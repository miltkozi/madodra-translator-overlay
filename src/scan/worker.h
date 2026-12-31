#pragma once
#include "ocr_cancel.h"
#include "translation.h"
#include "app_controller.h"
#include "frame_observations.h"
#include "scan_state.h"
#include "refresh_layer.h"
#include "battle_hud.h"

namespace md {
bool adoptVerifiedStory(Blocks& proposed,Blocks&& verified);
void commitStoryWrites(Cache&,const PendingWrites&,const Blocks&,const TranslationKeys&);

struct LocalStartup {
    enum class Phase { idle,preflight,starting,stopping };
    enum class Step { launch,retry,failed,finish };
    Phase phase=Phase::idle;
    Clock::time_point deadline=Clock::time_point::max();
    bool active()const{return phase!=Phase::idle;}
    void launched(Clock::time_point time){phase=Phase::starting;deadline=time+60s;}
    Step result(bool healthy,bool owned,Clock::time_point time)const{
        if(phase==Phase::stopping)return owned?Step::retry:Step::finish;
        if(phase==Phase::preflight && !healthy)return Step::launch;
        if(phase==Phase::starting){
            if(!owned || time>=deadline)return Step::failed;
            if(!healthy)return Step::retry;
        }
        return Step::finish;
    }
};
// Each capture invalidates the preceding DIB. Finish rendering before the
// publication check captures again, even for a fully cached translation.
template<class Current,class Render>
bool renderValidatedUi(Current current,Render render){
    auto live=current();
    if(!live)return false;
    render(*live);
    return current().has_value();
}

struct DesktopBattleHud : BattleHud {
    std::optional<Str> beginBatch(Server&,Clock::time_point)const;
};

// Only the worker thread owns these resources. Its lifetime is nested in
// the COM apartment, and all UI messages carry the current generation.
struct AppController::ScanServices {
    AppController& app;
    Server server;
    TranslationExecutor translations;
    unsigned translationGeneration=1;
    // A successful real request supersedes an earlier background health poll.
    std::atomic_uint remoteSuccess=0;
    Str translateLabel(const Str& text,const Cancel& cancel,const Str& batch){
        auto result=server.translate(text,{},cancel,true,batch);
        if(cfgNow.provider==TranslateProvider::RemotePlamo)++remoteSuccess;
        return result;
    }
    Cache cache;
    Ocr engine;
    History history;
    SceneRouter router;
    FrameAnalysis analysis;
    unsigned seen = 0;
    State task;
    Config& cfgNow = task.config;
    ScanState s;
    DesktopBattleHud combat;
    bool commitBattle(BattleHud::Plate&,const Block&,const PendingWrites&,const std::function<bool()>& validate);
    bool commitUi(const PendingWrites&,const std::function<bool()>& validate);
    bool commitStory(const PendingWrites&,const Blocks&,const TranslationKeys&,History&&);
    Rect region{};
    // Analysis facts only. A subsequent capture can reuse the DIB.
    struct FrameContext {
        Clock::time_point now{};
        Rect view{},panel{};
        Config layout;
        bool cinema=false;
        Frame::Hash screen{};
    } frameContext;
    bool isSkills()const{return s.route==ScanRoute::Skills;}
    bool isBattle()const{return isSkills() || s.route==ScanRoute::Commands;}
    bool isAutoUi()const{return cfgNow.autoUi && !task.manual;}
    Clock::time_point retryLabelsAt=Clock::time_point::max();
    void pollLabelRetry(Clock::time_point now){
        if(now<retryLabelsAt)return;
        retryLabelsAt=Clock::time_point::max();
        if(isAutoUi() && !task.skipUi && !isStoryMode())s.scheduler.automatic.request(now,true);
    }
    bool failedAutoUi=false;
    void onlineAgain(){
        if(std::exchange(failedAutoUi,false) && isAutoUi() && !task.skipUi && !isStoryMode() &&
           !s.scheduler.manualStarted())s.scheduler.automatic.request(Clock::now(),true);
    }
    bool isStoryMode()const{return s.route==ScanRoute::Dialogue && (cfgNow.story || isAutoUi());}
    RefreshLayer refreshLayer;
    uint64_t revision=0;
    bool publishLayer(std::shared_ptr<const OwnedFrame> frame, RefreshLayer& cacheEntry, bool ui){
        // Issue in publication order, including nested retirement during revalidation.
        return app.publish({seen,region,std::move(frame),false,ui,cacheEntry.publication(++revision)});
    }

