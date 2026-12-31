#include "worker.h"

namespace md {
bool adoptVerifiedStory(Blocks& proposed,Blocks&& verified){
    if(StoryDisplay::identity(verified)!=StoryDisplay::identity(proposed))return false;
    for(size_t i=0;i<verified.size();++i)verified[i].ko=std::move(proposed[i].ko);
    proposed=std::move(verified);
    return true;
}

void commitStoryWrites(Cache& cache,const PendingWrites& staged,const Blocks& visible,const TranslationKeys& keys){
    // Validation may retire a title or outlive the managed process. Keep the
    // batch namespace fixed and commit only rows belonging to this batch.
    for(const auto& [key,value]:staged){
        if(key.starts_with(keys.ui)){
            auto source=std::wstring_view(key).substr(keys.ui.size());
            if(std::ranges::none_of(visible,[&](const Block& b){return b.kind!=BlockKind::Dialogue && source==b.ja;}))continue;
        }else if(!key.starts_with(keys.story))continue;
        cache.set(key,value);
    }
}

bool AppController::ScanServices::commitStory(const PendingWrites& staged,const Blocks& rows,
                                        const TranslationKeys& keys,History&& proposed){
    return app.commitIfCurrent(seen,[&]{
        commitStoryWrites(cache,staged,rows,keys);
        history=std::move(proposed);
    });
}

bool AppController::StoryPipeline::retireHeading(const Frame& frame, Clock::time_point time) {
    if (!scan.s.dialogue.display.retireTitle(frame,time)) return false;
    scan.engine.clearTitle();
    return true;
}

void AppController::StoryPipeline::refreshPaused(const Frame& frame,Clock::time_point time,bool entered){
    // Suppress OCR throughout a transition, but keep visible keyboard
    // prompts translated until the source strip itself disappears.
    bool changed=scan.s.dialogue.refreshGuides(frame,scan.frameContext.view,scan.cfgNow.story && !scan.task.manual && !frame.film(scan.frameContext.view),scan.cache,time,scan.server.cacheKeys());
    if (entered || changed) {
        if (scan.s.dialogue.guides.empty()) scan.clear(scan.task.manual);
        else publishStory(frame,{});
    }
}

void AppController::StoryPipeline::observeFrame(const Frame& frame,bool switched){
    bool updateGuides=scan.s.dialogue.refreshGuides(frame,scan.frameContext.view,scan.cfgNow.story,scan.cache,scan.frameContext.now,scan.server.cacheKeys());
    bool retired = retireLine(frame, scan.frameContext.now);
    if (!retired && (retireHeading(frame,scan.frameContext.now) || updateGuides)) publishStory(frame, scan.s.dialogue.display.layer);
    const auto observation=scan.s.dialogue.observeFrame(frame,scan.frameContext.view,scan.frameContext.layout,scan.frameContext.now,!scan.s.initialized || switched || retired,
                                                   scan.s.dialogue.emptyLower(),scan.router.provisional(),scan.s.routing.subtitleBar);
    if(observation.emptyBar && !retired)publishStory(frame,{});
}

bool AppController::StoryPipeline::modalInterrupted(SceneKind hud) {
    return scan.s.dismissForModal(hud, Clock::now(), [&] {
        scan.router.reset();
        scan.clear();
    });
}

bool AppController::StoryPipeline::storyLayoutChanged(const Frame& fresh) {
    if (!scan.cfgNow.cinematic && !scan.frameContext.layout.subtitles && !fresh.movie(scan.frameContext.view)) return false;
    bool film = storyLayout(scan.cfgNow,fresh,scan.frameContext.view).subtitles, letterbox = scan.cfgNow.cinematic && fresh.cinema(scan.frameContext.view);
    if (film == scan.frameContext.layout.subtitles && (film || letterbox == scan.frameContext.cinema)) return false;
    auto time = Clock::now();
    if (scan.s.dialogue.expireStoryLayout(film, letterbox, time)) scan.clear();
    scan.s.dialogue.dirtyStory(time);
    return true;
}

bool AppController::StoryPipeline::publishStory(const Frame& frame, const Blocks& text) {
    Blocks combined = text;
    combined.append_range(scan.s.dialogue.guides);
    if (combined.empty()) { scan.clear(); return false; }
    RefreshLayer stagedCache;
    auto layer = scan.render(frame, combined, scan.cfgNow.bgRefresh > 0 ? &stagedCache : nullptr);
    if(scan.stop() || !scan.publishLayer(std::move(layer),stagedCache,false))return false;
    if (stagedCache.ready()) scan.refreshLayer = std::move(stagedCache);
    else scan.refreshLayer.clear();
    scan.s.clearUi();
    return true;
}

bool AppController::StoryPipeline::retireLine(const Frame& frame, Clock::time_point time) {
    if (!scan.s.dialogue.retireLine(frame,time)) return false;
    if (scan.s.dialogue.display.layer.empty()) scan.engine.clearTitle();
    publishStory(frame, scan.s.dialogue.display.layer);
    return true;
}

std::optional<BorrowedFrame> AppController::StoryPipeline::storyCurrent(const PendingTitles& source, Blocks& proposed, bool centered) {
    if (scan.stop()) return {};
    auto fresh = scan.analysis.capture(scan.region);
    if (!fresh || scan.flash(*fresh)) return {};
    if (scan.isStoryMode()) {
        auto hud = SceneRouter::anchors(*fresh, scan.frameContext.view);
        if (modalInterrupted(hud) || storyLayoutChanged(*fresh) || !storyAllowed(hud)) return {};
        auto stamp=Clock::now();
        if(retireHeading(*fresh,stamp))publishStory(*fresh,scan.s.dialogue.display.layer);
        if(scan.s.dialogue.display.validatePendingTitle(source,*fresh,proposed,stamp)){
            scan.engine.clearTitle();
            if(proposed.empty())return {};
        }
        auto live = storyLayout(scan.cfgNow,*fresh,scan.frameContext.view);
        auto sig = storyHashes(*fresh, scan.frameContext.view, live);
        if (fresh->speechPanel(scan.frameContext.view) != scan.frameContext.panel || different(scan.s.dialogue.signature(), sig, true, centered)) {
            auto mode=centered ? NarrationScan::Confirmed : NarrationScan::Skip;
            auto verified=scan.recognize(*fresh,live,false,mode);
            if(!adoptVerifiedStory(proposed,std::move(*verified)))return {};
            scan.s.dialogue.acceptVerified(sig,mode);
        }
    }
    if(scan.stop())return {};
    return std::move(*fresh);
}

bool AppController::StoryPipeline::publishVerified(const PendingTitles& titles,Blocks& rows,bool centered){
    auto live=storyCurrent(titles,rows,centered);
    if(!live || !publishStory(*live,rows)){
        scan.s.initialized=false;
        return false;
    }
    scan.s.dialogue.display.publish(rows,scan.frameContext.layout.subtitles,scan.frameContext.cinema,Clock::now());
    scan.s.dialogue.display.rememberInk(*live,scan.frameContext.view);
    return true;
}

void AppController::StoryPipeline::process(const Frame& frame) {
    if (auto pass=scan.s.dialogue.storyPass(frame,scan.frameContext.view,scan.frameContext.layout,scan.frameContext.cinema,scan.frameContext.now)) {
        auto found = scan.recognize(frame, scan.frameContext.layout, false,*pass);
        if (scan.stop()) return;
        bool centered=StoryDisplay::isCentered(*found);
        if(!scan.s.dialogue.confirmRead(*found,centered,*pass,frame,scan.frameContext.view,scan.frameContext.layout,scan.frameContext.cinema,scan.frameContext.now))return;
        auto next = StoryDisplay::identity(*found);
        auto action = scan.s.dialogue.display.inspect(next);
        if (action == StoryDisplay::Action::keep && !next.empty() && scan.cfgNow.story && scan.s.dialogue.display.moved(*found)) {
            for (size_t i = 0; i < found->size(); ++i) (*found)[i].ko = scan.s.dialogue.display.layer.at(i).ko;
            publishVerified(snapshotTitles(frame,*found),*found,centered);
            return;
        }
        if (action == StoryDisplay::Action::clear) {
            scan.engine.clearTitle();
            publishStory(frame, {});
            scan.s.dialogue.display.commit({}, Clock::now());
        } else if (action == StoryDisplay::Action::replace) {

            scan.s.scheduler.automatic.cancel();
            if (!scan.cfgNow.story) {
                if (scan.s.anchors.showingUi) scan.clear();
                scan.s.dialogue.display.commit(std::move(next), scan.frameContext.now);
                return;
            }
            // Even the first coordinator observation may recapture into the borrowed DIB.
            auto titles=snapshotTitles(frame,*found);
            History proposed = scan.history;
            PendingWrites staged;
            auto lastSceneCheck = scan.frameContext.now;
            bool layoutChanged = false;
            auto stopped=[&]{return scan.stop() || layoutChanged || scan.s.flash.paused || scan.s.route!=ScanRoute::Dialogue;};
            auto observe=[&]{
                if (ms(lastSceneCheck) >= scan.pollMs()) {
                    auto fresh = scan.analysis.capture(scan.region);
                    lastSceneCheck = Clock::now();
                    if (fresh && (scan.flash(*fresh) || modalInterrupted(SceneRouter::anchors(*fresh, scan.frameContext.view)))) return;
                    if (fresh) {
                        layoutChanged = storyLayoutChanged(*fresh) || retireLine(*fresh, lastSceneCheck);
                        if(!layoutChanged && retireHeading(*fresh,lastSceneCheck))publishStory(*fresh,scan.s.dialogue.display.layer);
                        if(!layoutChanged)scan.refreshVisible(&*fresh,lastSceneCheck);
                    }
                }else scan.refreshVisible(nullptr,Clock::now());
            };
            const auto keys=scan.server.cacheKeys();
            bool translated=false;
            auto result = translate(*found, scan.server, scan.cache, proposed, scan.cfgNow.turns, stopped, &staged,
                                    {&scan.translations,observe},scan.cfgNow.serverSlots,&translated);
            if(result && translated && scan.cfgNow.provider==TranslateProvider::RemotePlamo)++scan.remoteSuccess;
            if(stopped())return;
            if(!result){
                auto failure=scan.server.failure();
                if(failure.blocked(Clock::now())){
                    if(!failure.waitingForInput() && !failure.suspended())
                        scan.s.dialogue.retryTranslation(centered,Clock::now());
                    return;
                }
            }
            if (scan.stop() || layoutChanged || !scan.s.acceptStory(result)) return;
            if(!publishVerified(titles,*found,centered) || !scan.commitStory(staged,*found,keys,std::move(proposed)))return;
            scan.app.setSpeed(scan.translationGeneration,scan.server.speed.load());
            return;
        }
    }
}
}
