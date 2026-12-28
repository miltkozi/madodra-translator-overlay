#include "app_controller.h"

namespace md {
// Only the worker thread owns these resources. Its lifetime is nested in
// the COM apartment, and all UI messages carry the current generation.
struct AppController::Worker {
    AppController& app;
    const Config& initial;
    bool probe;
    Server server;
    Cache cache;
    Ocr engine;
    History history;
    SceneRouter router;
    unsigned seen = 0;
    State task;
    Config& cfgNow = task.config;
    ScanState s;
    Clock::time_point nextHealth = Clock::now(), now{};
    Rect region{}, view{}, panel{};
    Config layout;
    RefreshLayer refreshLayer;
    SceneKind scene = SceneKind::Unknown;
    bool skills = false, battle = false, cinema = false, autoUi = false, storyMode = false;
    Frame::Hash screen{};

    Worker(AppController& owner, const Config& config, bool probing)
        : app(owner), initial(config), probe(probing), server(config.host),
          cache(root / config.cache, 20000, probing) {
        if (probe) return;
        router.open(root / L"ocr_gpu");
        if (!cache.writable)
            app.warn(L"캐시를 안전하게 읽지 못했습니다. 이번 실행에서는 디스크에 저장하지 않습니다.");
        else if (cache.recovered)
            app.warn(L"손상된 캐시를 건너뛰고 새 캐시로 시작합니다.");
    }

    bool stop() const { return app.closing || app.generation != seen || app.clearRequested || app.busy(); }

    void resetScan(bool sameWindow=true) {
        engine.clearTitle();
        refreshLayer.clear();
        s.reset(sameWindow);
    }

    bool retireHeading(const Frame& frame, Clock::time_point time) {
        if (!s.display.retireTitle(frame,time)) return false;
        engine.clearTitle();
        return true;
    }

    int pollMs() const {
        return cfgNow.pollMs(task.active && task.target.window == GetForegroundWindow());
    }

    void serviceServer() {
        auto action = app.pending.load();
        if (!probe && (Clock::now() >= nextHealth || action != Intent::idle)) {
            // A target/focus change cancels translations, never a server intent.
            auto exiting = [&] { return app.closing.load(); };
            bool explicitAction = action != Intent::idle;
            if (action == Intent::stop) server.shutdown();
            auto cancelled = [&] { return exiting() || (!explicitAction && app.busy()); };
            bool alive = server.healthy(cancelled);
            if (cancelled()) return;
            if (!alive && action == Intent::start) {
                auto started = attempt([&] {
                    server.launch(initial, exiting);
                    auto deadline = Clock::now() + 60s;
                    while (!exiting() && server.ownsJob() && Clock::now() < deadline) {
                        if (server.healthy(exiting)) {
                            alive = true;
                            break;
                        }
                        std::this_thread::sleep_for(100ms);
                    }
                    if (!alive && !exiting()) alive = server.healthy(exiting);
                    require(alive || exiting(), "관리 서버 시작 실패 · 실행 환경을 확인하세요.");
                });
                if (!started) {
                    server.shutdown();
                    app.warn(started.error().message);
                }
            }
            if (explicitAction || alive != app.online) {
                resetScan();
                app.publish({seen, {}, {}, task.manual});
            }
            app.online = alive;
            app.owned = server.ownsJob();
            if (explicitAction) app.pending = Intent::idle;
            nextHealth = Clock::now() + (alive ? 5s : 2s);
            PostMessageW(app.receiver, ready, 0, 0);
        }
    }

