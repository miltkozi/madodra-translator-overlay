#include "setup_downloader.h"
#include "core/log.h"
#include <bcrypt.h>
#include <dxgi.h>
#include <bit>
#include <format>

namespace md {
namespace {
constexpr uint64_t GiB=1ull<<30;
bool regular(const Path& path){
    auto attr=GetFileAttributesW(path.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES && !(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
}
Str environment(const wchar_t* key){
    Str value(GetEnvironmentVariableW(key,nullptr,0),0);
    auto n=GetEnvironmentVariableW(key,value.data(),DWORD(value.size()));
    if(n>=value.size())return {};
    value.resize(n);return value;
}
}
namespace setup {
// Probe headers without loading any downloaded or third-party code into the UI.
bool x64Image(const Path& file){
    if(!regular(file))return false;
    std::ifstream in(file,std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if(!in.read(reinterpret_cast<char*>(&dos),sizeof(dos)) || dos.e_magic!=IMAGE_DOS_SIGNATURE ||
       dos.e_lfanew<LONG(sizeof(dos)))return false;
    in.seekg(dos.e_lfanew);
    if(!in.read(reinterpret_cast<char*>(&nt),sizeof(nt)) || nt.Signature!=IMAGE_NT_SIGNATURE ||
       nt.FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64 || nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
       (file.extension()==L".dll")!=bool(nt.FileHeader.Characteristics&IMAGE_FILE_DLL))return false;
    auto sections=nt.FileHeader.NumberOfSections;
    if(!sections || sections>96 || nt.FileHeader.SizeOfOptionalHeader!=sizeof(nt.OptionalHeader))return false;
    std::error_code ec;
    auto size=fs::file_size(file,ec);
    if(ec)return false;
    for(unsigned i=0;i<sections;++i){
        IMAGE_SECTION_HEADER section{};
        if(!in.read(reinterpret_cast<char*>(&section),sizeof(section)) ||
           uint64_t(section.PointerToRawData)+section.SizeOfRawData>size)return false;
    }
    return true;
}
}
namespace {
using setup::x64Image;
void detectCuda(HardwareProbe& result,LUID adapter,unsigned nvidiaCount){
    // Only the OS driver is loaded into the overlay. Runtime discovery never loads DLLs.
    std::unique_ptr<std::remove_pointer_t<HMODULE>,decltype(&FreeLibrary)> lib(
        LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32),FreeLibrary);
    if(!lib)return;
    auto function=[&]<class R,class... Args>(const char* name,R(WINAPI*)(Args...)){
        return std::bit_cast<R(WINAPI*)(Args...)>(GetProcAddress(lib.get(),name));
    };
    using One=int(WINAPI*)(int*);
    auto init=function("cuInit",static_cast<int(WINAPI*)(unsigned)>(nullptr));
    auto count=function("cuDeviceGetCount",One{});
    auto version=function("cuDriverGetVersion",One{});
    auto device=function("cuDeviceGet",static_cast<int(WINAPI*)(int*,int)>(nullptr));
    auto attr=function("cuDeviceGetAttribute",static_cast<int(WINAPI*)(int*,int,int)>(nullptr));
    auto luid=function("cuDeviceGetLuid",static_cast<int(WINAPI*)(char*,unsigned*,int)>(nullptr));
    auto name=function("cuDeviceGetName",static_cast<int(WINAPI*)(char*,int,int)>(nullptr));
    int n=0;
    if(!init || !count || !version || !device || !attr || init(0) || count(&n) || version(&result.cuDriverVersion))return;
    // Hybrid/virtual display adapters can expose a different DXGI LUID.
    // In that case use an unambiguous CUDA device name, never another adapter's VRAM.
    int matches=0,fallbackMajor=0,fallbackMinor=0,fallbackOrdinal=-1;
    for(int i=0;i<n;++i){
        int id=0,major=0,minor=0;
        if(device(&id,i) || attr(&major,75,id) || attr(&minor,76,id))continue;
        LUID current{};unsigned mask{};
        if(luid && !luid(reinterpret_cast<char*>(&current),&mask,id) &&
           std::bit_cast<uint64_t>(current)==std::bit_cast<uint64_t>(adapter)){
            result.major=major;result.minor=minor;result.cudaOrdinal=i;return;
        }
        char description[256]{};
        if((name && !name(description,sizeof(description),id) && wide(description)==result.gpu) ||
           (n==1 && nvidiaCount==1)){
            ++matches;fallbackMajor=major;fallbackMinor=minor;fallbackOrdinal=i;
        }
    }
    if(matches==1){result.major=fallbackMajor;result.minor=fallbackMinor;result.cudaOrdinal=fallbackOrdinal;}
}
}

namespace setup {
bool hasCompleteVulkanRuntime(const Path& directory){
    return std::ranges::all_of(vulkanFiles,[&](auto name){return x64Image(directory/name);});
}
bool hasCompleteCuda13Runtime(const Path& directory){
    return std::ranges::all_of(cudaFiles,[&](auto name){return x64Image(directory/name);});
}
bool cudaAvailable(const Path& localRoot,const Path& fast,const Path& cudaPath,const Path& toolkitRoot){
    std::array<bool,std::size(cudaFiles)> found{};
    auto complete=[&]{return std::ranges::all_of(found,[](bool present){return present;});};
    // A partial directory may contribute DLLs only if every present sibling
    // is valid. AddDllDirectory does not guarantee a search order.
    auto collect=[&](const Path& dir){
        auto candidate=found;
        for(size_t i=0;i<candidate.size();++i){
            auto file=dir/cudaFiles[i];
            if(GetFileAttributesW(file.c_str())==INVALID_FILE_ATTRIBUTES){
                auto error=GetLastError();
                if(error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND)continue;
                return false;
            }
            if(!x64Image(file))return false;
            candidate[i]=true;
        }
        found=candidate;
        return true;
    };
    // CDLL searches beside the engine even with a complete managed CUDA_PATH.
    // Match portable_cuda.dll_folders before considering any fallback.
    auto engine=fast;
    if(!regular(fast/L"plamo3_engine.dll") && regular(fast.parent_path()/L"plamo3_engine.dll"))
        engine=fast.parent_path();
    if(!collect(engine))return false;
    if(complete() || hasCompleteCuda13Runtime(localRoot/L"bin/x64"))return true;
    std::vector<Path> dirs;
    auto toolkit=[&](const Path& path){
        if(path.is_absolute())dirs.insert(dirs.end(),{path/L"bin/x64",path/L"bin"});
    };
    toolkit(cudaPath);
    std::error_code ec;
    for(fs::directory_iterator it(toolkitRoot,ec),end;!ec && it!=end;it.increment(ec)){
        if(it->path().filename().native().starts_with(L"v") && it->is_directory(ec))toolkit(it->path());
    }
    for(const auto& dir:dirs)if(collect(dir) && complete())return true;
    return false;
}
}
Path fastDirectory(const Path& base,bool blackwell,const Path& legacy){
    auto arch=blackwell?L"blackwell":L"multi-arch";
    for(auto dir:{base/L"runtime/plamo3-fast",base/L"plamo3-fast"}){
        for(auto candidate:{dir/arch,dir})if(regular(candidate/L"plamo3-madoka.cmd"))return candidate;
    }
    // The pre-setup machine-specific build is sm_120 only.
    return blackwell?legacy:base/L"runtime/plamo3-fast"/arch;
}
static bool legacyLauncher(const Path& fast,const Path& legacy){
    std::error_code ec;
    return fast==legacy || fs::equivalent(fast/L"plamo3-madoka.cmd",legacy/L"plamo3-madoka.cmd",ec);
}
Path checkedFastDirectory(const Path& base,const InstalledServer& selected,const Path& legacy){
    require(selected.backend==SetupBackend::Plamo3Fast,"Fast 서버 설정을 확인하세요.");
    // Resolve afresh at each boundary. The architecture-specific launcher can
    // disappear between the initial probe, applying settings and starting a job.
    auto fast=fastDirectory(base,selected.blackwell,legacy);
    require(regular(fast/L"plamo3-madoka.cmd"),"Fast 실행기 plamo3-madoka.cmd를 찾을 수 없습니다.");
    require(fastSupportsModel(legacyLauncher(fast,legacy),selected.model),
            "기존 Fast 실행기는 8B 주 모델만 지원합니다. 호환 실행기를 설치하거나 Vulkan을 선택하세요.");
    return fast;
}
static bool hasCudaDependencies(const Path& base,const Path& fast){
    return setup::cudaAvailable(base/cudaDirectory,fast,environment(L"CUDA_PATH"),
        LR"(C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA)");
}
static void validateRuntime(const Path& base,const InstalledServer& selected,const Path& legacy=runtime){
    if(selected.backend==SetupBackend::LlamaCppVulkan){
        require(setup::hasCompleteVulkanRuntime(base/vulkanDirectory),
                "Vulkan 런타임 파일이 없거나 손상되었습니다. 복구 설치를 선택하세요.");
        return;
    }
    auto fast=checkedFastDirectory(base,selected,legacy);
    require(hasCudaDependencies(base,fast),"CUDA 13 DLL이 없거나 손상되었습니다. 복구 설치를 선택하세요.");
}
void applySetup(const Path& base,Config& current,const InstalledServer& selected,const Path& legacy){
    Config next=current;
    next.installed=selected;
    // The dialog's original probe may predate a multi-GB download. Validate
    // again at the persistence boundary, including when reusing a runtime.
    validateRuntime(base,selected,legacy);
    next.save(base/L"config.json");
    current=std::move(next);
}
HardwareProbe probeHardware(const Path& base){
    HardwareProbe result;
    com_ptr<IDXGIFactory1> factory;
    std::vector<DXGI_ADAPTER_DESC1> adapters;
    unsigned nvidiaCount=0;
    if(SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),factory.put_void()))){
        for(UINT i=0;;++i){
            com_ptr<IDXGIAdapter1> item;DXGI_ADAPTER_DESC1 desc{};
            if(FAILED(factory->EnumAdapters1(i,item.put())))break;
            if(FAILED(item->GetDesc1(&desc)) || (desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE))continue;
            if(desc.VendorId==0x10de)++nvidiaCount;
            adapters.push_back(desc);
        }
    }
    // Prefer the largest supported CUDA device. Retain the largest display
    // adapter for Vulkan if none can run this Fast engine.
    bool foundFast=false;
    for(const auto& desc:adapters){
        HardwareProbe candidate;
        candidate.gpu=desc.Description;candidate.vramBytes=desc.DedicatedVideoMemory;
        candidate.nvidia=desc.VendorId==0x10de;
        if(candidate.nvidia)detectCuda(candidate,desc.AdapterLuid,nvidiaCount);
        bool fast=recommendSetup(candidate).backend==SetupBackend::Plamo3Fast;
        // Keep the first adapter on a VRAM tie, including zero-VRAM devices.
        if(&desc==&adapters.front() || (fast && !foundFast) ||
           (fast==foundFast && candidate.vramBytes>result.vramBytes)){
            result=std::move(candidate);foundFast=fast;
        }
    }
    auto fast=fastDirectory(base,recommendSetup(result).blackwell);
    result.hasFastServer=regular(fast/L"plamo3-madoka.cmd");
    result.legacyFast=result.hasFastServer && legacyLauncher(fast,runtime);
    result.hasAllThreeCuda13Dlls=hasCudaDependencies(base,fast);
    result.hasLocalLlamaServer=setup::hasCompleteVulkanRuntime(base/vulkanDirectory);
    diag::info(L"setup",L"GPU={} VRAM={}MiB CUDA driver={} compute={}.{} runtime={} fast={} Vulkan runtime={}",
               result.gpu,result.vramBytes>>20,result.cuDriverVersion,result.major,result.minor,
               result.hasAllThreeCuda13Dlls,result.hasFastServer,result.hasLocalLlamaServer);
    return result;
}
SetupRecommendation recommendSetup(const HardwareProbe& hw){
    const bool supported=(hw.major==7 && hw.minor==5) ||
                         (hw.major==8 && (hw.minor==6 || hw.minor==9)) || hw.major>=12;
    bool fast=hw.nvidia && supported && hw.cuDriverVersion>=13000;
    return {fast?SetupBackend::Plamo3Fast:SetupBackend::LlamaCppVulkan,
            hw.vramBytes>=10*GiB?SetupModel::Eight:hw.vramBytes>=6*GiB?SetupModel::Two:SetupModel::Small,
            fast && hw.major==12 && hw.minor==0,fast && !hw.hasAllThreeCuda13Dlls,
            !fast && !hw.hasLocalLlamaServer,fast && hw.vramBytes>=12*GiB};
}
static Str modelName(SetupModel model){
    return Str(L"plamo-3-translate-")+(model==SetupModel::Eight?L"8b":model==SetupModel::Two?L"2b":L"0.8b");
}
Str modelRepository(SetupModel model){return L"pfnet/"+modelName(model)+L"-GGUF";}
Str modelFilename(SetupModel model){return modelName(model)+L"-Q4_K_M.gguf";}

