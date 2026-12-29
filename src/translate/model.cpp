#include "hud_geometry.h"
#include "config.h"
#include "endpoint_policy.h"
#include "ocr.h"
#include "cache.h"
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
    if(bytes.empty())return {};
    int length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0);
    require(length>0,"Invalid UTF-8");
    Str s(length,L'\0');
    require(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),s.data(),length)==length,"Invalid UTF-8");
    return s;
}
Str readFile(const Path& f){return decodeUtf8(readBytes(f));}
void saveFile(const Path& file,std::wstring_view s){
    auto tmp=file;tmp+=L".tmp";
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
    out<<utf(s);out.close();
    require(out.good() && MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH),"File save failed");
}
Str trim(Str s){
    auto a=s.find_first_not_of(L" \t\r\n　");
    return a==Str::npos?L"":s.substr(a,s.find_last_not_of(L" \t\r\n　")-a+1);
}
std::atomic_uint glossaryVersion=1;
namespace {
std::mutex glossaryLock;
Path configuredFile=glossary;
std::optional<Path> activeFile;
}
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
Rect viewport(int w,int h){
    int a=std::min(w,int(std::round(h*16./9))),b=std::min(h,int(std::round(w*9./16)));
    return {(w-a)/2,(h-b)/2,a,b};
}
Rect Roi::pixels(Rect r)const{
    int l=int(std::round(x*r.w)),t=int(std::round(y*r.h));
    Rect result{r.x+l,r.y+t,int(std::round((x+w)*r.w))-l,int(std::round((y+h)*r.h))-t};
    require(result.w>0 && result.h>0 && l>=0 && t>=0 && result.right()<=r.right() && result.bottom()<=r.bottom(),"ROI outside image or smaller than a pixel");
    return result;
}
Roi Roi::ratio(Rect b,Rect v){return {double(b.x-v.x)/v.w,double(b.y-v.y)/v.h,double(b.w)/v.w,double(b.h)/v.h};}
JsonObject Roi::json()const{
    JsonObject o;num(o,L"x",x);num(o,L"y",y);num(o,L"w",w);num(o,L"h",h);return o;
}

