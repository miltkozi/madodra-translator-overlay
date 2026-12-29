#include "worker.h"
#include "core/log.h"

namespace md {
// Each probe owns its session. It never reads the scan worker or posts a
// result into a window that might have gone away while WinHTTP was waiting.
void RemoteProbe::start(const Config& config,unsigned generation){
    require(config.provider==TranslateProvider::RemotePlamo && !running(),"Invalid remote probe");
    result={generation};
    complete=false;
    auto deadline=Clock::now()+2500ms;
    thread=std::jthread([this,config,deadline](std::stop_token stop){
        try{
            Apartment apartment;
            Server client(config);
            client.testConnection([&]{return stop.stop_requested();},deadline);
            result.online=true;
        }catch(const TranslationFailure& error){result.failure=error;}
        catch(...){result.online=false;}
        complete=true;
    });
}
void RemoteProbe::cancel(){
    if(thread.joinable()){thread.request_stop();thread.join();}
    complete=false;
}
std::optional<RemoteProbe::Outcome> RemoteProbe::take(unsigned generation){
    if(!complete)return {};
    thread.join();
    complete=false;
    if(result.generation!=generation)return {};
    return result;
}

void AppController::Worker::serviceServer() {
    if(probe || app.generation!=seen)return;
    if(!cfgNow.sameTranslation(activeTranslationCfg)){
        remoteProbe.cancel();
        ++translationGeneration;
        remoteOnline=false;
        reportedFailure.clear();
        server.configure(cfgNow);
        activeTranslationCfg=cfgNow;
        history.clear();
        setActiveGlossary(std::nullopt);
        app.activeServer=std::nullopt;
        app.speed=0;
        app.online=false;
        nextHealth=Clock::now();
    }
    if(cfgNow.provider!=TranslateProvider::Local){
        const bool remote=cfgNow.provider==TranslateProvider::RemotePlamo;
        if(auto outcome=remoteProbe.take(translationGeneration)){
            remoteOnline=outcome->online;
            if(outcome->failure)server.reportFailure(*outcome->failure);
            nextHealth=Clock::now()+(remoteOnline?5s:2s);
        }
        const auto failure=server.failure();
        const bool blocked=failure.blocked(Clock::now());
        if(blocked){
            auto notice=failure.notice+(failure.suspended()?L" · 설정 변경 전까지 번역을 중지합니다.":
                failure.waitingForInput()?L" · 원문이 바뀌면 번역을 재개합니다.":
                failure.kind==FailureKind::RateLimit?L" · 요청 간격을 늘려 재시도합니다.":L" · 잠시 후 재시도합니다.");
            if(reportedFailure!=notice){
                reportedFailure=notice;
                app.warn(notice,seen);
            }
            if(failure.suspended())remoteProbe.cancel();
        }else{
            reportedFailure.clear();
            if(remote && server.isConfiguredReady() && !remoteProbe.running() && Clock::now()>=nextHealth)
                remoteProbe.start(cfgNow,translationGeneration);
        }
        const bool available=!blocked && server.isConfiguredReady() && (!remote || remoteOnline);
        if(app.online.exchange(available)!=available)PostMessageW(app.receiver,ready,0,0);
        return;
    }
    Intent action;
    {
        std::lock_guard guard(app.lock);
        if(app.generation!=seen)return;
        action=app.pending.forSnapshot(seen);
    }
    if (Clock::now() >= nextHealth || action != Intent::idle) {
        // A target/focus change cancels translations, never a server intent.
        auto exiting = [&] {
            if(app.closing)return true;
            if(app.generation==seen)return false;
            std::lock_guard guard(app.lock);
            return !app.state.config.sameTranslation(activeTranslationCfg);
        };
        auto reportServer = [&] {
            auto backend = server.activeBackend();
            if(!backend)server.reportExit();
            setActiveGlossary(backend ? std::optional<Path>(server.activeGlossary()) : std::nullopt);
            app.activeServer = backend;
        };
        bool explicitAction = action != Intent::idle;
        if (action == Intent::stop) {
            server.shutdown();
            reportServer();
        }
        auto cancelled = [&] { return exiting() || (!explicitAction && app.busy()); };
        bool alive = server.healthy(cancelled);
        if (cancelled()) return;
        if (!alive && action == Intent::start) {
            auto started = attempt([&] {
                Config launchConfig;
                { std::lock_guard guard(app.lock); launchConfig = app.state.config; }
                server.launch(launchConfig, exiting);
                reportServer();
                auto deadline = Clock::now() + 60s;
                while (!exiting() && server.ownsJob() && Clock::now() < deadline) {
                    if (server.healthy(exiting)) {
                        alive = true;
                        break;
                    }
                    std::this_thread::sleep_for(100ms);
                }
                if (!alive && !exiting()) alive = server.healthy(exiting);
                if(!alive && !exiting()){
                    if(Clock::now()>=deadline)diag::error(L"server",L"/health timeout after 60s");
                    else diag::error(L"server",L"/health failed during startup");
                    throw std::runtime_error("관리 서버 시작 실패 · 실행 환경을 확인하세요.");
                }
            });
            if (!started) {
                diag::error(L"server",L"Managed startup failed: {}",diag::detail(started.error().message));
                server.shutdown();
                app.warn(started.error().message);
            }
        }
        if(alive && (!app.online || action==Intent::start))diag::info(L"server",L"/health ready");
        if(!alive && app.online && action!=Intent::stop)diag::warn(L"server",L"/health lost");
        if (explicitAction || alive != app.online) {
            resetScan();
            app.publish({seen, {}, {}, task.manual});
        }
        app.online = alive;
        reportServer();
        if(explicitAction){
            std::lock_guard guard(app.lock);
            app.pending.finish(seen);
        }
        nextHealth = Clock::now() + (alive ? 5s : 2s);
        PostMessageW(app.receiver, ready, 0, 0);
    }
}

bool AppController::Worker::prepareOcr() {
    bool changed=engine.requested!=cfgNow.ocrBackend || engine.requestedModel!=cfgNow.ocrModel;
    if (!probe && changed && !stop()) {
        if (Clock::now() < task.prepareAfter) {
            std::unique_lock guard(app.lock);
            if (app.wake.wait_until(guard, task.prepareAfter, [&] { return stop(); })) return false;
        }
        app.warn(L"OCR 엔진 준비 중…", seen);
        auto cancelled = [&] {
            if (app.closing) return true;
            if (app.generation == seen) return false;
            std::lock_guard guard(app.lock);
            return !app.state.config.sameOcr(cfgNow);
        };
        engine.prepare(cfgNow.ocrBackend, root / L"ocr_gpu", cfgNow.ocrModel, cancelled);
        if (app.closing) return false;
        if (!engine.requested.empty()) app.reportOcr(engine, seen);
        if (stop()) return false;
    }

    return !stop();
}
}