    ScanServices(AppController& owner, const Config& config, bool probing,bool validating=false)
        : app(owner), server(config),
          cache(root / config.cache, 20000, probing || validating) {
        if (probing) return;
        router.open(root / L"ocr_gpu");
        if(!validating)reportCache();
    }
    void reportCache(){
        if (!cache.writable)
            app.warn(L"캐시를 안전하게 읽지 못했습니다. 이번 실행에서는 디스크에 저장하지 않습니다.");
        else if (cache.recovered)
            app.warn(L"손상된 캐시를 건너뛰고 새 캐시로 시작합니다.");
    }

    bool stop() const { return app.closing || app.generation != seen || app.clearRequested || app.busy(); }

    void resetScan(bool sameWindow=true);
    int pollMs() const;
    void clear(bool dismiss=false);
    std::shared_ptr<const OwnedFrame> render(const Frame&,const Blocks&,RefreshLayer* cached=nullptr,
                                        std::span<const Block> obstacles={});
    bool pauseFrame(bool paused, const Frame& frame);
    bool flash(const Frame& source) { return pauseFrame(transition(source,frameContext.view),source); }
    Result<Blocks> recognize(const Frame& source, const RecognitionConfig& config, bool ui, NarrationScan mode=NarrationScan::Auto);
    void refreshVisible(const Frame* captured,Clock::time_point started,Clock::time_point limit=Clock::time_point::max());
};

// Short-lived views over one scan thread's resources. No pipeline holds
// a DIB across a capture or owns a second copy of route state.
struct AppController::StoryPipeline {
    ScanServices& scan;
    void observeFrame(const Frame&,bool switched);
    bool observePending(const Frame&,Clock::time_point);
    void refreshPaused(const Frame&,Clock::time_point,bool entered);
    void process(const Frame&);
private:
    friend struct WorkerTestAccess;
    bool refreshGuides(const Frame&,Clock::time_point);
    bool refreshStoryLayer(const Frame&,Clock::time_point);
    bool retireHeading(const Frame& frame, Clock::time_point time);
    bool sceneInterrupted(const Frame&,SceneKind);
    bool storyLayoutChanged(const Frame& fresh);
    bool publishStory(const Frame& frame, const Blocks& text);
    bool retireLine(const Frame& frame, Clock::time_point time);
    std::optional<BorrowedFrame> storyCurrent(const PendingTitles& source, Blocks& proposed, bool centered);
    bool publishVerified(const PendingTitles& titles,Blocks& rows,bool centered);
};

struct AppController::UiPipeline {
    ScanServices& scan;
    bool observeFrame(const Frame&,bool switched,bool hadDialogue);
    void process(const Frame&);
private:
    using Trigger=ScanState::ManualTrigger;
    bool retireUiLabels(const Frame& frame);
    std::optional<BorrowedFrame> uiCurrent(UiObserver& observer, bool& interrupted);
    void retryUi(bool interrupted,const ScanTicket&);
    Trigger beginUiScan(const Frame& frame);
};

struct AppController::BattlePipeline {
    ScanServices& scan;
    bool observeFrame(const Frame&);
    void process(const Frame&);
};

// Generation changes, service lifetimes and the capture clock stay here.
struct AppController::Worker : ScanServices {
    bool probe;
    std::function<void(const Config&,Cancel)> launchLocal=[this](const Config& cfg,Cancel stopLaunch){
        server.launchAfterFailedProbe(cfg,std::move(stopLaunch));
    };
    std::function<void()> stopLocal=[this]{server.shutdown();};
    ConnectionProbe connectionProbe;
    LocalStartup local;
    unsigned launchGeneration=0;
    unsigned observedSuccess=0;
    bool remoteOnline=false;
    bool jobUnconfirmed=false;
    Str reportedFailure;
    Clock::time_point nextHealth = Clock::now();
    IdleRelease idle;
    Worker(AppController& owner,const Config& config,bool probing,bool validating=false)
        : ScanServices(owner,config,probing,validating),probe(probing) {}

    void serviceServer();
    bool prepareOcr();
    bool classifyFrame(const Frame& frame);
    void tick(Clock::time_point started,CaptureCadence::Pass);
    void drainClear();
    void finishServices();
    void iteration(CaptureCadence&);
    void runLoop();
};
}
