# Friend links, feeds and avatar cache

The JS job in [main.mjs](../Server/Scripts/FriendLinks/main.mjs) downloads avatars
through FeiLib binary HTTP. Server bindings persist bounded images; visitors use
the original avatar, then Gravatar mirrors when applicable, then the local cache.
A missing cache ends with the existing placeholder. Ordinary comments keep their
existing mirror order and final default image.

Build with scripting enabled and deploy matching Server and blogweb builds.
Add settings to the active environment in `Server/resources/config/server.cfg`:

```text
ScriptAdminEnabled: true
ScriptIntervalMs: 1200000
ScriptMemoryLimitMiB: 8
AvatarCacheDirectory: /data/blog/cache/avatars
```

Upload `main.mjs` in `/background/scripts`, then select `friends` in the friend
article's hook selector and save. The example finds the article titled `友链`;
change `ARTICLE_TITLE` to match a custom `LinksPageTitle`. Keep existing packages:
add this file as `friend-avatars.mjs`, and re-export `friends` from the current
entry. Call its `onStart`, `onTick` and `onStop` from existing lifecycle hooks
rather than replacing unrelated hooks. For example:

```js
import * as avatars from './friend-avatars.mjs';
export const friends = avatars.friends;
export async function onStart() { await avatars.onStart(); }
export async function onTick() { await avatars.onTick(); }
export async function onStop() { await avatars.onStop(); }
```

Add a feed as the final field of each friend card in the article:

````markdown
```links
[Example](https://example.org) | https://example.org/avatar.png | Description | rss=https://example.org/feed.xml
```
````

The editor accepts an absolute HTTP(S) feed URL. Rows already saved without a
feed may be filled in gradually. New sites, new copies of legacy rows, and sites
that already have a feed require a feed when saved with the `friends` hook.
The card renderer hides the trailing RSS field.

Use a `links aggregate` fenced block for blog directories and aggregators. These
rows share a “博客聚合站” section in author order. Feeds are optional there.
An offline aggregator returns to this section on recovery. A friend card whose
host is `feiqi3.cn` or `www.feiqi3.cn` appears once in “本站” after all other
cards, including offline entries. Set `OWN_HOST` in the script to use another domain.

At startup and each `ScriptIntervalMs` tick, the script takes the next batch
of up to 10 distinct friend pages. It checks the pages and reads their explicit
feed URLs in parallel, with serial requests in each worker and no overlapping batches.
The newest article timestamp wins across RSS
`item` or Atom `entry` dates (including `pubDate`, `dc:date`, `updated` and
`published`). The text download limit is 1 MiB per feed.
When a batch finishes, the script sorts each `links` block, adds the dates and
offline section, and publishes the completed Markdown. `friends.OnRequest`
returns the prepared patch when the article ID and source content match.
For articles with fixed sections, startup and submission also prepare the layout
before network checks finish. A request with no matching view uses the current
source. Ties follow the author's row order. Rows without a
usable date follow the dated rows. An inaccessible or undated feed keeps its
last successful date until the script version is retired. The editor retains
the original Markdown order. A restart or script upload repopulates the dates.

Each card shows the age of the latest article (for example “3天前更新”).
Hover over the time for the exact UTC+8 date. Undated cards show “暂无更新记录”.
Four consecutive failed checks of a webpage move its card to “失联友链”.
One successful check restores it to its original group. A failed feed is
independent of a failed webpage. Indeterminate results such as HTTP 403,
HTTP 429 or a body exceeding the probe limit interrupt an incomplete streak.
Sites already marked offline wait for a successful response. Streaks and
offline membership are held in memory for this version of the script.

`friends.OnSubmit` validates feed fields and queues avatar work without
waiting for remote sites. Startup and periodic ticks scan the
stored article; they recover failed submissions/restarts without visitor work.
Successful avatars refresh after 24 hours. The scan rotates through the article
in batches of up to 10 unique URLs. Avatar downloads run two at a time, with a
5-second timeout per hop and at most 3 redirects.
HTTPS downgrades, private network destinations and compressed responses fail.
Failures retain the last successful file and retry at a later tick.

`ctx.avatarCache.get(url)` returns metadata or null;
`ctx.avatarCache.store(url, base64)` validates and atomically replaces one record.
Invocation-scoped `call.avatarCache` exposes the same APIs. The example converts
ArrayBuffers to base64 only for this existing JSON native-binding boundary.
It does not require changes to FeiLib bindings or arbitrary filesystem access.
`db.posts.findByTitle(title)` is a read-only model lookup.

Each image is limited to 128 KiB; accepted formats are PNG, JPEG, GIF, WebP and
SVG. Larger images need a smaller source URL; there is no automatic resizing.
Raster metadata is inspected, without decoding every pixel. SVG records reject
scripts/DOCTYPE/entities/foreignObject and use a sandbox CSP with external
resources disabled. URLs are limited to 2048 UTF-8 bytes; the cache holds at most
256 source URLs. It does not evict good avatars automatically.

Records use SHA-256 filenames under `AvatarCacheDirectory`, defaulting to
`Server/resources/cache/avatars`. No cache bytes or secrets belong in Git.
Include this directory in server backups; keep it outside public static folders.
The public, read-only `/avatar-cache?source=<encoded-original-url>` endpoint
never downloads anything. It supports ETag validation and a 10-minute browser
cache. A missing record returns 404 with `no-store`. Native file work uses a
bounded FeiLib JobPool and callbacks return to the existing Server job loop.

The script can refresh an avatar before a submitted article finishes saving;
cache files are independent of article transactions. Disabling or rolling back
the script leaves successful cache records available. Stop script work before
draining the cache worker and Server loop.
