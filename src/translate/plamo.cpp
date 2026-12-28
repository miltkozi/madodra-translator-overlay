#include "ui_ocr.h"
namespace md {
static INTERNET_PORT portOf(const Str& endpoint){
    constexpr std::wstring_view prefix=L"http://127.0.0.1:";
    require(endpoint.starts_with(prefix),"Use http://127.0.0.1:<port>");
    auto suffix=endpoint.substr(prefix.size());
    require(suffix.size()<=5 && !suffix.empty() && suffix.find_first_not_of(L"0123456789")==Str::npos,"Invalid port");
    auto n=std::stoi(suffix);
    require(n>=1 && n<=65535 && n!=8080 && n!=8081,"Reserved or invalid port");
    return INTERNET_PORT(n);
}
void validateEndpoint(const Str& s){(void)portOf(s);}
bool managedEndpoint(const Config& cfg){return cfg.managedPort==portOf(cfg.host);}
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

namespace {
// WinHTTP may still own the POST body or read buffer after cancellation.
// The callback releases them only on the final HANDLE_CLOSING notification.
struct HttpState{
    winrt::handle event{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    std::string post;
    std::array<char,8192> buffer{};
    std::atomic<DWORD> stage{},count{};
    static void CALLBACK callback(HINTERNET,DWORD_PTR ctx,DWORD code,void*,DWORD bytes)noexcept{
        auto s=reinterpret_cast<HttpState*>(ctx);
        if(!s)return;
        if(code==WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING){delete s;return;}
        if(code==WINHTTP_CALLBACK_STATUS_HANDLE_CREATED)return;
        s->count=bytes;s->stage=code;SetEvent(s->event.get());
    }
    void wait(DWORD expected,const Cancel& cancelled,Clock::time_point deadline){
        for(;;){
            require(!cancelled(),"Request cancelled");
            require(Clock::now()<deadline,"HTTP request deadline exceeded");
            auto rc=WaitForSingleObject(event.get(),15);
            if(rc==WAIT_TIMEOUT)continue;
            require(rc==WAIT_OBJECT_0 && stage==expected,"서버 응답 없음");return;
        }
    }
};
struct ActiveRequest{
    std::atomic<HINTERNET> value;
    void close(){if(auto r=value.exchange(nullptr))WinHttpCloseHandle(r);}
    ~ActiveRequest(){close();}
};
}
std::string Server::request(const wchar_t* route,std::string_view body,Cancel stop){
    auto deadline=Clock::now()+(body.empty()?2s:12s);
    require(!stop(),"Request cancelled");
    auto r=WinHttpOpenRequest(connection,body.empty()?L"GET":L"POST",route,nullptr,nullptr,nullptr,0);
    require(r!=nullptr,"HTTP request failed");
    ActiveRequest owner{r};
    auto pending=std::make_unique<HttpState>();
    auto state=pending.get();
    winrt::check_bool(bool(state->event));
    state->post=body;
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)));
    winrt::check_bool(WinHttpSetTimeouts(r,500,500,1000,body.empty()?1250:10000));
    auto context=reinterpret_cast<DWORD_PTR>(state);
    winrt::check_bool(WinHttpSetOption(r,WINHTTP_OPTION_CONTEXT_VALUE,&context,sizeof(context)));
    constexpr DWORD flags=WINHTTP_CALLBACK_FLAG_HANDLES|WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE|
        WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE|WINHTTP_CALLBACK_FLAG_READ_COMPLETE|WINHTTP_CALLBACK_FLAG_REQUEST_ERROR;
    require(WinHttpSetStatusCallback(r,HttpState::callback,flags,0)!=WINHTTP_INVALID_STATUS_CALLBACK,"HTTP callback failed");
    pending.release();
    auto wait=[&](DWORD stage){
        state->wait(stage,stop,deadline);
        require(Clock::now()<deadline,"HTTP request deadline exceeded");
    };
    winrt::check_bool(WinHttpSendRequest(r,L"Content-Type: application/json; charset=utf-8\r\n",DWORD(-1),
        body.empty()?nullptr:state->post.data(),DWORD(body.size()),DWORD(body.size()),context));
    wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE);
    winrt::check_bool(WinHttpReceiveResponse(r,nullptr));
    wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE);
    DWORD code=0,n=sizeof(code);
    require(WinHttpQueryHeaders(r,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&n,nullptr) && code==200,"서버 요청 실패");
    std::string data;
    for(;;){
        winrt::check_bool(WinHttpReadData(r,state->buffer.data(),DWORD(state->buffer.size()),nullptr));
        wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE);
        DWORD got=state->count;
        if(!got)break;
        data.append(state->buffer.data(),got);require(data.size()<4194304,"Response too large");
    }
    return data;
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

