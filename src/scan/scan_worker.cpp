#include "worker.h"
#include "core/log.h"

namespace md {
void AppController::ScanServices::resetScan(bool sameWindow) {
    engine.clearTitle();
    refreshLayer.clear();
    retryLabelsAt=Clock::time_point::max();
    failedAutoUi=false;
    s.reset(sameWindow);
    combat={};
}

int AppController::ScanServices::pollMs() const {
    return cfgNow.pollMs(task.active && task.target.window == GetForegroundWindow());
}

bool AppController::ScanServices::pauseFrame(bool paused, const Frame& frame) {
    auto time=Clock::now();
    bool entered=false;
    if (!s.flash.suppress(paused,[&] {
        entered=true;
        if (task.skipUi && s.initialized && transition(frame,frameContext.view)) task.skipUi=false;
        router.reset();
        resetScan();
    })) return false;
    StoryPipeline{*this}.refreshPaused(frame,time,entered);
    return true;
}

void AppController::ScanServices::clear(bool dismiss) {
    engine.clearTitle();
    refreshLayer.clear();
    s.dialogue.clearGuides();
    if (s.anchors.showingUi && isSkills()) s.anchors.skills.detached(Clock::now());
    app.publish({seen, {}, {}, dismiss});
    s.clearUi();
}

bool AppController::Worker::classifyFrame(const Frame& frame) {
    // A replay seek or a new capture can reuse the same OCR engine.
    if (!s.initialized) engine.clearTitle();
    const auto scene = router.classify(frame, frameContext.view);
    const bool hadDialogue=s.dialogue.display.inStory() || !s.dialogue.guides.empty();
    const bool film=s.dialogue.display.showingFilm;
    if(film)frameContext.layout=storyLayout(cfgNow,frame,frameContext.view);
    bool switched=s.selectRoute(scene,router.provisional(),task.manual,&frame,frameContext.now,
                                film && !frameContext.layout.subtitles);
    if (pauseFrame(s.route==ScanRoute::Pause, frame)) return false;
    if(s.routing.movieGap){
        if(s.routing.enteredMovieGap)clear();
        return false;
    }
    frameContext.cinema = cfgNow.cinematic && frame.cinema(frameContext.view);
    if(!film)frameContext.layout=storyLayout(cfgNow,frame,frameContext.view);
    if (s.dialogue.expireStoryLayout(frameContext.layout.subtitles, frameContext.cinema, frameContext.now)) clear();
    frameContext.screen = frame.hash(frame.rect(), false);
    if (BattlePipeline{*this}.observeFrame(frame)) return true;
    if (!UiPipeline{*this}.observeFrame(frame,switched,hadDialogue)) return false;
    if (isStoryMode()) StoryPipeline{*this}.observeFrame(frame,switched);
    s.initialized = true;

    return true;
}

Result<Blocks> AppController::ScanServices::recognize(const Frame& source, const RecognitionConfig& config, bool ui, NarrationScan mode) {
    ocr_detail::CancelScope cancellation([this]{return stop();});
    auto result = engine.scan(source, frameContext.view, config, ui, ui && isSkills(), mode);
    if (!engine.notice.empty()) app.reportOcr(engine, seen);
    if (!result) throw std::runtime_error(utf(result.error().message));
    if(ui){
        s.filterFadingNotice(*result,frameContext.view,frameContext.now);
        if(!isSkills())splitResultLabels(source,frameContext.view,*result);
        if(s.anchors.showingUi && s.route==ScanRoute::Full)s.anchors.ui.snapshot().stabilizeExchangeHeading(source,frameContext.view,*result);
    }else{
        if(!config.subtitles)s.dialogue.display.filterFilmEcho(source,*result,frameContext.now);
        if(config.episode)s.dialogue.display.preserveTitle(source,*result,frameContext.now);
    }
    return result;
}

std::shared_ptr<const OwnedFrame> AppController::ScanServices::render(const Frame& frame, const Blocks& boxes, RefreshLayer* cached,
                                                          std::span<const Block> obstacles) {
    if (cached) {
        require(drawCached(*cached, frame, boxes, frameContext.layout, frameContext.view, obstacles), "일부 글자를 표시할 공간이 부족합니다");
        return cached->snapshot();
    }
    auto layer=std::make_shared<OwnedFrame>(frame.w,frame.h);
    require(draw(*layer, frame, boxes, frameContext.layout, frameContext.view, obstacles), "일부 글자를 표시할 공간이 부족합니다");
    return layer;
}

// The coordinator reuses its fresh DIB whenever possible. Paint wakes never run OCR.
void AppController::ScanServices::refreshVisible(const Frame* captured,Clock::time_point started,Clock::time_point limit){
    if(cfgNow.bgRefresh<=0 || stop())return;
    auto interval=refreshInterval(cfgNow.bgRefresh);
    std::optional<BorrowedFrame> extra;
    if(!captured){
        if(!refreshLayer.due(started))return;
        auto fresh=analysis.capture(region);
        if(!fresh){refreshLayer.beginAttempt(started);return;}
        captured=&extra.emplace(std::move(*fresh));
    }
    // A captured frame can retire a guide even while the old surface is
    // leased. Only in-place background refresh has to wait for its readers.
    if(isStoryMode() && !s.dialogue.guidesPresent(*captured,frameContext.view)){
        StoryPipeline{*this}.observePending(*captured,Clock::now());
        return;
    }
    // Keep enough time for validation and one atomic repaint even when
    // BitBlt or classification consumed most of the foreground interval.
    auto deadline=liveRefreshDeadline(std::min(limit,started+interval),Clock::now(),captured->w,captured->h);
    if(auto layer=s.refreshFrame(refreshLayer,*captured,isStoryMode(),started,deadline))
        publishLayer(std::move(layer),refreshLayer,s.anchors.showingUi);
}

void AppController::Worker::tick(Clock::time_point started,CaptureCadence::Pass pass) {
    region = task.target.client;
    if(!pass.canCapture(started,paintReserve(region.w,region.h)))return;
    frameContext.view = viewport(region.w, region.h);
    auto grab = analysis.capture(region);
    if (!grab) throw std::runtime_error(utf(grab.error().message));
    if(pass.analyze)frameContext.now=Clock::now();
    const bool scan=pass.analyze && classifyFrame(*grab);
    if(scan && combat.active){
        BattlePipeline{*this}.process(*grab);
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
    if(isStoryMode())StoryPipeline{*this}.process(*grab);
    else UiPipeline{*this}.process(*grab);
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
    // An indeterminate job still owns its model namespace. Do not start
    // even a cache-only scan before the next ownership sample.
    if(local.active() || jobUnconfirmed){
        std::unique_lock guard(app.lock);
        auto deadline=connectionProbe.running()?local.deadline:std::min(nextHealth,local.deadline);
        app.wake.wait_until(guard,deadline,[&]{
            const bool retryStop=local.phase==LocalStartup::Phase::stopping;
            const bool intentChanged=retryStop?app.busy():app.busy()!=local.active();
            return app.closing || app.generation!=seen || app.clearRequested || intentChanged || connectionProbe.ready();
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
                if (task.manual || !s.dialogue.display.inStory()) s.scheduler.automatic.request(Clock::now());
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
    if(pass.analyze && task.active && frameContext.now>=s.scheduler.retry){
        if(isStoryMode())cadence.analysisAt=std::min(cadence.analysisAt,s.dialogue.nextStoryWake(frameContext.now,frameContext.layout));
        else if(s.route==ScanRoute::Skills && s.scheduler.automatic.isPending())
            cadence.analysisAt=s.anchors.skills.confirmationWake(frameContext.now,cadence.analysisAt);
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
    try{server.shutdown();}
    catch(...){diag::exception(L"server",L"Worker shutdown could not confirm managed exit");}
    setActiveGlossary(std::nullopt);
    drainClear();
    auto saved=attempt([&]{cache.shutdown();});
    if(!saved){
        diag::error(L"cache",L"Final cache write failed: {}",diag::detail(saved.error().message));
        if(cache.takeFailureWarning())app.warn(saved.error().message);
    }
}
void AppController::loop(Config initial,bool probe,bool verifyOcr) {
    Worker worker(*this,initial,probe,verifyOcr);
    if(verifyOcr){
        auto& engine=worker.engine;
        engine.prepare(initial.ocrBackend,root/L"ocr_gpu",initial.ocrModel,[this]{return closing.load();});
        require(!closing && !engine.requested.empty(),"OCR initialization cancelled");
        if(!engine.accelerated()){
            auto native=winrt::Windows::Media::Ocr::OcrEngine::TryCreateFromLanguage(
                winrt::Windows::Globalization::Language(L"ja"));
            require(bool(native),"Windows Japanese OCR (ja) is unavailable");
        }
        reportOcr(engine,generation);
    }
    startup=Startup::ready;startup.notify_all();
    if(verifyOcr){
        std::unique_lock guard(lock);
        wake.wait(guard,[&]{return closing || activated;});
        if(closing)return;
        guard.unlock();
        if(!probe){
            worker.cache.activate(root/initial.cache);
            worker.reportCache();
        }
    }
    worker.runLoop();
}
}
