#pragma once
#ifdef FEILIB_ENABLE_SCRIPT
#include "Script/FScriptEngine.h"
#include <atomic>
#include <memory>
#include <map>
#include <optional>
#include <string>
namespace Blog::Script {
// Server-owned policy and persistence. Runtime work stays in FeiLib.
class ScriptAdminService : public std::enable_shared_from_this<ScriptAdminService> {
public:
    struct Submission { std::string id,error; };
    static std::shared_ptr<ScriptAdminService> create(Fei::FEventLoop&,Fei::FScriptEngine&,
        std::string directory,std::chrono::milliseconds interval,std::string bootstrap={},
        std::function<void(const nlohmann::json&)> activated={});
    static std::shared_ptr<ScriptAdminService> current();
    ~ScriptAdminService();
    struct Plugin {
        std::string version;
        nlohmann::json manifest;
        std::map<std::string,std::string> files;
    };
    std::shared_ptr<const Plugin> plugin(const std::string& version={}) const;
    nlohmann::json status() const;
    nlohmann::json job(const std::string& id) const;
    Submission upload(Fei::FScriptSource source);
    Submission rollback();
    nlohmann::json site() const;
    std::optional<Fei::Async::OperationHandle> invokeRoute(
        const std::string& handler,nlohmann::json event,Fei::FScriptEngine::Completion callback);
    nlohmann::json saveSite(nlohmann::json);
    void record(const Fei::FScriptExecution&);
    void shutdown();
private:
    struct State;
    explicit ScriptAdminService(std::unique_ptr<State>);
    Submission submit(std::string kind,Fei::FScriptSource source={},std::string bootstrap={});
    std::unique_ptr<State> state_;
    inline static std::atomic<std::shared_ptr<ScriptAdminService>> current_;
};
}
#endif
