#include "ocr.h"
#include "translation.h"
#include "app_controller.h"
#include "core/log.h"
#include "hud_geometry.h"
namespace md {
Result<Target> discover(const Config& cfg,HWND previous){
    struct Search{
        const Config& cfg;
        HWND found{};
        bool match(HWND w)const{
            if(!IsWindowVisible(w) || IsIconic(w))return false;
            wchar_t title[384]{},type[128]{};
            if(!GetWindowTextW(w,title,384) || !GetClassNameW(w,type,128))return false;
            if(!cfg.windowClass.empty() && cfg.windowClass!=type)return false;
            DWORD cloaked{};
            if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked)return false;
            std::wstring_view patterns(cfg.titles);
            while(!patterns.empty()){
                auto split=patterns.find(L'|');auto s=patterns.substr(0,split);
                if(!s.empty() && FindStringOrdinal(FIND_FROMSTART,title,-1,s.data(),int(s.size()),TRUE)>=0)return true;
                if(split==patterns.npos)break;
                patterns.remove_prefix(split+1);
            }
            return false;
        }
    } search{cfg};
    if(previous && search.match(previous))search.found=previous;
    else EnumWindows([](HWND w,LPARAM lp)->BOOL{
        auto& s=*reinterpret_cast<Search*>(lp);
        if(!s.match(w))return TRUE;
        s.found=w;return FALSE;
    },reinterpret_cast<LPARAM>(&search));
    HWND w=search.found;RECT r{};POINT origin{};
    if(!w || !GetClientRect(w,&r) || !supportedView(r.right,r.bottom) || !ClientToScreen(w,&origin))
        return std::unexpected(Error{L"게임 대기 중"});
    return Target{w,{origin.x,origin.y,r.right,r.bottom},GetDpiForWindow(w)};
}


void AppController::startThread(HWND handle,bool probe,bool restoreManaged,bool verifyOcr){
    closing=false;
    startup=Startup::pending;
    {
        std::lock_guard guard(lock);
        receiver=handle;state.config=cfg;state.translationGeneration=1;idleProbe=probe;
        activated=!verifyOcr;
        acceptingClears=!probe && activated;
        activeServer=std::nullopt;managedIssue=ManagedIssue::none;online=false;
        pending.finish(generation);
        if(!probe && !verifyOcr && (restoreManaged || cfg.autostart) && managedEndpoint(cfg))pending.queue(Intent::start,generation);
    }
    thread=std::jthread([this,initial=cfg,probe,verifyOcr]{
        std::optional<Apartment> apartment;
        try{
            apartment.emplace();
            loop(initial,probe,verifyOcr);
        }catch(...){
            {
                std::lock_guard guard(lock);
                online=false;activeServer=std::nullopt;managedIssue=ManagedIssue::none;speed=0;
                activeBackend.clear();activeModel.clear();activeTier.clear();activeStatus.clear();
                pending.finish(generation);
                acceptingClears=false;
                reply=Reply{generation,{}, {},true};
                startup=Startup::failed;
            }
            startup.notify_all();
            diag::exception(L"app",L"Scan worker");
            warn(L"작업 스레드가 중지되었습니다. 앱을 다시 시작하세요. "+errorText());
        }
    });
}
void AppController::waitForStartup(){
    startup.wait(Startup::pending);
    require(startup==Startup::ready,"작업 스레드를 시작하지 못했습니다.");
}
void AppController::activate(){
    std::lock_guard guard(lock);
    require(startup==Startup::ready && !closing,"작업 스레드 활성화 실패");
    activated=true;
    acceptingClears=!idleProbe;
    wake.notify_all();
}
AppController::~AppController(){shutdown();}
void AppController::shutdown(){
    {std::lock_guard guard(lock);if(closing.exchange(true))return;}
    wake.notify_all();
    if(thread.joinable())thread.join();
}
void AppController::warn(Str s,unsigned id){
    std::lock_guard guard(lock);
    if(id && generation!=id)return;
    message=std::move(s);noteGeneration=id;PostMessageW(receiver,ready,0,0);
}
void AppController::update(Target game,bool active,bool manual,bool skipUi){
    std::lock_guard guard(lock);
    if(active && (!state.active || game.window!=state.target.window))
        diag::info(L"capture",L"Start {}x{} DPI={}",game.client.w,game.client.h,game.dpi);
    auto prepareAfter=!cfg.sameOcr(state.config)?Clock::now()+300ms:state.prepareAfter;
    // Keep the revision even if a provider changes twice between worker
    // snapshots. Focus, target, and next-launch installation edits leave it intact.
    auto translationGeneration=state.translationGeneration;
    if(!cfg.sameTranslation(state.config)){
        // A stop follows the owned process, even across provider changes.
        if(pending.forSnapshot(generation)!=Intent::stop)pending.finish(generation);
        online=false;speed=0;
        if(activeServer.load() && managedIssue==ManagedIssue::none)managedIssue=ManagedIssue::unknown;
        activeServer=std::nullopt;
        ++translationGeneration;
    }
    state={cfg,game,active,manual,skipUi,prepareAfter,translationGeneration};
    ++generation;reply.reset();wake.notify_all();
}
void AppController::setSpeed(unsigned translationGeneration,int tokensPerSecond){
    std::lock_guard guard(lock);
    if(!closing && state.translationGeneration==translationGeneration)speed=tokensPerSecond;
}
void AppController::retireManagedJobLocked(){
    // Only the worker owns launches. A confirmed exit also retires stop
    // requests queued after its snapshot, without consuming a newer start.
    const bool stopping=pending.forSnapshot(generation)==Intent::stop;
    if(!hasManagedJob() && !stopping)return;
    if(stopping)pending.finish(generation);
    activeServer=std::nullopt;
    managedIssue=ManagedIssue::none;
    PostMessageW(receiver,ready,0,0);
}
void AppController::toggleServer(){
    std::lock_guard guard(lock);
    if(!closing && activated && !idleProbe && startup!=Startup::failed && !pending.busy() && (managedEndpoint(state.config) || hasManagedJob())){
        pending.queue(hasManagedJob()?Intent::stop:Intent::start,generation);
        wake.notify_one();
    }
}
void AppController::clearCache(){
    std::lock_guard guard(lock);
    if(closing || !acceptingClears)return;
    clearRequested=true;
    wake.notify_one();
}
bool AppController::publish(Reply r){
    std::lock_guard guard(lock);
    if(generation!=r.id || closing || !PostMessageW(receiver,ready,0,0))return false;
    reply=std::move(r);
    return true;
}
void AppController::reportOcr(Ocr& engine,unsigned id){
    std::lock_guard guard(lock);
    activeBackend=engine.requested;activeModel=engine.requestedModel;activeTier=engine.tier;
    activeStatus=engine.accelerated()?engine.notice:L"Windows OCR (CPU)";
    if(id==generation && currentOcr()){
        message=std::move(engine.notice);noteGeneration=id;
    }
    engine.notice.clear();
    PostMessageW(receiver,ready,0,0);
}
std::optional<Reply> AppController::take(Str& msg,Str& tier,Str& status){
    std::lock_guard guard(lock);
    tier=currentOcr()?activeTier:Str{};
    status=currentOcr()?activeStatus:Str{};
    if(!noteGeneration || noteGeneration==generation)msg.swap(message);
    else message.clear();
    return std::exchange(reply,std::nullopt);
}
}
