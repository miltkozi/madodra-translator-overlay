#include "worker.h"

namespace md {
static void applyLabels(Cache& cache,const PendingWrites& staged){
    for(const auto& [key,value]:staged)cache.set(key,value);
}

bool AppController::ScanServices::commitUi(const PendingWrites& staged,const std::function<bool()>& validate){
    // Capture outside the generation lock. A partial popup may have skipped
    // rendering entirely while still yielding successful translation slots.
    if(stop() || (!staged.empty() && !validate()))return false;
    return app.commitIfCurrent(seen,[&]{applyLabels(cache,staged);});
}

bool AppController::ScanServices::commitBattle(BattleHud::Plate& plate,const Block& reply,const PendingWrites& staged,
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

bool AppController::UiPipeline::observeFrame(const Frame& frame,bool switched,bool hadDialogue){
    scan.frameContext.panel = (scan.isBattle() && !scan.task.skipUi) || gachaMenu(frame, scan.frameContext.view) ? Rect{} : frame.speechPanel(scan.frameContext.view);
    bool panelChange = scan.s.anchors.observePanel(frame, scan.frameContext.panel);
    bool visual = scan.s.observeUi(frame, scan.frameContext.view, scan.frameContext.screen, scan.frameContext.now, panelChange, scan.task.skipUi);
    bool interrupted = switched || (scan.s.anchors.showingUi && scan.s.discontinuity(frame, scan.frameContext.screen, false));
    bool modalRefresh = scan.s.anchors.showingUi && scan.s.route == ScanRoute::Full && scan.s.anchors.ui.snapshot().newModal(frame);
    if(!interrupted && retireUiLabels(frame))scan.s.scheduler.rearm();
    bool sceneChange = !scan.s.initialized || interrupted || visual || modalRefresh;
    if(!scan.isStoryMode() && hadDialogue)scan.clear();
    if(scan.isStoryMode()){
        scan.s.scheduler.automatic.cancel();
        if(interrupted && scan.s.anchors.showingUi)scan.clear();
    }
    if (sceneChange && !scan.isStoryMode()) {
        if (modalRefresh || (!interrupted && (scan.s.anchors.interiorRefresh || (scan.s.anchors.showingUi && scan.s.anchors.ui.snapshot().isBanner()))))
            scan.s.scheduler.rearm();
        bool popup=!interrupted && scan.s.anchors.showingUi && scan.s.route==ScanRoute::Full &&
                   (scan.s.anchors.changes.popupAppeared || scan.s.popupPending());
        if(scan.s.anchors.showingUi && scan.s.anchors.changes.speechReady)scan.s.scheduler.rearm();
        if (scan.task.manual && scan.s.scheduler.manualStarted() && !popup) {
            if (!interrupted && scan.s.anchors.showingUi && ((panelChange && scan.frameContext.panel.w) || scan.s.anchors.changes.growth)) {
                // Delay OCR, not capture. A speaker change must still clear the old panel.
                scan.s.scheduler.scheduleManual(scan.frameContext.now+400ms);
                return false;
            }
            scan.clear(true);
            return false;
        }
        if (scan.s.scheduleRefresh(scan.frameContext.now, interrupted, modalRefresh || scan.s.anchors.front.toast)) scan.clear();
    }
    scan.s.anchors.screen = scan.frameContext.screen;
    return true;
}

bool AppController::UiPipeline::retireUiLabels(const Frame& frame){
    auto kept=scan.s.retireLabels();
    if(!kept)return false;
    if(kept->empty())scan.clear();
    else{
        RefreshLayer stagedCache;
        auto layer = scan.render(frame,*kept,scan.cfgNow.bgRefresh>0?&stagedCache:nullptr,scan.s.anchors.ui.snapshot().detectedRows());
        if(scan.publishLayer(std::move(layer),stagedCache,true)){
            if(stagedCache.ready())scan.refreshLayer=std::move(stagedCache);
            else scan.refreshLayer.clear();
        }
    }
    return true;
}

std::optional<BorrowedFrame> AppController::UiPipeline::uiCurrent(UiObserver& observer, bool& interrupted) {
    if (scan.stop()) return {};
    auto fresh = scan.analysis.capture(scan.region);
    if (!fresh || scan.flash(*fresh)) return {};
    auto hash = fresh->hash(fresh->rect(), false);
    auto hud = SceneRouter::anchors(*fresh, scan.frameContext.view);
    bool switched = hud != SceneKind::Unknown && routeFor(hud, scan.task.manual) != scan.s.route;
    auto phase = scan.task.manual ? UiPhase::manualRequest : UiPhase::autoRequest;
    auto request=observer.observe(*fresh,hash,phase,scan.isBattle());
    interrupted = scan.s.discontinuity(*fresh, hash, switched, phase,&observer,request);
    if(!interrupted && scan.s.route==ScanRoute::Full && scan.s.anchors.showingUi){
        if(&observer!=&scan.s.anchors.ui){
            scan.s.anchors.changes=scan.s.anchors.ui.observe(*fresh,hash,UiPhase::displayed);
            // The candidate was just revalidated. Changes to the old layer
            // are expected when a new reading replaces it.
            if(scan.s.anchors.ui.snapshot().newModal(*fresh)){interrupted=true;return {};}
        }else scan.s.anchors.changes=request;
        retireUiLabels(*fresh);
    }
    if(!interrupted)scan.refreshVisible(&*fresh,Clock::now());
    if(interrupted || request.stale || scan.stop())return {};
    return std::move(*fresh);
}

void AppController::UiPipeline::retryUi(bool interrupted,const ScanTicket& ticket) {
    if (scan.stop() || scan.s.flash.paused) return;
    if(!interrupted && scan.s.popupPending()){
        scan.s.popupMiss(Clock::now(),ticket);
        return;
    }
    if (scan.task.manual && (scan.s.scheduler.manualStarted() || interrupted)) {
        scan.clear(true);
        return;
    }
    if (scan.s.scheduleRefresh(Clock::now(), interrupted, true)) scan.clear();
}

ScanState::ManualTrigger AppController::UiPipeline::beginUiScan(const Frame& frame) {
    if(scan.isStoryMode())return Trigger::None;
    if(scan.s.anchors.showingUi && scan.s.anchors.ui.waitingForSpeech())return Trigger::None;
    if(scan.task.manual)return scan.s.beginManual(scan.frameContext.now);
    if(scan.s.scheduler.manualStarted() || !scan.isAutoUi() || scan.task.skipUi || !scan.s.uiDue(scan.frameContext.now) || !scan.s.canScanUi(frame,scan.frameContext.view,scan.frameContext.now))
        return Trigger::None;
    return scan.s.popupPending()?Trigger::Popup:Trigger::Ordinary;
}

void AppController::UiPipeline::process(const Frame& frame) {
    scan.pollLabelRetry(scan.frameContext.now);
    // Select once, before OCR can cross another request's deadline.
    const ScanTicket ticket=scan.s.ticket(beginUiScan(frame),scan.task.manual);
    const auto trigger=ticket.trigger;
    if(trigger==Trigger::None)return;
    scan.s.scheduler.automatic.start(scan.frameContext.now,trigger==Trigger::Popup || !scan.s.popupPending() ?
        AutoScan::Start::Consume : AutoScan::Start::PreservePending);
    if (scan.isSkills()) scan.s.anchors.skills.started(scan.frameContext.now);
    auto found = scan.recognize(frame, scan.frameContext.layout, true);
    if (scan.stop()) return;
    if(scan.s.route==ScanRoute::Full && scan.s.anchors.showingUi)
        scan.s.anchors.ui.snapshot().reconcile(frame,*found);
    if(scan.s.deferPopup(*found,Clock::now(),ticket,&frame))return;
    if(scan.s.rejectMixedMenu(*found,scan.frameContext.view,scan.frameContext.now)){
        scan.clear();
        return;
    }
    if (scan.isSkills() && !found->empty()) {
        if ((scan.s.anchors.showingUi && scan.s.anchors.skills.retryMissingTitle(*found,scan.frameContext.view)) ||
            scan.s.anchors.skills.needsConfirmation(*found,scan.frameContext.view,scan.frameContext.now)){
            scan.s.scheduler.automatic.request(scan.frameContext.now);
            return;
        }
    }
    if (!scan.task.manual && scan.s.clearAfterScan(found->empty(), scan.frameContext.now)) scan.clear();
    if (found->empty()) {
        if (scan.task.manual) {
            scan.app.warn(L"인식된 일본어가 없습니다.");
            scan.clear(true);
        }
        return;
    }
    UiAttempt attemptUi(ticket);
    attemptUi.candidate.begin(frame, scan.frameContext.screen, *found,&scan.s.anchors.ui);
    // Native OCR may span several typewriter ticks. Recheck the source
    // before making a request or reading any partial cache entry.
    bool interrupted = false;
    auto current = [&] { return uiCurrent(attemptUi.current(scan.s), interrupted); };
    if (!current()) return retryUi(interrupted,ticket);
    bool stale = false;
    auto lastCheck = Clock::now();
    auto stopped=[&]{return scan.stop() || stale;};
    auto observe=[&]{
        if (ms(lastCheck) >= scan.pollMs()) {
            stale = !current();
            lastCheck = Clock::now();
        }else scan.refreshVisible(nullptr,Clock::now());
    };
    const auto batch=scan.server.beginBatch(*found);
    PendingWrites staged;
    bool validated=false;
    auto result = translateUi(
        *found, scan.cache,
        [&](const Str& src, const Cancel& cancel) { return scan.translateLabel(src,cancel,batch); }, stopped,
        [&](const Blocks& readyBoxes) {
            // Each progress callback includes all successful rows so far.
            // A previous progressive paint cannot validate a later reply.
            validated=false;
            if(!attemptUi.canPublish(scan.s,*found,readyBoxes))return;
            RefreshLayer stagedCache;
            std::shared_ptr<const OwnedFrame> layer;
            if (!renderValidatedUi(current,[&](const Frame& live){
                // Reserve every detected label, including pending and failed slots.
                layer=scan.render(live,readyBoxes,scan.cfgNow.bgRefresh>0?&stagedCache:nullptr,*found);
            })) {
                stale = true;
                return;
            }
            validated=true;
            // The capture above can advance or retire an arrival
            // while the translation is being rendered.
            if(!attemptUi.canPublish(scan.s,*found,readyBoxes))return;
            lastCheck = Clock::now();
            if (!scan.publishLayer(std::move(layer),stagedCache,true))return;
            if (stagedCache.ready()) scan.refreshLayer = std::move(stagedCache);
            else scan.refreshLayer.clear();
            attemptUi.commit(scan.s,*found,readyBoxes,scan.frameContext.view,scan.frameContext.now);
        },
        scan.cfgNow.serverSlots, scan.s.anchors.showingUi,scan.server.cacheKeys(),{&scan.translations,observe,scan.cfgNow.provider==TranslateProvider::Local},&staged);
    if (scan.stop() || scan.s.flash.paused) return;
    if(stale || !scan.commitUi(staged,[&]{return validated || current().has_value();}))
        return retryUi(interrupted,ticket);
    scan.retryLabelsAt=Clock::time_point::max();
    scan.failedAutoUi=!result && scan.isAutoUi() && !scan.task.skipUi &&
                      scan.cfgNow.provider==TranslateProvider::Local;
    const bool retained=attemptUi.finish(scan.s,*found,Clock::now());
    if(!result){
        const auto failure=scan.server.failure();
        if(failure.blocked(Clock::now())){
            if(!scan.task.manual && !failure.waitingForInput() && !failure.suspended())
                scan.s.scheduler.automatic.request(Clock::now());
            if(!retained && !scan.s.anchors.showingUi && !scan.s.anchors.holdingMenu)scan.clear(scan.task.manual);
            return;
        }
        if(scan.isAutoUi())scan.retryLabelsAt=scan.server.labelRetry();
        scan.app.warn(result.error().message);
    }
    if(!retained && !scan.s.anchors.holdingMenu)scan.clear(scan.task.manual);
    scan.app.setSpeed(scan.translationGeneration,scan.server.speed.load());
}
}
