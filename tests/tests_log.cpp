#include "translation.h"
#include "tests.h"
#include "core/log.h"
#include "server_process.h"
#include <set>

namespace md {
namespace {
struct FilterProbe {
    LPTOP_LEVEL_EXCEPTION_FILTER handler{};
    winrt::handle entered{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    winrt::handle release{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    EXCEPTION_RECORD a{},b{};
    EXCEPTION_POINTERS first{&a,nullptr},second{&b,nullptr};
    unsigned firstCalls{},secondCalls{};
    LONG nested=EXCEPTION_EXECUTE_HANDLER;
    bool resumed{};
};
std::atomic<FilterProbe*> probe{};
struct SaturationProbe {
    winrt::handle full{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    winrt::handle release{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
    std::atomic_uint calls{},timeouts{};
};
std::atomic<SaturationProbe*> saturation{};
LONG WINAPI priorFilter(EXCEPTION_POINTERS* fault) {
    if(auto p=saturation.load()){
        unsigned count=++p->calls;
        if(count==16)SetEvent(p->full.get());
        if(count<=16 && WaitForSingleObject(p->release.get(),10000)!=WAIT_OBJECT_0)++p->timeouts;
    }
    if(auto p=probe.load()){
        if(fault==&p->first && p->firstCalls++==0){
            // Re-enter only once even if recursion protection regresses.
            p->nested=p->handler(fault);
            SetEvent(p->entered.get());
            p->resumed=WaitForSingleObject(p->release.get(),5000)==WAIT_OBJECT_0;
        }
        if(fault==&p->second)++p->secondCalls;
    }
    return fault->ExceptionRecord->ExceptionCode==EXCEPTION_BREAKPOINT?
        EXCEPTION_CONTINUE_EXECUTION:EXCEPTION_EXECUTE_HANDLER;
}
LONG WINAPI laterFilter(EXCEPTION_POINTERS*) {return EXCEPTION_CONTINUE_SEARCH;}

void verifyConcurrentFilters(TestSuite& suite,const Path& base,LPTOP_LEVEL_EXCEPTION_FILTER handler){
    auto dir=base/L"concurrent";
    fs::create_directory(dir);
    auto instance=GetModuleHandleW(nullptr);
    diag::start(dir,instance);
    FilterProbe state;
    require(state.entered && state.release,"Cannot create crash filter test events");
    state.handler=handler;
    auto image=reinterpret_cast<uintptr_t>(instance);
    state.a.ExceptionCode=EXCEPTION_BREAKPOINT;
    state.a.ExceptionAddress=reinterpret_cast<void*>(image+0x1357);
    state.b.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
    state.b.ExceptionAddress=reinterpret_cast<void*>(image+0x2468);
    LONG firstResult=EXCEPTION_CONTINUE_SEARCH;
    std::jthread first([&]{
        probe.store(&state);
        firstResult=handler(&state.first);
    });
    bool paused=WaitForSingleObject(state.entered.get(),5000)==WAIT_OBJECT_0;
    auto secondResult=paused?handler(&state.second):EXCEPTION_CONTINUE_SEARCH;
    SetEvent(state.release.get());
    first.join();
    probe.store(nullptr);
    diag::stop();
    auto data=readFile(dir/L"logs/overlay.log");
    suite.test(paused && state.resumed && firstResult==EXCEPTION_CONTINUE_EXECUTION &&
               secondResult==EXCEPTION_EXECUTE_HANDLER && state.secondCalls==1 &&
               data.contains(L"code=0x80000003 EXE_RVA=0x0000000000001357\r\n") &&
               data.contains(L"code=0xC0000005 EXE_RVA=0x0000000000002468\r\n"),
               L"Concurrent fault logs and chains while another thread is inside the previous filter");
    suite.test(state.nested==EXCEPTION_CONTINUE_SEARCH && state.firstCalls==1 &&
               std::ranges::count(data,L'\n')==2,L"Same-thread recursion neither logs nor re-enters the previous filter");
}

void verifySaturation(TestSuite& suite,const Path& base,LPTOP_LEVEL_EXCEPTION_FILTER handler){
    auto dir=base/L"saturation";
    fs::create_directory(dir);
    auto instance=GetModuleHandleW(nullptr);
    diag::start(dir,instance);
    SaturationProbe state;
    require(state.full && state.release,"Cannot create saturation test events");
    auto invoke=[&]{
        EXCEPTION_RECORD record{};
        record.ExceptionCode=EXCEPTION_BREAKPOINT;
        record.ExceptionAddress=instance;
        EXCEPTION_POINTERS fault{&record,nullptr};
        return handler(&fault);
    };
    std::atomic_uint recovered{};
    std::array<std::jthread,16> threads;
    saturation.store(&state);
    struct Release {
        SaturationProbe& state;
        ~Release(){saturation.store(nullptr);SetEvent(state.release.get());}
    } cleanup{state};
    for(auto& t:threads)t=std::jthread([&]{
        if(invoke()==EXCEPTION_CONTINUE_EXECUTION)++recovered;
    });
    bool full=WaitForSingleObject(state.full.get(),5000)==WAIT_OBJECT_0;
    // The test thread is number 17. No unguarded forwarding is safe here.
    bool rejected=full && invoke()==EXCEPTION_CONTINUE_SEARCH;
    SetEvent(state.release.get());
    for(auto& t:threads)t.join();
    saturation.store(nullptr);
    bool available=invoke()==EXCEPTION_CONTINUE_EXECUTION;
    diag::stop();
    auto report=readFile(dir/L"logs/overlay.log");
    suite.test(rejected && state.calls==16 && !state.timeouts && recovered==16 && available &&
               std::ranges::count(report,L'\n')==17,
               L"17th concurrent fault stops before forwarding, then released slots work again");
}

void verifyBlockedRotation(TestSuite& suite,const Path& base,LPTOP_LEVEL_EXCEPTION_FILTER handler){
    constexpr uintmax_t cap=1048576;
    auto dir=base/L"blocked-rotation",logs=dir/L"logs",file=logs/L"overlay.log";
    fs::create_directories(logs);
    // Room for two in-image crash lines, but not three or a normal record with its margin.
    saveFile(file,Str(cap-170,L'.'));
    auto raw=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                         nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(raw!=INVALID_HANDLE_VALUE,"Cannot deny log deletion");
    winrt::handle reader(raw);
    auto instance=GetModuleHandleW(nullptr);
    diag::start(dir,instance);
    diag::info(L"test",L"blocked");
    bool flushed=diag::flush();
    auto invoke=[&](DWORD code){
        EXCEPTION_RECORD record{};
        record.ExceptionCode=code;
        record.ExceptionAddress=instance;
        EXCEPTION_POINTERS fault{&record,nullptr};
        return handler(&fault);
    };
    bool recovered=invoke(EXCEPTION_BREAKPOINT)==EXCEPTION_CONTINUE_EXECUTION;
    diag::info(L"test",L"blocked again");
    bool fatal=invoke(EXCEPTION_ACCESS_VIOLATION)==EXCEPTION_EXECUTE_HANDLER;
    invoke(EXCEPTION_ILLEGAL_INSTRUCTION);
    suite.test(flushed && diag::flush(),L"FlushFileBuffers succeeds on writer and crash handle during blocked rotation");
    auto used=fs::file_size(file);
    reader.close();
    diag::info(L"test",L"rotation resumed");
    diag::stop();
    auto prior=readFile(logs/L"overlay.prev.log");
    suite.test(recovered && fatal && used<=cap && prior.size()==used &&
               prior.contains(L"code=0x80000003") && prior.contains(L"code=0xC0000005") &&
               std::ranges::count(prior,L'\n')==2 && readFile(file).contains(L"rotation resumed"),
               L"Blocked rotation keeps the same 1 MiB budget across recoverable and fatal faults");
}

void verifyCrash(TestSuite& suite,const Path& base){
    struct Restore {
        LPTOP_LEVEL_EXCEPTION_FILTER original=SetUnhandledExceptionFilter(priorFilter);
        ~Restore(){diag::stop();SetUnhandledExceptionFilter(original);}
    } restore;
    auto instance=GetModuleHandleW(nullptr);
    auto image=reinterpret_cast<uintptr_t>(instance);
    auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    auto nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(image+dos->e_lfanew);
    auto end=image+nt->OptionalHeader.SizeOfImage;
    auto invoke=[](LPTOP_LEVEL_EXCEPTION_FILTER handler,uintptr_t address,DWORD code=EXCEPTION_ACCESS_VIOLATION){
        EXCEPTION_RECORD record{};
        record.ExceptionCode=code;
        record.ExceptionAddress=reinterpret_cast<void*>(address);
        EXCEPTION_POINTERS fault{&record,nullptr};
        return handler(&fault);
    };
    const Path dir=base/L"crash";
    const Path file=dir/L"logs/overlay.log",backup=dir/L"logs/overlay.prev.log";
    fs::create_directory(dir);
    diag::start(dir,instance);
    // Only the isolated test swaps the top filter to retrieve our callback.
    auto handler=SetUnhandledExceptionFilter(laterFilter);
    require(handler && handler!=priorFilter,"Crash filter not installed");
    SetUnhandledExceptionFilter(handler);
    // Each record is just over 12 KiB. Records 85 and 170 must each rotate
    // with the separate crash handle still open on the outgoing file.
    const Str block(4096,L'한');
    for(int i=0;i<200;++i)diag::info(L"rotate",L"seq={} {}",i,block);
    std::barrier gate(2);
    std::jthread normal([&]{
        diag::info(L"live",L"before");
        gate.arrive_and_wait();
        for(int i=0;i<500;++i)diag::info(L"live",L"record {}",i);
    });
    gate.arrive_and_wait();
    bool recovered=invoke(handler,image+0x1122,EXCEPTION_BREAKPOINT)==EXCEPTION_CONTINUE_EXECUTION;
    bool chained=invoke(handler,image+0x1234)==EXCEPTION_EXECUTE_HANDLER;
    normal.join();
    diag::info(L"live",L"after");
    diag::stop();
    auto current=readFile(file),old=readFile(backup);
    suite.test(old.contains(L"seq=85 ") && !old.contains(L"seq=0 ") && current.contains(L"seq=170 ") &&
               current.contains(L"seq=199 ") && fs::file_size(backup)<=1048576 && fs::file_size(file)<=1048576,
               L"Two successful rotations with a pre-opened crash handle");
    suite.test(recovered && chained &&
               current.contains(L"ERROR [crash] code=0x80000003 EXE_RVA=0x0000000000001122\r\n") &&
               current.contains(L"ERROR [crash] code=0xC0000005 EXE_RVA=0x0000000000001234\r\n"),
               L"Continued exception re-arms logging for a subsequent fatal exception");
    suite.test(current.contains(L"[live] before\r\n") && current.ends_with(L"[live] after\r\n") &&
               std::ranges::count(current,L'\n')==534,L"Concurrent crash appends preserve all normal writes");
    bool stillInstalled=SetUnhandledExceptionFilter(laterFilter)==handler;
    suite.test(stillInstalled && invoke(handler,image+0x5678)==EXCEPTION_EXECUTE_HANDLER && readFile(file)==current,
               L"Stopped process-lifetime filter forwards without writing");

    verifyConcurrentFilters(suite,base,handler);
    verifySaturation(suite,base,handler);
    verifyBlockedRotation(suite,base,handler);
    // Simulate another library staying on top of our link through multiple sessions.
    for(auto pc:{image-1,end}){
        auto outside=base/(pc<image?L"below":L"above");
        fs::create_directory(outside);
        diag::start(outside,instance);
        bool preserved=SetUnhandledExceptionFilter(laterFilter)==laterFilter;
        auto linked=invoke(handler,pc)==EXCEPTION_EXECUTE_HANDLER;
        diag::stop();
        preserved&=SetUnhandledExceptionFilter(laterFilter)==laterFilter;
        auto report=readFile(outside/L"logs/overlay.log");
        suite.test(linked && preserved && report.contains(L"code=0xC0000005 FAULT=OUTSIDE_EXE\r\n") &&
                   !report.contains(L"EXE_RVA"),pc<image?L"Below EXE and later filter preserved":
                                                     L"At end of EXE and later filter preserved");
    }
}

// resize_file pads these fixtures with NULs. Verify the exact binary
// prefix and all padding without passing binary data to the text decoder.
bool paddedLog(const Path& path,std::wstring_view prefix){
    std::ifstream file(path,std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(file),{}};
    auto expected=utf(prefix);
    return bytes.size()==1048576 && bytes.starts_with(expected) &&
           bytes.find_first_not_of('\0',expected.size())==std::string::npos;
}

void verifyRotationOwner(TestSuite& suite,const Path& base){
    auto dir=base/L"owner",logs=dir/L"logs",live=logs/L"overlay.log",prev=logs/L"overlay.prev.log";
    fs::create_directories(logs);
    saveFile(live,L"active");
    fs::resize_file(live,1048576);
    saveFile(prev,L"earlier");
    auto lockPath=logs/L".owner.lock";
    auto acquire=[&]{
        return CreateFileW(lockPath.c_str(),GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_HIDDEN,nullptr);
    };
    auto raw=acquire();
    require(raw!=INVALID_HANDLE_VALUE,"Cannot hold rotation lock");
    winrt::handle owner(raw);
    diag::start(dir/L".");
    diag::info(L"test",L"competing launch");
    diag::stop();
    owner.close();
    suite.test(fs::file_size(live)==1048576 && paddedLog(live,L"active") && readFile(prev)==L"earlier",
               L"Contending log session cannot rotate or append to the owner's full live file");
    diag::start(dir);
    diag::info(L"test",L"new owner");
    auto competing=acquire();
    bool exclusive=competing==INVALID_HANDLE_VALUE && GetLastError()==ERROR_SHARING_VIOLATION;
    if(competing!=INVALID_HANDLE_VALUE)CloseHandle(competing);
    diag::stop();
    auto released=acquire();
    if(released!=INVALID_HANDLE_VALUE)CloseHandle(released);
    suite.test(exclusive && released!=INVALID_HANDLE_VALUE && (GetFileAttributesW(lockPath.c_str())&FILE_ATTRIBUTE_HIDDEN),
               L"Hidden rotation lock excludes other opens until shutdown");
    suite.test(fs::file_size(prev)==1048576 && readFile(live).contains(L"new owner"),
               L"Next session reuses the released lock file and rotates normally");
}

void verifyLimits(TestSuite& suite,const Path& base){
    auto dir=base/L"limits";
    fs::create_directory(dir);
    diag::start(dir);
    for(int i=0;i<100;++i)diag::warn(L"capture",L"Capture failed {}x{} error={}",i,i+1,i+2);
    for(int i=0;i<100;++i)diag::error(L"translation",L"Failed {} of {}",i,2*i);
    for(int i=0;i<80;++i)diag::write(diag::Level::error,L"overflow",L"budget",std::to_wstring(i));
    diag::info(L"app",L"After budget");
    diag::stop();
    auto data=readFile(dir/L"logs/overlay.log");
    suite.test(data.contains(L"Capture failed 0x1") && data.find(L"Capture failed")==data.rfind(L"Capture failed") &&
               data.contains(L"Failed 0 of 0") && data.find(L"Failed ")==data.rfind(L"Failed "),
               L"Stable event identity across 100 changing errors and counts");
    suite.test(std::ranges::count(data,L'\n')==diag::errorBudget+1 && data.ends_with(L"After budget\r\n"),
               L"Aggregate one-minute error budget leaves lifecycle logs available");

    diag::start(dir);
    bool privateData=true;
    int n=0;
    for(auto value:{L"recognition failed: 秘密の台詞",L"DEVICE_HUNG user text",L"0x887A0005 번역",
                    L"Free form private text",L"0x01020304\r\ninjected",L"AUTH_TOKEN_123",L"비공개 내용"}){
        auto safe=diag::detail(value);
        privateData&=safe==L"[redacted]";
        diag::error(std::to_wstring(n++),L"{}",safe);
    }
    diag::stop();
    auto filtered=readFile(dir/L"logs/overlay.log");
    suite.test(privateData && filtered.contains(L"[redacted]") && !filtered.contains(L"秘密") &&
               !filtered.contains(L"private text") && !filtered.contains(L"비공개") &&
               diag::detail(L"0x887A0005")==L"0x887A0005" && diag::detail(L"DEVICE_HUNG")==L"DEVICE_HUNG",
               L"Arbitrary engine output rejected, exact error tokens retained");
}
}

void TestSuite::diagnostics(){
    auto base=scratch/std::format(L"diagnostics-{}",GetTickCount64());
    require(fs::create_directory(base),"Diagnostic scratch already exists");
    struct Cleanup {
        Path dir;
        ~Cleanup(){
            diag::stop();
            std::error_code ec;
            fs::remove_all(dir,ec);
        }
    } cleanup{base};
    auto logs=base/L"logs",file=logs/L"overlay.log",backup=logs/L"overlay.prev.log";
    verifyCrash(*this,base);
    verifyRotationOwner(*this,base);
    verifyLimits(*this,base);
    diag::start(base);
    diag::info(L"test",L"한국어 日本語 🚀\r\nline");
    for(int i=0;i<50;++i)diag::warn(L"http",L"HTTP {}",503);
    diag::error(L"test",L"{}",diag::detail(L"C:\\Users\\Private\\file"));
    {
        std::vector<std::jthread> writers;
        for(int i=0;i<6;++i)writers.emplace_back([i]{
            for(int j=0;j<100;++j)diag::info(L"thread",L"{}-{}",i,j);
        });
    }
    diag::stop();
    auto data=readFile(file);
    test(data.size()>24 && data[4]=='-' && data[7]=='-' && data[10]=='T' && data[13]==':' && data[16]==':' &&
         data[19]=='.' && data.substr(23).starts_with(L" INFO [test] 한국어 日本語 🚀  line\r\n"),
         L"Local timestamp, single-line UTF-8 and non-BMP text");
    test(data.contains(L" WARN [http] HTTP 503") && data.find(L"HTTP 503")==data.rfind(L"HTTP 503") &&
         data.contains(L" ERROR [test]") && !data.contains(L"Private"),L"Duplicate throttling and path privacy");
    std::set<Str> expected;
    for(int i=0;i<6;++i)for(int j=0;j<100;++j)expected.insert(std::format(L" INFO [thread] {}-{}\r",i,j));
    std::wistringstream input(data);
    for(Str line;std::getline(input,line);)if(line.size()>=23)expected.erase(line.substr(23));
    test(expected.empty() && std::ranges::count(data,L'\n')==603,L"Concurrent writers preserve every record");

    constexpr uintmax_t cap=1024*1024;
    fs::resize_file(file,cap);
    saveFile(backup,L"stale");
    diag::start(base);
    diag::info(L"test",L"after rotation");
    diag::stop();
    test(fs::file_size(backup)==cap && paddedLog(backup,data) &&
         readFile(file).contains(L"after rotation") && fs::file_size(file)<cap,L"1 MiB rotation replaces stale backup");
    diag::start(base);
    Str block(4096,L'한');
    for(int i=0;i<200;++i)diag::info(L"test",L"{}",block);
    diag::stop();
    test(fs::file_size(file)<=cap && fs::file_size(backup)<=cap && readFile(backup).contains(block),
         L"Repeated rotation bounded in UTF-8 bytes");

    diag::start(base);
    Ocr engine;
    engine.prepare(L"auto",base/L"absent-ocr");
    diag::stop();
    test(!engine.accelerated() && readFile(file).contains(L"falling back to WinRT: Missing OCR runtime"),
         L"Missing OCR runtime reports fallback reason");

    diag::start(base);
    Cache cache(base/L"private-test.json",20,true);
    Blocks privateLabels={{BlockKind::Ui,{},L"秘密の台詞",{}},{BlockKind::Ui,{},L"翻訳結果",{}}};
    auto partial=translateUi(privateLabels,cache,[](const Str& source,const Cancel&){
        if(source==L"秘密の台詞")throw std::runtime_error("sensitive-error");
        return Str(L"비공개 번역");
    },[]{return false;});
    diag::stop();
    auto report=readFile(file);
    test(!partial && report.contains(L"UI requests failed=1 total=2") &&
         !report.contains(L"秘密の台詞") && !report.contains(L"翻訳結果") &&
         !report.contains(L"비공개 번역") && !report.contains(L"sensitive-error"),
         L"Partial UI failure logs counts without source, translation or exception payload");

    auto server=logs/L"server.log",prior=logs/L"server.prev.log";
    saveFile(server,L"previous run");saveFile(prior,L"obsolete");
    diag::start(base);
    wchar_t system[MAX_PATH]{};
    require(GetSystemDirectoryW(system,MAX_PATH)!=0,"System folder unavailable");
    auto exe=Path(system)/L"cmd.exe";
    saveFile(base/L"streams.cmd",
        L"@echo off\r\necho child-out\r\necho child-err 1>&2\r\n"
        L"for /l %%i in (1,1,500000) do if exist release.tmp exit /b 0\r\nexit /b 1\r\n");
    Str command=L"cmd.exe /d /c streams.cmd";
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    auto sentinel=base/L"unrelated.tmp";
    auto raw=CreateFileW(sentinel.c_str(),GENERIC_WRITE,0,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(raw!=INVALID_HANDLE_VALUE,"Sentinel creation failed");
    winrt::handle unrelated(raw);
    auto pi=spawnServer(exe,command,base,nullptr,L"Launch test cmd.exe");
    winrt::handle child(pi.hProcess),thread(pi.hThread);
    unrelated.close();
    bool isolated=DeleteFileW(sentinel.c_str())!=FALSE;
    bool live=false;
    if(ResumeThread(thread.get())!=DWORD(-1)){
        auto deadline=Clock::now()+3s;
        while(Clock::now()<deadline){
            auto reader=CreateFileW(server.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                    nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(reader==INVALID_HANDLE_VALUE)break;
            winrt::handle reading(reader);
            char bytes[512]{};
            DWORD size{};
            if(ReadFile(reader,bytes,sizeof(bytes),&size,nullptr) && std::string_view(bytes,size).contains("child-err")){
                live=WaitForSingleObject(child.get(),0)==WAIT_TIMEOUT;
                break;
            }
            Sleep(5);
        }
        saveFile(base/L"release.tmp",L"done");
    }
    bool exited=WaitForSingleObject(child.get(),5000)==WAIT_OBJECT_0;
    if(!exited){TerminateProcess(child.get(),1);WaitForSingleObject(child.get(),1000);}
    test(live,L"Server log can be read while child owns stdout and stderr");
    test(isolated && exited,L"Only server streams inherited by child");
    auto exclusive=[&]{
        auto h=CreateFileW(server.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h==INVALID_HANDLE_VALUE)return false;
        CloseHandle(h);return true;
    };
    test(exclusive(),L"Server output released after child exit");
    auto captured=readFile(server);
    test(readFile(prior)==L"previous run" && captured.contains(L" INFO [server] Launch test cmd.exe\r\n") &&
         captured.contains(L"child-out") && captured.contains(L"child-err") && !captured.contains(L"echo"),
         L"Server header, rotation, stdout and stderr capture");
    {
        auto locked=CreateFileW(server.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        require(locked!=INVALID_HANDLE_VALUE,"Server log lock failed");
        winrt::handle lock(locked);
        Str fallback=L"cmd.exe /d /c exit 27";
        auto fallbackPi=spawnServer(exe,fallback,base,nullptr,L"Locked log");
        winrt::handle process(fallbackPi.hProcess),mainThread(fallbackPi.hThread);
        DWORD exitCode{};
        bool completed=ResumeThread(mainThread.get())!=DWORD(-1) && WaitForSingleObject(process.get(),5000)==WAIT_OBJECT_0;
        if(!completed){TerminateProcess(process.get(),1);WaitForSingleObject(process.get(),1000);}
        test(completed && GetExitCodeProcess(process.get(),&exitCode) && exitCode==27 &&
             readFile(server)==captured && readFile(prior)==L"previous run",
             L"Locked server log permits unredirected launch without damaging either file");
    }
    auto missing=attempt([&]{spawnServer(base/L"missing.exe",command,base,nullptr,L"Failed launch");});
    test(!missing && exclusive() && readFile(prior)==captured,L"Failed launch closes handles and preserves previous run");
    diag::stop();
    auto blocked=base/L"blocked";
    fs::create_directory(blocked);
    saveFile(blocked/L"logs",L"preserved");
    diag::start(blocked);
    diag::info(L"test",L"discard");
    test(!diag::serverOutput(L"discard") && readFile(blocked/L"logs")==L"preserved",
         L"Unavailable log directory is nonfatal");
}
}
