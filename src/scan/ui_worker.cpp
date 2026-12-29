#include "worker.h"

namespace md {
bool AppController::Worker::retireUiLabels(const Frame& frame){
    auto kept=s.retireLabels();
    if(!kept)return false;
    if(kept->empty())clear();
    else{
        RefreshLayer stagedCache;
        auto layer = render(frame, *kept, cfgNow.bgRefresh > 0 ? &stagedCache : nullptr);
        if(publishLayer(std::move(layer),stagedCache,true)){
            if(stagedCache.ready())refreshLayer=std::move(stagedCache);
            else refreshLayer.clear();
        }
    }
    return true;
}

bool AppController::Worker::uiCurrent(UiSnapshot& snapshot, bool& interrupted) {
    if (stop()) return false;
    auto fresh = analysis.capture(region);
    if (!fresh || flash(*fresh)) return false;
    auto hash = fresh->hash(fresh->rect(), false);
    auto hud = SceneRouter::anchors(*fresh, view);
    bool switched = hud != SceneKind::Unknown && routeFor(hud, task.manual) != s.route;
    auto phase = task.manual ? UiPhase::manualRequest : UiPhase::autoRequest;
    bool stale = snapshot.stale(*fresh, hash, phase, battle);
    interrupted = s.discontinuity(*fresh, hash, switched, phase, &snapshot);
    if(!interrupted && s.route==ScanRoute::Full && s.anchors.showingUi){
        if(&snapshot!=&s.anchors.ui){
            s.anchors.ui.stale(*fresh,hash,UiPhase::displayed);
            // The candidate was just revalidated. Changes to the old layer
            // are expected when a new reading replaces it.
            if(s.anchors.ui.newModal(*fresh)){interrupted=true;return false;}
        }
        retireUiLabels(*fresh);
    }
    if(!interrupted)refreshVisible(&*fresh,Clock::now());
    return !interrupted && !stale && !stop();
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
    if(storyMode)return Trigger::None;
    if(task.manual)return s.beginManual(now);
    if(s.scheduler.manualStarted() || !autoUi || task.skipUi || !s.uiDue(now) || !s.canScanUi(frame,view,now))
        return Trigger::None;
    return s.popupPending()?Trigger::Popup:Trigger::Ordinary;
}

void AppController::Worker::processUi(const Frame& frame) {
    // Select once, before OCR can cross another request's deadline.
    const ScanTicket ticket=s.ticket(beginUiScan(frame),task.manual);
    const auto trigger=ticket.trigger;
    if(trigger==Trigger::None)return;
    if(trigger==Trigger::Popup || !s.popupPending())s.scheduler.automatic.pending=false;
    s.scheduler.automatic.lastStarted = now;
    if (skills) s.anchors.skills.started(now);
    auto found = recognize(frame, layout, true);
    if (stop()) return;
    if(s.route==ScanRoute::Full && s.anchors.showingUi)
        s.anchors.ui.reconcile(frame,*found);
    if(s.deferPopup(*found,Clock::now(),ticket,&frame))return;
    if(s.rejectMixedMenu(*found,view,now)){
        clear();
        return;
    }
    if (skills && !found->empty()) {
        if ((s.anchors.showingUi && s.anchors.skills.retryMissingTitle(*found,view)) ||
            s.anchors.skills.needsConfirmation(*found,view,now)){
            s.scheduler.automatic.changed(now);
            return;
        }
    }
    if (!task.manual && s.clearAfterScan(found->empty(), now)) clear();
    if (found->empty()) {
        if (task.manual) {
            app.warn(L"인식된 일본어가 없습니다.");
            clear(true);
        }
        return;
    }
    UiAttempt scan(ticket);
    scan.candidate.begin(frame, screen, *found,&s.anchors.ui);
    // Native OCR may span several typewriter ticks. Recheck the source
    // before making a request or reading any partial cache entry.
    bool interrupted = false;
    auto current = [&] { return uiCurrent(scan.current(s), interrupted); };
    if (!current()) return retryUi(interrupted,ticket);
    bool stale = false;
    auto lastCheck = Clock::now();
    auto cancelled = [&] {
        if (stop() || stale) return true;
        if (ms(lastCheck) >= pollMs()) {
            stale = !current();
            lastCheck = Clock::now();
        }else refreshVisible(nullptr,Clock::now());
        return stale;
    };
    auto result = translateUi(
        *found, cache,
        [&](const Str& src, const Cancel& cancel) { return server.translate(src, {}, cancel, true); }, cancelled,
        [&](const Blocks& readyBoxes) {
            if(!scan.canPublish(s,*found,readyBoxes))return;
            RefreshLayer stagedCache;
            auto layer = render(frame, readyBoxes, cfgNow.bgRefresh > 0 ? &stagedCache : nullptr);
            if (!current()) {
                stale = true;
                return;
            }
            // The capture above can advance or retire an arrival
            // while the translation is being rendered.
            if(!scan.canPublish(s,*found,readyBoxes))return;
            lastCheck = Clock::now();
            if (!publishLayer(std::move(layer),stagedCache,true))return;
            if (stagedCache.ready()) refreshLayer = std::move(stagedCache);
            else refreshLayer.clear();
            scan.commit(s,*found,readyBoxes,view,now);
        },
        cfgNow.serverSlots, s.anchors.showingUi);
    if (stop() || s.flash.paused) return;
    if (stale) return retryUi(interrupted,ticket);
    if (!scan.finish(s, *found, Clock::now()) && !s.anchors.holdingMenu) clear(task.manual);
    if (!result) app.warn(result.error().message);
    app.speed = int(server.speed.load());
}
}
