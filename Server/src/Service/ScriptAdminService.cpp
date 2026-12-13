#ifdef FEILIB_ENABLE_SCRIPT
#include "Service/ScriptAdminService.h"
#include "Service/ProfilerService.h"
#include "ScriptRuntime/VersionStore.h"
#include "Async/FJobPool.h"
#include "FEventLoop.h"
#include <future>
#include <mutex>
#include <deque>
#include <stdexcept>

namespace Blog::Script {
namespace {
long long now(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
std::string brief(std::string value){if(value.size()>2048)value.resize(2048);return value;}
}
namespace {
using Json = nlohmann::json;
Json defaults() {
    return {{"revision",0},{"routes",{{"train-config","routes.train"}}},
            {"slots",{{"home.hero","train-config"}}},
            {"train",{{"enabled",true},{"hour",nullptr},{"weather",nullptr},{"biome",nullptr},
                      {"pixelHeight",288},{"sspr",true},{"ssaa",false},{"pollSeconds",60}}}};
}
bool publicName(const std::string& name) {
    return !name.empty() && name.size() <= 64 &&
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") == std::string::npos;
}
// Shared with the train embed. Only declared channels may override a preset.
void validateTuning(const Json& tuning) {
    static const Json controls=Json::parse(
#include "TrainTuning.inc"
    );
    if (!tuning.is_object()) throw std::invalid_argument("Invalid tuning");
    for (const auto& [key,v]:tuning.items()) {
        const auto& spec=controls.at(key);
        if (spec.size()==2) {
            auto color=v.get<std::string>();
            if (color.size()!=7 || color.front()!='#' ||
                color.find_first_not_of("0123456789abcdefABCDEF",1)!=std::string::npos)
                throw std::invalid_argument("Invalid color");
        } else if (!v.is_number() || v<spec.at(2) || v>spec.at(3))
            throw std::invalid_argument("Invalid tuning value");
    }
    if (tuning.value("rainDensity",0.0)>0 && tuning.value("snowDensity",0.0)>0)
        throw std::invalid_argument("Conflicting precipitation");
}
bool accepts(const Json& spec,const Json& v) {
    auto kind=spec.at("type").get<std::string>();
    if(kind=="boolean")return v.is_boolean();
    if(kind=="number")return v.is_number() && spec.at("min").is_number() &&
        spec.at("max").is_number() && v>=spec.at("min") && v<=spec.at("max");
    if(kind=="text")return v.is_string() && v.get_ref<const std::string&>().size()<=512;
    if(kind=="color"){
        if(!v.is_string())return false;
        auto& s=v.get_ref<const std::string&>();
        return s.size()==7 && s[0]=='#' && s.find_first_not_of("0123456789abcdefABCDEF",1)==std::string::npos;
    }
    if(kind!="select")return false;
    const auto& choices=spec.at("choices");
    return v.is_string() && choices.is_array() && choices.size()<=64 &&
        std::all_of(choices.begin(),choices.end(),[](const auto& c){return c.is_string();}) &&
        std::find(choices.begin(),choices.end(),v)!=choices.end();
}
bool validSchema(const Json& schema) {
    if(!schema.is_object() || schema.dump().size()>16384 ||
        !publicName(schema.at("id").get<std::string>())) return false;
    const auto& fields=schema.at("fields");
    if(!fields.is_object() || fields.size()>80)return false;
    for(const auto& [key,spec]:fields.items())
        if(!publicName(key) || key=="__proto__" || !spec.at("label").is_string() ||
           !accepts(spec,spec.at("default")))return false;
    return true;
}
Json optionsFor(const Json& config,const Json& schema) {
    Json result=Json::object();
    if(schema.empty())return result;
    auto values=config.value("options",Json::object()).value(schema.at("id").get<std::string>(),Json::object());
    for(const auto& [key,spec]:schema.at("fields").items())
        result[key]=values.contains(key)&&accepts(spec,values.at(key))?values.at(key):spec.at("default");
    return result;
}
void validateSite(const Json& value) {
    auto check=[](bool ok){if(!ok) throw std::invalid_argument("Invalid site settings");};
    check(value.is_object() && value.size()==4+value.count("options") && value.at("revision").is_number_unsigned());
    if(value.contains("options")) check(value.at("options").is_object());
    const auto& routes=value.at("routes");
    const auto& slots=value.at("slots");
    check(routes.is_object() && routes.size()<=32 && slots.is_object() && slots.size()<=32);
    for(const auto& [key,fn]:routes.items()){
        auto name=fn.get<std::string>();
        check(publicName(key) && name.starts_with("routes.") && publicName(name.substr(7)) &&
              name.find('.',7)==std::string::npos && name.find('-',7)==std::string::npos);
    }
    for(const auto& [key,route]:slots.items())
        check(publicName(key) && route.is_string() && routes.contains(route.get<std::string>()));
    const auto& t=value.at("train");
    check(t.is_object() && t.size()==8+t.count("tuning") && t.at("enabled").is_boolean() &&
          t.at("sspr").is_boolean() && t.at("ssaa").is_boolean());
    if (t.contains("tuning")) validateTuning(t.at("tuning"));
    const auto& hour=t.at("hour");
    check(hour.is_null() || (hour.is_number() && hour>=0 && hour<24));
    auto choice=[&](const char* key,Json options){
        check(std::find(options.begin(),options.end(),t.at(key))!=options.end());
    };
    choice("weather",{nullptr,"clear","cloudy","fog","rain","heavyRain","snow"});
    choice("biome",{nullptr,"field","city","town","wasteland"});
    choice("pixelHeight",{216,288,360});
    check(t.at("pollSeconds").is_number_integer() && t.at("pollSeconds")>=15 && t.at("pollSeconds")<=3600);
}
}
struct ScriptAdminService::State {
    mutable std::mutex siteMutex;
    Json siteConfig=defaults();
    std::shared_ptr<const Plugin> currentPlugin, previousPlugin;
    static std::shared_ptr<const Plugin> extract(const std::string& id,Fei::FScriptSource& package){
        auto manifest=package.sources.extract("manifest.json");
        if(manifest.empty())return {};
        auto plugin=std::make_shared<Plugin>();
        plugin->version=id;
        plugin->manifest=Json::parse(manifest.mapped());
        for(auto it=package.sources.begin();it!=package.sources.end();){
            if(it->first.starts_with("client/") || it->first.starts_with("admin/"))
                plugin->files.insert(package.sources.extract(it++));
            else ++it;
        }
        return plugin;
    }
    Json schema=Json::object();
    State(Fei::FEventLoop& owner,Fei::FScriptEngine& runtime,std::string directory,std::chrono::milliseconds delay)
        :loop(owner),engine(runtime),store(std::move(directory)),interval(delay),workers({1,1}){
        auto text=store.readSite();
        if(!text.empty()){
            siteConfig=Json::parse(text);
            validateSite(siteConfig);
        }
    }
    Fei::FEventLoop& loop;
    Fei::FScriptEngine& engine;
    VersionStore store;
    std::chrono::milliseconds interval;
    Fei::Async::JobPool workers;
    mutable std::mutex mutex;
    std::mutex shutdownMutex;
    bool accepting=true,busy=false,ready=false,closed=false;
    nlohmann::json cached={{"current",""},{"previous",""},{"versions",nlohmann::json::array()}};
    std::map<std::string,nlohmann::json> jobs;
    std::deque<std::string> order;
    std::deque<nlohmann::json> events;
    nlohmann::json functions=nlohmann::json::array();
    std::function<void(const nlohmann::json&)> activated;
    struct Outcome {bool success=false;std::string version,error;nlohmann::json snapshot;};
    nlohmann::json snapshot(){
        auto active=store.active();
        nlohmann::json versions=nlohmann::json::array();
        for(const auto& id:store.versions()){
            try{
                auto source=store.loadPackage(id);std::size_t bytes=0;
                for(const auto& [path,text]:source.sources)bytes+=text.size();
                versions.push_back({{"id",id},{"entry",source.entry},{"bytes",bytes},{"files",source.sources.size()},{"valid",true}});
            }catch(const std::exception&){versions.push_back({{"id",id},{"valid",false}});}
        }
        return {{"current",active.current},{"previous",active.previous},{"versions",std::move(versions)},{"functions",functions}};
    }
    Outcome perform(const std::string& kind,Fei::FScriptSource source,const std::string& bootstrap){
        Outcome outcome;
        try{
            auto active=store.active();
            if(kind=="restore"){
                if(!active.current.empty())outcome.version=active.current;
                else if(!bootstrap.empty())outcome.version=store.save(Fei::FScriptEngine::readSource(bootstrap));
                else {outcome.success=true;outcome.snapshot=snapshot();return outcome;}
            }else if(kind=="upload")outcome.version=store.save(source);
            else if(kind=="rollback"){
                if(active.previous.empty())throw std::runtime_error("No previous version");
                outcome.version=active.previous;
            }
            if(kind=="upload"&&outcome.version==active.current){outcome.success=true;outcome.snapshot=snapshot();return outcome;}
            source=store.loadPackage(outcome.version);
            auto plugin=extract(outcome.version,source);
            std::shared_ptr<const Plugin> previous=currentPlugin;
            if(kind=="restore" && !active.previous.empty()){
                try {
                    auto prior=store.loadPackage(active.previous);
                    previous=extract(active.previous,prior);
                }catch(const std::exception&){ /* Corrupt history cannot block the active package. */ }
            }
            auto commit=store.prepareActivation(outcome.version);
            std::promise<Fei::FScriptResult> loaded;auto future=loaded.get_future();
            engine.load("blog",std::move(source),[this,&loaded](auto result){
                if(result.ok()&&activated){try{activated(result.value);}catch(...){}}
                loaded.set_value(std::move(result));
            },interval,std::move(commit));
            auto result=future.get();
            if(auto profiler=ProfilerService::current())profiler->version("blog",result.value.is_object()?result.value.value("generation",uint64_t(0)):0,outcome.version);
            if(!result.ok())throw std::runtime_error(result.error.message);
            functions=result.value.value("functions",nlohmann::json::array());
            Json nextSchema=Json::object();
            if(std::find(functions.begin(),functions.end(),"settingsSchema")!=functions.end()){
                try {
                    auto pending=std::make_shared<std::promise<Fei::FScriptResult>>();
                    auto done=pending->get_future();
                    auto handle=engine.invoke("blog","settingsSchema",Json::object(),
                        [pending](auto r){pending->set_value(std::move(r));},std::chrono::milliseconds(750));
                    if(done.wait_for(std::chrono::seconds(2))==std::future_status::ready){
                        auto r=done.get();
                        if(r.ok() && validSchema(r.value))nextSchema=std::move(r.value);
                    }
                } catch(const std::exception&) { /* Optional metadata must not disable the running script. */ }
            }
            {
                std::lock_guard lock(siteMutex);
                schema=std::move(nextSchema);
                previousPlugin=std::move(previous);
                currentPlugin=std::move(plugin);
            }
            outcome.success=true;
        }catch(const std::exception& e){outcome.error=brief(e.what());}
        catch(...){outcome.error="Script operation failed";}
        try{outcome.snapshot=snapshot();}catch(const std::exception& e){outcome.success=false;outcome.error=brief(e.what());}
        return outcome;
    }
};
ScriptAdminService::ScriptAdminService(std::unique_ptr<State> state):state_(std::move(state)){}
ScriptAdminService::~ScriptAdminService(){shutdown();}
std::shared_ptr<ScriptAdminService> ScriptAdminService::current(){return current_.load();}
std::shared_ptr<ScriptAdminService> ScriptAdminService::create(Fei::FEventLoop& loop,Fei::FScriptEngine& engine,
    std::string directory,std::chrono::milliseconds interval,std::string bootstrap,std::function<void(const nlohmann::json&)> activated){
    if(loop.HasStoped() || loop.isInLoopThread())throw std::logic_error("Create script administration on a control thread with a running Loop");
    auto service=std::shared_ptr<ScriptAdminService>(new ScriptAdminService(std::make_unique<State>(loop,engine,std::move(directory),interval)));
    service->state_->activated=std::move(activated);
    std::shared_ptr<ScriptAdminService> empty;
    if(!current_.compare_exchange_strong(empty,service))throw std::logic_error("Script administration already active");
    auto submitted=service->submit("restore",{},std::move(bootstrap));
    if(!submitted.error.empty()){service->shutdown();throw std::runtime_error(submitted.error);}
    return service;
}
ScriptAdminService::Submission ScriptAdminService::submit(std::string kind,Fei::FScriptSource source,std::string bootstrap){
    auto self=shared_from_this();
    auto id=std::to_string(Fei::Async::nextOperationId());
    std::unique_lock lock(state_->mutex);
    if(!state_->accepting)return {{},"Script administration is stopping"};
    if(state_->busy)return {{},"Another script operation is running"};
    state_->busy=true;
    state_->jobs[id]={{"id",id},{"kind",kind},{"state","queued"},{"submittedAt",now()}};
    state_->order.push_front(id);
    while(state_->order.size()>32){state_->jobs.erase(state_->order.back());state_->order.pop_back();}
    try {
    state_->workers.submit([self,id,kind=std::move(kind),source=std::move(source),bootstrap=std::move(bootstrap)](auto)->std::any{
        {std::lock_guard lock(self->state_->mutex);self->state_->jobs[id]["state"]="running";}
        return self->state_->perform(kind,std::move(source),bootstrap);
    },[self,id](Fei::Async::Result<std::any> result){
        State::Outcome outcome;
        if(result.ok())outcome=std::any_cast<State::Outcome>(std::move(*result.value));
        else outcome.error=result.error.message;
        std::lock_guard lock(self->state_->mutex);
        auto& job=self->state_->jobs[id];
        job["state"]=outcome.success?"succeeded":"failed";job["finishedAt"]=now();
        job["version"]=outcome.version;job["error"]=outcome.error;
        if(!outcome.snapshot.is_null())self->state_->cached=std::move(outcome.snapshot);
        self->state_->busy=false;self->state_->ready=true;
    },&state_->loop);
    } catch(const std::exception&) {
        state_->busy=false;
        state_->jobs[id]["state"]="failed";
        state_->jobs[id]["error"]="Could not dispatch script operation";
        return {{},"Could not dispatch script operation"};
    }
    return {id,{}};
}
ScriptAdminService::Submission ScriptAdminService::upload(Fei::FScriptSource source){return submit("upload",std::move(source));}
ScriptAdminService::Submission ScriptAdminService::rollback(){return submit("rollback");}
std::shared_ptr<const ScriptAdminService::Plugin> ScriptAdminService::plugin(const std::string& version) const {
    std::lock_guard lock(state_->siteMutex);
    if(version.empty())return state_->currentPlugin;
    for(auto plugin:{state_->currentPlugin,state_->previousPlugin})
        if(plugin && plugin->version==version)return plugin;
    return {};
}
std::optional<Fei::Async::OperationHandle> ScriptAdminService::invokeRoute(
    const std::string& handler,Json event,Fei::FScriptEngine::Completion callback){
    // Engine load and invoke are queued on the same loop. Hold the submission lock
    // through enqueue so a pending request cannot take old options into a new VM.
    std::scoped_lock lock(state_->mutex,state_->siteMutex);
    if(!state_->accepting || !state_->ready || state_->busy)return std::nullopt;
    const auto& config=state_->siteConfig;
    const auto route=event.at("route").get<std::string>();
    const auto slot=event.at("slot").get<std::string>();
    if(config.at("routes").value(route,"")!=handler ||
        (!slot.empty() && config.at("slots").value(slot,"")!=route))return std::nullopt;
    if(event.contains("config"))event["config"]=config.at("train");
    event["options"]=optionsFor(config,state_->schema);
    return state_->engine.invoke("blog",handler,std::move(event),std::move(callback),std::chrono::milliseconds(750));
}
Json ScriptAdminService::site() const {
    std::lock_guard lock(state_->siteMutex);
    auto result=state_->siteConfig;
    result.erase("options");
    if(!state_->schema.empty()){
        result["schema"]=state_->schema;
        result["options"]=optionsFor(state_->siteConfig,state_->schema);
    }
    return result;
}
Json ScriptAdminService::saveSite(Json value) {
    std::scoped_lock lock(state_->mutex,state_->siteMutex);
    auto options=value.value("options",Json::object());
    if(!options.is_object() || value.value("schema",Json::object())!=state_->schema)
        throw std::invalid_argument("Schema changed");
    value.erase("schema");
    value.erase("options");
    validateSite(value);
    if(!state_->schema.empty()){
        const auto& fields=state_->schema.at("fields");
        for(const auto& [key,v]:options.items())
            if(!fields.contains(key)||!accepts(fields.at(key),v))throw std::invalid_argument("Invalid option");
    }else if(!options.empty())throw std::invalid_argument("No settings schema");
    if(state_->busy || !state_->ready || !state_->accepting ||
       value.at("revision")!=state_->siteConfig.at("revision"))
        throw std::invalid_argument("Reload the current settings");
    auto functions=state_->cached.value("functions",Json::array());
    for(const auto& [key,fn]:value.at("routes").items()){
        if(fn=="routes.train" || state_->siteConfig.at("routes").value(key,"")==fn.get<std::string>()) continue;
        if(std::find(functions.begin(),functions.end(),fn)==functions.end())
            throw std::invalid_argument("Unknown route handler");
    }
    value["revision"]=value.at("revision").get<uint64_t>()+1;
    auto stored=state_->siteConfig.value("options",Json::object());
    if(!state_->schema.empty())stored[state_->schema.at("id").get<std::string>()]=options;
    if(!stored.empty())value["options"]=stored;
    if(value.dump().size()>65536)throw std::invalid_argument("Settings too large");
    state_->store.writeSite(value.dump());
    state_->siteConfig=std::move(value);
    auto result=state_->siteConfig;
    result.erase("options");
    if(!state_->schema.empty()){
        result["schema"]=state_->schema;
        result["options"]=optionsFor(state_->siteConfig,state_->schema);
    }
    return result;
}

nlohmann::json ScriptAdminService::status() const {
    std::lock_guard lock(state_->mutex);
    auto status=state_->cached;status["enabled"]=true;status["ready"]=state_->ready;
    status["busy"]=state_->busy;status["intervalMs"]=state_->interval.count();
    status["jobs"]=nlohmann::json::array();for(const auto& id:state_->order)status["jobs"].push_back(state_->jobs.at(id));
    status["events"]=state_->events;return status;
}
nlohmann::json ScriptAdminService::job(const std::string& id)const{
    std::lock_guard lock(state_->mutex);auto it=state_->jobs.find(id);return it==state_->jobs.end()?nlohmann::json(nullptr):it->second;
}
void ScriptAdminService::record(const Fei::FScriptExecution& event){
    if(event.script!="blog"&&!event.script.empty())return;
    std::lock_guard lock(state_->mutex);
    state_->events.push_front({{"at",now()},{"phase",event.phase},{"error",brief(event.error)},{"durationMs",event.duration.count()}});
    while(state_->events.size()>64)state_->events.pop_back();
}
void ScriptAdminService::shutdown(){
    {std::lock_guard lock(state_->mutex);if(state_->closed)return;}
    if(state_->loop.isInLoopThread())throw std::logic_error("Stop script administration on its control thread");
    std::lock_guard stopping(state_->shutdownMutex);
    {std::lock_guard lock(state_->mutex);if(state_->closed)return;state_->accepting=false;}
    auto current=current_.load();if(current.get()==this)current_.store({});
    state_->workers.shutdown();
    std::promise<void> drained;auto done=drained.get_future();state_->loop.AddTask([&drained]{drained.set_value();});done.get();
    std::lock_guard lock(state_->mutex);state_->closed=true;
}
}
#endif
