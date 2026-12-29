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
};
struct Reply{
    unsigned id{};
    Rect rect{};
    std::shared_ptr<const Frame> layer;
    bool dismiss=false,ui=false;
    Damage damage{};
};
class AppController{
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
    enum class Intent{idle,start,stop};
    std::atomic<Intent> pending=Intent::idle;
    std::jthread thread;
    void loop(Config,bool);
    void warn(Str,unsigned id=0);
    void reportOcr(Ocr&,unsigned);
    bool publish(Reply);
public:
    Config cfg;
    std::atomic_uint generation=1;
    std::atomic_bool online=false;
    std::atomic<std::optional<SetupBackend>> activeServer{std::nullopt};
    std::atomic_size_t count=0;
    std::atomic_int speed=0;
    ~AppController();
    void startThread(HWND,bool);
    void update(Target,bool active,bool manual,bool skipUi=false);
    void toggleServer();
    bool busy()const{return pending!=Intent::idle;}
    void shutdown();
    void clearCache();
    std::optional<Reply> take(Str&,Str& tier,Str& status);
};
}
