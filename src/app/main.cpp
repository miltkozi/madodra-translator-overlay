#include "config.h"
#include "cli_tools.h"
#include "core/log.h"
#include <bit>
#include "translation.h"
#include "tray_pill.h"
#include "updater.h"
namespace md {
void output(Str s){
    auto out=GetStdHandle(STD_OUTPUT_HANDLE);
    if(!out || out==INVALID_HANDLE_VALUE){
        AttachConsole(ATTACH_PARENT_PROCESS);
        out=GetStdHandle(STD_OUTPUT_HANDLE);
    }
    DWORD mode{},done{};s+=L"\r\n";
    if(GetConsoleMode(out,&mode))WriteConsoleW(out,s.data(),DWORD(s.size()),&done,nullptr);
    else{auto bytes=utf(s);WriteFile(out,bytes.data(),DWORD(bytes.size()),&done,nullptr);}
}
// Child processes in the self-test use an isolated singleton and hidden desktop.
#ifdef MADODRA_TEST_BUILD
constexpr auto singletonName=L"Local\\MadodraOverlay.Native.Tests";
constexpr bool testBuild=true;
winrt::handle testBeforeCommit(const Path&,HANDLE,bool);
constexpr BeforeCommit beforeCommit=testBeforeCommit;
#else
constexpr auto singletonName=desktopMutex;
constexpr bool testBuild=false;
constexpr BeforeCommit beforeCommit=nullptr;
#endif
static bool acquireDesktop(winrt::handle& singleton,bool postUpdate){
    auto handle=CreateMutexW(nullptr,TRUE,singletonName);
    DWORD status=GetLastError();
    singleton.attach(handle);
    winrt::check_bool(bool(singleton));
    if(status==ERROR_ALREADY_EXISTS){
        if(postUpdate){
            auto wait=WaitForSingleObject(handle,15000);
            require(wait==WAIT_OBJECT_0 || wait==WAIT_ABANDONED,"업데이트가 아직 진행 중입니다.");
            return true;
        }
        auto msg=showSettingsMessage();
        winrt::check_bool(msg!=0);
        // The first launch may still be creating the tray window.
        for(int retry=0;retry<60;++retry){
            if(auto pill=FindWindowW(pillClass,L"Madodra")){
                DWORD pid{};
                if(GetWindowThreadProcessId(pill,&pid) && pid)AllowSetForegroundWindow(pid);
                if(PostMessageW(pill,msg,0,0))return false;
            }
            Sleep(25);
        }
        throw std::runtime_error("기존 설정 창을 열 수 없습니다.");
    }
    return true;
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR cmdLine,int){
    using namespace md;
    useDesktopGlossary();
    if(cmdLine && *cmdLine)SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::handle singleton;
    struct Release {
        winrt::handle& mutex;
        ~Release(){if(mutex)ReleaseMutex(mutex.get());}
    } release{singleton};
    struct Session {
        ~Session(){ diag::info(L"app",L"Shutdown");diag::stop(); }
    } session;
    std::optional<Apartment> apartment;
    const wchar_t* stage=L"startup";
    try{
        apartment.emplace();
        int n=0;auto args=CommandLineToArgvW(GetCommandLineW(),&n);
        winrt::check_pointer(args);
        std::vector<Str> a(args+1,args+n);LocalFree(args);
        wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);
        root=Path(exe).parent_path();
        if(a.size()==2 && a[0]==L"--apply-update")
            return runUpdater(testBuild?nullptr:instance,a[1],Path(exe),singletonName,beforeCommit);
        if(a.size()==1 && a[0]==L"--recover-update"){
            require(root.filename()==L"payload" && root.parent_path().filename()==L"update_staging" &&
                    Path(exe).filename()==L"MadodraOverlay.exe" && fs::canonical(exe)==Path(exe),
                    "업데이트 복구 실행 경로 오류");
            root=root.parent_path().parent_path();
            acquireDesktop(singleton,true);
            stage=L"recovery";
            update::recoverInterrupted(root);
            if constexpr(!testBuild)MessageBoxW(nullptr,L"이전 버전으로 복구했습니다. 앱을 다시 실행하세요.",L"Madodra",MB_OK);
            return 0;
        }
        Str updateToken;
        if(!a.empty() && a[0]==L"--post-update-cleanup"){
            require(a.size()==2 && a[1].size()==32 && a[1].find_first_not_of(L"0123456789abcdef")==Str::npos,
                    "잘못된 업데이트 확인 번호입니다.");
            updateToken=a[1];a.clear();
        }
        // Validate all packaged DLLs before the replacement opens any OCR library.
        if(!updateToken.empty())setup::verifyOcrAssets(root,std::atomic_bool{false});
        Config cfg;
        if(!a.empty() && a[0]==L"--self-test")return cli(a,cfg);
        if(a.size()==1 && a.front()==L"--idle-probe")return desktop(instance,cfg,true);
        std::optional<Str> endpoint;
        std::optional<unsigned> port;
        for(auto i=a.begin();i!=a.end();){
            if(*i!=L"--endpoint" && *i!=L"--port"){++i;continue;}
            require(i+1!=a.end(),"Missing endpoint or port");
            if(*i==L"--endpoint")endpoint=i[1];
            else{
                validateEndpoint(L"http://127.0.0.1:"+i[1]);
                port=std::stoul(i[1]);
            }
            i=a.erase(i,i+2);
        }
        // Only the first desktop launch owns the release logs. CLI tools and
        // the settings activation path must leave the live log files alone.
        if(a.empty()){
            if(!acquireDesktop(singleton,!updateToken.empty()))return 0;
            if(updateToken.empty()){
                stage=L"recovery";
                if(update::beginRecovery(root))return 0;
                stage=L"startup";
            }
            diag::start(root,instance);
            OSVERSIONINFOW version{};
            version.dwOSVersionInfoSize=sizeof(version);
            using Version=LONG(WINAPI*)(OSVERSIONINFOW*);
            if(auto getVersion=std::bit_cast<Version>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion")))
                getVersion(&version);
            diag::info(L"app",L"MadodraOverlay x64 build " __DATE__ " " __TIME__ L" Windows={} monitors={} systemDpi={}",
                       version.dwBuildNumber,GetSystemMetrics(SM_CMONITORS),GetDpiForSystem());
        }
        stage=L"configuration";
        auto loaded=attempt([&]{cfg.load(root/L"config.json");});
        if(!loaded)throw std::runtime_error(utf(loaded.error().message));
        if(!cfg.translationIssue.empty())diag::warn(L"config",L"Translation disabled pending settings repair");
        setConfiguredGlossary(configuredGlossaryPath(root,cfg));
        cfg.savedEndpoint=cfg.host;cfg.savedPort=cfg.managedPort;
        applyLocalOverride(cfg,endpoint,port);
        stage=L"command";
        if(!a.empty())return cli(a,cfg);
        stage=L"desktop";
        return desktop(instance,cfg,testBuild && !updateToken.empty(),updateToken);
    }catch(...){
        diag::exception(L"app",stage);
        auto e=errorText();
        if constexpr(!testBuild)if(std::wstring_view(stage)==L"recovery")
            MessageBoxW(nullptr,(e+L"\n앱을 종료하고 다시 시도하세요. 계속 실패하면 update_backup을 보존한 뒤 이전 배포판을 복원하세요.").c_str(),L"Madodra",MB_ICONERROR);
        OutputDebugStringW(e.c_str());
        if(apartment)try{JsonObject result;put(result,L"error",e);output(Str(result.Stringify()));}catch(...){}
        return 1;
    }
}
