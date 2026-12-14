# BlogServer 脚本编写与 Hook 指南

BlogServer 在服务端的 QuickJS 中运行 JavaScript。一个脚本包可以同时执行后台任务，以及处理绑定到它的文章。用 `onStart`、`onTick`、`onStop` 管理后台任务，用 `OnSubmit` 修改即将保存的草稿，用 `OnRequest` 修改本次页面展示。

本文对应 BlogServer `cf0c613` 和 blogweb `ad7c169` 所提供的脚本接口。

## 支持的 Hook

| Hook | 触发时机 | 入参和返回值 | 超时与失败处理 |
| --- | --- | --- | --- |
| `onStart(input, call)` | 脚本初次启用、热更新、回滚或服务重启恢复版本时，在候选版本生效前执行。 | `input` 为 `null`。可以初始化内存状态并等待异步操作。 | 最多 30 秒。失败时该候选版本无法启用，若已有运行版本则继续使用。 |
| `onTick(input, call)` | 开启周期调度时，脚本版本启用后安排第一次执行。每次成功后，按 `ScriptIntervalMs` 等待下一次，同一版本的周期任务串行执行。 | `input` 为 `null`。适合刷新缓存和定期读取外部数据。 | 每次最多 30 秒。抛错或超时会暂停后续调度。 |
| `onStop(input, call)` | 脚本在正常关闭、替换或回滚时退役，由宿主在处理在途调用后执行。 | `input` 为 `null`。适合停止继续排队并清理内存状态。 | 最多 30 秒。停止阶段的错误会记录，运行时继续关闭。 |
| `OnSubmit(event, call)` | 管理后台创建或修改文章，且文章选中了包含该 Hook 的组。在写库前执行。 | `{ draft, operation, postId }`。返回要保存的字段补丁，或返回 `null` 保留草稿。 | 最多 10 秒。脚本错误、非法补丁、超时或并发编辑冲突会让此次保存失败。 |
| `OnRequest(event, call)` | 渲染绑定文章的详情页前执行。由文章提供内容的 `/about` 和 `/links` 也走这个路径。 | `{ post, postId, request: { path, method } }`。返回本次展示的字段补丁，或返回 `null` 使用原文章。 | 最多 2 秒。脚本错误、非法补丁或超时会回退到原文章。渲染失败本身仍会返回错误。 |

名称区分大小写。三个生命周期 Hook 按需编写，通常只需要执行操作即可。它们的返回值不影响文章。文章 Hook 也可只实现其中一个。自动调用依靠上表的固定名称与触发点。自定义导出函数供其他模块导入或由 C++ 宿主显式调用。[生命周期实现](../FeiLib/src/Script/FScriptEngine.cpp) · [文章 Hook 实现](../Server/src/Service/ArticleHookService.cpp) · [文章页面入口](../Server/src/Controller/FrontGroundController.cpp)

## 入口文件与文章 Hook 组

推荐用根目录的 `main.mjs` 作为入口。生命周期函数直接在入口导出。文章 Hook 放进一个具名导出对象，导出名就是文章编辑页可选的组名。例如 `export const normalize = { OnSubmit, OnRequest }` 注册 `normalize` 组，多篇文章可以共享这组逻辑。

- 直接导出 `export function OnSubmit(...) {}` 或 `export function OnRequest(...) {}` 时，两者归入内置的 `default` 组。给其他组起名时，使用 1 至 64 个 ASCII 字母、数字、下划线或连字符。
- 多文件脚本用包内相对路径导入，如 `import { normalizeTitle } from './lib/title.mjs'`。在入口导出或重新导出需要由宿主识别的对象与函数。顶层适合声明常量、状态和函数，把 HTTP 请求和数据库操作放进 Hook。
- 兼容的旧式 `.js` 入口使用全局函数，例如 `function onTick(input, call) { … }`。带 `import` 和 `export` 的脚本选用 `.mjs` 入口。

