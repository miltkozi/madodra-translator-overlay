#include "worker.h"

namespace md {
static void applyLabels(Cache& cache,const PendingWrites& staged){
    for(const auto& [key,value]:staged)cache.set(key,value);
}

bool AppController::Worker::commitUi(const PendingWrites& staged,const std::function<bool()>& validate){
    // Capture outside the generation lock. A partial popup may have skipped
    // rendering entirely while still yielding successful translation slots.
    if(stop() || (!staged.empty() && !validate()))return false;
    return app.commitIfCurrent(seen,[&]{applyLabels(cache,staged);});
}

bool AppController::Worker::commitBattle(BattleHud::Plate& plate,const Block& reply,const PendingWrites& staged,
                                         const std::function<bool()>& validate){
    // Even a reply faster than one poll must survive a fresh HUD observation.
    // The sample can clear a plate or start confirmation of its replacement.
    if(stop() || reply.ko.empty() || !validate() || !plate.confirmed ||
       plate.label.ja!=reply.ja || plate.label.box!=reply.box)return false;
    return app.commitIfCurrent(seen,[&]{
        applyLabels(cache,staged);
        plate.label.ko=reply.ko;
    });
}

bool AppController::Worker::retireUiLabels(const Frame& frame){
    auto kept=s.retireLabels();
    if(!kept)return false;
    if(kept->empty())clear();
    else{
        RefreshLayer stagedCache;
        auto layer = render(frame,*kept,cfgNow.bgRefresh>0?&stagedCache:nullptr,s.anchors.ui.snapshot().detectedRows());
        if(publishLayer(std::move(layer),stagedCache,true)){
            if(stagedCache.ready())refreshLayer=std::move(stagedCache);
            else refreshLayer.clear();
        }
    }
    return true;
}

std::optional<BorrowedFrame> AppController::Worker::uiCurrent(UiObserver& observer, bool& interrupted) {
    if (stop()) return {};
    auto fresh = analysis.capture(region);
    if (!fresh || flash(*fresh)) return {};
    auto hash = fresh->hash(fresh->rect(), false);
    auto hud = SceneRouter::anchors(*fresh, frameContext.view);
    bool switched = hud != SceneKind::Unknown && routeFor(hud, task.manual) != s.route;
    auto phase = task.manual ? UiPhase::manualRequest : UiPhase::autoRequest;
    auto request=observer.observe(*fresh,hash,phase,isBattle());
    interrupted = s.discontinuity(*fresh, hash, switched, phase,&observer,request);
    if(!interrupted && s.route==ScanRoute::Full && s.anchors.showingUi){
        if(&observer!=&s.anchors.ui){
            s.anchors.changes=s.anchors.ui.observe(*fresh,hash,UiPhase::displayed);
            // The candidate was just revalidated. Changes to the old layer
            // are expected when a new reading replaces it.
            if(s.anchors.ui.snapshot().newModal(*fresh)){interrupted=true;return {};}
        }else s.anchors.changes=request;
        retireUiLabels(*fresh);
    }
    if(!interrupted)refreshVisible(&*fresh,Clock::now());
    if(interrupted || request.stale || stop())return {};
    return std::move(*fresh);
}

void AppController::Worker::retryUi(bool interrupted,const ScanTicket& ticket) {
    if (stop() || s.flash.paused) return;
    if(!interrupted && s.popupPending()){
        s.popupMiss(Clock::now(),ticket);
        return;
    }
    if (task.manual && (s.scheduler.manualStarted() || interrupted)) {
        clear(true);
        return;
    }
    if (s.scheduleRefresh(Clock::now(), interrupted, true)) clear();
}

ScanState::ManualTrigger AppController::Worker::beginUiScan(const Frame& frame) {
    if(isStoryMode())return Trigger::None;
    if(s.anchors.showingUi && s.anchors.ui.waitingForSpeech())return Trigger::None;
    if(task.manual)return s.beginManual(frameContext.now);
    if(s.scheduler.manualStarted() || !isAutoUi() || task.skipUi || !s.uiDue(frameContext.now) || !s.canScanUi(frame,frameContext.view,frameContext.now))
        return Trigger::None;
    return s.popupPending()?Trigger::Popup:Trigger::Ordinary;
}

std::optional<Str> BattleHud::beginBatch(Server& server,Clock::time_point time)const{
    const auto failure=server.failure();
    if(!server.isConfiguredReady() || (failure.blocked(time) && !failure.waitingForInput()))return {};
    // Per-plate cooldowns and translated labels must not change the batch.
    // A second plate on the same screen cannot release the first one's gate.
    Blocks visible;
    for(auto plate:{&title,&ultimate,&action})
        if(plate->confirmed && !plate->label.ja.empty())visible.push_back(plate->label);
    auto batch=server.beginBatch(visible);
    if(server.failure().blocked(time))return {};
    return batch;
}
void AppController::Worker::processBattle(const Frame& frame){
    auto lookup=[&](const Str& text){
        auto label=cache.get(server.cacheKeys().ui+text);
        return label.empty()?glossaryLabel(text):label;
    };
    auto present=[&](const Frame& source,Blocks rows){
        if(stop())return;
        if(!combat.different(rows)){
            refreshVisible(&source,Clock::now());
            return;
        }
        if(rows.empty()){
            clear();
            combat.shown.clear();
            return;
        }
        RefreshLayer staged;
        auto layer=render(source,rows,cfgNow.bgRefresh>0?&staged:nullptr,rows);
        if(!publishLayer(std::move(layer),staged,true))return;
        refreshLayer=std::move(staged);
        s.anchors.showingUi=true;
        combat.shown=std::move(rows);
    };
    // Remove occluded buttons before starting even a cropped inference.
    // Reacquire after OCR: the capture DIB is borrowed until the next grab.
    auto sample=[&](const Frame& source,Clock::time_point time){
        present(source,combat.observe(source,frameContext.view,time,{},lookup));
        bool scanned=false;
        auto read=[&](const Frame& src,Rect r){
            scanned=true;
            return engine.battleCrop(src,r);
        };
        auto rows=combat.observe(source,frameContext.view,time,read,lookup);
        if(!engine.notice.empty())app.reportOcr(engine,seen);
        if(stop())return false;
        if(!scanned){
            present(source,std::move(rows));
            return true;
        }
        auto fresh=analysis.capture(region);
        if(!fresh)return false;
        auto next=SceneRouter::anchors(*fresh,frameContext.view);
        if(!combat.validateScene(next,[&]{clear();}))return false;
        present(*fresh,combat.observe(*fresh,frameContext.view,Clock::now(),{},lookup));
        return true;
    };
    if(!sample(frame,frameContext.now) || stop())return;
    // Confirm uncached text twice. While a provider works, keep servicing
    // the other independent bands on the worker's normal capture clock.
    for(auto plate:{&combat.title,&combat.ultimate,&combat.action}){
        if(!plate->confirmed || !plate->label.ko.empty() || plate->label.ja.empty() ||
           Clock::now()<plate->next)continue;
        Blocks request{plate->label};
        auto batch=combat.beginBatch(server,Clock::now());
        if(!batch)return;
        auto last=Clock::now();
        bool invalid=false;
        auto stopped=[&]{return stop() || invalid || !plate->confirmed || plate->label.ja!=request.front().ja;};
        auto validate=[&]{
            auto fresh=analysis.capture(region);
            last=Clock::now();
            if(!fresh)return false;
            auto next=SceneRouter::anchors(*fresh,frameContext.view);
            return combat.validateScene(next,[&]{clear();}) && sample(*fresh,last);
        };
        auto observe=[&]{if(ms(last)>=pollMs())invalid=!validate();};
        PendingWrites staged;
        auto result=translateUi(request,cache,[&](const Str& text,const Cancel& cancel){
            return server.translate(text,{},cancel,true,*batch);
        },stopped,{},1,true,server.cacheKeys(),{&translations,observe},&staged);
        if(!stopped()){
            if(result)commitBattle(*plate,request.front(),staged,validate);
            else plate->next=Clock::now()+1s;
        }
        return;
    }
}

void AppController::Worker::processUi(const Frame& frame) {
    // Select once, before OCR can cross another request's deadline.
    const ScanTicket ticket=s.ticket(beginUiScan(frame),task.manual);
    const auto trigger=ticket.trigger;
    if(trigger==Trigger::None)return;
    s.scheduler.automatic.start(frameContext.now,trigger==Trigger::Popup || !s.popupPending() ?
        AutoScan::Start::Consume : AutoScan::Start::PreservePending);
    if (isSkills()) s.anchors.skills.started(frameContext.now);
    auto found = recognize(frame, frameContext.layout, true);
    if (stop()) return;
    if(s.route==ScanRoute::Full && s.anchors.showingUi)
        s.anchors.ui.snapshot().reconcile(frame,*found);
    if(s.deferPopup(*found,Clock::now(),ticket,&frame))return;
    if(s.rejectMixedMenu(*found,frameContext.view,frameContext.now)){
        clear();
        return;
    }
    if (isSkills() && !found->empty()) {
        if ((s.anchors.showingUi && s.anchors.skills.retryMissingTitle(*found,frameContext.view)) ||
            s.anchors.skills.needsConfirmation(*found,frameContext.view,frameContext.now)){
            s.scheduler.automatic.request(frameContext.now);
            return;
        }
    }
    if (!task.manual && s.clearAfterScan(found->empty(), frameContext.now)) clear();
    if (found->empty()) {
        if (task.manual) {
            app.warn(L"인식된 일본어가 없습니다.");
            clear(true);
        }
        return;
    }
    UiAttempt scan(ticket);
    scan.candidate.begin(frame, frameContext.screen, *found,&s.anchors.ui);
    // Native OCR may span several typewriter ticks. Recheck the source
    // before making a request or reading any partial cache entry.
    bool interrupted = false;
    auto current = [&] { return uiCurrent(scan.current(s), interrupted); };
    if (!current()) return retryUi(interrupted,ticket);
    bool stale = false;
    auto lastCheck = Clock::now();
    auto stopped=[&]{return stop() || stale;};
    auto observe=[&]{
        if (ms(lastCheck) >= pollMs()) {
            stale = !current();
            lastCheck = Clock::now();
        }else refreshVisible(nullptr,Clock::now());
    };
    const auto batch=server.beginBatch(*found);
    PendingWrites staged;
    bool validated=false;
    auto result = translateUi(
        *found, cache,
        [&](const Str& src, const Cancel& cancel) { return server.translate(src, {}, cancel, true,batch); }, stopped,
        [&](const Blocks& readyBoxes) {
            // Each progress callback includes all successful rows so far.
            // A previous progressive paint cannot validate a later reply.
            validated=false;
            if(!scan.canPublish(s,*found,readyBoxes))return;
            RefreshLayer stagedCache;
            std::shared_ptr<const OwnedFrame> layer;
            if (!renderValidatedUi(current,[&](const Frame& live){
                // Reserve every detected label, including pending and failed slots.
                layer=render(live,readyBoxes,cfgNow.bgRefresh>0?&stagedCache:nullptr,*found);
            })) {
                stale = true;
                return;
            }
            validated=true;
            // The capture above can advance or retire an arrival
            // while the translation is being rendered.
            if(!scan.canPublish(s,*found,readyBoxes))return;
            lastCheck = Clock::now();
            if (!publishLayer(std::move(layer),stagedCache,true))return;
            if (stagedCache.ready()) refreshLayer = std::move(stagedCache);
            else refreshLayer.clear();
            scan.commit(s,*found,readyBoxes,frameContext.view,frameContext.now);
        },
        cfgNow.serverSlots, s.anchors.showingUi,server.cacheKeys(),{&translations,observe},&staged);
    if (stop() || s.flash.paused) return;
    if(stale || !commitUi(staged,[&]{return validated || current().has_value();}))
        return retryUi(interrupted,ticket);
    const bool retained=scan.finish(s,*found,Clock::now());
    if(!result){
        const auto failure=server.failure();
        if(failure.blocked(Clock::now())){
            if(!task.manual && !failure.waitingForInput() && !failure.suspended())
                s.scheduler.automatic.request(Clock::now());
            if(!retained && !s.anchors.showingUi && !s.anchors.holdingMenu)clear(task.manual);
            return;
        }
        app.warn(result.error().message);
    }
    if(!retained && !s.anchors.holdingMenu)clear(task.manual);
    app.setSpeed(translationGeneration,server.speed.load());
}
}
