#include "core/log.h"

namespace md::diag {
namespace {
constexpr DWORD limit=1024*1024;
std::mutex guard;
Path folder;
constexpr DWORD share=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
winrt::handle writer,rotationOwner;
// Each file has a separate crash handle and byte budget. Two slots let the
// writer publish a new file before retiring the renamed file's handle.
struct Destination {
    HANDLE crashHandle{};
    std::atomic<DWORD> remaining{};
    bool reserve(DWORD count,DWORD margin=0) noexcept {
        auto available=remaining.load();
        while(available>=count+margin){
            if(remaining.compare_exchange_weak(available,available-count))return true;
        }
        return false;
    }
};
Destination slots[2];
std::atomic<Destination*> current{};
std::atomic_bool crashEnabled{};
std::atomic<DWORD> installerTid{},activeTids[16]{};
static_assert(std::atomic<DWORD>::is_always_lock_free);
std::atomic<unsigned> inFlight{};
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> previous{};
std::once_flag installFilter;
std::atomic_bool filterReady{};
std::atomic<uintptr_t> exeBase{};
std::atomic<DWORD> exeSize{};
struct Entry {size_t category{},event{};ULONGLONG time{};};
std::array<Entry,errorBudget> recent{};
size_t cursor{};

bool admit(std::wstring_view category,std::wstring_view eventId){
    const auto hash=std::hash<std::wstring_view>{};
    Entry next{hash(category),hash(eventId),GetTickCount64()};
    // Sliding one-minute budget. Never evict an unexpired event to admit another.
    if(cursor>=recent.size() && next.time-recent[cursor%recent.size()].time<60000)return false;
    for(size_t i=0;i<std::min(cursor,recent.size());++i){
        const auto& entry=recent[i];
        if(entry.category==next.category && entry.event==next.event && next.time-entry.time<30000)return false;
    }
    recent[cursor++%recent.size()]=next;
    return true;
}

bool ensureFolder(){
    if(folder.empty())return false;
    if(CreateDirectoryW(folder.c_str(),nullptr))return true;
    if(GetLastError()!=ERROR_ALREADY_EXISTS)return false;
    auto attrs=GetFileAttributesW(folder.c_str());
    return attrs!=INVALID_FILE_ATTRIBUTES && (attrs&FILE_ATTRIBUTE_DIRECTORY) && !(attrs&FILE_ATTRIBUTE_REPARSE_POINT);
}
void closeWriter() noexcept {
    if(writer){FlushFileBuffers(writer.get());writer.close();}
}
// Only the normal writer retires handles. Sequentially consistent exchange
// and reader pinning ensure that a late reader can only borrow the successor.
void publish(Destination* next) noexcept {
    if(auto old=current.exchange(next)){
        while(inFlight.load())SwitchToThread();
        if(old->crashHandle)CloseHandle(old->crashHandle);
    }
}
bool append(HANDLE file,const char* bytes,DWORD size) noexcept {
    DWORD done{};
    // Each synchronous write targets EOF atomically, even across the two
    // independent handles. GENERIC_WRITE also permits FlushFileBuffers.
    OVERLAPPED end{};
    end.Offset=end.OffsetHigh=MAXDWORD;
    return WriteFile(file,bytes,size,&done,&end) && done==size;
}
// No CRT formatting, heap or logger lock on the faulting thread.
LONG WINAPI crash(EXCEPTION_POINTERS* fault) noexcept {
    // SetUnhandledExceptionFilter publishes this entry point before it returns
    // the original filter to the installing thread.
    const DWORD tid=GetCurrentThreadId();
    if(!filterReady.load(std::memory_order_acquire)){
        if(tid==installerTid.load(std::memory_order_acquire))return EXCEPTION_CONTINUE_SEARCH;
        for(unsigned i=0;i<1000 && !filterReady.load(std::memory_order_acquire);++i)YieldProcessor();
        if(!filterReady.load(std::memory_order_acquire))return EXCEPTION_CONTINUE_SEARCH;
    }
    // Check every slot before claiming one. An earlier slot may have become
    // free while this thread was inside the chained filter.
    for(auto& slot:activeTids)if(slot.load(std::memory_order_acquire)==tid)return EXCEPTION_CONTINUE_SEARCH;
    struct ActiveCall {
        std::atomic<DWORD>* slot{};
        ~ActiveCall(){if(slot)slot->store(0,std::memory_order_release);}
    } active;
    for(auto& slot:activeTids){
        DWORD empty=0;
        if(slot.compare_exchange_strong(empty,tid)){
            active.slot=&slot;
            break;
        }
    }
    // Never call third-party code without a recursion guard.
    if(!active.slot)return EXCEPTION_CONTINUE_SEARCH;
    auto chain=previous.load(std::memory_order_acquire);
    if(!crashEnabled.load(std::memory_order_acquire))
        return chain?chain(fault):EXCEPTION_CONTINUE_SEARCH;

    inFlight.fetch_add(1);
    auto target=crashEnabled.load(std::memory_order_acquire)?current.load():nullptr;
    if(target && target->crashHandle && fault && fault->ExceptionRecord){
        char line[]="0000-00-00T00:00:00.000 ERROR [crash] code=0x00000000 EXE_RVA=0x0000000000000000\r\n";
        auto digits=[](char* dest,unsigned width,ULONG64 value,unsigned base=10){
            while(width){dest[--width]="0123456789ABCDEF"[value%base];value/=base;}
        };
        SYSTEMTIME t{};
        GetLocalTime(&t);
        digits(line,4,t.wYear);digits(line+5,2,t.wMonth);digits(line+8,2,t.wDay);
        digits(line+11,2,t.wHour);digits(line+14,2,t.wMinute);digits(line+17,2,t.wSecond);
        digits(line+20,3,t.wMilliseconds);
        auto record=fault->ExceptionRecord;
        digits(line+45,8,record->ExceptionCode,16);
        auto pc=reinterpret_cast<DWORD64>(record->ExceptionAddress);
        const auto base=exeBase.load();
        DWORD length=sizeof(line)-1;
        if(pc>=base && pc-base<exeSize.load()){
            digits(line+64,16,pc-base,16);
        }else{
            constexpr char outside[]="FAULT=OUTSIDE_EXE\r\n";
            constexpr DWORD offset=54;
            for(DWORD i=0;i<sizeof(outside)-1;++i)line[offset+i]=outside[i];
            length=offset+sizeof(outside)-1;
        }
        if(target->reserve(length)){
            append(target->crashHandle,line,length);
            FlushFileBuffers(target->crashHandle);
        }
    }
    // Never hold a file pin across third-party code that may itself log or stop.
    inFlight.fetch_sub(1);
    return chain?chain(fault):EXCEPTION_CONTINUE_SEARCH;
}
std::string lineFor(Level level,std::wstring_view category,Str message){
    SYSTEMTIME t{};
    GetLocalTime(&t);
    constexpr const wchar_t* levels[]{L"INFO",L"WARN",L"ERROR"};
    if(message.size()>4096)message.resize(4096);
    for(auto& c:message)if(c<L' ')c=L' ';
    return utf(std::format(L"{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03} {} [{}] {}\r\n",
        t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,
        levels[size_t(level)],category,message));
}
bool openFile(bool withCrash){
    if(writer)return true;
    if(!ensureFolder())return false;
    auto path=folder/L"overlay.log";
    constexpr DWORD attrs=FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT;
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,share,nullptr,OPEN_ALWAYS,attrs,nullptr);
    if(file==INVALID_HANDLE_VALUE)return false;
    writer.attach(file);
    LARGE_INTEGER size{};
    if(!GetFileSizeEx(file,&size)){closeWriter();return false;}
    auto next=current.load()==&slots[0]?&slots[1]:&slots[0];
    next->remaining=size.QuadPart>=limit?0:limit-DWORD(size.QuadPart);
    next->crashHandle=nullptr;
    if(withCrash){
        auto handle=CreateFileW(path.c_str(),GENERIC_WRITE,share,nullptr,OPEN_EXISTING,attrs|FILE_FLAG_WRITE_THROUGH,nullptr);
        if(handle==INVALID_HANDLE_VALUE){closeWriter();return false;}
        next->crashHandle=handle;
    }
    publish(next);
    return true;
}
bool rotate(const wchar_t* name,const wchar_t* backup){
    return MoveFileExW((folder/name).c_str(),(folder/backup).c_str(),MOVEFILE_REPLACE_EXISTING) ||
           GetLastError()==ERROR_FILE_NOT_FOUND;
}
}