namespace setup {
namespace {
constexpr auto vulkanFile=L"llama-b13504-bin-win-vulkan-x64.zip";
constexpr auto vulkanDigest=L"f3901a2d52d93a5f22b30925da3c676938cd695b7c7534fba349d97ea161a608";
constexpr auto vulkanMetadata=L"https://api.github.com/repos/ggml-org/llama.cpp/releases/tags/b13504";
struct Url {Str host,path;};
std::optional<Url> parseUrl(std::wstring_view url,unsigned redirects,bool modelRedirect){
    if(redirects>8 || url.size()>16384 || !url.starts_with(L"https://") ||
       url.find_first_of(L"\\#@")!=url.npos ||
       std::ranges::any_of(url,[](wchar_t c){return c<=32 || c>=127;}))return {};
    url.remove_prefix(8);
    auto end=url.find_first_of(L"/?");
    Str host(url.substr(0,end));
    if(host.ends_with(L":443"))host.resize(host.size()-4);
    for(auto& c:host)if(c>=L'A' && c<=L'Z')c+=L'a'-L'A';
    constexpr std::wstring_view allowed[]{L"huggingface.co",L"cdn-lfs.huggingface.co",L"cdn-lfs-us-1.huggingface.co",
        L"cdn-lfs-eu-1.huggingface.co",L"cas-bridge.xethub.hf.co",L"pypi.org",L"files.pythonhosted.org",
        L"api.github.com",L"github.com",L"objects.githubusercontent.com",L"release-assets.githubusercontent.com"};
    if(std::ranges::find(allowed,host)==std::end(allowed) &&
       !(modelRedirect && redirects && host==L"us.aws.cdn.hf.co"))return {};
    Str path=end==url.npos?L"/":Str(url.substr(end));
    if(path.front()!=L'/')path.insert(0,1,L'/');
    return Url{host,path};
}
void checkCancel(const std::atomic_bool& stop){require(!stop.load(),"설치를 취소했습니다.");}
void checkHash(const Str& value){
    require(value.size()==64 && value.find_first_not_of(L"0123456789abcdef")==Str::npos,"SHA-256 메타데이터 오류");
}
uint64_t exactSize(const JsonObject& object,uint64_t limit){
    auto value=object.GetNamedNumber(L"size");
    require(value>0 && value<=double(limit) && std::floor(value)==value,"배포 파일 크기 오류");
    return uint64_t(value);
}
struct HttpCloser {void operator()(HINTERNET h)const{WinHttpCloseHandle(h);}};
using Http=std::unique_ptr<void,HttpCloser>;
struct Response {Http connection,request;};
Str header(HINTERNET response,DWORD key){
    Str buffer(16385,0);DWORD bytes=DWORD(buffer.size()*sizeof(wchar_t));
    if(!WinHttpQueryHeaders(response,key,nullptr,buffer.data(),&bytes,nullptr)){
        if(GetLastError()==ERROR_WINHTTP_HEADER_NOT_FOUND)return {};
        winrt::throw_last_error();
    }
    buffer.resize(bytes/sizeof(wchar_t));return buffer;
}
Response get(HINTERNET session,Str url,const std::atomic_bool& stop,bool model=false){
    for(unsigned hop=0;;++hop){
        checkCancel(stop);
        auto u=parseUrl(url,hop,model);
        require(u.has_value(),"허용되지 않은 다운로드 주소 또는 리디렉션입니다.");
        Response r;
        r.connection.reset(WinHttpConnect(session,u->host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0));
        winrt::check_pointer(r.connection.get());
        r.request.reset(WinHttpOpenRequest(r.connection.get(),L"GET",u->path.c_str(),nullptr,nullptr,nullptr,
                                          WINHTTP_FLAG_SECURE|WINHTTP_FLAG_ESCAPE_DISABLE));
        auto req=winrt::check_pointer(r.request.get());
        DWORD disabled=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
        winrt::check_bool(WinHttpSetOption(req,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)));
        winrt::check_bool(WinHttpSendRequest(req,nullptr,0,nullptr,0,0,0));
        winrt::check_bool(WinHttpReceiveResponse(req,nullptr));
        DWORD code{},bytes=sizeof(code);
        winrt::check_bool(WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                             nullptr,&code,&bytes,nullptr));
        diag::info(L"download",L"host={} HTTP {} hop={}",u->host,code,hop);
        if(code==200)return r;
        if(code!=301 && code!=302 && code!=303 && code!=307 && code!=308)
            throw std::runtime_error("배포처 응답 HTTP "+std::to_string(code));
        url=header(req,WINHTTP_QUERY_LOCATION);
        if(url.starts_with(L"/") && !url.starts_with(L"//"))url=L"https://"+u->host+url;
    }
}
template<class Consume>
void stream(HINTERNET request,uint64_t limit,const std::atomic_bool& stop,Consume consume){
    std::vector<uint8_t> block(128*1024);
    uint64_t total=0;
    for(;;){
        checkCancel(stop);
        DWORD n{};
        winrt::check_bool(WinHttpReadData(request,block.data(),DWORD(block.size()),&n));
        checkCancel(stop);
        if(!n)break;
        total+=n;
        require(total<=limit,"다운로드 크기 제한을 초과했습니다.");
        consume(block.data(),n);
    }
}
JsonObject metadata(HINTERNET session,const Str& url,const std::atomic_bool& stop){
    auto r=get(session,url,stop);
    std::string data;
    stream(r.request.get(),4*1024*1024,stop,[&](const uint8_t* p,DWORD n){data.append(reinterpret_cast<const char*>(p),n);});
    return JsonObject::Parse(wide(data));
}
struct Sha256 {
    BCRYPT_HASH_HANDLE handle{};
    Sha256(){check_hresult(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&handle,nullptr,0,nullptr,0,0));}
    Sha256(const Sha256&)=delete;
    ~Sha256(){BCryptDestroyHash(handle);}
    void update(uint8_t* p,DWORD n){check_hresult(BCryptHashData(handle,p,n,0));}
    Str finish(){
        uint8_t digest[32]{};
        check_hresult(BCryptFinishHash(handle,digest,sizeof(digest),0));
        Str hex;
        for(auto b:digest)hex+=std::format(L"{:02x}",b);
        return hex;
    }
};
void cleanPartials(const Path& dest){
    auto prefix=dest.filename().wstring()+L".";
    auto digits=[](std::wstring_view s){return !s.empty() && s.find_first_not_of(L"0123456789")==s.npos;};
    std::error_code ec;
    for(fs::directory_iterator it(dest.parent_path(),ec),end;!ec && it!=end;it.increment(ec)){
        auto name=it->path().filename().wstring();
        if(!name.starts_with(prefix) || !name.ends_with(L".part"))continue;
        auto suffix=std::wstring_view(name).substr(prefix.size());
        if(suffix!=L"part"){
            if(suffix.size()<=5)continue;
            suffix.remove_suffix(5);
            auto split=suffix.find(L'.');
            if(split==suffix.npos || !digits(suffix.substr(0,split)) || !digits(suffix.substr(split+1)))continue;
        }
        // Live writers hold an exclusive handle. Never recurse or follow a link.
        if(regular(it->path()))DeleteFileW(it->path().c_str());
    }
}
struct Partial {
    Path path;
    winrt::handle file;
    explicit Partial(const Path& dest,bool fixed){
        if(fixed){
            path=dest.wstring()+L".part";
            auto raw=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(raw==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            file.attach(raw);return;
        }
        static std::atomic_uint64_t sequence=0;
        for(unsigned i=0;i<64;++i){
            path=dest.wstring()+std::format(L".{}.{}.part",GetCurrentProcessId(),++sequence);
            auto raw=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(raw!=INVALID_HANDLE_VALUE){file.attach(raw);return;}
            if(GetLastError()!=ERROR_FILE_EXISTS)winrt::throw_last_error();
        }
        throw std::runtime_error("임시 파일을 만들 수 없습니다.");
    }
    ~Partial(){file.close();if(!path.empty())DeleteFileW(path.c_str());}
};
}
bool allowedUrl(std::wstring_view url,unsigned redirects,bool modelFile){
    return parseUrl(url,redirects,modelFile).has_value();
}
Asset modelAsset(const JsonObject& json,SetupModel model){
    auto name=modelFilename(model),repo=modelRepository(model);
    require(str(json,L"id")==repo,"Hugging Face 모델 ID 오류");
    for(auto item:json.GetNamedArray(L"siblings")){
        auto object=item.GetObject();
        if(str(object,L"rfilename")!=name)continue;
        auto lfs=object.GetNamedObject(L"lfs");
        auto hash=str(lfs,L"sha256");checkHash(hash);
        return {L"https://huggingface.co/"+repo+L"/resolve/main/"+name,hash,exactSize(lfs,8*GiB)};
    }
    throw std::runtime_error("공식 Q4_K_M 모델을 찾지 못했습니다.");
}
Asset runtimeAsset(const JsonObject& json,Package package){
    if(package==Package::Vulkan){
        for(auto item:json.GetNamedArray(L"assets")){
            auto object=item.GetObject();
            if(str(object,L"name")!=vulkanFile)continue;
            auto url=str(object,L"browser_download_url");
            require(url==Str(L"https://github.com/ggml-org/llama.cpp/releases/download/b13504/")+vulkanFile &&
                    str(object,L"digest")==Str(L"sha256:")+vulkanDigest,"Vulkan 릴리스 SHA-256 또는 주소 오류");
            return {url,vulkanDigest,exactSize(object,GiB)};
        }
    }else{
        bool runtimePackage=package==Package::CudaRuntime;
        auto expected=runtimePackage?L"nvidia_cuda_runtime-13.5.76-py3-none-win_amd64.whl":
                                     L"nvidia_cublas-13.11.0.59-py3-none-win_amd64.whl";
        auto digest=runtimePackage?L"424d690b162ede9cfca058fb9f48a195d34cd67a424040a75fceb467b5caf9c8":
                                   L"d588500dea1bbb55139862456cfb9d869c984ffd408a28f04351a47f19eec3b0";
        for(auto item:json.GetNamedArray(L"urls")){
            auto object=item.GetObject();auto file=str(object,L"filename");
            if(file!=expected || object.GetNamedBoolean(L"yanked",false))continue;
            auto url=str(object,L"url");
            require(url.starts_with(L"https://files.pythonhosted.org/packages/") && url.ends_with(L"/"+file) &&
                    allowedUrl(url),"PyPI 패키지 주소 오류");
            auto hash=str(object.GetNamedObject(L"digests"),L"sha256");checkHash(hash);
            require(hash==digest,"NVIDIA 패키지 SHA-256 오류");
            return {url,hash,exactSize(object,GiB)};
        }
    }
    throw std::runtime_error("공식 Windows x64 런타임을 찾지 못했습니다.");
}
void receiveFile(HINTERNET response,const Path& dest,const Asset& asset,const std::atomic_bool& stop,
                 const SetupCallback& notify,const AsyncRead& read){
    if(!read)cleanPartials(dest);
    checkHash(asset.sha256);
    auto length=header(response,WINHTTP_QUERY_CONTENT_LENGTH);
    require(asset.size && asset.size<=8*GiB && (length.empty() || length==std::to_wstring(asset.size)),
            "공식 파일 크기가 일치하지 않습니다.");
    checkCancel(stop);
    Partial part(dest,bool(read));Sha256 hash;
    auto start=Clock::now();
    SetupProgress info{dest.filename().wstring(),0,asset.size};
    auto consume=[&](uint8_t* p,DWORD n){
        require(n<=asset.size-info.bytesDone,"다운로드 크기 제한을 초과했습니다.");
        DWORD written{};
        winrt::check_bool(WriteFile(part.file.get(),p,n,&written,nullptr));
        require(written==n,"파일 쓰기 실패");
        hash.update(p,n);info.bytesDone+=n;
        info.speedBps=double(info.bytesDone)*1000/std::max(ms(start),1.);
        if(notify)notify(info);
    };
    if(read){
        for(;;){
            checkCancel(stop);
            auto block=read();
            if(block.empty())break;
            consume(block.data(),DWORD(block.size()));
        }
    }else stream(response,asset.size,stop,consume);
    if(info.bytesDone!=asset.size || hash.finish()!=asset.sha256){
        diag::error(L"download",L"SHA-256 or size mismatch received={} expected={}",info.bytesDone,asset.size);
        throw std::runtime_error("SHA-256 검증에 실패했습니다.");
    }
    winrt::check_bool(FlushFileBuffers(part.file.get()));
    part.file.close();checkCancel(stop);
    winrt::check_bool(MoveFileExW(part.path.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
    part.path.clear();
}

namespace {
void ensureDirectory(const Path& dir){
    fs::create_directory(dir);
    auto attr=GetFileAttributesW(dir.c_str());
    require(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY) && !(attr&FILE_ATTRIBUTE_REPARSE_POINT),
            "설치 경로에 연결된 폴더를 사용할 수 없습니다.");
}
struct Staging {
    Path path;
    bool retain=false;
    explicit Staging(const Path& base):path(base/std::format(L".setup-{}-{}",GetCurrentProcessId(),GetTickCount64())){
        winrt::check_bool(CreateDirectoryW(path.c_str(),nullptr));
    }
    ~Staging(){if(!retain){std::error_code ec;fs::remove_all(path,ec);}}
};
bool sameModel(const Path& file,const Asset& asset,const std::atomic_bool& stop,const SetupCallback& notify){
    if(!regular(file) || fs::file_size(file)!=asset.size)return false;
    std::ifstream in(file,std::ios::binary);
    Sha256 hash;
    std::vector<uint8_t> data(256*1024);
    uint64_t done=0;
    while(done<asset.size){
        checkCancel(stop);
        in.read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size()));
        if(!in.gcount())return false;
        hash.update(data.data(),DWORD(in.gcount()));
        done+=in.gcount();
        notify({L"기존 모델 SHA-256 검사",done,asset.size});
    }
    return hash.finish()==asset.sha256;
}
}
void publishRuntime(const Path& from,const Path& to,SetupBackend backend,
                    const std::atomic_bool& cancel,const SetupCallback& notify){
    checkCancel(cancel);
    bool vulkan=backend==SetupBackend::LlamaCppVulkan;
    require(vulkan?hasCompleteVulkanRuntime(from):hasCompleteCuda13Runtime(from),
            "런타임 파일이 누락되었거나 손상되었습니다.");
    std::span<const std::string_view> manifest=vulkan?std::span<const std::string_view>(vulkanFiles):
                                                    std::span<const std::string_view>(cudaFiles);
    checkCancel(cancel);
    ensureDirectory(to);
    // Back up every previous file before touching any live path. A sharing
    // violation mid-install must not destroy a partially working installation.
    Staging backup(to);
    struct Change {Path source,target,previous;bool existed;};
    std::vector<Change> entries;
    struct CopyContext {const std::atomic_bool& stop;} context{cancel};
    auto copying=[](LARGE_INTEGER,LARGE_INTEGER,LARGE_INTEGER,LARGE_INTEGER,DWORD,DWORD,HANDLE,HANDLE,void* state)->DWORD{
        return static_cast<const CopyContext*>(state)->stop.load()?PROGRESS_CANCEL:PROGRESS_CONTINUE;
    };
    for(auto name:manifest){
        checkCancel(cancel);
        Path target=to/name,previous=backup.path/name;
        bool existed=GetFileAttributesW(target.c_str())!=INVALID_FILE_ATTRIBUTES;
        if(existed){
            require(regular(target),"런타임 대상 경로 오류");
            if(!CopyFileExW(target.c_str(),previous.c_str(),copying,&context,
                            nullptr,COPY_FILE_FAIL_IF_EXISTS)){
                auto error=GetLastError();
                checkCancel(cancel);
                winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            }
        }else if(GetLastError()!=ERROR_FILE_NOT_FOUND)winrt::throw_last_error();
        entries.push_back({from/name,target,previous,existed});
        if(notify)notify({std::format(L"런타임 백업 중 · {}/{}",entries.size(),manifest.size())});
    }
    checkCancel(cancel);
    constexpr DWORD replace=MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH;
    size_t moved=0;
    try{
        for(auto& change:entries){
            checkCancel(cancel);
            winrt::check_bool(MoveFileExW(change.source.c_str(),change.target.c_str(),replace));
            ++moved;
            if(notify)notify({std::format(L"런타임 적용 중 · {}/{}",moved,entries.size())});
        }
        checkCancel(cancel);
    }catch(...){
        // Cancellation is a rollback trigger, never a reason to interrupt
        // recovery. Report any failed restoration ahead of the original error.
        while(moved){
            auto& change=entries[--moved];
            if(!(change.existed?MoveFileExW(change.previous.c_str(),change.target.c_str(),replace):
                              DeleteFileW(change.target.c_str())))backup.retain=true;
        }
        if(backup.retain)throw std::runtime_error("런타임 복구 실패 · 백업 위치 "+utf(backup.path.wstring()));
        throw;
    }
}
}

