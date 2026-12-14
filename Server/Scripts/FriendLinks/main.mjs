// Upload this module, or re-export its hooks from the active package's entry.
const ARTICLE_TITLE = '友链'; // Match LinksPageTitle when customized.
const OWN_HOST = 'feiqi3.cn';
const REFRESH_MS = 24 * 60 * 60 * 1000;
const MAX_BYTES = 128 * 1024;
const TIMEOUT_MS = 5000;
const BATCH_SIZE = 10;
const CONCURRENCY = 2;
const OFFLINE_AFTER = 4;
const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
let stopping = false;
let nextUrl = 0;
const queued = new Set();
const known = new Map();
const inFlight = new Set();
function remember(url, record) {
    known.delete(url); known.set(url, record);
    if (known.size > 256) known.delete(known.keys().next().value);
}

function parseLinks(content) {
    const lines = content.split(/(\r?\n)/), groups = [];
    let fence = '', group = null;
    for (let i = 0; i < lines.length; i += 2) {
        const marker = lines[i].match(/^ {0,3}(`{3,}|~{3,})(.*)$/);
        if (!fence && marker) {
            fence = marker[1];
            const [language, kind] = marker[2].trim().split(/\s+/);
            if (language === 'links') {
                group = {open: i, end: lines.length - 1, closed: false, fence, aggregate: kind === 'aggregate', rows: []};
                groups.push(group);
            }
        } else if (marker && marker[1].startsWith(fence) && !marker[2].trim()) {
            if (group) { group.end = i; group.closed = true; }
            fence = '';
            group = null;
        } else if (group) {
            const row = lines[i].trim().match(/^\[([^\]]+)\]\(([^)]+)\)\s*\|\s*([^|]*)(?:\|(.*))?$/);
            if (!row) continue;
            const rss = row[4]?.match(/(?:^|\|)\s*rss\s*=\s*([^|]*)$/i);
            const site = row[2].trim();
            const host = site.match(/^https?:\/\/([^:/?#@]+)(?::\d+)?(?:[/?#]|$)/i)?.[1].toLowerCase();
            group.rows.push({index: i, name: row[1], site, avatar: row[3].trim(), feed: rss?.[1].trim(),
                aggregate: group.aggregate, own: host === OWN_HOST || host === 'www.' + OWN_HOST});
        }
    }
    return {lines, groups};
}

function linkRows(content) {
    return parseLinks(content).groups.flatMap(group => group.rows);
}

function validHttpUrl(url) {
    if (!url || url.length > 2048 || /[\s\\#<>]/.test(url)) return false;
    const address = url.match(/^https?:\/\/(?:[a-zA-Z0-9.-]+|\[[\da-fA-F:]+\])(?::(\d{1,5}))?(?:[/?].*)?$/);
    return !!address && (!address[1] || (+address[1] > 0 && +address[1] <= 65535));
}

async function validateFeeds(rows, postId, call) {
    const missing = [];
    for (const row of rows) {
        if (row.feed === undefined) {
            if (!row.aggregate) missing.push(row);
        } else if (!validHttpUrl(row.feed)) throw Error(`友链「${row.name}」的 RSS 地址必须是完整的 HTTP(S) 地址`);
    }
    if (!missing.length) return;
    // Grandfather only as many RSS-less rows as the saved article had for that site.
    const previous = postId ? await call.db.posts.get(postId) : null;
    const allowance = new Map();
    if (previous) {
        for (const row of linkRows(previous.content)) {
            if (!row.aggregate && row.feed === undefined) allowance.set(row.site, (allowance.get(row.site) || 0) + 1);
        }
    }
    for (const row of missing) {
        const count = allowance.get(row.site) || 0;
        if (!count) throw Error(`请在友链「${row.name}」行末填写 | rss=https://…`);
        allowance.set(row.site, count - 1);
    }
}

function base64(buffer) {
    const bytes = new Uint8Array(buffer), parts = [];
    // Small chunks avoid a large argument list or one JS object per four bytes.
    for (let begin = 0; begin < bytes.length; begin += 768) {
        let part = '';
        for (let i = begin; i < Math.min(begin + 768, bytes.length); i += 3) {
            const a = bytes[i], b = bytes[i + 1], c = bytes[i + 2];
            part += alphabet[a >> 2] + alphabet[((a & 3) << 4) | ((b ?? 0) >> 4)] +
                (i + 1 < bytes.length ? alphabet[((b & 15) << 2) | ((c ?? 0) >> 6)] : '=') +
                (i + 2 < bytes.length ? alphabet[c & 63] : '=');
        }
        parts.push(part);
    }
    return parts.join('');
}

function redirect(base, location) {
    // QuickJS has no browser URL object. Support ordinary absolute/root/query/
    // relative HTTP locations; the native client validates each resolved URL.
    if (/^https?:\/\//.test(location)) return location;
    const match = base.match(/^(https?):\/\/([^/?#]+)([^?#]*)(?:\?[^#]*)?/);
    if (!match || /[\s\\]/.test(location)) throw Error('Invalid redirect');
    const origin = `${match[1]}://${match[2]}`;
    if (location.startsWith('//')) return `${match[1]}:${location}`;
    if (location.startsWith('/')) return origin + location;
    if (location.startsWith('?')) return origin + (match[3] || '/') + location;
    if (/^[a-z][a-z0-9+.-]*:/i.test(location)) throw Error('Unsupported redirect');
    const [, relativePath, suffix] = location.match(/^([^?#]*)(.*)$/);
    const path = (match[3] || '/').replace(/[^/]*$/, '') + relativePath;
    const normalized = [];
    for (const part of path.slice(1).split('/')) {
        if (part === '..') normalized.pop(); else if (part !== '.') normalized.push(part);
    }
    return origin + '/' + normalized.join('/') + suffix;
}

async function getFollowingRedirects(source, options) {
    let url = source;
    for (let hop = 0; hop <= 3; ++hop) {
        if (stopping) throw Error('Script is stopping');
        const response = await ctx.http.get(url, {...options, timeoutMs: TIMEOUT_MS});
        if ([301, 302, 303, 307, 308].includes(response.status)) {
            const location = response.headers.find(([name]) => name.toLowerCase() === 'location')?.[1];
            if (!location || hop === 3) throw Error('HTTP redirect limit');
            const next = redirect(url, location);
            if (url.startsWith('https:') && !next.startsWith('https:')) throw Error('TLS downgrade');
            url = next; continue;
        }
        return response;
    }
    throw Error('HTTP redirect limit');
}

async function download(source, options) {
    const response = await getFollowingRedirects(source, options);
    if (response.status !== 200) throw Error('HTTP status ' + response.status);
    const encoding = response.headers.find(([name]) => name.toLowerCase() === 'content-encoding')?.[1];
    if (encoding && encoding.toLowerCase() !== 'identity') throw Error('Encoded response unsupported');
    return response.body;
}

async function refresh(url) {
    let record = known.get(url);
    if (!record) record = await ctx.avatarCache.get(url);
    if (record && Date.now() - record.cachedAt < REFRESH_MS) { remember(url, record); return; }
    const bytes = await download(url, {responseType: 'arrayBuffer', maxBytes: MAX_BYTES});
    if (!bytes.byteLength) throw Error('Empty avatar');
    if (!stopping) remember(url, await ctx.avatarCache.store(url, base64(bytes)));
}

function pump() {
    while (!stopping && inFlight.size < CONCURRENCY && queued.size) {
        const url = queued.values().next().value;
        queued.delete(url); inFlight.add(url);
        // Intentionally version-scoped: submission completion must not cancel
        // the refresh or make article persistence depend on a remote avatar.
        refresh(url).catch(() => { /* Keep the previous successful cache. */ }).finally(() => {
            inFlight.delete(url); pump();
        });
    }
}
function enqueue(rows) {
    if (stopping) return;
    const sources = [...new Set(rows.map(row => row.avatar).filter(url => /^https?:\/\/[^\s]+$/.test(url) && url.length <= 2048))];
    if (!sources.length) { nextUrl = 0; return; }
    nextUrl %= sources.length;
    const now = Date.now();
    for (let scanned = 0; scanned < Math.min(BATCH_SIZE, sources.length) && queued.size < BATCH_SIZE; ++scanned) {
        const url = sources[nextUrl];
        nextUrl = (nextUrl + 1) % sources.length;
        const cached = known.get(url);
        if (!inFlight.has(url) && (!cached || now - cached.cachedAt >= REFRESH_MS)) queued.add(url);
    }
    pump();
}
// QuickJS has no DOMParser. Read only dates directly inside feed items/entries.
// Skip comments, quoted attributes and CDATA so embedded article markup stays opaque.
function latestEntryTime(xml) {
    const tag = /<(\/?)([\w:.-]+)(?=[\s/>])(?:[^"'<>]|"[^"]*"|'[^']*')*>/y;
    const stack = [];
    let root = '', entryDepth = 0, dateStart = -1, latest = -Infinity, pos = 0;
    while ((pos = xml.indexOf('<', pos)) !== -1) {
        let endMarker;
        if (xml.startsWith('<!--', pos)) endMarker = '-->';
        else if (xml.startsWith('<![CDATA[', pos)) endMarker = ']]>';
        else if (xml.startsWith('<?', pos)) endMarker = '?>';
        if (endMarker) {
            const end = xml.indexOf(endMarker, pos + 2);
            if (end < 0) return;
            pos = end + endMarker.length;
            continue;
        }
        tag.lastIndex = pos;
        const match = tag.exec(xml);
        if (!match) return;
        const name = match[2], local = name.split(':').pop().toLowerCase();
        const empty = match[0].endsWith('/>');
        if (match[1]) {
            if (stack.pop() !== name) return;
            if (dateStart >= 0 && stack.length === entryDepth) {
                if (pos - dateStart <= 128) {
                    const raw = xml.slice(dateStart, pos).trim().replace(/^<!\[CDATA\[([\s\S]*)\]\]>$/, '$1').trim();
                    const time = Date.parse(raw);
                    if (Number.isFinite(time)) latest = Math.max(latest, time);
                }
                dateStart = -1;
            }
            if (stack.length < entryDepth) entryDepth = 0;
        } else if (!empty) {
            if (!stack.length) {
                if (root || !['rss', 'rdf', 'feed'].includes(local)) return;
                root = local;
            }
            stack.push(name);
            const depth = stack.length;
            if ((root === 'feed' && depth === 2 && local === 'entry') ||
                (root === 'rdf' && depth === 2 && local === 'item') ||
                (root === 'rss' && depth === 3 && stack[1] === 'channel' && local === 'item')) {
                entryDepth = depth;
            } else if (entryDepth && depth === entryDepth + 1 &&
                       ['pubdate', 'date', 'updated', 'published'].includes(local)) {
                dateStart = tag.lastIndex;
            }
        }
        pos = tag.lastIndex;
    }
    if (!stack.length && Number.isFinite(latest)) return latest;
}

const feedTimes = new Map();

async function refreshFeeds(sources) {
    for (const url of sources) {
        if (stopping) break;
        try {
            const xml = await download(url, {maxBytes: 1024 * 1024});
            const time = latestEntryTime(xml);
            if (time !== undefined && !stopping) feedTimes.set(url, time);
        } catch { /* An unavailable feed keeps its last successful date. */ }
    }
}

const siteFailures = new Map();

function pageUrl(site) {
    const url = site.split('#', 1)[0];
    if (!validHttpUrl(url)) return null;
    return url.replace(/^(https?:\/\/)([^/?]+)(.*)$/, (_, scheme, host, path) =>
        scheme + host.toLowerCase() + (path.startsWith('/') ? path : '/' + path));
}

// The host rejects request promises with a message string. Count transport
// failures, while local limits and access policy cannot establish an outage.
async function pageReachability(url) {
    try {
        const {status} = await getFollowingRedirects(url, {
            headers: {Range: 'bytes=0-1023'}, responseType: 'arrayBuffer', maxBytes: 512 * 1024
        });
        if (status >= 200 && status < 300) return 'up';
        if ([404, 408, 410].includes(status) || (status >= 500 && status < 600)) return 'down';
    } catch (error) {
        if (/^(?:Host resolution failed|Request deadline exceeded|TCP connection failed|Socket error|TLS (?:certificate verification|handshake or certificate verification) failed|(?:HTTP|TLS) (?:request write|response read) failed|Connection closed before response|Unexpected EOF before complete HTTP response)$/.test(String(error))) return 'down';
    }
    return 'unknown';
}

async function checkSites(sites) {
    for (const url of sites) {
        if (stopping) break;
        const status = await pageReachability(url);
        const count = siteFailures.get(url) || 0;
        if (status === 'down') siteFailures.set(url, Math.min(OFFLINE_AFTER, count + 1));
        else if (status === 'up' || count < OFFLINE_AFTER) siteFailures.delete(url);
    }
}

function sortedView(content, parsed) {
    const {groups} = parsed;
    const lines = parsed.lines.slice();
    const offline = new Map();
    const aggregates = [];
    let own = null;
    for (const group of groups) {
        const active = [];
        for (const row of group.rows) {
            const url = pageUrl(row.site);
            const time = feedTimes.get(row.feed);
            if (time !== undefined) lines[row.index] += ' | updated=' + new Date(time).toISOString();
            if (row.own) {
                own ??= lines[row.index];
            } else if (siteFailures.get(url) === OFFLINE_AFTER) {
                if (!offline.has(url)) offline.set(url, lines[row.index]);
            } else if (row.aggregate) {
                aggregates.push(lines[row.index]);
            } else {
                active.push(row);
                continue;
            }
            lines[row.index] = '';
            lines[row.index + 1] = '';
        }
        // Remove an emptied card grid while preserving non-card author text.
        if (!active.length && group.rows.length &&
            !lines.slice(group.open + 1, group.closed ? group.end : group.end + 1).join('').trim()) {
            lines.fill('', group.open, group.end + 1);
        }
        const sorted = active.slice().sort((a, b) => {
            const first = feedTimes.get(a.feed) ?? -Infinity;
            const second = feedTimes.get(b.feed) ?? -Infinity;
            return first === second ? a.index - b.index : second - first;
        }).map(row => lines[row.index]);
        active.forEach((row, i) => { lines[row.index] = sorted[i]; });
    }
    if (aggregates.length || offline.size || own !== null) {
        const last = groups[groups.length - 1], newline = content.includes('\r\n') ? '\r\n' : '\n';
        if (!last.closed && lines[last.open]) lines[last.end] += newline + last.fence;
        const sections = [['博客聚合站', aggregates], ['失联友链', [...offline.values()]], ['本站', own === null ? [] : [own]]];
        for (const [title, entries] of sections) {
            if (entries.length) lines[last.end] += ['', '', '## ' + title, '', '```links', ...entries, '```', ''].join(newline);
        }
    }
    const updated = lines.join('');
    return updated === content ? null : {content: updated};
}

let remainingSites = new Set();
let activeBatch = null;
let preparedView = null;
let submittedView = null;

async function scan() {
    if (stopping || activeBatch) return;
    const post = await ctx.db.posts.findByTitle(ARTICLE_TITLE);
    if (stopping || activeBatch) return;
    const source = post?.content ?? '';
    const parsed = parseLinks(source);
    const rows = parsed.groups.flatMap(group => group.rows);
    // Publish fixed sections before waiting for the first remote response.
    if (post && (post.id !== preparedView?.id || source !== preparedView?.source) &&
        rows.some(row => row.own || row.aggregate)) {
        preparedView = {id: post.id, source, patch: sortedView(source, parsed)};
    }
    const bySite = new Map();
    const currentFeeds = new Set();
    for (const row of rows) {
        const key = pageUrl(row.site) ?? row.site;
        if (!bySite.has(key)) bySite.set(key, []);
        bySite.get(key).push(row);
        if (row.feed) currentFeeds.add(row.feed);
    }
    for (const url of feedTimes.keys()) if (!currentFeeds.has(url)) feedTimes.delete(url);
    for (const url of siteFailures.keys()) if (!bySite.has(url)) siteFailures.delete(url);
    for (const key of remainingSites) if (!bySite.has(key)) remainingSites.delete(key);
    if (!remainingSites.size) remainingSites = new Set(bySite.keys());
    const batch = [], sites = [];
    for (const key of remainingSites) {
        batch.push(...bySite.get(key));
        sites.push(key);
        remainingSites.delete(key);
        if (sites.length === BATCH_SIZE) break;
    }
    enqueue(batch);
    // The two version-scoped workers run serial requests within this batch.
    activeBatch = Promise.all([
        refreshFeeds(new Set(batch.map(row => row.feed).filter(validHttpUrl))),
        checkSites(sites.filter(site => validHttpUrl(site) && bySite.get(site).some(row => !row.own)))
    ]).then(() => {
        if (!stopping) {
            preparedView = post ? {id: post.id, source, patch: sortedView(source, parsed)} : null;
        }
    }).finally(() => { activeBatch = null; });
}

export async function onStart() { await scan(); }
export async function onTick() { await scan(); }
export async function onStop() {
    stopping = true;
    queued.clear();
    await activeBatch;
}
export const friends = {
    async OnSubmit(event, call) {
        const source = event.draft.content;
        const parsed = parseLinks(source);
        const rows = parsed.groups.flatMap(group => group.rows);
        await validateFeeds(rows, event.postId, call);
        if (event.draft.title === ARTICLE_TITLE && rows.some(row => row.own || row.aggregate)) {
            submittedView = {id: event.postId, source, patch: sortedView(source, parsed)};
        }
        enqueue(rows);
        return null;
    },
    OnRequest({post}) {
        if (preparedView && post.id === preparedView.id && post.content === preparedView.source) {
            return preparedView.patch;
        }
        if (submittedView && post.title === ARTICLE_TITLE && post.content === submittedView.source &&
            (submittedView.id === null || submittedView.id === post.id)) return submittedView.patch;
        return null;
    }
};
