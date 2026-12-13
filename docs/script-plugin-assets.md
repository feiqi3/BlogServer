# BlogServer 脚本包中的网页资源

服务端继续加载一个活动脚本包。发布一个新包会同时替换服务端脚本和网页资源。已有文章钩子、友链逻辑等需要保留的功能，应一并放入新包。生产环境启用脚本管理后，先在本地实例验证。

## 文件约定

上传入口仍为 POST /api/scripts，使用后台会话、同源 JSON 和 X-Blog-Script-Request 请求头。请求包含入口 entry 和路径到 UTF-8 文件文本的映射 files。下例是 files 中 manifest.json 文件的内容。

~~~json
{
  "id": "train",
  "version": "1.0",
  "admin": { "title": "列车", "page": "admin/index.html" },
  "mounts": [{ "slot": "home.hero", "page": "client/index.html" }]
}
~~~

- 入口在根目录。服务端模块沿用 32 个文件、单个 128 KiB、合计 512 KiB 的限制。
- 清单最多 16 KiB，可只提供 admin 或 mounts。槽位名不得重复，引用的 HTML 必须在包里。
- 有清单时，admin/ 和 client/ 是**公开资源目录**，只支持一级文件名及 .html、.js、.mjs、.css、.json 后缀。合计最多 64 个文件、3 MiB。整个上传 JSON 编码后不得超过 4 MiB。不要在公开资源和清单中保存密钥或后台配置。
- 服务端代码在独立目录由 QuickJS 读取。网页中使用相对路径加载外部脚本、模块和样式。脚本响应允许跨来源的无凭证访问。页面使用 sandbox allow-scripts，脚本只允许来自自身站点，外部网络请求限定 GeoJS 和 Open-Meteo。
- 旧版本没有清单时保留原来的纯服务端模块格式。直接从 ScriptFile 启动只能读取服务端代码，网页资源需由管理员上传完整脚本包。

## 热更新和回滚

上传后根据 jobId 轮询 GET /api/scripts/jobs/{id}。校验和脚本启动成功后，通过 GET /api/site/plugin 读取 version 和 manifest。version 是对入口和全部文件计算的 64 位小写 SHA-256，独立于清单中的展示版本号。没有活动网页时 version 为空字符串，manifest 为 null。

宿主应定期获取清单，在版本变化时通过 /api/site/assets/{version}/{page} 加载新 iframe，如 /api/site/assets/{version}/client/index.html。资源内容随版本固定，服务器只在内存提供活动版本和上一个版本。页面切换期间可以保留旧 iframe 直至新版准备好。服务端不会自动检测浏览器脚本运行故障。使用 POST /api/scripts/rollback 和原有后台鉴权恢复上一版本，之后检查清单并刷新预览。

宿主 iframe 也应启用 sandbox="allow-scripts" 并检查消息来源窗口和协议。插件不能拿到后台会话、任意 URL 代理或通用管理能力。通过受限消息传递草稿，在宿主页面由管理员主动保存。反向代理必须保留 CSP、CORS、Content-Type 和 Cache-Control 响应头。

## 验证

Tests/ScriptBindingTest/admin_smoke_checks.py 通过真实 Server 及隔离数据库检查公开清单、资源大小限制、内容类型、版本与回滚。运行入口是 server_smoke.py 的 --admin 模式。
## 从零写一个可配置的脚本

启用带脚本运行时的 BlogServer，部署对应的 blogweb，将服务配置 ScriptAdminEnabled 设为 true。首次启用需要重新启动服务。登录 /background/scripts 后，纯脚本可选择单个 main.mjs，带页面的插件选择包含入口的文件夹。上传成功即启用。服务一次运行一个包，替换前合并现有钩子、友链等入口，先用测试实例调试。

下例可独立放进测试包 main.mjs。脚本负责声明可见字段和默认值，后台负责渲染表单，路由负责确定对外返回什么。

~~~js
export function settingsSchema() {
  return {
    id: 'notice', title: '首页公告',
    fields: {
      enabled: {type:'boolean',label:'显示',default:true},
      text: {type:'text',label:'内容',default:'欢迎回来'},
      size: {type:'number',label:'字号',min:12,max:24,default:16},
      ink: {type:'color',label:'文字颜色',default:'#334455'},
      align: {type:'select',label:'对齐',choices:['left','center'],default:'left'}
    }
  }
}

export const routes = {
  notice({options,route,slot,method}) {
    if (!options.enabled) return {enabled:false}
    return {enabled:true,text:options.text,size:options.size,ink:options.ink,align:options.align}
  }
}
~~~

1. 激活后检查后台是否出现“首页公告”，修改文字。
2. 在“公开路由与全局槽位”中保留旧绑定，路由新增一行 `notice = routes.notice`，槽位新增一行 `home.notice = notice`。
3. 单击“保存并生效”。访问 `/api/site/routes/notice` 和 `/api/site/slots/home.notice`，两者都应返回新文字。新槽位只提供数据，页面需要有相应消费组件。
4. 保留相同 id 再增加字段，重新上传包。兼容旧值继续生效，新增字段取 default。换用途时更换 id。后台内置的五类控件无需重新构建网页。自定义控件可随包提供 admin 页面。

### 声明和调用约定

- settingsSchema 在激活时读取，返回 JSON 对象，最多 80 个字段，声明上限 16 KiB。每项必须有 label、type、合法 default。标识使用 1 至 64 个英文字母、数字、点、下划线或连字符。文本上限 512 UTF-8 字节，颜色用 #RRGGBB，数值必须有 min/max，下拉 choices 最多 64 个字符串。
- 只有显式绑定的 routes 函数用于公开 GET。请求事件含 method、route、slot、options，直接访问路由时 slot 为空。列车绑定另含 config，具体示例见 Server/Scripts/Train/main.mjs。返回一个 JSON 对象，限 16 KiB，调用预算 750 ms。不要输出敏感数据，也不要在浏览器可见的选项中保存密钥。
- 管理端 GET /api/scripts/site 读取 settings。POST 同一路径提交完整 settings，保留 revision、schema、routes、slots、train，修改 options。持有登录会话，使用同源 application/json 和 X-Blog-Script-Request: 1。版本冲突时重新读取并合并，不要覆盖其他人的修改。脚本包回滚和配置保存各自独立。
- 首页面板默认绑定 `train-config = routes.train`、`home.hero = train-config`。配套插件指定 widget 为 train，画质策略通过 options 传入，场景参数通过 config 传入。若想更换背景，更新清单和路由，保留宿主与插件间的消息协议。
- 设置页发送 scene:admin-ready 后，宿主用 scene:admin-init 提供 scene、options 和 weather。插件可发 scene:options-change 回传 options 草稿，或 scene:admin-change 回传列车 scene 和 valid。宿主保留保存按钮及鉴权，插件没有通用管理 API。场景接口见 TrainTravelling 的 docs/train-integration.md。
