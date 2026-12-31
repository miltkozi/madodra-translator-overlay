#include "hud_geometry.h"
#include "portable/unicode.h"
#include "config.h"
#include "obs_bridge.h"
#include "core/log.h"
#include "endpoint_policy.h"
#include "ocr.h"
#include "cache.h"
#include "glossary.h"
namespace md {
Str errorText(){
    try{throw;}catch(const winrt::hresult_error& e){return Str(e.message());}
    catch(const std::exception& e){return wide(e.what());}catch(...){return L"알 수 없는 오류";}
}
static std::string readHandle(HANDLE file){
    LARGE_INTEGER size{};winrt::check_bool(GetFileSizeEx(file,&size));
    require(size.QuadPart>=0 && size.QuadPart<=INT_MAX,"Unsupported file size");
    std::string bytes(size_t(size.QuadPart),'\0');
    DWORD count{};
    winrt::check_bool(ReadFile(file,bytes.data(),DWORD(bytes.size()),&count,nullptr));
    require(count==bytes.size(),"Incomplete file read");
    return bytes;
}
static std::string readBytes(const Path& f){
    auto raw=CreateFileW(f.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(raw==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    winrt::handle file(raw);
    return readHandle(file.get());
}
Str decodeUtf8(std::string_view bytes){
    if(bytes.starts_with("\xef\xbb\xbf"))bytes.remove_prefix(3);
    return utf8ToStr(bytes);
}
Str readFile(const Path& f){return decodeUtf8(readBytes(f));}
void saveFile(const Path& file,std::wstring_view s){
    auto tmp=file;tmp+=L".tmp";
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
    out<<utf(s);out.close();
    require(out.good() && MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),"File save failed");
}
std::atomic_uint glossaryVersion=1;
namespace {
std::mutex glossaryLock;
Path configuredFile=glossary;
std::optional<Path> activeFile;
}
static GlossarySnapshot desktopGlossary() {
    static std::mutex mutex;
    static unsigned loaded=0;
    static std::shared_ptr<const GlossaryMatcher> snapshot;
    static Clock::time_point retryAt{};
    std::lock_guard lock(mutex);
    const auto version=glossaryVersion.load();
    if(version==loaded && snapshot && (retryAt==Clock::time_point{} || Clock::now()<retryAt))
        return snapshot;
    auto update=attempt([]{return std::make_shared<const GlossaryMatcher>(readFile(glossaryFile()));});
    // Never leak the previous backend's terms while the new file is unavailable.
    snapshot=update?std::move(*update):std::make_shared<const GlossaryMatcher>();
    retryAt=update?Clock::time_point{}:Clock::now()+1s;
    loaded=version;
    return snapshot;
}

void useDesktopGlossary(){setGlossaryLoader(desktopGlossary);}
Path glossaryFile(){
    std::lock_guard guard(glossaryLock);
    return activeFile?*activeFile:configuredFile;
}
void setConfiguredGlossary(Path file){
    std::lock_guard guard(glossaryLock);
    if(configuredFile==file)return;
    configuredFile=std::move(file);
    if(!activeFile)++glossaryVersion;
}
void setActiveGlossary(std::optional<Path> file){
    std::lock_guard guard(glossaryLock);
    if(activeFile==file)return;
    activeFile=std::move(file);
    ++glossaryVersion;
}
bool appendTerm(const Path& file,Str src,Str dst){
    static std::mutex appendLock;
    std::lock_guard guard(appendLock);
    src=trim(src);dst=trim(dst);
    for(auto& s:{src,dst})require(!s.empty() && s.front()!=L'#' && s.find_first_of(L"\n\r")==Str::npos &&
        s.find(L"=>")==Str::npos && s.find(L"<|")==Str::npos,"Invalid glossary entry");
    if(file==glossaryFile())fs::create_directories(file.parent_path());
    auto raw=CreateFileW(file.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(raw==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    winrt::handle handle(raw);
    Str current=decodeUtf8(readHandle(raw));
    std::wistringstream in(current);
    for(Str line;std::getline(in,line);){
        auto sep=line.find(L"=>");
        if(sep!=Str::npos && trim(line.substr(0,sep))==src)return false;
    }
    auto entry=utf((!current.empty() && current.back()!=L'\n'?L"\r\n":L"")+src+L" => "+dst+L"\r\n");
    DWORD bytes{};
    require(WriteFile(raw,entry.data(),DWORD(entry.size()),&bytes,nullptr) && bytes==entry.size(),"Glossary append failed");
    handle.close();
    if(file==glossaryFile())++glossaryVersion;
    return true;
}
static double configVersion(const JsonObject& o){
    const double version=o.HasKey(L"schema_version")?o.GetNamedNumber(L"schema_version"):0;
    require(version>=0 && std::isfinite(version) && std::trunc(version)==version,"Invalid schema version");
    return version;
}
void DesktopConfig::load(const Path& f){
    if(!fs::exists(f))return;
    auto o=JsonObject::Parse(readFile(f));
    const auto version=configVersion(o);
    for(int i=0;i<4;++i){
        auto a=o.GetNamedObject(names[i],roiJson(regions[i]));
        Roi b{a.GetNamedNumber(L"x"),a.GetNamedNumber(L"y"),a.GetNamedNumber(L"w"),a.GetNamedNumber(L"h")};
        require(b.x>=0 && b.y>=0 && b.w>=.02 && b.h>=.018 && b.x+b.w<=1.000001 && b.y+b.h<=1.000001,"Invalid ROI");
        regions[i]=b;
    }

    titles=str(o,L"titles",titles);windowClass=str(o,L"class",windowClass);
    font=str(o,L"font",font);host=str(o,L"endpoint",host);cache=str(o,L"cache",cache);keys=str(o,L"alt_keys",keys);
    localOverride=false;
    auto key=o.HasKey(L"translation_provider")?str(o,L"translation_provider"):L"local";
    using enum TranslateProvider;
    translationIssue.clear();
    provider=Unconfigured;
    for(auto candidate:{Local,OpenAiCompat,DeepL,AzureTranslator,GoogleTranslate,RemotePlamo,PfnPlamo})
        if(key==providerKey(candidate))provider=candidate;
    if(provider==Unconfigured)translationIssue=L"알 수 없는 번역 서비스입니다. 외부 API / 서버에서 다시 선택하세요.";
    externalEndpoint=str(o,L"external_endpoint");
    externalModel=str(o,L"external_model");
    applyChatDefaults(*this);
    azureRegion.clear();
    if(o.HasKey(L"azure_region") && !attempt([&]{
        auto region=Str(o.GetNamedString(L"azure_region"));
        validateAzureRegion(region);
        azureRegion=std::move(region);
    })){
        if(provider!=AzureTranslator)provider=Unconfigured;
        translationIssue=L"저장된 리전이 잘못되었습니다. 외부 API / 서버에서 설정을 수정하세요.";
    }
    apiKeyDpapi=str(o,L"api_key_dpapi");apiKeyOrigin=str(o,L"api_key_origin");
    deepLPro=o.GetNamedBoolean(L"deepl_pro",false);
    constexpr std::wstring_view letters=L"ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    // Prefer A for the new action without taking over an existing shortcut.
    if(version<schemaVersion && keys.size()==6)keys+=letters[letters.find_first_not_of(keys)];
    require(keys.size()==7 && keys.find_first_not_of(letters)==Str::npos,"Invalid alt_keys");
    episode=o.GetNamedBoolean(L"scan_episode_title",true);
    autoUi=o.GetNamedBoolean(L"auto_ui",defaultAutoUi);
    auto integer=[&](auto key,unsigned fallback,unsigned minVal,unsigned maxVal){
        auto n=o.GetNamedNumber(key,fallback);
        require(n>=minVal && n<=maxVal && std::floor(n)==n,"Invalid server setting");
        return unsigned(n);
    };
    serverSlots=integer(L"server_slots",4,1,8);
    auto backend=str(o,L"ocr_backend",L"auto");
    ocrBackend=validBackend(backend)?backend:L"auto";
    ocrModel=ocrModelChoice(str(o,L"ocr_model",L"auto")).value;
    serverCtx=integer(L"server_ctx",4096,9,INT_MAX);
    // The managed server is pinned to the same endpoint as validateEndpoint().
    if(o.HasKey(L"managed_port"))require(o.GetNamedNumber(L"managed_port")==18082,"Invalid managed port");
    managedPort=18082;
    obsOverlay=o.GetNamedBoolean(L"obs_overlay",false);
    obsPort=defaultObsPort;
    if(o.HasKey(L"obs_port")){
        auto value=o.GetNamedValue(L"obs_port");
        const double n=value.ValueType()==JsonValueType::Number?value.GetNumber():0;
        if(n>=0 && n<=65535 && std::floor(n)==n && validObsPort(unsigned(n),managedPort))obsPort=unsigned(n);
        else diag::warn(L"config",L"Invalid obs_port, using {}",defaultObsPort);
    }
    installed.reset();
    if(o.HasKey(L"translation_server")){
        auto server=o.GetNamedObject(L"translation_server");
        auto kind=str(server,L"backend"),size=str(server,L"model");
        require(kind==L"plamo3-fast" || kind==L"llama-vulkan","Unknown translation backend");
        require(size==L"8b" || size==L"2b" || size==L"0.8b","Unknown translation model");
        installed=InstalledServer{kind==L"plamo3-fast"?SetupBackend::Plamo3Fast:SetupBackend::LlamaCppVulkan,
                                  size==L"8b"?SetupModel::Eight:size==L"2b"?SetupModel::Two:SetupModel::Small,
                                  server.GetNamedBoolean(L"blackwell",false),server.GetNamedBoolean(L"draft",false)};
        require(!installed->draft || (kind==L"plamo3-fast" && size==L"8b"),"Invalid draft setting");
    }
    require(!titles.empty() && !font.empty() && Path(cache).filename()==Path(cache) && cache.ends_with(L".json") &&
        _wcsicmp(cache.c_str(),L"config.json")!=0,"Invalid config");
    scale=std::clamp(o.GetNamedNumber(L"font_scale",1),.5,3.);
    opacity=std::clamp(o.GetNamedNumber(L"opacity",1),.1,1.);
    poll=int(std::clamp(o.GetNamedNumber(L"poll_ms",poll),double(defaultPollMs),2000.));
    // Only unversioned installations used 100 ms as an implicit default.
    if(version==0 && poll==100)poll=defaultPollMs;
    debounce=int(std::clamp(o.GetNamedNumber(L"debounce_ms",debounce),0.,2000.));
    turns=int(std::clamp(o.GetNamedNumber(L"context_turns",4),0.,16.));
    story=o.GetNamedBoolean(L"story_auto",true);choices=o.GetNamedBoolean(L"scan_choices",false);
    original=o.GetNamedBoolean(L"original",false);always=o.GetNamedBoolean(L"keep_visible",false);
    autostart=o.GetNamedBoolean(L"auto_start_server",false);contrast=o.GetNamedBoolean(L"contrast",true);
    cinematic=o.GetNamedBoolean(L"auto_cinema",true);
    bgRefresh=int(std::clamp(std::round(o.GetNamedNumber(L"bg_refresh",1.)),0.,2.));
}
void DesktopConfig::save(const Path& f)const{
    if(!translationIssue.empty())throw std::runtime_error(utf(translationIssue));
    // Inspect the destination even when this instance predates a newer writer.
    JsonObject previous{nullptr};
    if(fs::exists(f)){
        previous=JsonObject::Parse(readFile(f));
        require(configVersion(previous)<=schemaVersion,"더 최신 버전의 설정 파일이므로 덮어쓸 수 없습니다.");
    }
    JsonObject o;
    num(o,L"schema_version",schemaVersion);
    for(int i=0;i<4;++i)o.SetNamedValue(names[i],roiJson(regions[i]));
    flag(o,L"scan_episode_title",episode);flag(o,L"auto_ui",autoUi);
    put(o,L"titles",titles);put(o,L"class",windowClass);put(o,L"font",font);
    put(o,L"endpoint",savedEndpoint.value_or(host));put(o,L"cache",cache);put(o,L"alt_keys",keys);
    // A CLI-only local selection must survive unrelated desktop saves without
    // replacing the saved provider or retaining its encrypted key in memory.
    if(localOverride){
        if(previous){
            // The local session has cleared the saved service and its warning.
            // Do not rewrite a file still awaiting an explicit repair.
            Config savedConfig;
            savedConfig.load(f);
            if(!savedConfig.translationIssue.empty())throw std::runtime_error(utf(savedConfig.translationIssue));
            for(auto field:{L"translation_provider",L"external_endpoint",L"external_model",
                            L"api_key_dpapi",L"api_key_origin",L"deepl_pro",L"azure_region"})
                if(previous.HasKey(field))o.SetNamedValue(field,previous.GetNamedValue(field));
        }
    }else{
        put(o,L"translation_provider",providerKey(provider));
        put(o,L"external_endpoint",externalEndpoint);put(o,L"external_model",externalModel);
        validateAzureRegion(azureRegion);
        if(!azureRegion.empty())put(o,L"azure_region",azureRegion);
        put(o,L"api_key_dpapi",apiKeyDpapi);put(o,L"api_key_origin",apiKeyOrigin);
        flag(o,L"deepl_pro",deepLPro);
    }
    require(savedPort.value_or(managedPort)==18082,"Invalid managed port");
    num(o,L"managed_port",savedPort.value_or(managedPort));
    require(validObsPort(obsPort,managedPort) && validObsPort(obsPort,savedPort.value_or(managedPort)),
            "Invalid OBS port");
    flag(o,L"obs_overlay",obsOverlay);num(o,L"obs_port",obsPort);
    num(o,L"server_slots",serverSlots);num(o,L"server_ctx",serverCtx);
    if(installed){
        JsonObject server;
        put(server,L"backend",installed->backend==SetupBackend::Plamo3Fast?L"plamo3-fast":L"llama-vulkan");
        put(server,L"model",installed->model==SetupModel::Eight?L"8b":installed->model==SetupModel::Two?L"2b":L"0.8b");
        flag(server,L"blackwell",installed->blackwell);flag(server,L"draft",installed->draft);
        o.SetNamedValue(L"translation_server",server);
    }
    put(o,L"ocr_backend",ocrBackend);put(o,L"ocr_model",ocrModel);
    
    num(o,L"font_scale",scale);num(o,L"opacity",opacity);num(o,L"poll_ms",poll);
    num(o,L"debounce_ms",debounce);num(o,L"context_turns",turns);
    flag(o,L"story_auto",story);flag(o,L"scan_choices",choices);flag(o,L"original",original);
    flag(o,L"keep_visible",always);flag(o,L"auto_start_server",autostart);flag(o,L"contrast",contrast);
    flag(o,L"auto_cinema",cinematic);
    num(o,L"bg_refresh",bgRefresh);
    saveFile(f,o.Stringify());
}
namespace {
struct MalformedCache {};

// Preflight on the same read-locked handle, before allocating a file-sized
// string or WinRT DOM. Count structure only outside escaped JSON strings.
// A compact file with millions of tiny values must also stay bounded.
std::string cacheBytes(const Path& file,size_t byteLimit,size_t entries){
    auto raw=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(raw==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    winrt::handle handle(raw);
    LARGE_INTEGER size{};
    winrt::check_bool(GetFileSizeEx(raw,&size));
    require(size.QuadPart>=0 && uint64_t(size.QuadPart)<=byteLimit,"Cache file too large");
    std::array<char,65536> chunk;
    size_t arrays=0,separators=0;
    int depth=0;
    bool quoted=false,escaped=false;
    for(auto left=size_t(size.QuadPart);left;){
        auto want=DWORD(std::min(chunk.size(),left));
        DWORD got{};
        winrt::check_bool(ReadFile(raw,chunk.data(),want,&got,nullptr));
        require(got==want,"Incomplete cache read");
        left-=got;
        for(char c:std::string_view(chunk.data(),got)){
            if(escaped){escaped=false;continue;}
            if(quoted && c=='\\'){escaped=true;continue;}
            if(c=='"'){quoted=!quoted;continue;}
            if(quoted)continue;
            // One outer array and N pairs have N+1 arrays and 2N-1 commas.
            if(c=='['){
                if(++depth>2)throw MalformedCache{};
                if(arrays++>entries)throw std::length_error("Too many cache records");
            }
            if(c==']' && --depth<0)throw MalformedCache{};
            if(c==',' && ++separators/2>=entries)throw std::length_error("Too many cache values");
            if(c=='{')throw MalformedCache{};
        }
    }
    winrt::check_bool(SetFilePointerEx(raw,{},nullptr,FILE_BEGIN));
    return readHandle(raw);
}
JsonArray parseCache(std::string_view bytes){
    Str json;
    try{json=decodeUtf8(bytes);}
    catch(const std::runtime_error&){throw MalformedCache{};}
    try{return JsonArray::Parse(json);}
    catch(const winrt::hresult_error& error){
        if(error.code()==WEB_E_INVALID_JSON_STRING || error.code()==WEB_E_INVALID_JSON_NUMBER)
            throw MalformedCache{};
        throw;
    }
}
}
Cache::Cache(Path file,size_t limit,bool readOnly):cap(limit){
    open(file,readOnly);
}
void Cache::open(const Path& file,bool readOnly){
    writable=!readOnly;
    persist=[file](const Rows& records){
        Apartment apartment;
        JsonArray data;
        for(auto& [k,v]:records){
            JsonArray a;a.Append(JsonValue::CreateStringValue(k));a.Append(JsonValue::CreateStringValue(v));data.Append(a);
        }
        saveFile(file,data.Stringify());
    };
    std::error_code ec;
    if(!fs::exists(file,ec)){if(ec)writable=false;return;}
    try{
        auto data=parseCache(cacheBytes(file,serializedLimit,cap));
        if(data.Size()>cap)throw std::length_error("Too many cache records");
        for(auto v:data){
            if(v.ValueType()!=JsonValueType::Array)throw MalformedCache{};
            auto row=v.GetArray();
            if(row.Size()!=2 || row.GetAt(0).ValueType()!=JsonValueType::String ||
               row.GetAt(1).ValueType()!=JsonValueType::String)throw MalformedCache{};
            set(Str(row.GetStringAt(0)),Str(row.GetStringAt(1)));
        }
    }catch(const MalformedCache&){
        discardRows();
        dirty=false;
        if(!writable)return;
        auto backup=file;backup+=L".corrupt";
        if(fs::exists(backup,ec))backup+=L"."+std::to_wstring(GetTickCount64());
        if(ec || !CopyFileW(file.c_str(),backup.c_str(),TRUE)){writable=false;return;}
        recovered=true;
        OutputDebugStringW(L"Madodra: malformed cache preserved; rebuilding.\n");
    }catch(...){
        // Resource limits, allocation failures and IO errors say nothing
        // about the validity of the file. Never repair or overwrite it.
        discardRows();
        writable=false;
    }
    dirty=recovered;
}
}
