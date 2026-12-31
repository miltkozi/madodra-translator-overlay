#include "worker.h"
#include "core/log.h"

namespace md {
void AppController::Worker::serviceServer() {
    jobUnconfirmed=false;
    if(probe || app.generation!=seen)return;
    // Called with app.lock held. Joining a probe must always happen outside
    // this lock because its completion callback takes the same lock.
    auto currentLocked=[&]{return !app.closing && app.state.translationGeneration==task.translationGeneration;};
    Intent action;
    {
        std::lock_guard guard(app.lock);
        if(app.generation!=seen || !currentLocked())return;
        action=app.pending.forSnapshot(seen);
    }
    auto reportServer=[&](std::optional<SetupBackend> backend,bool alive,bool finish,Str notice={},ManagedIssue issue=ManagedIssue::none){
        const bool retired=app.activeServer.load() && !backend;
        if(retired)history.clear();
        if(retired || (finish && local.active())){
            resetScan();
            app.publish({seen,{}, {},task.manual});
        }
        std::lock_guard guard(app.lock);
        // Ownership is independent of the provider generation. Only the
        // outgoing transport's health and notices are stale after a switch.
        if(!server.managedLaunchRecorded() && !backend && issue==ManagedIssue::none)
            app.retireManagedJobLocked();
        if(!currentLocked())return false;
        setActiveGlossary(backend?std::optional<Path>(server.activeGlossary()):std::nullopt);
        app.activeServer=backend;
        app.managedIssue=issue;
        if(alive && !app.online)onlineAgain();
        app.online=alive;
        if(!notice.empty()){
            app.message=std::move(notice);
            app.noteGeneration=0;
        }
        if(finish && local.active()){
            app.pending.finish(seen);
            local={};
        }
        PostMessageW(app.receiver,ready,0,0);
        return true;
    };
    auto stopJob=[&](Str notice={}){
        connectionProbe.cancel();
        server.invalidateModel();
        local.phase=LocalStartup::Phase::stopping;
        local.deadline=Clock::time_point::max();
        auto stopped=attempt([&]{
            stopLocal();
            require(!server.managedLaunchRecorded(),"관리 서버 종료 미확인");
        });
        if(!stopped){
            jobUnconfirmed=true;
            nextHealth=Clock::now()+2s;
            reportServer({},false,false,L"관리 서버 중지 실패 · 다시 시도합니다.",ManagedIssue::stopFailed);
            std::lock_guard guard(app.lock);
            if(currentLocked())app.pending.finish(seen);
            return;
        }
        if(!reportServer({},false,true,std::move(notice)))local={};
        nextHealth=Clock::now();
    };
    if(task.translationGeneration!=translationGeneration){
        connectionProbe.cancel();
        if(server.managedLaunchRecorded() || local.phase==LocalStartup::Phase::stopping){
            if(local.phase!=LocalStartup::Phase::stopping || action==Intent::stop || Clock::now()>=nextHealth)
                stopJob();
            if(local.phase==LocalStartup::Phase::stopping)return;
            action=Intent::idle;
        }
        // The previous job may have exited during the generation change,
        // before the new provider had a chance to enter the stop path.
        {
            std::lock_guard guard(app.lock);
            app.retireManagedJobLocked();
            if(!currentLocked())return;
            action=app.pending.forSnapshot(seen);
        }
        local={};
        observedSuccess=remoteSuccess.load();
        remoteOnline=false;
        reportedFailure.clear();
        history.clear();
        setActiveGlossary(std::nullopt);
        server.configure(cfgNow);
        translationGeneration=task.translationGeneration;
        nextHealth=Clock::now();
    }
    auto startProbe=[&]{
        auto config=cfgNow;
        config.installed=server.managedModel();
        connectionProbe.start(config,translationGeneration,launchGeneration,[owner=&app]{
            // Synchronize with the predicate-to-wait transition.
            std::lock_guard guard(owner->lock);
            owner->wake.notify_one();
        },local.deadline);
    };
    if(cfgNow.provider!=TranslateProvider::Local){
        // Validation errors stay suspended until a settings change. Only
        // failed transport initialization can reopen on a backoff deadline.
        if(!server.isConfiguredReady())server.retryInitialization();
        const bool remote=cfgNow.provider==TranslateProvider::RemotePlamo;
        if(remote && observedSuccess!=remoteSuccess.load()){
            observedSuccess=remoteSuccess.load();
            ++launchGeneration;
            remoteOnline=true;
            nextHealth=Clock::now()+5s;
        }
        if(auto outcome=connectionProbe.take(translationGeneration,launchGeneration)){
            std::lock_guard guard(app.lock);
            if(!currentLocked())return;
            remoteOnline=outcome->online;
            // Health has no translation input. Keep transport/protocol retries
            // on nextHealth, preserving any per-input block on the server.
            if(outcome->failure){
                auto kind=outcome->failure->kind;
                if(kind==FailureKind::Auth || kind==FailureKind::Quota ||
                   kind==FailureKind::Endpoint || kind==FailureKind::RateLimit)
                    server.reportFailure(*outcome->failure);
            }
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
            if(failure.suspended())connectionProbe.cancel();
        }else{
            reportedFailure.clear();
        }
        if(remote && (!blocked || failure.waitingForInput()) && server.isConfiguredReady() &&
           !connectionProbe.running() && Clock::now()>=nextHealth)startProbe();
        const bool available=!blocked && server.isConfiguredReady() && (!remote || remoteOnline);
        std::lock_guard guard(app.lock);
        if(currentLocked() && app.online.exchange(available)!=available)PostMessageW(app.receiver,ready,0,0);
        return;
    }
    if(action!=Intent::idle && !local.active()){
        connectionProbe.cancel();
        ++launchGeneration;
        local.phase=action==Intent::start?LocalStartup::Phase::preflight:LocalStartup::Phase::stopping;
        nextHealth=Clock::now();
    }
    if(local.phase==LocalStartup::Phase::stopping){
        if(action==Intent::stop || Clock::now()>=nextHealth)stopJob();
        return;
    }
    auto outcome=connectionProbe.take(translationGeneration,launchGeneration);
    if(outcome){
        std::lock_guard guard(app.lock);
        if(!currentLocked())return;
    }
    // Sample ownership once after joining. The same snapshot decides whether
    // to retire the old context, accept the health result and publish a backend.
    auto backend=server.refreshManagedChild();
    if(!backend && server.managedLaunchRecorded()){
        jobUnconfirmed=true;
        // An HTTP reply cannot establish process ownership. Discard it while
        // the job is indeterminate, without terminating or replacing the job.
        connectionProbe.cancel();
        nextHealth=Clock::now()+500ms;
        if(app.managedIssue!=ManagedIssue::unknown || local.active())
            reportServer({},false,true,L"관리 서버 실행을 확인할 수 없습니다.",ManagedIssue::unknown);
        return;
    }
    if(backend && !server.matchesManagedService()){
        server.invalidateModel();
        // No /health response can substitute for a matching listener.
        jobUnconfirmed=true;
        connectionProbe.cancel();
        nextHealth=Clock::now()+250ms;
        if(local.phase==LocalStartup::Phase::starting && Clock::now()>=local.deadline)
            stopJob(L"관리 서버 응답을 확인하지 못했습니다.");
        else if(app.managedIssue!=ManagedIssue::unmatched)
            reportServer({},false,false,{},ManagedIssue::unmatched);
        return;
    }
    if(!local.active() && app.hasManagedJob() && !backend){
        connectionProbe.cancel();
        outcome.reset();
        ++launchGeneration;
        if(!reportServer(backend,false,false))return;
        nextHealth=Clock::now();
    }
    auto time=Clock::now();
    if(backend && !server.modelReady())jobUnconfirmed=true;
    if(!outcome && time<local.deadline){
        if(!connectionProbe.running() && time>=nextHealth)startProbe();
        return;
    }
    bool alive=outcome && outcome->online;
    if(backend){
        if(alive)alive=server.confirmModel(outcome->identity);
        else server.invalidateModel();
        jobUnconfirmed=!alive;
        if(!alive && !local.active()){
            reportServer({},false,false,{},ManagedIssue::unmatched);
            nextHealth=time+2s;
            return;
        }
    }
    const auto step=local.result(alive,backend.has_value(),time);
    if(step==LocalStartup::Step::retry){
        nextHealth=time+100ms;
        return;
    }
    if(step==LocalStartup::Step::launch){
        // Focus and target changes do not revoke a server request. Use the
        // latest installation at launch, then retain that model until exit.
        auto exiting=[&]{
            std::lock_guard guard(app.lock);
            return !currentLocked() || !app.busy();
        };
        auto started=attempt([&]{
            Config launchConfig;
            {std::lock_guard guard(app.lock);launchConfig=app.state.config;}
            launchLocal(launchConfig,exiting);
        });
        if(exiting())return;
        if(started){
            ++launchGeneration;
            history.clear();
            local.launched(Clock::now());
            nextHealth=Clock::now();
            auto launched=server.refreshManagedChild();
            if(launched && server.matchesManagedService())startProbe();
            else nextHealth=Clock::now()+100ms;
            return;
        }
        diag::error(L"server",L"Managed startup failed: {}",diag::detail(started.error().message));
        stopJob(started.error().message);
        return;
    }else if(step==LocalStartup::Step::failed){
        connectionProbe.cancel();
        if(time>=local.deadline)diag::error(L"server",L"/health timeout after 60s");
        else diag::error(L"server",L"/health failed during startup");
        stopJob(L"관리 서버 시작 실패 · 실행 환경을 확인하세요.");
        return;
    }
    if(alive && (!app.online || action==Intent::start))diag::info(L"server",L"/health ready");
    if(!alive && app.online && action!=Intent::stop)diag::warn(L"server",L"/health lost");
    if(!reportServer(backend,alive,true))return;
    nextHealth=Clock::now()+(alive?5s:2s);
}

bool AppController::Worker::prepareOcr() {
    bool changed=engine.requested!=cfgNow.ocrBackend || engine.requestedModel!=cfgNow.ocrModel;
    if (!probe && changed && !stop()) {
        if (Clock::now() < task.prepareAfter) {
            std::unique_lock guard(app.lock);
            if (app.wake.wait_until(guard, task.prepareAfter, [&] { return stop() || connectionProbe.ready(); })) return false;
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
        // The OCR startup notice may have replaced the provider warning.
        if(!server.isConfiguredReady() && !reportedFailure.empty())app.warn(reportedFailure,seen);
        if (stop()) return false;
    }

    return !stop();
}
}
