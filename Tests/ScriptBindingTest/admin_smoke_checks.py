"""Checks against the real Server inside server_smoke.py's isolated namespace."""
import concurrent.futures
import json
import time
import urllib.error
import urllib.request

BASE='http://127.0.0.1'
cookie=''
expected_version=''

def request(path, data=None, auth=True, headers=None, expected=200):
    fields={'Content-Type':'application/json','X-Blog-Script-Request':'1'}
    if auth and cookie: fields['Cookie']=cookie
    if headers: fields.update(headers)
    req=urllib.request.Request(BASE+path, data=None if data is None else json.dumps(data).encode(), headers=fields)
    try: response=urllib.request.urlopen(req,timeout=5)
    except urllib.error.HTTPError as error: response=error
    with response:
        body=response.read()
        assert response.status==expected,(path,response.status,expected,body)
        if 'application/json' in response.headers.get('Content-Type',''): return json.loads(body)
        return body

def login():
    global cookie
    req=urllib.request.Request(BASE+'/api/login',data=json.dumps({'username':'smoke','userpassword':'smoke-only'}).encode(),headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(req,timeout=5) as response:
        value=json.loads(response.read());assert value['result']==200,value
        cookie=response.headers['Set-Cookie'].split(';')[0]
        assert cookie.startswith('sessionId='),cookie

def until(predicate, seconds=15):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        value=predicate()
        if value:return value
        time.sleep(.05)
    raise RuntimeError('Timed out waiting for Server state')

def status():return request('/api/scripts')

def finish(submission, success=True):
    def poll():
        result=request('/api/scripts/jobs/'+submission['jobId'])
        return result if result['state'] in ('succeeded','failed') else None
    job=until(poll)
    assert job['state']==('succeeded' if success else 'failed'),job
    return job

def upload(entry, files):return request('/api/scripts',{'entry':entry,'files':files},expected=202)

def exercise(url,seen):
    global expected_version
    request('/api/scripts',auth=False,expected=401)
    request('/api/scripts',{},auth=False,expected=401)
    login()
    initial=until(lambda: (value if (value:=status())['ready'] and value['current'] else None))
    v1=initial['current'];assert len(v1)==64,initial
    page=request('/background/scripts');assert b'id="script-upload"' in page and b'/assets/' in page
    request('/api/scripts',{},headers={'X-Blog-Script-Request':''},expected=403)
    request('/api/scripts',{},headers={'Origin':'https://other.example'},expected=403)
    request('/api/scripts',{},headers={'Origin':'null'},expected=403)
    request('/api/scripts',{},headers={'Sec-Fetch-Site':'cross-site'},expected=403)
    request('/api/scripts',{'entry':12,'files':{}},expected=400)
    request('/api/scripts',{'entry':'big.js','files':{'big.js':'x'*(128*1024+1)}},expected=400)
    finish(upload('../escape.js',{'../escape.js':'function onStart(){}'}),False)
    finish(upload('bad.mjs',{'bad.mjs':'export function onStart( {'}),False)
    finish(upload('bad.mjs',{'bad.mjs':f"ctx.http.get('{url}/validation-side-effect'); export function onStart(){{}}"}),False)
    assert status()['current']==v1
    files={'main.mjs':"import {request} from './helper.js'; export async function onStart(){await new Promise(resolve=>ctx.after(1000,resolve));await request('v2/start')} export async function onTick(){await request('v2/tick')} export async function onStop(){await request('v2/stop')}",
           'helper.js':f"export async function request(path){{const r=await ctx.http.get('{url}/'+path);if(r.status!==200)throw new Error('HTTP status')}}"}
    files['main.mjs']+="""
export function settingsSchema(){return {id:'demo',fields:{volume:{label:'Volume',type:'number',min:0,max:1,default:0.3}}}}
export const routes = {
  train({config}) {return {...config, script:true}},
  forecast({route,slot,options}) {return {route,slot,volume:options.volume}}
}
"""
    plugin='/api/site/plugin'
    assert request(plugin,auth=False)['manifest'] is None
    manifest={'id':'demo','version':'1.0','admin':{'title':'Demo','page':'admin/index.html'},
              'mounts':[{'slot':'home.hero','page':'client/index.html'}]}
    files.update({'manifest.json':json.dumps(manifest),
                  'admin/index.html':'<!doctype html><title>admin</title>',
                  'client/index.html':'<!doctype html><script type="module" src="./hero.js"></script>',
                  'client/hero.js':'export const demo=1;'+(' '*700000)})
    finish(upload('main.mjs',{**files,'admin/index.html':'','manifest.json':'{}'}),False)
    finish(upload('main.mjs',{**files,'client/hidden/other.js':'x'}),False)
    finish(upload('main.mjs',{**files,'client/bad.txt':'x'}),False)
    finish(upload('main.mjs',{**files,'manifest.json':json.dumps({**manifest,'admin':{'page':'main.mjs'}})}),False)
    begin=time.monotonic();submitted=upload('main.mjs',files)
    assert time.monotonic()-begin<.9,'Upload blocked on async startup'
    warming=status();assert warming['busy'] and warming['current']==v1,warming
    request('/api/scripts/rollback',{},expected=429)
    with concurrent.futures.ThreadPoolExecutor(max_workers=20) as pool:
        results=list(pool.map(lambda _:request('/api/categories'),range(20)))
        assert all(isinstance(json.loads(value) if isinstance(value,bytes) else value,(dict,list)) for value in results),results
    v2=finish(submitted)['version'];assert v2!=v1
    descriptor=request(plugin,auth=False)
    assert descriptor['version']==v2 and descriptor['manifest']==manifest,descriptor
    assets='/api/site/assets/'+v2+'/'
    with urllib.request.urlopen(BASE+assets+'client/index.html',timeout=5) as response:
        assert 'sandbox allow-scripts' in response.headers['Content-Security-Policy']
        assert 'allow-same-origin' not in response.headers['Content-Security-Policy']
        assert 'immutable' in response.headers['Cache-Control']
        assert response.headers['Content-Type'].startswith('text/html')
        assert response.read().decode()==files['client/index.html']
    with urllib.request.urlopen(BASE+assets+'client/hero.js',timeout=5) as response:
        assert 'javascript' in response.headers['Content-Type']
        assert response.headers['Access-Control-Allow-Origin']=='*'
        assert response.read().decode()==files['client/hero.js']
    assert request(assets+'admin/index.html',auth=False)==files['admin/index.html'].encode()
    for name in ['code/main.mjs','client/main.mjs','client/helper.js','admin/manifest.json']:
        request(assets+name,auth=False,expected=404)
    request(assets.replace(v2,'0'*64)+'client/index.html',auth=False,expected=404)
    print('PASS versioned plugin manifest, separate static size limit, sandbox and restricted resources')
    until(lambda:'/v2/tick' in seen)
    assert status()['previous']==v1
    endpoint='/api/scripts/site'
    hero='/api/site/slots/home.hero'
    request(endpoint,auth=False,expected=401)
    original=request(endpoint)['settings']
    assert request(hero,auth=False)['script'] is True
    request(endpoint,original,headers={'X-Blog-Script-Request':''},expected=403)
    request(endpoint,{**original,'train':{**original['train'],'hour':24}},expected=400)
    request(endpoint,{**original,'routes':{'train-config':'friends.OnRequest'}},expected=400)
    request(endpoint,{**original,'slots':{'home.hero':'missing'}},expected=400)
    updated={**original,'train':{**original['train'],'hour':18.5,'weather':'snow','biome':'town','pollSeconds':15},
             'routes':{**original['routes'],'demo':'routes.forecast'},
             'slots':{**original['slots'],'site.demo':'demo'}}
    for invalid in ({'fogContrast':4},{'skyTopColor':'red'},{'unknown':0},{'rainDensity':1,'snowDensity':1}):
        request(endpoint,{**updated,'train':{**updated['train'],'tuning':invalid}},expected=400)
    updated['train']['tuning']={'fogContrast':2.1,'sunColor':'#ffb622','trainSpeed':1.2}
    assert original['options']=={'volume':0.3},original
    request(endpoint,{**updated,'options':{'volume':5}},expected=400)
    updated['options']={'volume':0.7}
    saved=request(endpoint,updated)['settings']
    assert saved['train']==updated['train']
    request(endpoint,original,expected=400)
    assert request(hero,auth=False)=={**saved['train'],'script':True}
    assert request('/api/site/routes/demo',auth=False)=={'volume':0.7,'route':'demo','slot':''}
    assert request('/api/site/slots/site.demo',auth=False)=={'volume':0.7,'route':'demo','slot':'site.demo'}
    request('/api/site/routes/onStart',auth=False,expected=404)
    print('PASS JS public route, slot, authentication, revision and train config')
    starts=seen.count('/v2/start')
    assert finish(upload('main.mjs',files))['version']==v2
    assert seen.count('/v2/start')==starts and status()['previous']==v1
    finish(upload('bad.mjs',{'bad.mjs':"export function onStart(){throw new Error('startup rejected')}"}),False)
    finish(upload('private.mjs',{'private.mjs':"export async function onStart(){await ctx.http.get('http://127.0.0.1/should-not-connect')}"}),False)
    assert status()['current']==v2
    assert request(plugin,auth=False)['version']==v2
    finish(request('/api/scripts/rollback',{},expected=202))
    assert request(plugin,auth=False)['manifest'] is None
    assert request(assets+'client/index.html',auth=False)==files['client/index.html'].encode()
    state=status();assert state['current']==v1 and state['previous']==v2,state
    assert any(event['error'] for event in state['events']),state
    assert '/validation-side-effect' not in seen
    assert len(state['jobs'])<=32 and len(state['events'])<=64
    request('/api/scripts/jobs/unknown',expected=404)
    expected_version=v1
    print('PASS admin API: authentication, same-origin guard, bounded uploads, module activation, nonblocking startup, 20 concurrent blog requests, failed-update isolation, duplicate uploads, rollback, execution history')

def restored(seen):
    login_ready=False
    last_error=None
    deadline=time.monotonic()+60
    while time.monotonic()<deadline:
        try:login();login_ready=True;break
        except (OSError,ValueError) as error:last_error=repr(error);time.sleep(.1)
    assert login_ready,('Restored Server did not listen',last_error)
    current=until(lambda: (value if (value:=status())['ready'] else None))
    assert current['current']==expected_version,current
    assert request('/api/site/plugin',auth=False)['manifest'] is None
    assert b'<title>admin' in request('/api/site/assets/'+current['previous']+'/admin/index.html',auth=False)
    assert request('/api/site/slots/home.hero',auth=False)['hour']==18.5
    request('/api/site/routes/demo',auth=False,expected=404)
    print('PASS slot persistence and native train fallback after rollback/restart')
    assert current['jobs'][0]['kind']=='restore' and current['jobs'][0]['state']=='succeeded',current
    assert seen.count('/start')>=3,seen