std::wstring_view detail(std::wstring_view message) noexcept {
    // Engine errors can contain entire input strings. Return only recognized
    // constants, never a substring of arbitrary free-form text.
    constexpr std::wstring_view known[]{
        L"Missing OCR runtime",L"Incomplete OCR library",L"No matching GPU",L"GPU session unavailable",
        L"Invalid OCR bounds",L"Invalid OCR output",L"Invalid capture size",L"Desktop capture failed",
        L"DIB allocation failed",L"DEVICE_REMOVED",L"DEVICE_HUNG",L"DEVICE_RESET",
        L"DXGI_ERROR_DEVICE_REMOVED",L"DXGI_ERROR_DEVICE_HUNG",L"DXGI_ERROR_DEVICE_RESET",
        L"Cannot own server job",L"Server start failed"
    };
    for(auto token:known)if(message==token)return token;
    if(message.size()==10 && message.starts_with(L"0x") &&
       message.find_first_not_of(L"0123456789abcdefABCDEF",2)==message.npos)return message;
    return L"[redacted]";
}
void exception(std::wstring_view category,std::wstring_view operation) noexcept {
    try {throw;}
    catch(const winrt::hresult_error& e){error(category,L"{} failed HRESULT=0x{:08X}",operation,DWORD(e.code().value));}
    catch(const std::system_error& e){error(category,L"{} failed code={}",operation,e.code().value());}
    catch(...){error(category,L"{} failed",operation);}
}
void start(const Path& base,HINSTANCE instance) noexcept {
    try {
        std::lock_guard lock(guard);
        if(rotationOwner)return;
        folder=base/L"logs";
        if(!ensureFolder())return;
        // The exclusive open, not the presence of the file, owns rotation
        // across sessions. Leave the hidden file in place for the next open.
        auto owner=CreateFileW((folder/L".owner.lock").c_str(),GENERIC_WRITE,0,nullptr,
                               OPEN_ALWAYS,FILE_ATTRIBUTE_HIDDEN,nullptr);
        if(owner==INVALID_HANDLE_VALUE)return;
        rotationOwner.attach(owner);
        cursor=0;
        if(instance){
            openFile(true);
            std::call_once(installFilter,[]{
                const auto image=reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
                const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
                const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(image+dos->e_lfanew);
                exeBase=reinterpret_cast<uintptr_t>(image);
                exeSize=nt->OptionalHeader.SizeOfImage;
                installerTid.store(GetCurrentThreadId(),std::memory_order_release);
                previous.store(SetUnhandledExceptionFilter(crash),std::memory_order_release);
                filterReady.store(true,std::memory_order_release);
            });
            crashEnabled.store(true,std::memory_order_release);
        }
    } catch(...) {}
}
bool flush() noexcept {
    try {
        std::lock_guard lock(guard);
        auto target=current.load();
        return writer && FlushFileBuffers(writer.get()) &&
               (!target || !target->crashHandle || FlushFileBuffers(target->crashHandle));
    } catch(...) {return false;}
}
void stop() noexcept {
    try {
        std::lock_guard lock(guard);
        // Leave any subsequently installed filter alone. Our entry point
        // remains a forwarding-only link in the process-wide chain.
        crashEnabled.store(false,std::memory_order_release);
        publish(nullptr);
        closeWriter();
        rotationOwner.close();
        folder.clear();
    } catch(...) {}
}
void write(Level level,std::wstring_view category,Str message,std::wstring_view eventId) noexcept {
    try {
        std::lock_guard lock(guard);
        if(!rotationOwner)return;
        if(level!=Level::info && !admit(category,eventId))return;
        auto line=lineFor(level,category,std::move(message));
        bool withCrash=crashEnabled.load();
        if(!openFile(withCrash))return;
        // Reserve space for a recoverable exception followed by a fatal one.
        DWORD bytes=DWORD(line.size()),margin=withCrash?256u:0u;
        if(!current.load()->reserve(bytes,margin)){
            // Both handles share deletion. A blocked rename must keep the
            // original destination and its live crash reservations intact.
            if(!rotate(L"overlay.log",L"overlay.prev.log"))return;
            closeWriter();
            if(!openFile(withCrash) || !current.load()->reserve(bytes,margin))return;
        }
        if(!append(writer.get(),line.data(),bytes)){
            // Drain pins before a later reopen resamples this same file.
            publish(nullptr);
            closeWriter();
        }
    } catch(...) {}
}
winrt::handle serverOutput(std::wstring_view summary) noexcept {
    try {
        std::lock_guard lock(guard);
        if(!rotationOwner || !ensureFolder() || !rotate(L"server.log",L"server.prev.log"))return {};
        SECURITY_ATTRIBUTES attrs{sizeof(attrs),nullptr,TRUE};
        HANDLE raw=CreateFileW((folder/L"server.log").c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                               &attrs,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(raw==INVALID_HANDLE_VALUE)return {};
        winrt::handle file(raw);
        auto line=lineFor(Level::info,L"server",Str(summary));
        DWORD done{};
        if(!WriteFile(raw,line.data(),DWORD(line.size()),&done,nullptr) || done!=line.size())return {};
        return file;
    } catch(...) {return {};}
}
bool openFolder(HWND owner) noexcept {
    try {
        Path path;
        {
            std::lock_guard lock(guard);
            if(!ensureFolder())return false;
            path=folder;
        }
        SHELLEXECUTEINFOW op{};
        op.cbSize=sizeof(op);op.fMask=SEE_MASK_FLAG_NO_UI;op.hwnd=owner;
        op.lpVerb=L"open";op.lpFile=path.c_str();op.nShow=SW_SHOWNORMAL;
        return ShellExecuteExW(&op)!=FALSE;
    } catch(...) {return false;}
}
bool excludeFromCapture(HWND window,const wchar_t* name) noexcept {
    DWORD actual{};
    bool verified=SetWindowDisplayAffinity(window,WDA_EXCLUDEFROMCAPTURE) && GetWindowDisplayAffinity(window,&actual);
    if(verified && actual==WDA_EXCLUDEFROMCAPTURE)return true;
    auto code=verified?ERROR_INVALID_DATA:GetLastError();
    error(L"window",L"{} capture exclusion failed affinity=0x{:X} win32={}",name,actual,code);
    SetLastError(code?code:ERROR_INVALID_DATA);
    return false;
}
}
