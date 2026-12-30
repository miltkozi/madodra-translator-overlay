#include "translation.h"
#include "core/log.h"
#include "glossary.h"
#include "server_process.h"
#include "setup_downloader.h"

namespace md {
Path glossaryPath(const Path& base,const Path& launcher,SetupBackend backend){
    auto local=base/glossaryRelative,fast=launcher/glossaryRelative;
    std::error_code ec;
    if(fs::is_regular_file(local,ec)){
        if(backend==SetupBackend::LlamaCppVulkan)return local;
        // Prefer launcher terms only inside the app tree. Resolve junctions and
        // keep edits local on other drives or if containment cannot be verified.
        auto relative=fs::relative(fast,base,ec);
        if(ec || relative.empty() || *relative.begin()==L"..")return local;
    }
    return fs::is_regular_file(fast,ec)?fast:local;
}
// Before setup there is no saved architecture. Prefer either bundled layout
// and consult the developer installation only if neither has a launcher.
static Path defaultFastDirectory(const Path& base,const Path& legacy){
    for(const auto& dir:{base/L"runtime/plamo3-fast",base/L"plamo3-fast"}){
        for(const auto& candidate:{dir,dir/L"multi-arch",dir/L"blackwell"}){
            std::error_code ec;
            if(fs::is_regular_file(candidate/L"plamo3-madoka.cmd",ec))return candidate;
        }
    }
    return legacy;
}
Path configuredGlossaryPath(const Path& base,const Config& cfg){
    auto backend=cfg.configuredBackend();
    if(backend==SetupBackend::Plamo3Fast && cfg.installed){
        // Keep settings accessible when a saved launcher has since gone away.
        auto dir=attempt([&]{return checkedFastDirectory(base,*cfg.installed);});
        return dir?glossaryPath(base,*dir,backend):base/glossaryRelative;
    }
    return glossaryPath(base,defaultFastDirectory(base,runtime),backend);
}
Str serverArguments(const Config& cfg){
    require(managedEndpoint(cfg),"External endpoint is connect-only");
    Str common=L"--port "+std::to_wstring(cfg.managedPort)+L" --slots "+std::to_wstring(cfg.serverSlots)+
           L" --max-ctx "+std::to_wstring(cfg.serverCtx);
    if(!cfg.installed)return common;
    auto& server=*cfg.installed;
    auto model=[](SetupModel size){return L"\"models\\"+modelFilename(size)+L"\"";};
    if(server.backend==SetupBackend::LlamaCppVulkan)
        return L"--host 127.0.0.1 --port 18082 --model "+model(server.model)+
               L" -ngl 99 --ctx-size 4096 --parallel 4 --alias plamo-3-translate --jinja --no-prefill-assistant";
    return L"--host 127.0.0.1 "+common+L" --model "+model(server.model)+L" --draft "+
           (server.draft?model(SetupModel::Small):L"none");
}
FastLaunch fastLaunchCommand(const Path& base,const Config& cfg,const Path& legacy){
    auto dir=cfg.installed?checkedFastDirectory(base,*cfg.installed,legacy):defaultFastDirectory(base,legacy);
    auto script=dir/L"plamo3-madoka.cmd";
    script.make_preferred();
    require(fs::is_regular_file(script),"plamo3-madoka.cmd 경로를 확인하세요.");
    auto terms=glossaryPath(base,dir,SetupBackend::Plamo3Fast);
    terms.make_preferred();
    // Both paths cross cmd.exe and the launcher's %* expansion. Quote each,
    // disable delayed expansion, and reject embedded quotes and substitutions.
    auto quoted=[](const Path& path){
        auto& value=path.native();
        require(path.is_absolute() && value.find_first_of(L"\"%\r\n")==Str::npos && !value.contains(L'\0'),
                "Fast 실행기 또는 용어집 경로를 확인하세요.");
        return L"\""+value+L"\"";
    };
    auto arguments=serverArguments(cfg);
    if(dir!=legacy && fs::is_regular_file(dir/L"plamo3_engine.dll")){
        // Re-evaluate the visible ordinal after a hardware or environment change.
        // The child inherits the same CUDA visibility and device order.
        auto hw=probeHardware(base);
        require(recommendSetup(hw).backend==SetupBackend::Plamo3Fast && hw.cudaOrdinal>=0,
                "지원되는 CUDA GPU가 없습니다. Vulkan을 선택하세요.");
        arguments+=L" --device "+std::to_wstring(hw.cudaOrdinal);
    }
    // The launcher supplies a default first. Python argparse keeps the last
    // --glossary, so pass the very same path that the UI will edit.
    auto line=L"cmd.exe /d /v:off /s /c \""+quoted(script)+L" "+arguments+
              L" --glossary "+quoted(terms)+L"\"";
    return {std::move(terms),std::move(line)};
}
static void ensurePortableGlossary(const Path& file){
    // The Fast server reads the supplied file at startup, even on a new
    // installation with no terms. Never truncate an existing glossary.
    if(file!=root/glossaryRelative || fs::is_regular_file(file))return;
    fs::create_directories(file.parent_path());
    auto raw=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(raw==INVALID_HANDLE_VALUE){
        auto error=GetLastError();
        if(error==ERROR_FILE_EXISTS && fs::is_regular_file(file))return;
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    CloseHandle(raw);
}
// PFN and local PLaMo share the translation template. PFN accepts only
// complete source/translation pairs followed by the current source.
static JsonObject plamoTemplate(const Str& text,const History& history,bool ui,const GlossaryMatcher* terms,
                                const Str& model){
    JsonArray messages;
    auto add=[&](auto role,const Str& content){
        JsonObject m;put(m,L"role",role);put(m,L"content",content);messages.Append(m);
    };
    if(!ui)for(auto& [src,dst]:history){add(L"user",src);add(L"assistant",dst);}
    add(L"user",text);
    JsonObject body;put(body,L"model",model);body.SetNamedValue(L"messages",messages);
    JsonObject languages;put(languages,L"source_lang",L"ja");put(languages,L"target_lang",L"ko");
    if(terms){
        // Let the translation template serialize its own PFML markers.
        Str context;
        for(auto message:messages)context+=str(message.GetObject(),L"content")+L"\n";
        auto matched=terms->translationTerms(context);
        JsonArray entries;
        for(const auto& [source,target]:matched){
            JsonObject pair;put(pair,L"source",source);put(pair,L"target",target);entries.Append(pair);
        }
        if(entries.Size())languages.SetNamedValue(L"glossary",entries);
    }
    body.SetNamedValue(L"chat_template_kwargs",languages);
    num(body,L"temperature",0);
    return body;
}
JsonObject payload(const Str& text,const History& history,bool ui,const GlossaryMatcher* terms){
    auto body=plamoTemplate(text,history,ui,terms,L"plamo-3-translate");
    flag(body,L"cache_prompt",true);flag(body,L"stream",false);
    if(ui)num(body,L"max_tokens",double(std::clamp<size_t>(text.size()*3+12,24,256)));
    JsonArray stops;
    for(auto token:{L"<|plamo:tag|>",L"<|plamo:bos|>"})stops.Append(JsonValue::CreateStringValue(token));
    body.SetNamedValue(L"stop",stops);return body;
}
void TranslationGate::failed(const TranslationFailure& error,Clock::time_point now,
                             std::wstring_view batch,std::wstring_view item){
    std::lock_guard guard(lock);
    if(state.suspended())return;
    FailureState next{error.kind,wide(error.what())};
    if(!next.suspended()){
        if(state.blocked(now))return;
        delay=delay==0s || error.kind==FailureKind::Protocol?2s:std::min(delay*2,30s);
        next.retryAt=now+delay;
        if(next.inputSpecific()){
            // Allow one delayed retry. Repeated malformed completions for the
            // same text should not keep incurring charges on a static screen.
            // A health probe has no input batch and must always retry on a timer.
            if(error.kind==FailureKind::Input ||
               (!batch.empty() && state.kind==FailureKind::Protocol && batch==failedBatch))
                next.retryAt=Clock::time_point::max();
            failedBatch=batch;
            failedItem=item;
        }
    }
    state=std::move(next);
}
void TranslationGate::succeeded(Clock::time_point now,std::wstring_view item){
    std::lock_guard guard(lock);
    if(state.inputSpecific() && failedItem!=item)return;
    if(!state.blocked(now)){state={};delay=0s;failedBatch.clear();failedItem.clear();}
}
void TranslationGate::observe(std::wstring_view batch){
    std::lock_guard guard(lock);
    if(state.inputSpecific() && failedBatch!=batch){
        state={};delay=0s;failedBatch.clear();failedItem.clear();
    }
}
void TranslationGate::reset(){
    std::lock_guard guard(lock);
    state={};delay=0s;failedBatch.clear();failedItem.clear();
}
void TranslationGate::check()const{
    std::lock_guard guard(lock);
    if(state.blocked(current()))throw TranslationFailure(state.kind,utf(state.notice).c_str());
}
Server::Server(const Str& address){
    Config local;local.host=address;
    configure(local);
}
void Server::disconnect(){
    if(connection)WinHttpCloseHandle(std::exchange(connection,nullptr));
    if(session)WinHttpCloseHandle(std::exchange(session,nullptr));
}
Server::~Server(){shutdown();disconnect();}

SecretString Server::headers()const{
    if(encryptedKey.empty())return SecretString{};
    auto key=unprotectApiKey(encryptedKey,provider,endpoint.origin);
    if(!key)throw std::runtime_error(utf(key.error().message));
    return authorization(provider,key->view(),azureRegion);
}
void Server::configure(const Config& cfg){
    shutdown();disconnect();speed=0;
    gate.reset();
    provider=cfg.provider;
    keys=provider==TranslateProvider::Local?TranslationKeys{}:TranslationKeys(L"ext|invalid|");
    encryptedKey.clear();configurationError.clear();endpoint={};
    model=trim(cfg.externalModel);
    using enum TranslateProvider;
    azureRegion=provider==AzureTranslator?cfg.azureRegion:Str{};
    if(!cfg.translationIssue.empty()){
        configurationError=cfg.translationIssue;
        gate.failed(TranslationFailure(FailureKind::Endpoint,utf(configurationError).c_str()));
        return;
    }
    try{
        endpoint=translationEndpoint(cfg);
        if(provider==OpenAiCompat)require(!model.empty(),"모델 이름을 입력하세요.");
        if(provider!=Local){
            if(provider==RemotePlamo && model.empty())model=L"plamo-3-translate";
            if(provider==PfnPlamo && model.empty())model=pfnPlamoModel;
            if(!editableChat(provider))model.clear();
            Str escaped;
            for(auto ch:model){
                if(ch==L'|')escaped+=L"%7C";
                else if(ch==L'%')escaped+=L"%25";
                else escaped+=ch;
            }
            keys=TranslationKeys(L"ext|"+Str(providerKey(provider))+L"|"+endpoint.origin+endpoint.chatRoute+L"|"+
                                 (provider==AzureTranslator?azureRegion:escaped)+L"|");
            if(!cfg.apiKeyDpapi.empty()){
                require(cfg.apiKeyOrigin==endpoint.origin,"서버 주소가 변경되었습니다. API 키를 다시 입력하세요.");
                encryptedKey=cfg.apiKeyDpapi;
                (void)headers();
            }else require(!requiresKey(provider,endpoint),"API 키를 입력하세요.");
        }
    }catch(...){
        if(provider==Local)throw;
        configurationError=errorText();
        gate.failed(TranslationFailure(FailureKind::Endpoint,utf(configurationError).c_str()));
        return;
    }
    retryInitialization();
}
void Server::retryInitialization(){
    if(connection || gate.snapshot().blocked(gate.current()))return;
    try{
        session=WinHttpOpen(L"MadodraOverlay/1.0",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC);
        require(session!=nullptr,"WinHTTP 초기화 실패");
        if(endpoint.secure)setSecureProtocols();
        connection=WinHttpConnect(session,endpoint.host.c_str(),endpoint.port,0);
        require(connection!=nullptr,"서버 연결 초기화 실패");
        configurationError.clear();
        gate.succeeded();
    }catch(...){
        disconnect();
        if(provider==TranslateProvider::Local)throw;
        configurationError=errorText();
        gate.failed(TranslationFailure(FailureKind::Transient,utf(configurationError).c_str()));
    }
}
static Str responseText(std::string_view data){
    require(!data.contains('\0'),"Invalid JSON");
    return decodeUtf8(data);
}
Str Server::testConnection(Cancel stop,Clock::time_point limit)try{
    if(endpoint.openRouter || provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::GoogleTranslate ||
       provider==TranslateProvider::PfnPlamo)
        gate.check();
    bool missing=false;
    limit=std::min(limit,Clock::now()+6s);
    std::string probe;
    if(provider==TranslateProvider::AzureTranslator)probe=utf(azurePayload(L"あ").Stringify());
    if(provider==TranslateProvider::PfnPlamo){
        auto body=plamoTemplate(L"こんにちは。",{},true,nullptr,model);
        num(body,L"max_tokens",32);
        probe=utf(body.Stringify());
    }
    auto data=request(endpoint.testRoute,probe,stop,provider==TranslateProvider::RemotePlamo?&missing:nullptr,limit);
    if(missing)data=request(endpoint.modelsRoute,{},stop,nullptr,limit);
    if(provider==TranslateProvider::Local)return L"연결 성공";
    try{
        if(provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::PfnPlamo){
            const bool pfn=provider==TranslateProvider::PfnPlamo;
            auto ko=pfn?parseResponse(JsonObject::Parse(responseText(data))):parseAzure(responseText(data));
            require(std::ranges::any_of(ko,[](wchar_t ch){return ch>=L'가' && ch<=L'힣';}),"Expected Korean");
            return pfn?L"연결 성공 · PFN PLaMo 번역 확인됨":L"연결 성공 · Azure 번역 확인됨";
        }
        auto json=JsonObject::Parse(responseText(data));
        if(provider==TranslateProvider::DeepL)return deepLUsage(json);
        require(!json.HasKey(L"error"),"Server reported error");
        if(endpoint.openRouter){
            auto key=json.GetNamedObject(L"data");
            require(!trim(str(key,L"label")).empty() || key.GetNamedNumber(L"usage",-1)>=0,
                    "Invalid OpenRouter key metadata");
            auto route=openRouterModelRoute(model);
            constexpr auto unverified=L"연결 성공 · API 키 확인됨 · 모델 미확인";
            if(route.empty())return unverified;
            auto entry=request(route,{},stop,&missing,limit);
            if(missing)return unverified;
            auto record=JsonObject::Parse(responseText(entry)).GetNamedObject(L"data");
            return str(record,L"id")==model?L"연결 성공 · API 키와 모델 확인됨":unverified;
        }
        if(provider==TranslateProvider::GoogleTranslate){
            auto languages=json.GetNamedObject(L"data").GetNamedArray(L"languages");
            require(languages.Size()>0,"Empty language list");
            for(auto entry:languages)
                require(!trim(Str(entry.GetObject().GetNamedString(L"language"))).empty(),"Missing language code");
            return L"연결 성공 · Google 번역 확인됨";
        }
        if(provider==TranslateProvider::RemotePlamo && !missing){
            const bool status=json.HasKey(L"status"),ok=json.HasKey(L"ok");
            require(!json.HasKey(L"data") && (status || ok) &&
                    (!status || json.GetNamedString(L"status")==L"ok") &&
                    (!ok || json.GetNamedBoolean(L"ok")),"Unhealthy remote server");
            return L"연결 성공";
        }
        bool matched=false;
        for(auto entry:json.GetNamedArray(L"data")){
            auto id=Str(entry.GetObject().GetNamedString(L"id"));
            require(!trim(id).empty(),"Invalid model ID");
            matched|=id==model;
        }
        if(provider==TranslateProvider::RemotePlamo)return L"연결 성공";
        return matched?L"연결 성공 · 모델 확인됨":L"연결 성공 · 모델 목록에서 미확인";
    }catch(const TranslationFailure&){throw;}
    catch(...){
        throw TranslationFailure(FailureKind::Protocol,"서버 응답 형식을 확인하세요.");
    }
}catch(const TranslationFailure& error){
    if((endpoint.openRouter || provider==TranslateProvider::AzureTranslator || provider==TranslateProvider::GoogleTranslate ||
        provider==TranslateProvider::PfnPlamo) &&
       error.kind!=FailureKind::Protocol && error.kind!=FailureKind::Input)gate.failed(error);
    throw;
}
bool Server::healthy(Cancel stop){
    if(provider!=TranslateProvider::Local && gate.snapshot().blocked(gate.current()))return false;
    if(provider!=TranslateProvider::Local && provider!=TranslateProvider::RemotePlamo)return isConfiguredReady();
    try{testConnection(std::move(stop));return true;}catch(...){return false;}
}
// Supply the verified CUDA runtime to this child only. No global PATH mutation.
static Str cudaEnvironment(const Path& cuda){
    std::unique_ptr<wchar_t,decltype(&FreeEnvironmentStringsW)> env(GetEnvironmentStringsW(),FreeEnvironmentStringsW);
    winrt::check_pointer(env.get());
    Str block;
    bool added=false;
    auto add=[&](Str value){block+=value;block.push_back(0);};
    for(auto p=env.get();*p;p+=wcslen(p)+1){
        if(!added && _wcsicmp(p,L"CUDA_PATH=")>=0){add(L"CUDA_PATH="+cuda.wstring());added=true;}
        if(!_wcsnicmp(p,L"CUDA_PATH=",10))continue;
        add(p);
    }
    if(!added)add(L"CUDA_PATH="+cuda.wstring());
    block.push_back(0);return block;
}
std::optional<SetupBackend> Server::refreshManagedChild(){
    if(!launched || ownsJob())return launched;
    childActive={};
    launchedKeys.reset();
    launched.reset();
    if(!launcher)return std::nullopt;
    DWORD code{};
    if(GetExitCodeProcess(launcher.get(),&code))
        diag::error(L"server",L"Premature exit code={} (0x{:08X})",code,code);
    launcher.close();
    return std::nullopt;
}
void Server::shutdown(){
    if(job){
        refreshManagedChild();
        job.close();
        if(launcher){
            // The job kills the whole group. Allow file handles to drain before a restart.
            if(WaitForSingleObject(launcher.get(),1000)==WAIT_OBJECT_0)diag::info(L"server",L"Managed server stopped");
            else diag::warn(L"server",L"Shutdown not confirmed within 1s");
            launcher.close();
        }
    }
    launched.reset();
    launchedKeys.reset();
    childActive={};
}

PROCESS_INFORMATION spawnServer(const Path& exe,Str& command,const Path& directory,
                                wchar_t* environment,std::wstring_view summary){
    // Keep all inherited handles and the attribute list local to CreateProcess.
    auto log=diag::serverOutput(summary);
    winrt::handle input;
    STARTUPINFOEXW si{};
    auto& startup=si.StartupInfo;
    startup.cb=sizeof(startup);
    HANDLE handles[2]{};
    std::unique_ptr<BYTE[]> storage;
    std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,decltype(&DeleteProcThreadAttributeList)>
        attributes(nullptr,DeleteProcThreadAttributeList);
    if(log){
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        auto nul=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr);
        if(nul!=INVALID_HANDLE_VALUE){
            input.attach(nul);
            handles[0]=nul;handles[1]=log.get();
            SIZE_T bytes{};
            InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
            if(bytes)storage.reset(new(std::nothrow) BYTE[bytes]);
            auto list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
            if(list && InitializeProcThreadAttributeList(list,1,0,&bytes)){
                attributes.reset(list);
                if(UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr)){
                    si.lpAttributeList=list;
                    startup.cb=sizeof(si);
                    startup.dwFlags=STARTF_USESTDHANDLES;
                    startup.hStdInput=nul;
                    startup.hStdOutput=startup.hStdError=log.get();
                }
            }
        }
    }
    const BOOL redirect=si.lpAttributeList!=nullptr;
    if(!redirect)diag::warn(L"server",L"Output capture unavailable");
    PROCESS_INFORMATION pi{};
    DWORD flags=CREATE_SUSPENDED|CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT;
    if(redirect)flags|=EXTENDED_STARTUPINFO_PRESENT;
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,redirect,flags,
                       environment,directory.c_str(),&startup,&pi)){
        auto code=GetLastError();
        diag::error(L"server",L"CreateProcess failed win32={}",code);
        winrt::throw_hresult(HRESULT_FROM_WIN32(code));
    }
    return pi;
}

