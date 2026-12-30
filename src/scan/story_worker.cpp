#include "worker.h"

namespace md {
bool AppController::Worker::modalInterrupted(SceneKind hud) {
    return s.dismissForModal(hud, Clock::now(), [&] {
        router.reset();
        clear();
    });
}

bool AppController::Worker::storyLayoutChanged(const Frame& fresh) {
    if (!cfgNow.cinematic && !frameContext.layout.subtitles && !fresh.movie(frameContext.view)) return false;
    bool film = storyLayout(cfgNow,fresh,frameContext.view).subtitles, letterbox = cfgNow.cinematic && fresh.cinema(frameContext.view);
    if (film == frameContext.layout.subtitles && (film || letterbox == frameContext.cinema)) return false;
    auto time = Clock::now();
    if (s.dialogue.expireStoryLayout(film, letterbox, time)) clear();
    s.dialogue.dirtyStory(time);
    return true;
}

bool AppController::Worker::publishStory(const Frame& frame, const Blocks& text) {
    Blocks combined = text;
    combined.append_range(s.dialogue.guides);
    if (combined.empty()) { clear(); return false; }
    RefreshLayer stagedCache;
    auto layer = render(frame, combined, cfgNow.bgRefresh > 0 ? &stagedCache : nullptr);
    if(stop() || !publishLayer(std::move(layer),stagedCache,false))return false;
    if (stagedCache.ready()) refreshLayer = std::move(stagedCache);
    else refreshLayer.clear();
    s.clearUi();
    return true;
}

bool AppController::Worker::retireLine(const Frame& frame, Clock::time_point time) {
    if (!s.dialogue.retireLine(frame,time)) return false;
    if (s.dialogue.display.layer.empty()) engine.clearTitle();
    publishStory(frame, s.dialogue.display.layer);
    return true;
}

std::optional<BorrowedFrame> AppController::Worker::storyCurrent(const PendingTitles& source, Blocks& proposed, bool centered) {
    if (stop()) return {};
    auto fresh = analysis.capture(region);
    if (!fresh || flash(*fresh)) return {};
    if (isStoryMode()) {
        auto hud = SceneRouter::anchors(*fresh, frameContext.view);
        if (modalInterrupted(hud) || storyLayoutChanged(*fresh) || !storyAllowed(hud)) return {};
        auto stamp=Clock::now();
        if(retireHeading(*fresh,stamp))publishStory(*fresh,s.dialogue.display.layer);
        if(s.dialogue.display.validatePendingTitle(source,*fresh,proposed,stamp)){
            engine.clearTitle();
            if(proposed.empty())return {};
        }
        auto live = storyLayout(cfgNow,*fresh,frameContext.view);
        auto sig = storyHashes(*fresh, frameContext.view, live);
        if (fresh->speechPanel(frameContext.view) != frameContext.panel || different(s.dialogue.signature(), sig, true, centered)) {
            auto mode=centered ? NarrationScan::Confirmed : NarrationScan::Skip;
            auto verified=recognize(*fresh,live,false,mode);
            if (StoryDisplay::identity(*verified) != StoryDisplay::identity(proposed)) return {};
            s.dialogue.acceptVerified(sig,mode);
        }
    }
    if(stop())return {};
    return std::move(*fresh);
}

bool AppController::Worker::publishVerified(const PendingTitles& titles,Blocks& rows,bool centered){
    auto live=storyCurrent(titles,rows,centered);
    if(!live || !publishStory(*live,rows)){
        s.initialized=false;
        return false;
    }
    s.dialogue.display.publish(rows,frameContext.layout.subtitles,frameContext.cinema,Clock::now());
    s.dialogue.display.rememberInk(*live,frameContext.view);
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

bool AppController::Worker::commitStory(const PendingWrites& staged,const Blocks& rows,
                                        const TranslationKeys& keys,History&& proposed){
    return app.commitIfCurrent(seen,[&]{
        commitStoryWrites(cache,staged,rows,keys);
        history=std::move(proposed);
    });
}

void AppController::Worker::processStory(const Frame& frame) {
    if (auto pass=s.dialogue.storyPass(frame,frameContext.view,frameContext.layout,frameContext.cinema,frameContext.now)) {
        auto found = recognize(frame, frameContext.layout, false,*pass);
        if (stop()) return;
        bool centered=StoryDisplay::isCentered(*found);
        if(!s.dialogue.confirmRead(*found,centered,*pass,frame,frameContext.view,frameContext.layout,frameContext.cinema,frameContext.now))return;
        auto next = StoryDisplay::identity(*found);
        auto action = s.dialogue.display.inspect(next);
        if (action == StoryDisplay::Action::keep && !next.empty() && cfgNow.story && s.dialogue.display.moved(*found)) {
            for (size_t i = 0; i < found->size(); ++i) (*found)[i].ko = s.dialogue.display.layer.at(i).ko;
            publishVerified(snapshotTitles(frame,*found),*found,centered);
            return;
        }
        if (action == StoryDisplay::Action::clear) {
            engine.clearTitle();
            publishStory(frame, {});
            s.dialogue.display.commit({}, Clock::now());
        } else if (action == StoryDisplay::Action::replace) {

            s.scheduler.automatic.cancel();
            if (!cfgNow.story) {
                if (s.anchors.showingUi) clear();
                s.dialogue.display.commit(std::move(next), frameContext.now);
                return;
            }
            // Even the first coordinator observation may recapture into the borrowed DIB.
            auto titles=snapshotTitles(frame,*found);
            History proposed = history;
            PendingWrites staged;
            auto lastSceneCheck = frameContext.now;
            bool layoutChanged = false;
            auto stopped=[&]{return stop() || layoutChanged || s.flash.paused || s.route!=ScanRoute::Dialogue;};
            auto observe=[&]{
                if (ms(lastSceneCheck) >= pollMs()) {
                    auto fresh = analysis.capture(region);
                    lastSceneCheck = Clock::now();
                    if (fresh && (flash(*fresh) || modalInterrupted(SceneRouter::anchors(*fresh, frameContext.view)))) return;
                    if (fresh) {
                        layoutChanged = storyLayoutChanged(*fresh) || retireLine(*fresh, lastSceneCheck);
                        if(!layoutChanged && retireHeading(*fresh,lastSceneCheck))publishStory(*fresh,s.dialogue.display.layer);
                        if(!layoutChanged)refreshVisible(&*fresh,lastSceneCheck);
                    }
                }else refreshVisible(nullptr,Clock::now());
            };
            const auto keys=server.cacheKeys();
            auto result = translate(*found, server, cache, proposed, cfgNow.turns, stopped, &staged,
                                    {&translations,observe},cfgNow.serverSlots);
            if(stopped())return;
            if(!result){
                auto failure=server.failure();
                if(failure.blocked(Clock::now())){
                    if(!failure.waitingForInput() && !failure.suspended())
                        s.dialogue.retryTranslation(centered,Clock::now());
                    return;
                }
            }
            if (stop() || layoutChanged || !s.acceptStory(result)) return;
            if(!publishVerified(titles,*found,centered) || !commitStory(staged,*found,keys,std::move(proposed)))return;
            app.setSpeed(translationGeneration,server.speed.load());
            return;
        }
    }
}
}