后台接收 UTF-8 编码的 `.js` 和 `.mjs` 文件，最多 32 个。单文件最多 128 KiB，源码合计最多 512 KiB。入口在包根目录。文件路径使用 ASCII 字母、数字、下划线、连字符、点和目录分隔符 `/`。包内依赖应一起上传。[版本存储校验](../Server/ScriptRuntime/VersionStore.cpp) · [模块加载实现](../FeiLib/src/Script/ScriptRuntime.cpp)

## 一个完整的 main.mjs 示例

这个脚本在启动和周期执行时读取分类名。保存时校验并清理标题和摘要。访问文章时，如果分类名已缓存，就在页面标题后附加分类名。

```js
let categoryNames = new Map();

async function refreshCategories(call) {
    const categories = await call.db.categories.list({ limit: 100 });
    categoryNames = new Map(categories.map(category => [category.id, category.name]));
}

export async function onStart(_input, call) {
    await refreshCategories(call);
}

export async function onTick(_input, call) {
    await refreshCategories(call);
}

export function onStop() {
    categoryNames.clear();
}

export const normalize = {
    async OnSubmit({ draft }, call) {
        const title = draft.title.trim();
        if (!title) throw new Error('标题不能为空');
        const profile = draft.profile.trim();
        if (!profile) throw new Error('摘要不能为空');

        const category = draft.category_id
            ? await call.db.categories.get(draft.category_id)
            : null;
        if (!category) throw new Error('请选择有效的分类');

        return { title, profile };
    },

    OnRequest({ post }) {
        const categoryName = categoryNames.get(post.category_id);
        return categoryName ? { title: `${post.title} · 分类 ${categoryName}` } : null;
    },
};
```

在一篇测试文章上选择 `normalize`，填写有效分类、正文和封面图，再保存带首尾空格的标题和摘要。在编辑器中复查清理后的文字。访问文章页时，应看到类似“原来标题 · 分类 摄影”的标题。重新打开编辑器，存储的标题仍是清理后的文字。示例缓存最多 100 条分类，未缓存的分类继续使用原来标题。

## 文章事件与字段补丁

| 数据 | 内容 |
| --- | --- |
| `event.draft` | 保存前的草稿快照。更新时，宿主用存储值填补这次提交省略的可编辑字段。新建时，`event.postId` 为 `null`。更新时，`event.postId` 是十进制字符串。 |
| `event.operation` | `'create'` 或 `'update'`，仅由 `OnSubmit` 收到。 |
| `event.post` | 已存储文章的快照，由 `OnRequest` 收到。文章的 `id`、`category_id` 和 `user_id` 是十进制字符串。 |
| `event.request` | 当前请求的 `path` 和 `method`，仅由 `OnRequest` 收到。 |

补丁只写需要更改的字段，例如 `return { title: draft.title.trim() }`。直接修改 `event.draft` 或 `event.post` 的属性只影响本次 JavaScript 中的对象。宿主根据返回值应用更改。

| 用途 | 可返回字段 |
| --- | --- |
| `OnSubmit` 保存补丁 | `title`、`profile`、`content`、`titlepic`、`category_id`、`tags`、`allow_comment`、`allow_rss`、`hide` |
| `OnRequest` 展示补丁 | `title`、`profile`、`content`、`titlepic`、`allow_comment` |

`profile` 是摘要，`titlepic` 是封面图字段。返回正文 `content` 时直接给 Markdown 字符串，由宿主处理存储或渲染所需的转义。`allow_comment`、`allow_rss` 和 `hide` 使用整数 `0` 或 `1`。文章和分类 ID 推荐传十进制字符串。模型接口也接受 JavaScript 能精确表示的正整数。ID 和文章绑定的 `script_name` 由宿主和后台管理。[草稿、补丁与 ID 校验](../Server/ScriptRuntime/ArticleDraft.cpp)

应用保存补丁后，服务器继续校验文章。标题、摘要、正文和封面图须非空。可以在 `OnSubmit` 里补齐这些字段，再交给服务器保存。[文章保存校验](../Server/src/Service/AdminLogin.cpp)

## HTTP、定时器与数据访问

