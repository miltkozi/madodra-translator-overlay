#include "translation.h"

namespace md {
static constexpr std::wstring_view allowedEndpoint=L"http://127.0.0.1:18082";
static INTERNET_PORT portOf(const Str& endpoint){
    require(endpoint==allowedEndpoint,"Only http://127.0.0.1:18082 is allowed");
    return 18082;
}
void validateEndpoint(const Str& s){(void)portOf(s);}
bool managedEndpoint(const Config& cfg){
    return cfg.host==allowedEndpoint && cfg.managedPort==portOf(cfg.host);
}
Str serverArguments(const Config& cfg){
    require(managedEndpoint(cfg),"External endpoint is connect-only");
    return L"--port "+std::to_wstring(cfg.managedPort)+L" --slots "+std::to_wstring(cfg.serverSlots)+
           L" --max-ctx "+std::to_wstring(cfg.serverCtx);
}
JsonObject payload(const Str& text,const History& history,bool ui){
    JsonArray messages;
    auto add=[&](auto role,const Str& content){
        JsonObject m;put(m,L"role",role);put(m,L"content",content);messages.Append(m);
    };
    if(!ui)for(auto& [src,dst]:history){add(L"user",src);add(L"assistant",dst);}
    add(L"user",text);
    JsonObject body;put(body,L"model",L"plamo-3-translate");body.SetNamedValue(L"messages",messages);
    num(body,L"temperature",0);flag(body,L"cache_prompt",true);flag(body,L"stream",false);
    if(ui)num(body,L"max_tokens",double(std::clamp<size_t>(text.size()*3+12,24,256)));
    JsonArray stops;
    for(auto token:{L"<|plamo:tag|>",L"<|plamo:bos|>"})stops.Append(JsonValue::CreateStringValue(token));
    body.SetNamedValue(L"stop",stops);return body;
}
Server::Server(const Str& endpoint):host(endpoint){
    auto port=portOf(host);
    session=WinHttpOpen(L"MadodraOverlay/1.0",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC);
    require(session!=nullptr,"WinHTTP failed");
    connection=WinHttpConnect(session,L"127.0.0.1",port,0);
    if(!connection){WinHttpCloseHandle(session);throw std::runtime_error("WinHTTP connect failed");}
}
Server::~Server(){
    WinHttpCloseHandle(connection);WinHttpCloseHandle(session);
}

bool Server::healthy(Cancel stop){
    try{request(L"/health",{},std::move(stop));return true;}catch(...){return false;}
}
bool Server::ownsJob()const{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    return job && QueryInformationJobObject(job.get(),JobObjectBasicAccountingInformation,&info,sizeof(info),nullptr) && info.ActiveProcesses;
}
void Server::launch(const Config& cfg,Cancel stop){
    require(managedEndpoint(cfg) && host==cfg.host,"외부 주소는 연결만 가능합니다");
    if(ownsJob() || healthy(stop) || stop())return;
    job.close();
    auto script=runtime/L"plamo3-madoka.cmd";
    require(fs::exists(script),"plamo3-madoka.cmd not found");
    winrt::handle group(CreateJobObjectW(nullptr,nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    winrt::check_bool(SetInformationJobObject(group.get(),JobObjectExtendedLimitInformation,&limits,sizeof(limits)));
    wchar_t sys[MAX_PATH]{};GetSystemDirectoryW(sys,MAX_PATH);
    auto exe=Path(sys)/L"cmd.exe";
    Str line=L"cmd.exe /d /s /c \"\""+script.wstring()+L"\" "+serverArguments(cfg)+L"\"";
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    winrt::check_bool(CreateProcessW(exe.c_str(),line.data(),nullptr,nullptr,FALSE,CREATE_SUSPENDED|CREATE_NO_WINDOW,
        nullptr,root.c_str(),&si,&pi));
    winrt::handle child(pi.hProcess),thread(pi.hThread);
    if(!AssignProcessToJobObject(group.get(),child.get())){
        TerminateProcess(child.get(),1);throw std::runtime_error("Cannot own server job");
    }
    require(ResumeThread(thread.get())!=DWORD(-1),"Server start failed");
    job=std::move(group);
}

Str Server::translate(const Str& ja,const History& h,Cancel cancel,bool ui){
    auto reply=request(L"/v1/chat/completions",utf(payload(ja,h,ui).Stringify()),cancel);
    auto json=JsonObject::Parse(wide(reply));
    if(json.HasKey(L"timings"))speed=json.GetNamedObject(L"timings").GetNamedNumber(L"predicted_per_second",0);
    return parseResponse(json);
}
}
