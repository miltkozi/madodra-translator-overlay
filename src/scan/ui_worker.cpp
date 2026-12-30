#include "worker.h"

namespace md {
bool AppController::Worker::retireUiLabels(const Frame& frame){
    auto kept=s.retireLabels();
    if(!kept)return false;
    if(kept->empty())clear();
    else{
        RefreshLayer stagedCache;
        auto layer = render(frame,*kept,cfgNow.bgRefresh>0?&stagedCache:nullptr,s.anchors.ui.detectedRows());
        if(publishLayer(std::move(layer),stagedCache,true)){
            if(stagedCache.ready())refreshLayer=std::move(stagedCache);
            else refreshLayer.clear();
        }
    }
    return true;
}

std::optional<BorrowedFrame> AppController::Worker::uiCurrent(UiSnapshot& snapshot, bool& interrupted) {
    if (stop()) return {};
    auto fresh = analysis.capture(region);
    if (!fresh || flash(*fresh)) return {};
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
            if(s.anchors.ui.newModal(*fresh)){interrupted=true;return {};}
        }
        retireUiLabels(*fresh);
    }
    if(!interrupted)refreshVisible(&*fresh,Clock::now());
    if(interrupted || stale || stop())return {};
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
    if(storyMode)return Trigger::None;
    if(s.anchors.showingUi && s.anchors.ui.waitingForSpeech())return Trigger::None;
    if(task.manual)return s.beginManual(now);
    if(s.scheduler.manualStarted() || !autoUi || task.skipUi || !s.uiDue(now) || !s.canScanUi(frame,view,now))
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
        present(source,combat.observe(source,view,time,{},lookup));
        bool scanned=false;
        auto read=[&](const Frame& src,Rect r){
            scanned=true;
            return engine.battleCrop(src,r);
        };
        auto rows=combat.observe(source,view,time,read,lookup);
        if(!engine.notice.empty())app.reportOcr(engine,seen);
        if(stop())return false;
        if(!scanned){
            present(source,std::move(rows));
            return true;
        }
        auto fresh=analysis.capture(region);
        if(!fresh)return false;
        auto next=SceneRouter::anchors(*fresh,view);
        if(!combat.validateScene(next,[&]{clear();}))return false;
        present(*fresh,combat.observe(*fresh,view,Clock::now(),{},lookup));
        return true;
    };
    if(!sample(frame,now) || stop())return;
    // Confirm uncached text twice. While a provider works, keep servicing
    // the other independent bands on the worker's normal capture clock.
    for(auto plate:{&combat.title,&combat.ultimate,&combat.action}){
        if(!plate->confirmed || !plate->label.ko.empty() || plate->label.ja.empty() ||
           Clock::now()<plate->next)continue;
        Blocks request{plate->label};
        auto batch=combat.beginBatch(server,Clock::now());
        if(!batch)return;
        auto last=Clock::now();
        auto cancelled=[&]{
            if(stop() || plate->label.ja!=request.front().ja)return true;
            if(ms(last)<pollMs())return false;
            auto fresh=analysis.capture(region);
            last=Clock::now();
            if(!fresh)return true;
            auto next=SceneRouter::anchors(*fresh,view);
            if(!combat.validateScene(next,[&]{clear();}) || !sample(*fresh,last))return true;
            return plate->label.ja!=request.front().ja;
        };
        auto result=translateUi(request,cache,[&](const Str& text,const Cancel& cancel){
            return server.translate(text,{},cancel,true,*batch);
        },cancelled,{},1,true,server.cacheKeys());
        if(!stop() && plate->label.ja==request.front().ja){
            if(result)plate->label.ko=request.front().ko;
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
    const auto batch=server.beginBatch(*found);
    auto result = translateUi(
        *found, cache,
        [&](const Str& src, const Cancel& cancel) { return server.translate(src, {}, cancel, true,batch); }, cancelled,
        [&](const Blocks& readyBoxes) {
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
            // The capture above can advance or retire an arrival
            // while the translation is being rendered.
            if(!scan.canPublish(s,*found,readyBoxes))return;
            lastCheck = Clock::now();
            if (!publishLayer(std::move(layer),stagedCache,true))return;
            if (stagedCache.ready()) refreshLayer = std::move(stagedCache);
            else refreshLayer.clear();
            scan.commit(s,*found,readyBoxes,view,now);
        },
        cfgNow.serverSlots, s.anchors.showingUi,server.cacheKeys());
    if (stop() || s.flash.paused) return;
    if (stale) return retryUi(interrupted,ticket);
    const bool retained=scan.finish(s,*found,Clock::now());
    if(!result){
        const auto failure=server.failure();
        if(failure.blocked(Clock::now())){
            if(!task.manual && !failure.waitingForInput() && !failure.suspended())
                s.scheduler.automatic.changed(Clock::now());
            if(!retained && !s.anchors.showingUi && !s.anchors.holdingMenu)clear(task.manual);
            return;
        }
        app.warn(result.error().message);
    }
    if(!retained && !s.anchors.holdingMenu)clear(task.manual);
    app.setSpeed(translationGeneration,server.speed.load());
}
}