void installSetup(const Path& base,const SetupRequest& request,const std::atomic_bool& cancel,const SetupCallback& progress) try {
    using namespace setup;
    require(request.consent,"다운로드 및 라이선스 확인 동의가 필요합니다.");
    auto server=request.server;
    bool fast=server.backend==SetupBackend::Plamo3Fast;
    require(!server.draft || (fast && server.model==SetupModel::Eight),"잘못된 드래프트 모델입니다.");
    checkCancel(cancel);
    if(fast)checkedFastDirectory(base,server);
    SetupCallback notify=progress?progress:[](const SetupProgress&){};
    Http session(WinHttpOpen(L"MadodraOverlay/1.0",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0));
    winrt::check_pointer(session.get());
    winrt::check_bool(WinHttpSetTimeouts(session.get(),5000,8000,10000,15000));
    auto download=[&](const Asset& asset,const Path& dest,bool model){
        auto file=dest.filename().wstring();
        // Asset builders have already validated these origins. Never include the redirect URL.
        std::wstring_view origin(asset.url);
        origin.remove_prefix(8);
        diag::info(L"download",L"Start host={} file={} bytes={}",origin.substr(0,origin.find(L'/')),file,asset.size);
        notify({file,0,asset.size});
        try{
            auto r=get(session.get(),asset.url,cancel,model);
            receiveFile(r.request.get(),dest,asset,cancel,notify);
            diag::info(L"download",L"Verified file={} bytes={}",file,asset.size);
        }catch(...){
            if(!cancel)diag::error(L"download",L"Failed file={}",file);
            throw;
        }
    };
    auto model=[&](SetupModel id){
        notify({L"Hugging Face · 모델 정보 확인 중"});
        auto json=metadata(session.get(),L"https://huggingface.co/api/models/"+modelRepository(id)+L"?blobs=true",cancel);
        auto asset=modelAsset(json,id);
        ensureDirectory(base/L"models");
        auto dest=base/L"models"/modelFilename(id);
        if(sameModel(dest,asset,cancel,notify))cleanPartials(dest);
        else download(asset,dest,true);
    };
    model(server.model);
    if(server.draft)model(SetupModel::Small);
    checkCancel(cancel);
    if(!request.installRuntime){
        validateRuntime(base,server);
        return;
    }
    ensureDirectory(base/L"runtime");
    Staging stage(base/L"runtime");
    Path files=stage.path/L"files";ensureDirectory(files);
    auto extract=[&](Package package,const wchar_t* url,const wchar_t* file){
        notify({L"런타임 배포 정보 확인 중"});
        auto asset=runtimeAsset(metadata(session.get(),url,cancel),package);
        download(asset,stage.path/file,false);
        notify({L"런타임 압축 해제 중"});
        extractArchive(stage.path/file,files,package,cancel);
        checkCancel(cancel);
    };
    if(fast){
        extract(Package::CudaRuntime,L"https://pypi.org/pypi/nvidia-cuda-runtime/13.5.76/json",L"cuda-runtime.whl");
        extract(Package::Cublas,L"https://pypi.org/pypi/nvidia-cublas/13.11.0.59/json",L"cublas.whl");
        // The Python fast wrapper uses CUDA_PATH/bin/x64 via os.add_dll_directory.
        Path cuda=base/cudaDirectory;
        ensureDirectory(cuda);ensureDirectory(cuda/L"bin");
        publishRuntime(files,cuda/L"bin/x64",server.backend,cancel,notify);
    }else{
        extract(Package::Vulkan,vulkanMetadata,L"llama-vulkan.zip");
        publishRuntime(files,base/vulkanDirectory,server.backend,cancel,notify);
    }
}catch(...){
    if(!cancel)diag::exception(L"setup",L"Download or installation");
    throw;
}
}
