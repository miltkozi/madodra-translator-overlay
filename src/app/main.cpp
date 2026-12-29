#include "config.h"
#include "translation.h"
#include "tray_pill.h"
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
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR cmdLine,int){
    using namespace md;
    if(cmdLine && *cmdLine)SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::optional<Apartment> apartment;
    try{
        apartment.emplace();
        int n=0;auto args=CommandLineToArgvW(GetCommandLineW(),&n);
        winrt::check_pointer(args);
        std::vector<Str> a(args+1,args+n);LocalFree(args);
        wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);
        root=Path(exe).parent_path();
        Config cfg;
        if(!a.empty() && a[0]==L"--self-test")return cli(a,cfg);
        if(a.size()==1 && a.front()==L"--idle-probe")return desktop(instance,cfg,true);
        auto loaded=attempt([&]{cfg.load(root/L"config.json");});
        if(!loaded)throw std::runtime_error(utf(loaded.error().message));
        setConfiguredGlossary(configuredGlossaryPath(root,cfg));
        cfg.savedEndpoint=cfg.host;cfg.savedPort=cfg.managedPort;
        bool external=false,portGiven=false;
        for(auto i=a.begin();i!=a.end();){
            if(*i!=L"--endpoint" && *i!=L"--port"){++i;continue;}
            require(i+1!=a.end(),"Missing endpoint or port");
            if(*i==L"--endpoint"){cfg.host=i[1];external=true;}
            else{
                validateEndpoint(L"http://127.0.0.1:"+i[1]);
                cfg.managedPort=std::stoul(i[1]);portGiven=true;
            }
            i=a.erase(i,i+2);
        }
        if(portGiven && !external)cfg.host=L"http://127.0.0.1:"+std::to_wstring(cfg.managedPort);
        validateEndpoint(cfg.host);
        if(!a.empty())return cli(a,cfg);
        winrt::handle singleton(CreateMutexW(nullptr,FALSE,L"Local\\MadodraOverlay.Native"));
        DWORD status=GetLastError();
        winrt::check_bool(bool(singleton));
        if(status==ERROR_ALREADY_EXISTS){
            auto msg=showSettingsMessage();
            winrt::check_bool(msg!=0);
            // The first launch may still be creating the tray window.
            for(int retry=0;retry<60;++retry){
                if(auto pill=FindWindowW(pillClass,L"Madodra")){
                    DWORD pid{};
                    if(GetWindowThreadProcessId(pill,&pid) && pid)AllowSetForegroundWindow(pid);
                    if(PostMessageW(pill,msg,0,0))return 0;
                }
                Sleep(25);
            }
            throw std::runtime_error("기존 설정 창을 열 수 없습니다.");
        }
        return desktop(instance,cfg);
    }catch(...){
        auto e=errorText();
        OutputDebugStringW(e.c_str());
        if(apartment)try{JsonObject result;put(result,L"error",e);output(Str(result.Stringify()));}catch(...){}
        return 1;
    }
}