优先在 Hook 内使用第二个参数 `call`。经它启动的 HTTP、定时器和异步宿主操作归属本次调用，调用结束时会取消仍在进行的操作。全局 `ctx` 上的对应接口归属脚本版本，适合刻意脱离单次文章请求的后台工作。模块顶层声明的状态也由同一脚本版本的调用共享，更新脚本或重启会创建新的运行时。

| 接口 | 用法 |
| --- | --- |
| `call.http.get(url, options?)` | 发起异步 HTTP GET。返回 `{ status, body, headers }`。默认 `body` 是文本，设置 `responseType: 'arrayBuffer'` 可读取二进制。用 `status` 检查响应结果，重定向也作为响应返回。 |
| `call.after(ms, callback)` | 注册一次回调。需要等待时可写 `await new Promise(resolve => call.after(100, resolve))`。 |
| `call.db.posts.get(id)` 或 `call.db.posts.findByTitle(title)` | 按 ID 或标题查询一篇文章。查不到时返回 `null`。 |
| `call.db.posts.list(options?)` | 分页返回文章摘要，包含 `id`、`title`、`profile`、`category_id` 和 `updated_at`。读取正文时用 `.get(id)`。 |
| `call.db.categories.get(id)` 或 `call.db.categories.list(options?)` | 查询分类或分页列出分类。 |
| `call.db.posts.update(id, patch)` | 显式写入文章。用于允许模型写入的调用，如 `OnRequest`。写入会持久化，沿用保存补丁的字段规则，且不会递归触发文章 Hook。`OnSubmit` 的修改通过返回补丁提交。全局 `ctx.db` 用于读取。 |
| `call.avatarCache.get(url)` 或 `call.avatarCache.store(url, base64)` | 读取友链头像缓存元数据或持久化头像。接口在头像缓存服务初始化成功后提供。 |

分页选项为 `{ limit, offset }`，默认分别为 `20` 和 `0`。范围为 `limit` 1 至 100、`offset` 0 至 100000。BlogServer 将调用输入和输出 JSON 分别限制为 256 KiB。HTTP 响应和 QuickJS 堆另有独立上限，二进制数据适合在脚本内处理后返回小型 JSON 结果。[模型接口](../Server/ScriptRuntime/DatabaseModels.cpp) · [HTTP 选项和二进制响应](../FeiLib/docs/script-http.md) · [友链头像示例](friend-avatars.md)

`OnRequest` 的 2 秒预算包含等待 HTTP 的时间。如果渲染依赖外部数据，可以在 `onTick` 中提前刷新到内存，再由 `OnRequest` 读取缓存。

## 上传、绑定与验证

1. 使用以 `-DFEILIB_ENABLE_SCRIPT=ON` 构建的 BlogServer，并部署含脚本管理页的 blogweb。服务器在 `Server/resources/config/server.cfg` 的当前环境段设置 `ScriptAdminEnabled: true`，重启后生效。
2. 登录后台，打开 `/background/scripts`。选择 `main.mjs`，或选择包含入口和依赖的文件夹，再点击 **上传并启用**。在 **管理任务** 中等到成功，并核对 **当前版本** 和 **文章 hook 组**。
3. 打开文章编辑页，选中需要的 Hook 组，例如 `normalize`，然后保存。访问该文章的详情页验证 `OnRequest`，再回到编辑器核对真正保存的字段。
4. 在 **最近执行** 查看 `start`、`tick`、`stop`、`OnSubmit` 和 `OnRequest` 的耗时与错误。更新脚本时上传完整的包。需要恢复时点 **回滚到上一个版本**。回滚会启动上一个版本，先前已发生的网络或数据库副作用需要单独处理。

`ScriptIntervalMs` 默认是 `1200000`（20 分钟），设为 `0` 可关闭周期执行。正数范围为 10 到 86400000 毫秒。单用 `ScriptFile` 的本地加载模式适合生命周期任务，文章 Hook 的分组和绑定通过脚本后台使用。服务器还可配置 `ScriptStoreDirectory` 和每版本的 `ScriptMemoryLimitMiB`。[配置与版本管理](../Server/ScriptRuntime/README.md)

## 常见问题

