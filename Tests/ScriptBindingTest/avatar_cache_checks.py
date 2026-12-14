"""Real script/cache integration; fixtures live in a private mount/network namespace."""
import base64
import concurrent.futures
import http.client
import json
from pathlib import Path
import sqlite3
import ssl
import subprocess
import urllib.parse
import urllib.request
import urllib.error
import xml.etree.ElementTree as ET
import admin_smoke_checks as admin

def exercise(url,seen,resources,state,png):
    admin.login();admin.until(lambda:admin.status()['ready'])
    module=(Path(__file__).resolve().parents[2]/'Server/Scripts/FriendLinks/main.mjs').read_text()
    wrapper="""import * as job from './friends.mjs';
export const friends=job.friends;
export async function onStart(){await job.onStart()}
export async function onTick(){await job.onTick()}
export async function onStop(){await job.onStop();await ctx.http.get('FIXTURE/stop')}
export const inspect={async OnSubmit(event,call){
 const input=JSON.parse(event.draft.content);let value;
 try{value=input.data===undefined?await call.avatarCache.get(input.url):await call.avatarCache.store(input.url,input.data)}
 catch(error){value={error:String(error)}}
 return {profile:JSON.stringify(value)};
}};
""".replace('FIXTURE',url)
    def upload(suffix=''):
        admin.finish(admin.upload('main.mjs',{'main.mjs':wrapper+suffix,'friends.mjs':module}))
    upload()
    def draft(title,content,group='friends'):
        return {'title':title,'content':content,'profile':'Fixture','titlepic':'fixture.png','category_id':'1',
                'allow_comment':0,'allow_rss':0,'hide':0,'script_name':group}
    def save(value):
        result=admin.request('/api/blog',value);assert result['result']==200,result;return result['id']
    def inspect(source,data=None):
        value={'url':source}
        if data is not None:value['data']=data
        post=save(draft('Storage inspection',json.dumps(value),'inspect'))
        record=admin.request('/api/blog/'+post)
        if isinstance(record,bytes):record=json.loads(record)
        return json.loads(record['profile'])
    def fetch(source,tls=False,headers=None):
        path='/avatar-cache?source='+urllib.parse.quote(source,safe='')
        request=urllib.request.Request(('https' if tls else 'http')+'://127.0.0.1'+path,headers=headers or {})
        try:response=urllib.request.urlopen(request,context=ssl._create_unverified_context() if tls else None,timeout=5)
        except urllib.error.HTTPError as error:response=error
        with response:return response.status,response.headers,response.read()
    avatar=url+'/friend/avatar.png?a=1&b=two%20words'
    content=f'```links\n[One]({url}/pages/legacy) | {avatar} | Description\n[Duplicate]({url}/pages/other) | {avatar} | Other\n```'
    admin.request('/api/blog', draft('友链',content), expected=400)
    admin.request('/api/blog',draft('友链',content,''))  # Existing links can be migrated incrementally.
    with sqlite3.connect(resources/'database/blog.db') as db:
        post=str(db.execute("SELECT id FROM Posts WHERE title='友链'").fetchone()[0])
    def edit(updated):
        return dict(draft('友链',updated), id=post)
    save(edit(content))
    admin.until(lambda:fetch(avatar)[0]==200)
    assert fetch(avatar)[2]==png
    assert seen.count('/friend/avatar.png?a=1&b=two%20words')==1,'No URL deduplication'
    assert fetch(url+'/never-cached')[0]==404
    before=len(seen)
    for _ in range(5):admin.request('/links')
    assert all(path.startswith('/pages/') for path in seen[before:]),'Unexpected download during visits'
    status,headers,body=fetch(avatar,True)
    assert status==200 and body==png and headers['Content-Type'].startswith('image/png')
    assert headers['X-Content-Type-Options']=='nosniff'
    assert fetch(avatar,True,{'If-None-Match':headers['ETag']})[0]==304
    with concurrent.futures.ThreadPoolExecutor(max_workers=10) as executor:
        assert all(result[2]==png for result in executor.map(lambda _:fetch(avatar),range(20)))
    binary=base64.b64encode(png).decode()
    maximum=base64.b64encode(png+b'\0'*(128*1024-len(png))).decode()
    large=url+'/large-avatar';assert inspect(large,maximum)['size']==128*1024
    assert len(fetch(large)[2])==128*1024,'128 KiB bridge lost bytes'
    assert inspect(avatar)['size']==len(png)
    for invalid in ('!', 'AAAA=',base64.b64encode(b'<html>bad</html>').decode(),base64.b64encode(b'\0'*(128*1024+1)).decode()):
        assert 'error' in inspect(avatar,invalid)
        assert fetch(avatar)[2]==png,'Invalid refresh damaged cached image'
    assert 'error' in inspect('../outside',binary)
    svg=url+'/svg';image=b'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1 1"><path d="M0 0h1v1H0"/></svg>'
    assert inspect(svg,base64.b64encode(image).decode())['type']=='image/svg+xml'
    assert fetch(svg)[2]==image and 'sandbox' in fetch(svg)[1]['Content-Security-Policy']
    for malicious in (b'<svg><script>alert(1)</script></svg>',b'<!DOCTYPE svg><svg/>'):
        assert 'error' in inspect(svg,base64.b64encode(malicious).decode())
        assert fetch(svg)[2]==image
    # Expire only this temporary fixture. A failed periodic refresh must keep it.
    cache=resources/'cache/avatars'
    for record in cache.glob('*.avatar'):
        fields,body=record.read_bytes().split(b'\n',1)
        metadata=json.loads(fields);metadata['cachedAt']=0
        record.write_bytes(json.dumps(metadata).encode()+b'\n'+body)
    state['fail']=True;before=seen.count('/friend/avatar.png?a=1&b=two%20words')
    upload('\n// restart refresh state\n')
    admin.until(lambda:seen.count('/friend/avatar.png?a=1&b=two%20words')>before)
    assert fetch(avatar)[2]==png,'Network failure removed last successful avatar'
    assert inspect(avatar)['cachedAt']==0
    state['fail']=False
    admin.until(lambda:inspect(avatar)['cachedAt']>0)
    assert fetch(avatar)[2]==png
    assert not list(cache.glob('*.tmp'))
    # The public cache route serves HTTP/2 independently of article execution.
    script=Path(__file__).with_name('avatar_http2.mjs')
    subprocess.run(['node',str(script),avatar,base64.b64encode(png).decode()],check=True,timeout=15)
    article=admin.request('/api/blog/'+post)
    if isinstance(article,bytes):article=json.loads(article)
    assert article['content']==content,'Cache rewrote the article'
    rss=url+'/feeds/redirect'
    atom=url+'/feeds/atom'
    rows=[f'[Legacy]({url}/pages/legacy) | | Legacy',
          f'[First]({url}/pages/first) | | First | rss={rss}',
          f'[Twin]({url}/pages/twin) | | Twin | rss={rss}',
          f'[Second]({url}/pages/second) | | Second | rss={atom}']
    # The second group reuses a dated feed and must stay in its own section.
    content='\n'.join(['Intro','```links',*rows,'```','Outro','~~~links',rows[1],'~~~'])
    admin.request('/api/blog', edit(content.replace(' | rss='+atom,'')), expected=400)
    admin.request('/api/blog', edit(content.replace(atom,'invalid')), expected=400)
    save(edit(content))
    def ordered(names):
        body=admin.request('/links').decode()
        indices=[body.index('['+name+']') for name in names]
        return indices==sorted(indices) and body.rindex('[First]')>body.index('Outro')
    admin.until(lambda:ordered(['Second','First','Twin','Legacy']))
    state['rss_year']=2026
    admin.until(lambda:ordered(['First','Twin','Second','Legacy']))
    state['rss_fail']=True
    count=seen.count('/feeds/rss')
    admin.until(lambda:seen.count('/feeds/rss')>=count+2)
    assert ordered(['First','Twin','Second','Legacy'])
    assert 'updated=2026-01-01T00:00:00.000Z' in admin.request('/links').decode()
    state['page_status']=503
    def offline():
        body=admin.request('/links').decode()
        return '## 失联友链' in body and body.count('[First]')==1 and body.index('[First]')>body.index('## 失联友链')
    admin.until(offline)
    state['page_status']=200
    admin.until(lambda: '## 失联友链' not in admin.request('/links').decode())
    assert ordered(['First','Twin','Second','Legacy'])
    admin.request('/api/blog', edit(content.replace(' | rss='+atom,'')), expected=400)
    saved=admin.request('/api/blog/'+post)
    if isinstance(saved,bytes):saved=json.loads(saved)
    assert saved['content']==content
    own=f'[Own](https://feiqi3.cn/) | | My blog | rss={atom}'
    hubs=['[Hub A]('+url+'/pages/hub-a) | | Directory',
          f'[Hub B]({url}/pages/hub-b) | | Directory | rss={atom}']
    grouped='\n'.join(['```links',own,rows[2],'```','~~~links aggregate',*hubs,'~~~','Afterword'])
    save(edit(grouped))
    def sections_ready():
        body=admin.request('/links').decode()
        expected=['[Twin]', '## 博客聚合站', '[Hub A]', '[Hub B]', '## 本站', '[Own]', 'Afterword']
        offsets=[body.find(value) for value in expected]
        return all(i>=0 for i in offsets) and offsets==sorted(offsets)
    admin.until(sections_ready)
    print('PASS friend sections: aggregate without RSS, manual order and own site pinned after all friend cards')
    rss_title = 'Camera & test <2026>'
    rss_profile = 'A summary with ]]> and <em>markup</em>'
    value = dict(draft(rss_title, 'RSS fixture', ''), profile=rss_profile, allow_rss=1)
    result = admin.request('/api/blog', value)
    if isinstance(result, bytes):
        result = json.loads(result)
    assert result['result'] == 200
    rss_item = ET.fromstring(admin.request('/rss.xml')).find('./channel/item')
    assert rss_item.findtext('title') == rss_title
    assert rss_item.findtext('description') == rss_profile
    print('PASS RSS titles and CDATA descriptions round-trip as valid XML')
    print('PASS friend feeds: RSS/Atom, latest entry, periodic reorder, stable ties, groups, stale-on-error, legacy migration and required feed validation')
    print('PASS friend avatars: nonblocking submit, deduplication, 128 KiB binary bridge, HTTP/HTTPS/H2, SVG policy, ETag, concurrent reads, atomic replacement, stale-on-error and periodic recovery')
