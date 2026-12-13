#include "ScriptController.h"
#include "Service/AdminLogin.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <optional>
#ifdef FEILIB_ENABLE_SCRIPT
#include "Service/ScriptAdminService.h"
#include "Service/ArticleHookService.h"
#include "Service/ProfilerService.h"
#endif
namespace Blog {
namespace {
using namespace Fei::Http;
FHttpResponse reply(StatusCode status, int code, nlohmann::json body) {
    FHttpResponse response;
    body["result"] = code;
    response.setStatusCode(status).setContentType("application/json; charset=utf-8")
        .addHeader("Cache-Control", "no-store").addHeader("X-Content-Type-Options", "nosniff").setBody(body.dump());
    return response;
}
std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c){return std::tolower(c);});
    return value;
}
std::string header(const FHttpRequest& request, const std::string& name) {
    std::string value;
    request.traverseHeaders([&](const auto& entry){
        if (lower(entry.first) == name) {value = entry.second; return false;} return true;
    });
    return value;
}
std::optional<FHttpResponse> authorize(const FHttpRequest& request, bool mutate) {
    if (!AdminLogin::instance()->isLogin(request)) return reply(StatusCode::_401,401,{{"error","Login required"}});
    if (!mutate) return {};
    // Custom header prevents cross-origin simple form submissions, including debug cookies.
    auto type = lower(header(request,"content-type"));
    auto origin = lower(header(request,"origin"));
    auto host = lower(header(request,"host"));
    if (host.empty()) host=lower(header(request,":authority"));
    bool sameOrigin=origin.empty() || (!host.empty() && (origin=="http://"+host || origin=="https://"+host));
    if (header(request,"x-blog-script-request")!="1" || type.substr(0,type.find(';'))!="application/json" ||
        !sameOrigin || lower(header(request,"sec-fetch-site"))=="cross-site")
        return reply(StatusCode::_403,403,{{"error","Same-origin JSON request required"}});
    return {};
}
FHttpResponse unavailable() {return reply(StatusCode::_501,501,{{"enabled",false},{"error","Script administration is not enabled"}});}
#ifdef FEILIB_ENABLE_SCRIPT
FHttpResponse submitted(const Script::ScriptAdminService::Submission& submission) {
    if (!submission.error.empty()) return reply(StatusCode::_429,429,{{"error",submission.error}});
    return reply(StatusCode::_202,202,{{"jobId",submission.id}});
}
#endif
}
Fei::Http::FHttpResponse ScriptController::Settings(const Fei::Http::FHttpRequest& request,const Fei::Http::FPathVar&){
    bool save=request.getMethod()==Fei::Http::Method::POST;
    if(auto denied=authorize(request,save))return *denied;
#ifdef FEILIB_ENABLE_SCRIPT
    if(auto admin=Script::ScriptAdminService::current()){
        try{
            if(save && request.getRequestBody().size()>16384)throw std::invalid_argument("Too large");
            auto settings=save ? admin->saveSite(nlohmann::json::parse(request.getRequestBody())) : admin->site();
            return reply(StatusCode::_200,200,{{"settings",std::move(settings)}});
        }catch(const std::exception&){
            return reply(StatusCode::_400,400,{{"error","Invalid or outdated settings. Reload and retry."}});
        }
    }
#endif
    return unavailable();
}
namespace {
FHttpResponse dispatch(const FPathVar& path,bool isSlot){
#ifdef FEILIB_ENABLE_SCRIPT
    auto admin=Script::ScriptAdminService::current();
    auto hooks=Script::ArticleHookService::current();
    if(admin && hooks){
        auto settings=admin->site();
        const auto key=path.get("name");
        auto route=isSlot ? settings.at("slots").value(key,"") : key;
        auto handler=settings.at("routes").value(route,"");
        if(handler.empty())return reply(StatusCode::_404,404,{{"error","Unbound site endpoint"}});
        nlohmann::json event={{"route",route},{"slot",isSlot?key:""},{"method","GET"}};
        if(route=="train-config" || handler=="routes.train" || (isSlot && key=="home.hero"))
            event["config"]=settings.at("train");
        return hooks->dispatchSite(handler,std::move(event));
    }
#endif
    return unavailable();
}
}
Fei::Http::FHttpResponse SiteController::Plugin(const FHttpRequest&,const FPathVar&){
#ifdef FEILIB_ENABLE_SCRIPT
    if(auto service=Script::ScriptAdminService::current()){
        auto plugin=service->plugin();
        if(plugin)return reply(StatusCode::_200,200,{{"version",plugin->version},{"manifest",plugin->manifest}});
    }
#endif
    return reply(StatusCode::_200,200,{{"version",""},{"manifest",nullptr}});
}
Fei::Http::FHttpResponse SiteController::Asset(const FHttpRequest&,const FPathVar& path){
#ifdef FEILIB_ENABLE_SCRIPT
    auto service=Script::ScriptAdminService::current();
    const auto version=path.get("version");
    if(service && version.size()==64){
        if(auto plugin=service->plugin(version)){
            auto key=path.get("scope")+"/"+path.get("name");
            auto file=plugin->files.find(key);
            if(file!=plugin->files.end()){
                const char* type=key.ends_with(".html")?"text/html; charset=utf-8":
                    key.ends_with(".css")?"text/css; charset=utf-8":
                    key.ends_with(".json")?"application/json; charset=utf-8":"text/javascript; charset=utf-8";
                FHttpResponse response;
                response.setStatusCode(StatusCode::_200).setContentType(type)
                    .addHeader("Cache-Control","public, max-age=31536000, immutable")
                    .addHeader("X-Content-Type-Options","nosniff")
                    .addHeader("Referrer-Policy","no-referrer")
                    .addHeader("Access-Control-Allow-Origin","*")
                    .addHeader("Content-Security-Policy",
                        "sandbox allow-scripts; default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
                        "img-src 'self' data:; font-src 'self'; frame-src 'self'; base-uri 'none'; form-action 'none'; "
                        "connect-src https://get.geojs.io https://api.open-meteo.com")
                    .setBody(file->second);
                return response;
            }
        }
    }
#endif
    return reply(StatusCode::_404,404,{{"error","Asset unavailable"}});
}
Fei::Http::FHttpResponse SiteController::Route(const Fei::Http::FHttpRequest&,const Fei::Http::FPathVar& path){return dispatch(path,false);}
Fei::Http::FHttpResponse SiteController::Slot(const Fei::Http::FHttpRequest&,const Fei::Http::FPathVar& path){return dispatch(path,true);}

