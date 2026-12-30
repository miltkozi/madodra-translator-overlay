#include "translation.h"
#include "core/log.h"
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
std::optional<SetupBackend> translation_detail::ManagedServerProcess::refreshManagedChild(){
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
void translation_detail::ManagedServerProcess::shutdown(){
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

void translation_detail::ManagedServerProcess::recordLaunch(const Config& cfg,std::function<bool()> running){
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
void translation_detail::ManagedServerProcess::launch(const Config& cfg,const Cancel& stop){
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
}