Str parseResponse(const JsonObject& json){
    auto choice=json.GetNamedArray(L"choices").GetObjectAt(0);
    require(str(choice,L"finish_reason")==L"stop","Translation incomplete");
    auto result=trim(str(choice.GetNamedObject(L"message"),L"content"));
    require(!result.empty(),"Empty translation");return result;
}
Str Server::translate(const Str& ja,const History& h,Cancel cancel,bool ui){
    auto reply=request(L"/v1/chat/completions",utf(payload(ja,h,ui).Stringify()),cancel);
    auto json=JsonObject::Parse(wide(reply));
    if(json.HasKey(L"timings"))speed=json.GetNamedObject(L"timings").GetNamedNumber(L"predicted_per_second",0);
    return parseResponse(json);
}
namespace {
bool speakerEcho(std::wstring_view label,std::wstring_view prefix,std::wstring_view translated){
    if(label.empty() || prefix.empty() || (prefix.back()!=L'：' && prefix.back()!=L':'))return false;
    prefix.remove_suffix(1);
    if(prefix.empty())return false;
    Str canonical(prefix);
    repairSpeaker(canonical);
    if(label==prefix || label==translated || label==glossaryLabel(canonical))return true;
    // Legacy model spellings observed on the two event nameplates.
    return (prefix==L"凪星そらな" && label==L"굴성지나") ||
           (prefix==L"エリュー・アリアドネ・ミクニ" && label.ends_with(L"아리아드네 미쿠니"));
}
}
Str stripSpeaker(Str s,std::wstring_view prefix,std::wstring_view body,std::wstring_view translatedName){
    auto colon=s.find_first_of(L"：:");
    if(!prefix.empty() && body.find_first_of(L"：:")==body.npos && colon<s.find_first_of(L"\r\n")){
        auto digit=[](wchar_t c){return (c>=L'0' && c<=L'9') || (c>=L'０' && c<=L'９');};
        bool numeric=colon>0 && colon+1<s.size() && digit(s[colon-1]) && digit(s[colon+1]);
        if(!numeric && speakerEcho(trim(s.substr(0,colon)),prefix,translatedName))
            s=trim(s.substr(colon+1));
    }
    require(!s.empty(),"Empty dialogue");return s;
}
namespace {
// Desktop inspection in stop() belongs to the scan thread. Workers only
// observe the shared cancellation flag and write their own result slots.
bool dispatchStory(size_t count,const Cancel& stop,const auto& request){
    if(count<2){
        if(count)request(0,stop);
        return !stop();
    }
    std::atomic_size_t next{};
    std::atomic_bool halt{};
    std::mutex mutex;
    std::condition_variable cv;
    std::exception_ptr failure;
    size_t running=std::min<size_t>(4,count);
    std::vector<std::jthread> workers;
    auto worker=[&](std::stop_token token){
        try{
            Apartment apartment;
            Cancel cancel=[&]{return halt.load() || token.stop_requested();};
            while(!cancel()){
                auto i=next++;
                if(i>=count)break;
                request(i,cancel);
            }
        }catch(...){
            std::lock_guard guard(mutex);
            if(!failure)failure=std::current_exception();
            halt=true;
        }
        {std::lock_guard guard(mutex);--running;}
        cv.notify_one();
    };
    const size_t slots=running;
    for(size_t i=0;i<slots;++i)workers.emplace_back(worker);
    for(;;){
        if(stop()){halt=true;return false;}
        std::unique_lock guard(mutex);
        if(cv.wait_for(guard,10ms,[&]{return running==0;}))break;
    }
    if(failure)std::rethrow_exception(failure);
    return !stop();
}
}

Result<void> translateStory(Blocks& blocks,const StoryRequest& ask,Cache& cache,History& history,int turns,
                            Cancel stop,PendingWrites* staged){
    return attempt([&]{
        struct Item{Str prefix,input,key,result;bool fresh=false;};
        std::vector<Item> plan(blocks.size());
        std::vector<size_t> pending;
        Str speaker;
        for(size_t i=0;i<blocks.size();++i){
            if(stop())return;
            auto& b=blocks[i];
            auto& item=plan[i];
            if(b.kind==0){
                if(!knownUiTerm(b.ja))b.ja=fuzzySpeakerMatch(b.ja);
                speaker=b.ja;
                item.result=unknownSpeaker(speaker)?speaker:glossaryLabel(speaker);
            }else item.result=b.ko;
            if(b.kind==1 && !speaker.empty())item.prefix=speaker+L"：";
            item.input=item.prefix+b.ja;
            item.key=(b.kind==1?L"story|":L"ui|")+item.input;
            if(item.result.empty())item.result=cache.get(item.key);
            item.fresh=item.result.empty();
            if(!item.fresh)continue;
            if(japanese(item.input))pending.push_back(i);
            else item.result=item.input;
        }
        const History empty;
        if(!dispatchStory(pending.size(),stop,[&](size_t index,const Cancel& cancel){
            auto i=pending[index];
            auto& item=plan[i];
            bool dialogue=blocks[i].kind==1;
            item.result=ask(item.input,dialogue?history:empty,cancel,!dialogue);
            require(!item.result.empty(),"Empty story translation");
        }))return;

        History next=history;
        Str name;
        for(size_t i=0;i<blocks.size();++i){
            auto& b=blocks[i];
            auto& item=plan[i];
            if(b.kind==0)name=item.result;
            if(b.kind!=1)continue;
            if(item.fresh)item.result=stripSpeaker(std::move(item.result),item.prefix,b.ja,name);
            if(next.empty() || next.back().first!=item.input){
                next.emplace_back(item.input,(name.empty()?L"":name+L"：")+item.result);
                while(next.size()>size_t(turns))next.pop_front();
            }
        }
        if(stop())return;
        for(size_t i=0;i<blocks.size();++i){
            auto& item=plan[i];
            blocks[i].ko=std::move(item.result);
            if(!item.fresh)continue;
            if(staged)staged->emplace_back(item.key,blocks[i].ko);
            else cache.set(item.key,blocks[i].ko);
        }
        history=std::move(next);
    });
}

Result<void> translate(Blocks& blocks,Server& server,Cache& cache,History& history,int turns,Cancel stop,PendingWrites* staged){
    return translateStory(blocks,[&](const Str& input,const History& context,const Cancel& cancel,bool ui){
        return server.translate(input,context,cancel,ui);
    },cache,history,turns,std::move(stop),staged);
}
}