Fei::Http::FHttpResponse ScriptController::Status(const Fei::Http::FHttpRequest& request,const Fei::Http::FPathVar&) {
    if(auto denied=authorize(request,false))return *denied;
#ifdef FEILIB_ENABLE_SCRIPT
    if(auto service=Script::ScriptAdminService::current()){
        auto status=service->status();auto profiler=ProfilerService::current();
        status["profiling"]=profiler?profiler->status():nlohmann::json({{"enabled",false}});
        return reply(Fei::Http::StatusCode::_200,200,std::move(status));
    }
#endif
    return unavailable();
}
Fei::Http::FHttpResponse ScriptController::Job(const Fei::Http::FHttpRequest& request,const Fei::Http::FPathVar& path) {
    if(auto denied=authorize(request,false))return *denied;
#ifdef FEILIB_ENABLE_SCRIPT
    if(auto service=Script::ScriptAdminService::current()) {
        auto job=service->job(path.get("id"));
        if(job.is_null())return reply(Fei::Http::StatusCode::_404,404,{{"error","Job expired or unknown"}});
        return reply(Fei::Http::StatusCode::_200,200,std::move(job));
    }
#endif
    return unavailable();
}
Fei::Http::FHttpResponse ScriptController::Upload(const Fei::Http::FHttpRequest& request,const Fei::Http::FPathVar&) {
    if(auto denied=authorize(request,true))return *denied;
#ifdef FEILIB_ENABLE_SCRIPT
    auto service=Script::ScriptAdminService::current();
    if(!service)return unavailable();
    try {
        if(request.getRequestBody().size()>4*1024*1024)throw std::invalid_argument("Upload exceeds 4 MiB JSON limit");
        auto body=nlohmann::json::parse(request.getRequestBody());
        if(!body.is_object() || !body.contains("entry") || !body["entry"].is_string() ||
            !body.contains("files") || !body["files"].is_object() || body["files"].empty() || body["files"].size()>97)
            throw std::invalid_argument("Expected entry and 1-32 JavaScript files");
        Fei::FScriptSource source;source.entry=body["entry"].get<std::string>();
        std::size_t bytes=0,count=0,assets=0,assetBytes=0;
        bool plugin=body["files"].contains("manifest.json");
        for(const auto& [name,value]:body["files"].items()) {
            if(name.size()>160 || !value.is_string())throw std::invalid_argument("Invalid module file");
            auto text=value.get<std::string>();
            if(name=="manifest.json"){
                if(text.size()>16384)throw std::invalid_argument("Manifest too large");
            }else if(plugin && (name.starts_with("admin/") || name.starts_with("client/"))){
                assetBytes+=text.size();
                if(++assets>64 || assetBytes>3*1024*1024)throw std::invalid_argument("Assets too large");
            }else{
                bytes+=text.size();
                if(++count>32 || text.size()>128*1024 || bytes>512*1024)throw std::invalid_argument("Script package is too large");
            }
            source.sources.emplace(name,std::move(text));
        }
        return submitted(service->upload(std::move(source)));
    }catch(const std::exception&){return reply(Fei::Http::StatusCode::_400,400,{{"error","Invalid package (32 modules / 512 KiB, 64 assets / 3 MiB, 4 MiB JSON)"}});}
#else
    return unavailable();
#endif
}
Fei::Http::FHttpResponse ScriptController::Rollback(const Fei::Http::FHttpRequest& request,const Fei::Http::FPathVar&) {
    if(auto denied=authorize(request,true))return *denied;
#ifdef FEILIB_ENABLE_SCRIPT
    if(auto service=Script::ScriptAdminService::current())return submitted(service->rollback());
#endif
    return unavailable();
}
}