    bool prepareOcr() {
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

    bool pauseFrame(bool paused, const Frame& frame) {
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
        bool changed=s.refreshGuides(frame,view,cfgNow.story && !task.manual && !frame.film(view),cache,time);
        if (entered || changed) {
            if (s.guides.empty()) clear(task.manual);
            else publishStory(frame,{});
        }
        return true;
    }

    bool flash(const Frame& source) { return pauseFrame(transition(source,view),source); }

    void clear(bool dismiss = false) {
        engine.clearTitle();
        refreshLayer.clear();
        if (s.showingUi && skills) s.skills.detached(Clock::now());
        app.publish({seen, {}, {}, dismiss});
        s.clearUi();
    }

    bool modalInterrupted(SceneKind hud) {
        return s.dismissForModal(hud, Clock::now(), [&] {
            router.reset();
            clear();
        });
    }

    bool storyLayoutChanged(const Frame& fresh) {
        if (!cfgNow.cinematic && !layout.subtitles && !fresh.movie(view)) return false;
        bool film = storyLayout(cfgNow,fresh,view).subtitles, letterbox = cfgNow.cinematic && fresh.cinema(view);
        if (film == layout.subtitles && (film || letterbox == cinema)) return false;
        auto time = Clock::now();
        if (s.expireStoryLayout(film, letterbox, time)) clear();
        s.dirtyStory(time);
        return true;
    }

    bool publishStory(const Frame& frame, const Blocks& text) {
        Blocks combined = text;
        combined.append_range(s.guides);
        if (combined.empty()) { clear(); return false; }
        RefreshLayer stagedCache;
        auto layer = render(frame, combined, cfgNow.bgRefresh > 0 ? &stagedCache : nullptr);
        if(stop() || !app.publish({seen,region,std::move(layer)}))return false;
        if (stagedCache.valid) refreshLayer = std::move(stagedCache);
        else refreshLayer.clear();
        s.clearUi();
        return true;
    }

    bool retireLine(const Frame& frame, Clock::time_point time) {
        if (!s.retireLine(frame,time)) return false;
        if (s.display.layer.empty()) engine.clearTitle();
        publishStory(frame, s.display.layer);
        return true;
    }

    bool retireMenuLabels(const Frame& frame){
        if(!s.showingUi || s.route!=ScanRoute::Full || s.ui.isBanner())return false;
        auto kept=s.ui.retireChanged();
        if(!kept)return false;
        if(kept->empty())clear();
        else{
            RefreshLayer stagedCache;
            auto layer = render(frame, *kept, cfgNow.bgRefresh > 0 ? &stagedCache : nullptr);
            if(app.publish({seen,region,std::move(layer),false,true})){
                if(stagedCache.valid)refreshLayer=std::move(stagedCache);
                else refreshLayer.clear();
            }
        }
        return true;
    }

    bool classifyFrame(const Frame& frame) {
        // A replay seek or a new capture can reuse the same OCR engine.
        if (!s.initialized) engine.clearTitle();
        scene = router.classify(frame, view);
        bool switched = s.selectRoute(scene, router.provisional(), task.manual);
        if (pauseFrame(s.route==ScanRoute::Pause, frame)) return false;
        skills = s.route == ScanRoute::Skills;
        battle = skills || s.route == ScanRoute::Commands;
        cinema = cfgNow.cinematic && frame.cinema(view);
        layout = storyLayout(cfgNow,frame,view);
        if (s.expireStoryLayout(layout.subtitles, cinema, now)) clear();
        autoUi = cfgNow.autoUi && !task.manual;
        storyMode = s.route == ScanRoute::Dialogue && (cfgNow.story || autoUi);
        screen = frame.hash(frame.rect(), false);
        panel = (battle && !task.skipUi) || guideLayout(frame,view)==GuideLayout::Corridor || gachaMenu(frame, view) ? Rect{} : frame.speechPanel(view);
        bool panelChange = s.observePanel(frame, panel);
        bool visual = s.observeUi(frame, view, screen, now, panelChange, task.skipUi);
        bool interrupted = switched || (s.showingUi && s.discontinuity(frame, screen, false));
        bool modalRefresh = s.showingUi && s.route == ScanRoute::Full && s.ui.newModal(frame);
        if(!interrupted && retireMenuLabels(frame))s.manualStarted=false;
        bool sceneChange = !s.initialized || interrupted || visual || modalRefresh;
        if (!storyMode) {
            s.storyPending = s.centerPending = s.lowerEmpty = false;
            if (s.display.inStory() || !s.guides.empty()) {
                s.guides.clear();
                clear();
                s.display.commit({}, now);
            }
        }
        if(storyMode){
            s.automatic.pending=false;
            if(interrupted && s.showingUi)clear();
        }
        if (sceneChange && !storyMode) {
            if (modalRefresh || (!interrupted && (s.interiorRefresh || (s.showingUi && s.ui.isBanner()))))
                s.manualStarted = false;
            bool popup=!interrupted && s.showingUi && s.route==ScanRoute::Full &&
                       (s.ui.popupAppeared || s.popupPending());
            if (task.manual && s.manualStarted && !popup) {
                if (!interrupted && s.showingUi && ((panelChange && panel.w) || s.ui.growth)) {
                    s.manualStarted = false;
                    // Delay OCR, not capture. A speaker change must still clear the old panel.
                    s.manualRefreshAt = now + 400ms;
                    return false;
                }
                clear(true);
                return false;
            }
            if (s.scheduleRefresh(now, interrupted, modalRefresh || s.front.toast)) clear();
        }
        s.screen = screen;
        if (storyMode) {
            bool updateGuides=s.refreshGuides(frame,view,cfgNow.story,cache,now);
            bool retired = retireLine(frame, now);
            if (!retired && (retireHeading(frame,now) || updateGuides)) publishStory(frame, s.display.layer);
            s.observeStory(storyHashes(frame,view,layout),now,!s.initialized || switched || retired);
            if (router.provisional() && !s.storyPending) {
                s.dirtyStory(now);
            }
        }
        s.initialized = true;

        return true;
    }

    Result<Blocks> recognize(const Frame& source, const Config& config, bool ui, NarrationScan mode=NarrationScan::Auto) {
        auto result = engine.scan(source, view, config, ui, ui && skills, mode);
        if (!engine.notice.empty()) app.reportOcr(engine, seen);
        if (!result) throw std::runtime_error(utf(result.error().message));
        if(ui){
            s.filterFadingNotice(*result,view,now);
            if(!skills)splitResultLabels(source,view,*result);
            if(s.showingUi && s.route==ScanRoute::Full)s.ui.stabilizeExchangeHeading(source,view,*result);
        }else{
            if(!config.subtitles)s.display.filterFilmEcho(source,*result,now);
            if(config.episode)s.display.preserveTitle(source,*result,now);
        }
        return result;
    }

    bool uiCurrent(UiSnapshot& snapshot, bool& interrupted) {
        if (stop()) return false;
        auto fresh = Frame::capture(region);
        if (!fresh || flash(*fresh)) return false;
        auto hash = fresh->hash(fresh->rect(), false);
        auto hud = SceneRouter::anchors(*fresh, view);
        bool switched = hud != SceneKind::Unknown && routeFor(hud, task.manual) != s.route;
        auto phase = task.manual ? UiPhase::manualRequest : UiPhase::autoRequest;
        bool stale = snapshot.stale(*fresh, hash, phase, battle);
        interrupted = s.discontinuity(*fresh, hash, switched, phase, &snapshot);
        if(!interrupted && s.route==ScanRoute::Full && s.showingUi){
            if(&snapshot!=&s.ui){
                s.ui.stale(*fresh,hash,UiPhase::displayed);
                if(s.ui.newModal(*fresh) || s.ui.replaced){interrupted=true;return false;}
            }
            retireMenuLabels(*fresh);
        }
        return !interrupted && !stale && !stop();
    }

    void retryUi(bool interrupted) {
        if (stop() || s.flash.paused) return;
        if(!interrupted && s.popupPending()){
            s.popupMiss(Clock::now());
            return;
        }
        if (task.manual && (s.manualStarted || interrupted)) {
            clear(true);
            return;
        }
        if (s.scheduleRefresh(Clock::now(), interrupted, true)) clear();
    }

    std::optional<Frame> storyCurrent(const PendingTitles& source, Blocks& proposed, bool centered) {
        if (stop()) return {};
        auto fresh = Frame::capture(region);
        if (!fresh || flash(*fresh)) return {};
        if (storyMode) {
            auto hud = SceneRouter::anchors(*fresh, view);
            if (modalInterrupted(hud) || storyLayoutChanged(*fresh) || !storyAllowed(hud)) return {};
            auto stamp=Clock::now();
            if(retireHeading(*fresh,stamp))publishStory(*fresh,s.display.layer);
            if(s.display.validatePendingTitle(source,*fresh,proposed,stamp)){
                engine.clearTitle();
                if(proposed.empty())return {};
            }
            auto live = storyLayout(cfgNow,*fresh,view);
            auto sig = storyHashes(*fresh, view, live);
            if (fresh->speechPanel(view) != panel || different(s.story, sig, true, centered)) {
                auto mode=centered ? NarrationScan::Confirmed : NarrationScan::Skip;
                auto verified=recognize(*fresh,live,false,mode);
                if (StoryDisplay::identity(*verified) != StoryDisplay::identity(proposed)) return {};
                s.acceptVerified(sig,mode);
            }
        }
        if(stop())return {};
        return std::move(*fresh);
    }

    bool publishVerified(const PendingTitles& titles,Blocks& rows,bool centered){
        auto live=storyCurrent(titles,rows,centered);
        if(!live || !publishStory(*live,rows)){
            s.initialized=false;
            return false;
        }
        s.display.commit(StoryDisplay::identity(rows),Clock::now());
        s.display.setLayer(rows,layout.subtitles,cinema);
        s.display.rememberInk(*live,view);
        return true;
    }

    std::shared_ptr<const Frame> render(const Frame& frame, const Blocks& boxes, RefreshLayer* cached = nullptr) {
        if (cached) {
            require(drawCached(*cached, frame, boxes, layout, view), "일부 글자를 표시할 공간이 부족합니다");
            return cached->composite;
        }
        auto layer=std::make_shared<Frame>(frame.w,frame.h);
        require(draw(*layer, frame, boxes, layout, view), "일부 글자를 표시할 공간이 부족합니다");
        return layer;
    }

    void processStory(const Frame& frame) {
        if (auto pass=s.storyPass(frame,view,layout,cinema,now)) {
            auto found = recognize(frame, layout, false,*pass);
            if (stop()) return;
            bool centered=std::ranges::any_of(*found,[&](const Block& b){
                return b.kind==1 && b.narration;
            });
            bool unmarked=!centered && !cinema && !layout.subtitles && !frame.hasAdvanceDiamond(view,cinema);
            if (s.holdIncomplete(*found,unmarked,now) || !s.acceptStoryRead(*found,centered,*pass,now)) return;
            auto next = StoryDisplay::identity(*found);
            auto action = s.display.inspect(next);
            if (action == StoryDisplay::Action::keep && !next.empty() && cfgNow.story && s.display.moved(*found)) {
                for (size_t i = 0; i < found->size(); ++i) (*found)[i].ko = s.display.layer.at(i).ko;
                publishVerified(snapshotTitles(frame,*found),*found,centered);
                return;
            }
            if (action == StoryDisplay::Action::clear) {
                engine.clearTitle();
                publishStory(frame, {});
                s.display.commit({}, Clock::now());
            } else if (action == StoryDisplay::Action::replace) {

                s.automatic.pending = false;
                if (!cfgNow.story) {
                    if (s.showingUi) clear();
                    s.display.commit(std::move(next), now);
                    return;
                }
                // Even the first cancellation poll may recapture into frame.dib.
                auto titles=snapshotTitles(frame,*found);
                History proposed = history;
                PendingWrites staged;
                auto lastSceneCheck = now;
                bool layoutChanged = false;
                auto cancelled = [&] {
                    if (stop() || layoutChanged || s.flash.paused || s.route != ScanRoute::Dialogue) return true;
                    if (ms(lastSceneCheck) >= pollMs()) {
                        auto fresh = Frame::capture(region);
                        lastSceneCheck = Clock::now();
                        if (fresh && (flash(*fresh) || modalInterrupted(SceneRouter::anchors(*fresh, view)))) return true;
                        if (fresh) {
                            layoutChanged = storyLayoutChanged(*fresh) || retireLine(*fresh, lastSceneCheck);
                            if(!layoutChanged && retireHeading(*fresh,lastSceneCheck))publishStory(*fresh,s.display.layer);
                        }
                    }
                    return layoutChanged;
                };
                auto result = translate(*found, server, cache, proposed, cfgNow.turns, cancelled, &staged);
                if (stop() || layoutChanged || !s.acceptStory(result)) return;
                if(!publishVerified(titles,*found,centered) || stop())return;
                // Only a rendered, generation-accepted layer can populate the
                // cache. A title may have expired while its body was in flight.
                for(const auto& [key,value]:staged){
                    if(key.starts_with(L"ui|") && std::ranges::none_of(*found,[&](const Block& b){
                        return b.kind!=1 && std::wstring_view(key).substr(3)==b.ja;
                    }))continue;
                    cache.set(key,value);
                }
                app.speed = int(server.speed.load());
                history = std::move(proposed);
                return;
            }
        }
    }

    using Trigger=ScanState::ManualTrigger;
    Trigger beginUiScan(const Frame& frame) {
        if(storyMode)return Trigger::None;
        if(task.manual)return s.beginManual(now);
        if(s.manualStarted || !autoUi || task.skipUi || !s.uiDue(now) || !s.canScanUi(frame,view,now))
            return Trigger::None;
        return s.popupPending()?Trigger::Popup:Trigger::Ordinary;
    }

    void processUi(const Frame& frame) {
        // Select once, before OCR can cross another request's deadline.
        const auto trigger=beginUiScan(frame);
        if(trigger==Trigger::None)return;
        if(trigger==Trigger::Popup || !s.popupPending())s.automatic.pending=false;
        s.automatic.lastStarted = now;
        if (skills) s.skills.started(now);
        auto found = recognize(frame, layout, true);
        if (stop()) return;
        if(s.deferPopup(*found,Clock::now(),trigger,&frame))return;
        if(s.rejectMixedMenu(*found,view,now)){
            clear();
            return;
        }
        if (skills && !found->empty()) {
            if (s.showingUi && s.skills.retryMissingTitle(*found,view)){
                s.automatic.changed(now);
                return;
            }
            s.skills.restore(*found, view, now);
        }
        if (!task.manual && s.clearAfterScan(found->empty(), now)) clear();
        if (found->empty()) {
            if (task.manual) {
                app.warn(L"인식된 일본어가 없습니다.");
                clear(true);
            }
            return;
        }
        UiAttempt scan;
        scan.candidate.begin(frame, screen, *found,&s.ui);
        // Native OCR may span several typewriter ticks. Recheck the source
        // before making a request or reading any partial cache entry.
        bool interrupted = false;
        auto current = [&] { return uiCurrent(scan.current(s), interrupted); };
        if (!current()) return retryUi(interrupted);
        bool stale = false;
        auto lastCheck = Clock::now();
        auto cancelled = [&] {
            if (stop() || stale) return true;
            if (ms(lastCheck) >= pollMs()) {
                stale = !current();
                lastCheck = Clock::now();
            }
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
                if (!app.publish({seen, region, std::move(layer), false, true}))return;
                if (stagedCache.valid) refreshLayer = std::move(stagedCache);
                else refreshLayer.clear();
                scan.commit(s,task.manual);
                if(s.route==ScanRoute::Full)s.ui.published(*found);
                if (skills) s.skills.remember(readyBoxes, view);
            },
            cfgNow.serverSlots, s.showingUi);
        if (stop() || s.flash.paused) return;
        if (stale) return retryUi(interrupted);
        if (!scan.finish(s, *found, Clock::now()) && !s.holdingMenu) clear(task.manual);
        if (!result) app.warn(result.error().message);
        app.speed = int(server.speed.load());
    }

