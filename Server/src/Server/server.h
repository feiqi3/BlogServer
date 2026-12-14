#ifndef SERVER_H
#define SERVER_H

#include "Http/FHttpServer.h"
#include <functional>
#include <condition_variable>
#include <mutex>
#include <memory>

namespace Blog {
	class ImageService;
    class TrafficGuard;
    class ProfilerService;
	namespace Script { class ScriptAdminService; class ArticleHookService; class AvatarCache; }
	class Server {
	public:
		Server();
		void run();
		void init();
		void shutdown();
		static void CurThreadCleanCallback(std::function<void()> callback);
		~Server();
	private:
		std::mutex shutdownMutex;
		std::condition_variable shutdownRequested;
		bool shouldClose = false;
		Fei::Http::FHttpServer* server;
		std::unique_ptr<ImageService> images;
        std::shared_ptr<TrafficGuard> trafficGuard;
        std::shared_ptr<ProfilerService> profiler;
#ifdef FEILIB_ENABLE_SCRIPT
        void stopScriptServices();
		std::shared_ptr<Script::ScriptAdminService> scripts;
        std::shared_ptr<Script::ArticleHookService> articleHooks;
        std::shared_ptr<Script::AvatarCache> avatars;
#endif
	};
}
#endif