Config Config::layout(bool letterbox,bool film)const{
    Config c=*this;
    if(cinematic && film){
        c.subtitles=true;c.choices=false;c.episode=false;
        c.regions[1]={.14,.839,.72,.11};
    }else if(cinematic && letterbox){
        for(int i=0;i<2;++i)c.regions[i].y=std::max(0.,regions[i].y-cinemaShift);
    }
    return c;
}
void Config::load(const Path& f){
    if(!fs::exists(f))return;
    auto o=JsonObject::Parse(readFile(f));
    for(int i=0;i<4;++i){
        auto a=o.GetNamedObject(names[i],regions[i].json());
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
    for(auto candidate:{Local,OpenAiCompat,DeepL,AzureTranslator,GoogleTranslate,RemotePlamo})
        if(key==providerKey(candidate))provider=candidate;
    if(provider==Unconfigured)translationIssue=L"알 수 없는 번역 서비스입니다. 외부 API / 서버에서 다시 선택하세요.";
    externalEndpoint=str(o,L"external_endpoint");
    externalModel=str(o,L"external_model");
    if(provider==OpenAiCompat){
        if(externalEndpoint.empty())externalEndpoint=defaultChatUrl;
        if(externalModel.empty())externalModel=defaultChatModel;
    }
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
    if(keys.size()==6)keys+=L'A';
    require(keys.size()==7 && keys.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZ")==Str::npos,"Invalid alt_keys");
    episode=o.GetNamedBoolean(L"scan_episode_title",true);
    autoUi=o.GetNamedBoolean(L"auto_ui",false);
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
    managedPort=integer(L"managed_port",18082,1,65535);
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
    validateEndpoint(L"http://127.0.0.1:"+std::to_wstring(managedPort));
    require(!titles.empty() && !font.empty() && Path(cache).filename()==Path(cache) && cache.ends_with(L".json") &&
        _wcsicmp(cache.c_str(),L"config.json")!=0,"Invalid config");
    scale=std::clamp(o.GetNamedNumber(L"font_scale",1),.5,3.);
    opacity=std::clamp(o.GetNamedNumber(L"opacity",1),.1,1.);
    poll=int(std::clamp(o.GetNamedNumber(L"poll_ms",poll),double(defaultPollMs),2000.));
    debounce=int(std::clamp(o.GetNamedNumber(L"debounce_ms",debounce),0.,2000.));
    turns=int(std::clamp(o.GetNamedNumber(L"context_turns",4),0.,16.));
    story=o.GetNamedBoolean(L"story_auto",true);choices=o.GetNamedBoolean(L"scan_choices",false);
    original=o.GetNamedBoolean(L"original",false);always=o.GetNamedBoolean(L"keep_visible",false);
    autostart=o.GetNamedBoolean(L"auto_start_server",false);contrast=o.GetNamedBoolean(L"contrast",true);
    cinematic=o.GetNamedBoolean(L"auto_cinema",true);
    bgRefresh=int(std::clamp(std::round(o.GetNamedNumber(L"bg_refresh",1.)),0.,2.));
}
void Config::save(const Path& f)const{
    if(!translationIssue.empty())throw std::runtime_error(utf(translationIssue));
    JsonObject o;
    for(int i=0;i<4;++i)o.SetNamedValue(names[i],regions[i].json());
    flag(o,L"scan_episode_title",episode);flag(o,L"auto_ui",autoUi);
    put(o,L"titles",titles);put(o,L"class",windowClass);put(o,L"font",font);
    put(o,L"endpoint",savedEndpoint.value_or(host));put(o,L"cache",cache);put(o,L"alt_keys",keys);
    // A CLI-only local selection must survive unrelated desktop saves without
    // replacing the saved provider or retaining its encrypted key in memory.
    if(localOverride){
        if(fs::exists(f)){
            // The local session has cleared the saved service and its warning.
            // Do not rewrite a file still awaiting an explicit repair.
            Config savedConfig;
            savedConfig.load(f);
            if(!savedConfig.translationIssue.empty())throw std::runtime_error(utf(savedConfig.translationIssue));
            auto previous=JsonObject::Parse(readFile(f));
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
    num(o,L"managed_port",savedPort.value_or(managedPort));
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
bool validTranslationText(std::wstring_view text)noexcept{
    if(text.empty())return false;
    for(size_t i=0;i<text.size();++i){
        if(IS_HIGH_SURROGATE(text[i])){
            ++i;
            if(i==text.size() || !IS_LOW_SURROGATE(text[i]))return false;
        }else if(!text[i] || IS_LOW_SURROGATE(text[i]))return false;
    }
    return true;
}
Cache::Cache(Path f,size_t limit,bool readOnly):file(std::move(f)),cap(limit),writable(!readOnly){
    std::error_code ec;
    if(!fs::exists(file,ec)){if(ec)writable=false;return;}
    auto bytes=attempt([&]{return readBytes(file);});
    if(!bytes){writable=false;return;}
    auto loaded=attempt([&]{
        auto data=JsonArray::Parse(decodeUtf8(*bytes));
        for(auto v:data){
            auto row=v.GetArray();require(row.Size()==2,"Invalid cache record");
            set(Str(row.GetStringAt(0)),Str(row.GetStringAt(1)));
        }
    });
    if(!loaded){
        index.clear();rows.clear();
        if(!writable)return;
        auto backup=file;backup+=L".corrupt";
        if(fs::exists(backup,ec))backup+=L"."+std::to_wstring(GetTickCount64());
        if(ec || !CopyFileW(file.c_str(),backup.c_str(),TRUE)){writable=false;return;}
        recovered=true;
        OutputDebugStringW(L"Madodra: malformed cache preserved; rebuilding.\n");
    }
    dirty=recovered;
}
Str Cache::get(const Str& k){
    std::lock_guard lock(mutex);
    auto it=index.find(k);if(it==index.end())return {};
    rows.splice(rows.end(),rows,it->second);
    return it->second->second;
}
void Cache::set(const Str& k,const Str& v){
    // Both persisted rows and fresh translations enter the cache through set().
    if(!validTranslationText(k) || !validTranslationText(v) || trim(v).empty())return;
    std::lock_guard lock(mutex);
    if(auto it=index.find(k);it!=index.end()){
        it->second->second=v;
        rows.splice(rows.end(),rows,it->second);
    }else{
        rows.emplace_back(k,v);
        try{ index.emplace(k,std::prev(rows.end())); }
        catch(...){ rows.pop_back();throw; }
    }
    if(rows.size()>cap){index.erase(rows.front().first);rows.pop_front();}
    if(!dirty)since=Clock::now();
    dirty=true;
}
void Cache::clear(){
    require(writable,"캐시를 안전하게 읽지 못해 삭제할 수 없습니다.");
    {std::lock_guard guard(mutex);index.clear();rows.clear();dirty=true;resetRetry();}
    flush(true);
}
bool Cache::takeFailureWarning(){
    std::lock_guard lock(mutex);
    if(warnedFailure || nextRetry==Clock::time_point{})return false;
    warnedFailure=true;
    return true;
}
void Cache::flush(bool force,Clock::time_point now){
    std::lock_guard lock(mutex);
    if(!writable || !dirty || (!force && (now<nextRetry || now-since<1200ms)))return;
    try{
        JsonArray data;
        for(auto& [k,v]:rows){
            JsonArray a;a.Append(JsonValue::CreateStringValue(k));a.Append(JsonValue::CreateStringValue(v));data.Append(a);
        }
        saveFile(file,data.Stringify());
    }catch(...){
        // Even a slow failed write must leave a full interval before the next attempt.
        nextRetry=std::max(now,Clock::now())+retryDelay;
        retryDelay=std::min(60s,retryDelay*2);
        throw;
    }
    dirty=false;
    resetRetry();
}
}
