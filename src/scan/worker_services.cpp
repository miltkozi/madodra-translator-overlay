#include "worker.h"
#include "core/log.h"

namespace md {
void AppController::Worker::serviceServer() {
    auto action = app.pending.load();
    if (!probe && (Clock::now() >= nextHealth || action != Intent::idle)) {
        // A target/focus change cancels translations, never a server intent.
        auto exiting = [&] { return app.closing.load(); };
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
        if (explicitAction) app.pending = Intent::idle;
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
