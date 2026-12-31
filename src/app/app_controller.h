#pragma once
#include "config.h"
#include "presentation.h"
namespace md { class Ocr; }
namespace md {
constexpr UINT ready=WM_APP+2;
struct Target{
    HWND window{};Rect client{};UINT dpi{};
    bool operator==(const Target&)const=default;
};
Result<Target> discover(const Config&,HWND);
struct State{
    Config config;
    Target target;
    bool active=false,manual=false,skipUi=false;
    Clock::time_point prepareAfter{};
    unsigned translationGeneration=1;
};
struct Reply{
    unsigned id{};
    Rect rect{};
    std::shared_ptr<const OwnedFrame> layer;
    bool dismiss=false,ui=false;
    Damage damage{};
};
// Enqueue/inspect/finish under AppController::lock. Cancellation callbacks
// only read busy(), including when already holding that lock.
class ServerIntent {
public:
    enum class Action { idle,start,stop };
    bool busy()const{return action!=Action::idle;}
    void queue(Action next,unsigned id){generation=id;action=next;}
    Action forSnapshot(unsigned id)const{return generation<=id?action.load():Action::idle;}
    void finish(unsigned id){if(generation<=id)action=Action::idle;}
private:
    unsigned generation{};
    std::atomic<Action> action=Action::idle;
};
enum class ManagedIssue { none,unknown,unmatched,stopFailed };
class AppController{
    friend struct WorkerTestAccess;
    struct ScanServices;
    struct StoryPipeline;
    struct UiPipeline;
    struct BattlePipeline;
    struct Worker;
    HWND receiver{};
    std::mutex lock;
    std::condition_variable wake;
    State state;
    std::optional<Reply> reply;
    Str message,activeBackend,activeModel,activeTier,activeStatus;
    bool currentOcr()const{
        return activeBackend==state.config.ocrBackend && activeModel==state.config.ocrModel;
    }
    unsigned noteGeneration=0;
    std::atomic_bool closing=false,clearRequested=false;
    using Intent=ServerIntent::Action;
    ServerIntent pending;
    bool idleProbe=false,acceptingClears=false,activated=true;
    std::jthread thread;
    enum class Startup { pending,ready,failed };
    std::atomic<Startup> startup=Startup::pending;
    void loop(Config,bool,bool verifyOcr);
    void warn(Str,unsigned id=0);
    void reportOcr(Ocr&,unsigned);
    void retireManagedJobLocked();
    void setSpeed(unsigned translationGeneration,int tokensPerSecond);
    bool publish(Reply);
    // Serialize the final acceptance with update(), clearCache() and shutdown().
    // Callers must finish all capture, rendering and publication before entering.
    template<class Commit> bool commitIfCurrent(unsigned expected,Commit commit){
        std::lock_guard guard(lock);
        if(generation!=expected || closing || clearRequested || pending.busy())return false;
        commit();
        return true;
    }
public:
    Config cfg;
    std::atomic_uint generation=1;
    std::atomic_bool online=false;
    std::atomic<std::optional<SetupBackend>> activeServer{std::nullopt};
    std::atomic<ManagedIssue> managedIssue=ManagedIssue::none;
    bool hasManagedJob()const{return activeServer.load() || managedIssue!=ManagedIssue::none;}
    std::atomic_size_t count=0;
    std::atomic_int speed=0;
    ~AppController();
    void startThread(HWND,bool,bool restoreManaged=false,bool verifyOcr=false);
    bool starting()const{return startup==Startup::pending;}
    void waitForStartup();
    void activate();
    void update(Target,bool active,bool manual,bool skipUi=false);
    void toggleServer();
    bool busy()const{return pending.busy();}
    void shutdown();
    void clearCache();
    std::optional<Reply> take(Str&,Str& tier,Str& status);
};
}