void Server::recordLaunch(const Config& cfg,std::function<bool()> running){
    childActive=std::move(running);
    launched=cfg.configuredBackend();
    launchedKeys.reset();
    // The original launcher may choose its own model. Only namespace an
    // explicit model that was actually passed on the child command line.
    if(!cfg.installed)return;
    const auto& installed=*cfg.installed;
    const bool fast=installed.backend==SetupBackend::Plamo3Fast;
    const auto primary=installed.model==SetupModel::Eight?L"8b":installed.model==SetupModel::Two?L"2b":L"0.8b";
    launchedKeys.emplace(Str(L"local|plamo3|")+(fast?L"fast|":L"vulkan|")+primary+
                         (fast && installed.draft?L"|draft-0.8b":L"")+L"|v1|");
}
void Server::launchAfterFailedProbe(const Config& cfg,Cancel stop){
    require(managedEndpoint(cfg) && provider==TranslateProvider::Local && isConfiguredReady(),"외부 주소는 연결만 가능합니다");
    if(ownsJob() || stop())return;
    shutdown();
    Path exe;
    Str line,env;
    if(cfg.installed){
        require(fs::is_regular_file(root/L"models"/modelFilename(cfg.installed->model)),"설치된 모델을 확인하세요.");
        if(cfg.installed->draft)require(fs::is_regular_file(root/L"models"/modelFilename(SetupModel::Small)),
                                        "드래프트 모델을 확인하세요.");
    }
    if(cfg.installed && cfg.installed->backend==SetupBackend::LlamaCppVulkan){
        launchedGlossary=configuredGlossaryPath(root,cfg);
        exe=root/vulkanDirectory/L"llama-server.exe";
        require(setup::hasCompleteVulkanRuntime(exe.parent_path()),"Vulkan 런타임을 복구 설치하세요.");
        line=L"\""+exe.wstring()+L"\" "+serverArguments(cfg);
    }else{
        auto launch=fastLaunchCommand(root,cfg);
        ensurePortableGlossary(launch.terms);
        launchedGlossary=std::move(launch.terms);
        line=std::move(launch.commandLine);
        wchar_t sys[MAX_PATH]{};GetSystemDirectoryW(sys,MAX_PATH);
        exe=Path(sys)/L"cmd.exe";
        if(cfg.installed && setup::hasCompleteCuda13Runtime(root/cudaDirectory/L"bin/x64"))
            env=cudaEnvironment(root/cudaDirectory);
    }
    winrt::handle group(CreateJobObjectW(nullptr,nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    winrt::check_bool(SetInformationJobObject(group.get(),JobObjectExtendedLimitInformation,&limits,sizeof(limits)));
    const auto summary=cfg.configuredBackend()==SetupBackend::Plamo3Fast?
        L"Launch plamo3-fast cmd.exe / plamo3_server.py port=18082":
        L"Launch Vulkan llama-server.exe port=18082";
    diag::info(L"server",L"{}",summary);
    auto pi=spawnServer(exe,line,root,env.empty()?nullptr:env.data(),summary);
    winrt::handle child(pi.hProcess),thread(pi.hThread);
    if(!AssignProcessToJobObject(group.get(),child.get())){
        TerminateProcess(child.get(),1);throw std::runtime_error("Cannot own server job");
    }
    require(ResumeThread(thread.get())!=DWORD(-1),"Server start failed");
    launcher=std::move(child);
    job=std::move(group);
    // cmd.exe may exit before its server. Track the entire owned job.
    recordLaunch(cfg,[this]{
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
        return job && QueryInformationJobObject(job.get(),JobObjectBasicAccountingInformation,&info,sizeof(info),nullptr)
                   && info.ActiveProcesses;
    });
}

Str Server::beginBatch(const Blocks& blocks){
    if(provider==TranslateProvider::Local)return {};
    // Give all parallel slots one identity. Ignore translations, geometry
    // and arrival order of replies when matching a later OCR pass.
    Str batch;
    for(const auto& b:blocks){
        batch+=std::to_wstring(int(b.kind))+L":"+std::to_wstring(b.ja.size())+L":"+b.ja;
    }
    gate.observe(batch);
    return batch;
}
void Server::acknowledge(std::wstring_view item){
    if(provider!=TranslateProvider::Local)gate.succeeded(gate.current(),item);
}
void Server::reportProtocolFailure(std::wstring_view batch,std::wstring_view item){
    if(provider==TranslateProvider::Local)return;
    gate.failed(TranslationFailure(FailureKind::Protocol,"번역 응답이 비어 있거나 올바르지 않습니다."),
                gate.current(),batch.empty()?item:batch,item);
}
std::optional<int> providerSpeed(double value) noexcept {
    if(!std::isfinite(value) || value<0 || value>INT_MAX)return {};
    return static_cast<int>(value);
}
std::optional<int> providerSpeed(const JsonObject& json) noexcept {
    try{
        if(json.HasKey(L"timings"))
            return providerSpeed(json.GetNamedObject(L"timings").GetNamedNumber(L"predicted_per_second",-1));
    }catch(...){/* Optional diagnostics cannot invalidate a translation. */}
    return {};
}
Str Server::translate(const Str& ja,const History& h,Cancel cancel,bool ui,std::wstring_view batch,bool deferAck)try{
    using enum TranslateProvider;
    if(ui && (provider==AzureTranslator || provider==GoogleTranslate || provider==DeepL)){
        auto label=glossaryLabel(ja);
        if(!label.empty())return label;
    }
    if(provider!=TranslateProvider::Local){
        if(batch.empty())gate.observe(ja);
        gate.check();
    }
    std::string body;
    if(provider==AzureTranslator){
        if(ja.size()>50000)throw TranslationFailure(FailureKind::Input,"Azure 번역은 한 번에 50,000자까지 가능합니다.");
        body=utf(azurePayload(ja).Stringify());
    }else if(provider==GoogleTranslate){
        constexpr auto tooLarge="Google 번역 요청이 100,000바이트를 초과했습니다.";
        if(ja.size()>100000)throw TranslationFailure(FailureKind::Input,tooLarge);
        body=utf(googlePayload(ja).Stringify());
        if(body.size()>100000)throw TranslationFailure(FailureKind::Input,tooLarge);
    }
    else if(provider==OpenAiCompat)body=utf(openAiPayload(ja,h,ui,model).Stringify());
    else if(provider==PfnPlamo)body=utf(plamoTemplate(ja,h,ui,currentGlossary().get(),model).Stringify());
    else if(provider==DeepL)body=utf(deepLPayload(ja,h,ui).Stringify());
    else{
        // Managed Fast selects from its own glossary in the packaged server.
        // Both matchers share tests/glossary_cases.txt, including kana boundaries.
        auto terms=provider==RemotePlamo || activeBackend()==SetupBackend::LlamaCppVulkan?currentGlossary():nullptr;
        auto json=payload(ja,h,ui,terms.get());
        if(provider==RemotePlamo && !model.empty())put(json,L"model",model);
        body=utf(json.Stringify());
    }
    auto reply=request(endpoint.chatRoute,body,cancel);
    // A translation may span a child exit and a replacement on the same
    // port. Never return that response to a plan holding the managed keys.
    require(!launchedKeys || ownsJob(),"관리 서버가 종료되어 번역을 취소했습니다.");
    try{
        Str text;
        if(provider==AzureTranslator)text=parseAzure(responseText(reply));
        else{
            auto json=JsonObject::Parse(responseText(reply));
            if(provider==OpenAiCompat)text=parseOpenAi(json);
            else if(provider==PfnPlamo)text=parseResponse(json);
            else if(provider==DeepL)text=parseDeepL(json);
            else if(provider==GoogleTranslate)text=parseGoogle(json);
            else{
                text=parseResponse(json);
                if(auto reading=providerSpeed(json))speed=*reading;
            }
        }
        if(provider!=Local && !deferAck)gate.succeeded(gate.current(),ja);
        return text;
    }catch(...){
        constexpr auto invalid="번역 응답이 비어 있거나 올바르지 않습니다.";
        if(provider!=Local)throw TranslationFailure(FailureKind::Protocol,invalid);
        throw std::runtime_error(invalid);
    }
}catch(const TranslationFailure& error){
    gate.failed(error,gate.current(),batch.empty()?std::wstring_view(ja):batch,ja);
    throw;
}
}
