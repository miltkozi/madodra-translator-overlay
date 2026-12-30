#include "worker.h"
#include "core/log.h"

namespace md {
void AppController::Worker::resetScan(bool sameWindow) {
    engine.clearTitle();
    refreshLayer.clear();
    s.reset(sameWindow);
    combat={};
}

bool AppController::Worker::retireHeading(const Frame& frame, Clock::time_point time) {
    if (!s.dialogue.display.retireTitle(frame,time)) return false;
    engine.clearTitle();
    return true;
}

int AppController::Worker::pollMs() const {
    return cfgNow.pollMs(task.active && task.target.window == GetForegroundWindow());
}

bool AppController::Worker::pauseFrame(bool paused, const Frame& frame) {
    auto time=Clock::now();
    bool entered=false;
    if (!s.flash.suppress(paused,[&] {
        entered=true;
        if (task.skipUi && s.initialized && transition(frame,view)) task.skipUi=false;
        router.reset();
        resetScan();
    })) return false;
    // Suppress OCR throughout a transition, but keep visible keyboard
    // prompts translated until the source strip itself disappears.
    bool changed=s.dialogue.refreshGuides(frame,view,cfgNow.story && !task.manual && !frame.film(view),cache,time,server.cacheKeys());
    if (entered || changed) {
        if (s.dialogue.guides.empty()) clear(task.manual);
        else publishStory(frame,{});
    }
    return true;
}

void AppController::Worker::clear(bool dismiss) {
    engine.clearTitle();
    refreshLayer.clear();
    if (s.anchors.showingUi && skills) s.anchors.skills.detached(Clock::now());
    app.publish({seen, {}, {}, dismiss});
    s.clearUi();
}

bool AppController::Worker::classifyFrame(const Frame& frame) {
    // A replay seek or a new capture can reuse the same OCR engine.
    if (!s.initialized) engine.clearTitle();
    scene = router.classify(frame, view);
    bool switched = s.selectRoute(scene, router.provisional(), task.manual,&frame,now);
    if (pauseFrame(s.route==ScanRoute::Pause, frame)) return false;
    if(s.routing.movieGap){
        if(s.routing.enteredMovieGap)clear();
        return false;
    }
    skills = s.route == ScanRoute::Skills;
    battle = skills || s.route == ScanRoute::Commands;
    cinema = cfgNow.cinematic && frame.cinema(view);
    layout = storyLayout(cfgNow,frame,view);
    if (s.dialogue.expireStoryLayout(layout.subtitles, cinema, now)) clear();
    autoUi = cfgNow.autoUi && !task.manual;
    storyMode = s.route == ScanRoute::Dialogue && (cfgNow.story || autoUi);
    screen = frame.hash(frame.rect(), false);
    if(combat.active && !battle){
        combat={};
        clear();
    }
    if(autoUi && battle && !task.skipUi && (combat.active || battleStrip(guideLayout(frame,view)))){
        if(!combat.active){
            clear();
            s.dialogue.cancelPending();
            s.dialogue.guides.clear();
            s.dialogue.display.commit({},now);
            combat.active=true;
        }
        s.initialized=true;
        s.anchors.screen=screen;
        return true;
    }
    panel = (battle && !task.skipUi) || gachaMenu(frame, view) ? Rect{} : frame.speechPanel(view);
    bool panelChange = s.anchors.observePanel(frame, panel);
    bool visual = s.observeUi(frame, view, screen, now, panelChange, task.skipUi);
    bool interrupted = switched || (s.anchors.showingUi && s.discontinuity(frame, screen, false));
    bool modalRefresh = s.anchors.showingUi && s.route == ScanRoute::Full && s.anchors.ui.newModal(frame);
    if(!interrupted && retireUiLabels(frame))s.scheduler.rearm();
    bool sceneChange = !s.initialized || interrupted || visual || modalRefresh;
    if (!storyMode) {
        s.dialogue.cancelPending();
        if (s.dialogue.display.inStory() || !s.dialogue.guides.empty()) {
            s.dialogue.guides.clear();
            clear();
            s.dialogue.display.commit({}, now);
        }
    }
    if(storyMode){
        s.scheduler.automatic.pending=false;
        if(interrupted && s.anchors.showingUi)clear();
    }
    if (sceneChange && !storyMode) {
        if (modalRefresh || (!interrupted && (s.anchors.interiorRefresh || (s.anchors.showingUi && s.anchors.ui.isBanner()))))
            s.scheduler.rearm();
        bool popup=!interrupted && s.anchors.showingUi && s.route==ScanRoute::Full &&
                   (s.anchors.ui.popupAppeared || s.popupPending());
        if(s.anchors.showingUi && s.anchors.ui.speechReady)s.scheduler.rearm();
        if (task.manual && s.scheduler.manualStarted() && !popup) {
            if (!interrupted && s.anchors.showingUi && ((panelChange && panel.w) || s.anchors.ui.growth)) {
                // Delay OCR, not capture. A speaker change must still clear the old panel.
                s.scheduler.scheduleManual(now+400ms);
                return false;
            }
            clear(true);
            return false;
        }
        if (s.scheduleRefresh(now, interrupted, modalRefresh || s.anchors.front.toast)) clear();
    }
    s.anchors.screen = screen;
    if (storyMode) {
        bool updateGuides=s.dialogue.refreshGuides(frame,view,cfgNow.story,cache,now,server.cacheKeys());
        bool retired = retireLine(frame, now);
        if (!retired && (retireHeading(frame,now) || updateGuides)) publishStory(frame, s.dialogue.display.layer);
        const auto observation=s.dialogue.observeFrame(frame,view,layout,now,!s.initialized || switched || retired,
                                                       s.dialogue.lowerEmpty,router.provisional(),s.routing.subtitleBar);
        if(observation.emptyBar && !retired)publishStory(frame,{});
    }
    s.initialized = true;

    return true;
}

Result<Blocks> AppController::Worker::recognize(const Frame& source, const RecognitionConfig& config, bool ui, NarrationScan mode) {
    auto result = engine.scan(source, view, config, ui, ui && skills, mode);
    if (!engine.notice.empty()) app.reportOcr(engine, seen);
    if (!result) throw std::runtime_error(utf(result.error().message));
    if(ui){
        s.filterFadingNotice(*result,view,now);
        if(!skills)splitResultLabels(source,view,*result);
        if(s.anchors.showingUi && s.route==ScanRoute::Full)s.anchors.ui.stabilizeExchangeHeading(source,view,*result);
    }else{
        if(!config.subtitles)s.dialogue.display.filterFilmEcho(source,*result,now);
        if(config.episode)s.dialogue.display.preserveTitle(source,*result,now);
    }
    return result;
}

std::shared_ptr<const OwnedFrame> AppController::Worker::render(const Frame& frame, const Blocks& boxes, RefreshLayer* cached,
                                                          std::span<const Block> obstacles) {
    if (cached) {
        require(drawCached(*cached, frame, boxes, layout, view, obstacles), "일부 글자를 표시할 공간이 부족합니다");
        return cached->snapshot();
    }
    auto layer=std::make_shared<OwnedFrame>(frame.w,frame.h);
    require(draw(*layer, frame, boxes, layout, view, obstacles), "일부 글자를 표시할 공간이 부족합니다");
    return layer;
}

// Cancellation callbacks on the scan thread also service this clock.
// Reuse their fresh DIB whenever possible and never run OCR on a paint wake.
void AppController::Worker::refreshVisible(const Frame* captured,Clock::time_point started,Clock::time_point limit){
    if(cfgNow.bgRefresh<=0 || !refreshLayer.due(started) || stop())return;
    auto interval=refreshInterval(cfgNow.bgRefresh);
    std::optional<BorrowedFrame> extra;
    if(!captured){
        auto fresh=analysis.capture(region);
        if(!fresh){refreshLayer.beginAttempt(started);return;}
        captured=&extra.emplace(std::move(*fresh));
    }
    // Keep enough time for validation and one atomic repaint even when
    // BitBlt or classification consumed most of the foreground interval.
    auto deadline=liveRefreshDeadline(std::min(limit,started+interval),Clock::now(),captured->w,captured->h);
    if(auto layer=s.refreshFrame(refreshLayer,*captured,storyMode,started,deadline))
        publishLayer(std::move(layer),refreshLayer,s.anchors.showingUi);
}

void AppController::Worker::tick(Clock::time_point started,CaptureCadence::Pass pass) {
    region = task.target.client;
    if(!pass.canCapture(started,paintReserve(region.w,region.h)))return;
    view = viewport(region.w, region.h);
    auto grab = analysis.capture(region);
    if (!grab) throw std::runtime_error(utf(grab.error().message));
    if(pass.analyze)now=Clock::now();
    const bool scan=pass.analyze && classifyFrame(*grab);
    if(scan && combat.active){
        processBattle(*grab);
        return;
    }
    // A paused frame may still own translated guides. Refresh before
    // synchronous OCR or revalidation can reuse the captured DIB.
    if(!combat.active)refreshVisible(&*grab,started,pass.deadline);
    if(!scan)return;
    if(cfgNow.provider!=TranslateProvider::Local){
        const auto failure=server.failure();
        // Once protocol retries are exhausted, keep recognizing changes.
        // The server gate rejects a repeat of the same input before sending.
        if(!server.isConfiguredReady() || (failure.blocked(started) && !failure.waitingForInput())){
            if(task.manual && !s.anchors.showingUi)clear(true);
            return;
        }
    }
    if(storyMode)processStory(*grab);
    else processUi(*grab);
}

void AppController::Worker::drainClear(){
    if(!app.clearRequested.exchange(false))return;
    auto cleared=attempt([&]{cache.clear();});
    app.count=cache.size();
    if(cleared)app.warn(L"번역 캐시를 비웠습니다.");
    else if(!cache.writable || cache.takeFailureWarning())app.warn(cleared.error().message);
    if(app.closing)return;
    history.clear();
    resetScan();
    app.publish({seen,{}, {},task.manual});
}

void AppController::Worker::iteration(CaptureCadence& cadence){
    drainClear();
    auto saved=attempt([&]{cache.flushAsync();});
    if(!saved && cache.takeFailureWarning())app.warn(saved.error().message);
    app.count = cache.size();
    if (seen != app.generation) {
        router.reset();
        std::lock_guard guard(app.lock);
        if (app.state.target.window != task.target.window) history.clear();
        resetScan(app.state.target.window == task.target.window);
        task = app.state;
        seen = app.generation;
        if(!server.isConfiguredReady())reportedFailure.clear();
        cadence={};
    }

    serviceServer();
    // A pending intent interrupts OCR, but it is not itself a reason to
    // wake repeatedly while waiting for the startup probe.
    if(local.active()){
        std::unique_lock guard(app.lock);
        auto deadline=connectionProbe.running()?local.deadline:std::min(nextHealth,local.deadline);
        app.wake.wait_until(guard,deadline,[&]{
            return app.closing || app.generation!=seen || app.clearRequested || !app.busy() || connectionProbe.ready();
        });
        return;
    }
    if (!prepareOcr()) return;
    auto started=Clock::now();
    trimIdleCanvases(started);
    if(idle.due(!task.active,started)){
        releaseCaptureSurface();
        releaseRenderScratch();
    }
    auto pass=cadence.begin(started,task.active?pollMs():500,cfgNow.bgRefresh);
    pass.analyze&=started>=s.scheduler.retry;
    if (task.active && !stop() && (started>=s.scheduler.retry || refreshLayer.ready())) {
        auto run = attempt([&] { tick(started,pass); });
        if (!run && !stop()) {
            if (engine.retryAt() != Clock::time_point{}) {
                // Retry the same mode without dismissing a manual request or
                // clearing an already displayed layer on a single bad frame.
                s.scheduler.retry = engine.retryAt();
                s.scheduler.rearm();
                if (task.manual || !s.dialogue.display.inStory()) s.scheduler.automatic.changed(Clock::now());
                if (!task.manual) s.dialogue.dirtyStory(Clock::now());
                app.warn(L"OCR 프레임 재시도 중…", seen);
            } else {
                app.warn(run.error().message, seen);
                if (s.dialogue.display.inStory())
                    s.initialized = false;
                else {
                    app.publish({seen, {}, {}, task.manual});
                    resetScan();
                }
                diag::warn(L"scan",L"Worker recovery scheduled in 1500 ms");
                s.scheduler.retry = Clock::now() + 1500ms;
            }
        }
    }
    std::unique_lock guard(app.lock);
    // A deadline crossed during frame analysis needs a fresh capture
    // immediately. Never count processing time as another observation.
    if(pass.analyze && task.active && now>=s.scheduler.retry){
        if(storyMode)cadence.analysisAt=std::min(cadence.analysisAt,s.dialogue.nextStoryWake(now,layout));
        else if(s.route==ScanRoute::Skills && s.scheduler.automatic.pending)
            cadence.analysisAt=s.anchors.skills.confirmationWake(now,cadence.analysisAt);
    }
    auto nextPoll=cadence.wake(started,cfgNow.bgRefresh,task.active && refreshLayer.ready(),refreshLayer.attemptedAt());
    app.wake.wait_until(guard, nextPoll, [&] { return stop() || connectionProbe.ready(); });
}

void AppController::Worker::runLoop() {
    CaptureCadence cadence;
    unsigned failures=0;
    std::exception_ptr terminal;
    while(!app.closing){
        try{
            iteration(cadence);
            failures=0;
        }catch(...){
            diag::exception(L"scan",L"Worker service");
            if(++failures>3){terminal=std::current_exception();break;}
            app.warn(L"작업 오류 · 잠시 후 다시 시도합니다. "+errorText());
            cadence={};
            std::unique_lock guard(app.lock);
            const auto current=app.generation.load();
            app.wake.wait_for(guard,250ms*(1u<<(failures-1)),[&]{
                return app.closing || app.generation!=current || app.clearRequested;
            });
        }
    }
    finishServices();
    if(terminal)std::rethrow_exception(terminal);
}

void AppController::Worker::finishServices(){
    // A terminal worker failure can get here before shutdown() sets closing.
    // Fence clearCache() first so every accepted request precedes this drain.
    {std::lock_guard guard(app.lock);app.acceptingClears=false;}
    connectionProbe.cancel();
    server.shutdown();
    setActiveGlossary(std::nullopt);
    drainClear();
    auto saved=attempt([&]{cache.shutdown();});
    if(!saved && cache.takeFailureWarning())app.warn(saved.error().message);
}
void AppController::loop(Config initial, bool probe) {
    Worker worker(*this, initial, probe);
    startup=Startup::ready;startup.notify_all();
    worker.runLoop();
}
}