| 现象 | 检查项 |
| --- | --- |
| 上传成功但文章编辑页没有目标组 | 确认选对了入口，目标组或根级文章 Hook 已从入口导出，且拼写为 `OnSubmit` 或 `OnRequest`。子模块中的组可以用 `export { normalize } from './lib/article.mjs'` 转出。 |
| `OnSubmit` 报错或保存失败 | 查看管理记录。检查返回值是否为合法字段补丁或 `null`，确认异步操作能在 10 秒内结束。遇到并发编辑冲突时重新加载文章后再保存。 |
| `OnRequest` 访问时仍显示原文 | 确认文章选了包含 `OnRequest` 的组，并访问文章详情页。再检查是否返回了 `null`，或是否触发了非法补丁、异常或 2 秒超时所导致的回退。 |
| `onTick` 执行一次后停止 | 检查 `ScriptIntervalMs` 和最近的 `tick` 记录。若某次失败，修正后上传改动过的完整脚本包以恢复调度。 |

## 友链按 RSS 更新时间排序

将[友链脚本](../Server/Scripts/FriendLinks/main.mjs)上传并启用，在友链文章中绑定 `friends` 组。如果已有脚本包，从原入口转出 `friends`，并在对应的生命周期函数中调用友链脚本的 `onStart`、`onTick` 和 `onStop`。前端使用支持 RSS 字段的友链卡片渲染器。

````markdown
```links
[站点名称](https://example.org) | https://example.org/avatar.png | 站点简介 | rss=https://example.org/feed.xml
```
````

普通博客的订阅地址手动填在每行最后。已保存的旧友链可分批补齐。绑定后新增普通友链或修改站点地址时，`friends.OnSubmit` 要求填写完整的 HTTP(S) 订阅地址，已经补过的地址也需要保留。保存时只检查格式。

自己的博客可以照常写在 `links` 中。脚本按域名识别 `feiqi3.cn` 和 `www.feiqi3.cn`，在所有友链栏位之后的「本站」栏显示一次。聚合站使用 `links aggregate` 块，脚本自动生成「博客聚合站」标题，按原文顺序展示。聚合站的 RSS 可选，填写后仍显示更新时间。聚合站沿用网页失联和恢复规则，本站始终置底。

````markdown
```links aggregate
[博客目录](https://directory.example.org) | | 独立博客索引
[博客周刊](https://weekly.example.org) | | 每周精选 | rss=https://weekly.example.org/feed.xml
```
````

脚本在启动时和每个调度周期轮流抓取一批友链，周期由 `ScriptIntervalMs` 控制（默认 20 分钟），每批最多 10 个不同的网页地址。例如 23 个地址分三次检查，分别处理 10、10、3 个，第四次从头开始。上一批仍在运行时跳过这次调度。每批网页和 RSS 检查都完成后，后台按已知时间排好普通博客，生成包含日期和失联栏的完整展示正文，再一次性替换内存缓存。含本站或聚合站的文章在启动扫描和提交时会先准备好固定栏位。访问时 `friends.OnRequest` 只核对并读取匹配的结果，缺少对应展示缓存时使用当前保存的原文。

卡片按该站 RSS 或 Atom 中最新一篇文章的时间显示「刚刚更新」「3天前更新」等相对时间。将鼠标悬停在时间上可查看 UTC+8 的具体日期和时刻。每个普通博客分组内按更新时间倒序排列，同一时间沿用编辑顺序。订阅读取失败时保留已有时间，从未读到有效时间的卡片显示「暂无更新记录」并排在分组末尾。

同一网页连续四次检查失败后，后台生成展示正文时会把卡片移入「失联友链」栏。下次检查能打开网页时，卡片回到作者原来的分组。RSS 读取失败独立于网页失败次数。网页的 DNS、连接、超时、证书错误和 HTTP 404、408、410、5xx 计作失败。403、429 或探测限制等无法判定的结果会中断尚未达到四次的计数，已失联的站点继续等待成功响应。日期和计数保存在当前脚本版本的内存中，重启或重新启用后重新采集。友链正文只需手动填写订阅地址。
