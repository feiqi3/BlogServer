import assert from 'node:assert/strict';
import {onStart, onTick, friends} from '../../Server/Scripts/FriendLinks/main.mjs';

const rows = Array.from({length: 23}, (_, i) =>
    `[Site ${i}](https://blog.example/${i}) | | About ${i} | rss=https://feed.example/${i}`);
const post = {id: '17', content: ['Intro', '```links', ...rows, '```', '~~~links', rows[0], '~~~', 'Outro'].join('\r\n')};
const calls = {page: [], feed: []};
let pageStatus = 200, releasePage;
const pageGate = new Promise(resolve => { releasePage = resolve; });
globalThis.ctx = {
    db: {posts: {findByTitle: async () => post}},
    http: {async get(url) {
        const {hostname, pathname} = new URL(url);
        const id = Number(pathname.slice(1));
        if (hostname === 'feed.example') {
            calls.feed.push(id);
            return {status: 200, headers: [], body: '<feed><entry><updated>2025-12-31T22:15:00Z</updated></entry></feed>'};
        }
        assert.equal(hostname, 'blog.example');
        calls.page.push(id);
        await pageGate;
        return {status: id === 0 ? pageStatus : 200, headers: [], body: new ArrayBuffer(0)};
    }}
};
const settle = () => new Promise(resolve => setImmediate(resolve));
const view = () => friends.OnRequest({post})?.content ?? post.content;
async function tick(ids) {
    calls.page.length = calls.feed.length = 0;
    await onTick();
    await settle();
    assert.deepEqual(calls.page, ids);
    assert.deepEqual(calls.feed, ids);
}
const ids = rows.map((_, i) => i);
await onStart();
await settle();
assert.deepEqual(calls.feed, ids.slice(0, 10));
assert.deepEqual(calls.page, [0]);
assert.equal(friends.OnRequest({post}), null, 'First batch is still in progress');
await onTick(); // The first batch is still waiting for a webpage.
await settle();
assert.deepEqual(calls.feed, ids.slice(0, 10));
assert.deepEqual(calls.page, [0]);
releasePage();
await settle();
assert.deepEqual(calls.page, ids.slice(0, 10));
const firstView = friends.OnRequest({post});
assert.ok(firstView?.content.includes('updated='));
assert.strictEqual(friends.OnRequest({post}), firstView, 'Repeated visits reuse the prepared patch');
assert.equal(friends.OnRequest({post: {...post, id: '18'}}), null);
await tick(ids.slice(10, 20));
await tick(ids.slice(20));
assert.equal(view().match(/updated=2025-12-31T22:15:00.000Z/g).length, 24);

// Check the exact boundary and a recovery between failed checks on a small roster.
post.content = ['```links', rows[0], rows[1], '```', '~~~links', rows[0], '~~~', 'Outro'].join('\r\n');
assert.equal(friends.OnRequest({post}), null, 'An edit must not receive a patch for the previous content');
async function probe(status, offline) {
    pageStatus = status;
    await tick([0, 1]);
    const body = view();
    assert.equal(body.includes('## 失联友链'), offline);
    assert.equal(body.match(/\[Site 0\]/g).length, offline ? 1 : 2);
    if (offline) {
        assert.ok(body.indexOf('[Site 0]') > body.indexOf('## 失联友链'));
        assert.ok(body.indexOf('[Site 1]') < body.indexOf('## 失联友链'));
        assert.ok(!body.includes('~~~links'));
    }
    assert.ok(body.endsWith('Outro'));
}
await probe(503, false);
await probe(503, false);
await probe(200, false);
await probe(503, false);
await probe(429, false);
for (let i = 1; i <= 4; ++i) await probe(503, i === 4);
await probe(403, true);
await probe(206, false);
console.log('PASS 10/10/3 rotation, deduplication, overlap, cached dates, fourth failure and recovery');

const own = '[Own](https://WWW.FeiQi3.CN/) | | Blog | rss=https://feed.example/own';
const lookalike = '[Other](https://feiqi3.cn.example/) | | Other | rss=https://feed.example/1';
const manual = '[Manual](https://hub.example/one) | | Index';
const dated = '[Dated](https://hub.example/two) | | Index | rss=https://feed.example/own';
post.title = '友链';
post.content = ['Intro', '~~~links', own, rows[0], lookalike, '~~~', '```links aggregate', manual, dated,
    '```', '~~~links', own.replace('WWW.FeiQi3.CN/', 'feiqi3.cn'), '~~~', 'Outro'].join('\r\n');
await friends.OnSubmit({draft: post, postId: post.id}, {});
const requests = [];
let fail = false;
ctx.http.get = async url => {
    requests.push(url);
    if (url.startsWith('https://feed.example/')) {
        const year = url.endsWith('/own') ? 2026 : 2025;
        return {status: 200, headers: [], body: `<feed><entry><updated>${year}-01-01T00:00:00Z</updated></entry></feed>`};
    }
    return {status: fail && url === 'https://hub.example/one' ? 503 : 200, headers: []};
};
function checkSections(offline) {
    const body = view();
    assert.ok(body.includes('## 博客聚合站'));
    assert.equal(body.match(/\[Own\]/g).length, 1);
    assert.ok(body.indexOf('[Other]') < body.indexOf('## 博客聚合站'));
    const order = [ '## 博客聚合站', ...(offline ? ['[Dated]', '## 失联友链', '[Manual]'] : ['[Manual]', '[Dated]']),
        '## 本站', '[Own]', 'Outro' ];
    for (let i = 1; i < order.length; i++) assert.ok(body.indexOf(order[i]) > body.indexOf(order[i-1]), body);
}
checkSections(false); // The saved draft is ready even before the next tick.
await onTick(); await settle();
checkSections(false);
assert.ok(view().includes('updated=2026-01-01'));
fail = true;
for (let i = 0; i < 4; ++i) { await onTick(); await settle(); }
checkSections(true);
fail = false;
await onTick(); await settle();
checkSections(false);
assert.ok(!requests.some(url => /^https:\/\/(www\.)?feiqi3\.cn\//i.test(url)));
const plain = ['~~~links', manual, '~~~'].join('\n');
await assert.rejects(friends.OnSubmit({draft: {content: plain}, postId: post.id},
    {db: {posts: {get: async () => post}}}), /rss=/);
console.log('PASS own site pinned last, aggregation order, optional feeds, offline recovery and draft preview');
