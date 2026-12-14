// Merge these exports into the active package alongside existing hooks.
export function settingsSchema() {
  return {id:'train', title:'本机画质适配', widget:'train', fields:{
    enabled:{type:'boolean',label:'低帧率自动降级',default:true},
    minFps:{type:'number',label:'帧率下限（FPS）',min:10,max:120,default:45},
    sampleSeconds:{type:'number',label:'采样时长（秒）',min:2,max:30,default:5},
    warmupSeconds:{type:'number',label:'启动保护（秒）',min:0,max:30,default:3},
    pixelHeight:{type:'select',label:'降级分辨率',choices:['216','288'],default:'216'},
    disableSsaa:{type:'boolean',label:'降级时关闭 SSAA',default:true}
  }}
}
// The server clock is the only schedule. No timer, writes or replay after downtime.
const stops = ['field', 'town', 'city', 'wasteland']
const stopMs = 60 * 60 * 1000
export const routes = {
  train({config,options}) {
    const now = Date.now()
    const schedule = config.biome == null ? {
      biome: stops[Math.floor(now / stopMs) % stops.length],
      nextStopInMs: stopMs - now % stopMs
    } : {}
    return {...config,...schedule,qualityFallback:{...options,pixelHeight:Number(options.pixelHeight)}}
  }
}