    void tick(Clock::time_point deadline) {
        region = task.target.client;
        view = viewport(region.w, region.h);
        auto grab = Frame::capture(region);
        if (!grab) throw std::runtime_error(utf(grab.error().message));
        now = Clock::now();
        if (!classifyFrame(*grab)) return;
        if (storyMode)
            processStory(*grab);
        else
            processUi(*grab);
        if(!stop() && cfgNow.bgRefresh>0){
            if(auto layer=s.refreshFrame(refreshLayer,*grab,storyMode,now,deadline))
                app.publish({seen,region,std::move(layer),false,s.showingUi});
        }
    }

    void runLoop() {
        while (!app.closing) {
            if (app.clearRequested.exchange(false)) {
                auto cleared = attempt([&] { cache.clear(); });
                app.warn(cleared ? L"번역 캐시를 비웠습니다." : cleared.error().message);
                history.clear();
                resetScan();
                app.publish({seen, {}, {}, task.manual});
            }
            if (auto saved = attempt([&] { cache.flush(); }); !saved) app.warn(saved.error().message);
            app.count = cache.size();
            if (seen != app.generation) {
                router.reset();
                std::lock_guard guard(app.lock);
                if (app.state.target.window != task.target.window) history.clear();
                resetScan(app.state.target.window == task.target.window);
                seen = app.generation;
                task = app.state;
            }

            serviceServer();
            if (!prepareOcr()) continue;
            auto nextPoll=captureDeadline(Clock::now(),task.active?pollMs():500);
            if (task.active && Clock::now() >= s.retry && !stop()) {
                auto run = attempt([&] { tick(nextPoll); });
                if (!run && !stop()) {
                    if (engine.retryAt() != Clock::time_point{}) {
                        // Retry the same mode without dismissing a manual request or
                        // clearing an already displayed layer on a single bad frame.
                        s.retry = engine.retryAt();
                        s.manualStarted = false;
                        if (task.manual || !s.display.inStory()) s.automatic.changed(Clock::now());
                        if (!task.manual) s.dirtyStory(Clock::now());
                        app.warn(L"OCR 프레임 재시도 중…", seen);
                    } else {
                        app.warn(run.error().message, seen);
                        if (s.display.inStory())
                            s.initialized = false;
                        else {
                            app.publish({seen, {}, {}, task.manual});
                            resetScan();
                        }
                        s.retry = Clock::now() + 1500ms;
                    }
                }
            }
            std::unique_lock guard(app.lock);
            // A deadline crossed during frame analysis needs a fresh capture
            // immediately. Never count processing time as another observation.
            if (task.active && storyMode && now >= s.retry)
                nextPoll = std::min(nextPoll, s.nextStoryWake(now, layout));
            app.wake.wait_until(guard, nextPoll, [&] { return stop(); });
        }
        server.shutdown();
        cache.flush(true);
    }
};

void AppController::loop(Config initial, bool probe) {
    Worker worker(*this, initial, probe);
    worker.runLoop();
}
}
