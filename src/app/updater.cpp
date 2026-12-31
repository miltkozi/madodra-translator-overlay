#include "updater.h"
#include "core/winhttp_util.h"
#include "core/log.h"
#include <bcrypt.h>
#include <set>

namespace md {
namespace {
using View=std::wstring_view;
constexpr uint64_t zipLimit=512ull<<20,sumsLimit=64u<<10,jsonLimit=256u<<10;
constexpr View downloadPrefix=L"/miltkozi/madodra-translator-overlay/releases/download/";
constexpr auto exeName=L"MadodraOverlay.exe";
constexpr auto fastGlossary=L"runtime/plamo3-fast/glossaries/madoka_exedra.txt";
bool safeName(View value){
    return !value.empty() && value.size()<=160 && !value.starts_with('.') && !value.ends_with('.') &&
        !value.contains(L"..") && value.find_first_not_of(
            L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-")==value.npos;
}
struct Url {Str host,path;};
std::optional<Url> parseUrl(View value,unsigned hop){
    if(hop>3 || value.size()>16384 || !value.starts_with(L"https://") || value.find_first_of(L"\\@#")!=value.npos ||
       std::ranges::any_of(value,[](wchar_t c){return c<=32 || c>=127;}))return {};
    value.remove_prefix(8);
    auto slash=value.find('/');
    if(slash==value.npos)return {};
    auto host=value.substr(0,slash);
    if(host.ends_with(L":443"))host.remove_suffix(4);
    auto path=value.substr(slash);
    if(host==L"api.github.com"){
        if(hop || path!=L"/repos/miltkozi/madodra-translator-overlay/releases/latest")return {};
    }else if(host==L"github.com"){
        if(!path.starts_with(downloadPrefix))return {};
        auto tail=path.substr(downloadPrefix.size());
        auto split=tail.find('/');
        if(split==tail.npos || !safeName(tail.substr(0,split)) || !safeName(tail.substr(split+1)))return {};
    }else{
        if(!hop || (host!=L"objects.githubusercontent.com" && host!=L"release-assets.githubusercontent.com" &&
                     host!=L"github-releases.githubusercontent.com"))return {};
        auto query=path.find('?');
        auto file=path.substr(0,query);
        if(file.size()<2 || file.contains(L"..") || file.contains(L"//") || file.contains(L"/./") ||
           file.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-/")!=file.npos)return {};
        // GitHub signs CDN redirects. Keep the opaque values out of diagnostics.
        if(query!=path.npos){
            auto fields=path.substr(query+1);
            while(!fields.empty()){
                auto end=fields.find('&');
                auto pair=fields.substr(0,end);
                Str key(pair.substr(0,pair.find('=')));
                for(auto& c:key)if(c>=L'A' && c<=L'Z')c+=32;
                if(!safeName(key) || key==L"token" || key==L"access_token" || key==L"password" ||
                   key==L"user" || key==L"username" || key==L"auth" || key==L"authorization" ||
                   key==L"api_key" || key==L"api-key" || key==L"passwd" || key==L"credentials")return {};
                if(end==fields.npos)break;
                fields.remove_prefix(end+1);
            }
        }
    }
    return Url{Str(host),Str(path)};
}
Str notesSummary(View body){
    Str result;
    for(auto c:body){
        if(result.size()>=8192){
            if(IS_HIGH_SURROGATE(result.back()))result.pop_back();
            result+=L"…";break;
        }
        if(c=='\n')result+=L"\r\n";
        else if(c>=32 || c=='\t')result+=c;
    }
    return result;
}
}
std::optional<VersionNumbers> parseVersion(View text){
    if(text.starts_with('v'))text.remove_prefix(1);
    VersionNumbers result{};
    for(size_t i=0;i<result.size();++i){
        auto end=text.find('.');
        if((end==text.npos)!=(i==2))return {};
        auto digits=text.substr(0,end);
        if(digits.empty() || (digits.size()>1 && digits.front()=='0'))return {};
        for(auto c:digits){
            if(c<'0' || c>'9')return {};
            auto n=unsigned(c-'0');
            if(result[i]>(UINT_MAX-n)/10)return {};
            result[i]=result[i]*10+n;
        }
        if(end!=text.npos)text.remove_prefix(end+1);
    }
    return result;
}
bool isNewerVersion(View remote,View current){
    auto a=parseVersion(remote),b=parseVersion(current);
    return a && b && *a>*b;
}
bool allowedUpdateUrl(View url,unsigned redirects){return parseUrl(url,redirects).has_value();}
UpdateInfo parseReleaseJson(const JsonObject& json){
    auto tag=str(json,L"tag_name");
    require(!json.GetNamedBoolean(L"draft") && !json.GetNamedBoolean(L"prerelease") && parseVersion(tag),
            "정식 릴리스가 아닙니다.");
    UpdateInfo result;
    result.latestVersion=tag.starts_with('v')?tag.substr(1):tag;
    result.available=isNewerVersion(tag);
    result.notes=notesSummary(str(json,L"body"));
    result.page=str(json,L"html_url");
    require(result.page==Str(releasePage)+L"tag/"+tag,"공식 릴리스 주소가 아닙니다.");
    for(auto item:json.GetNamedArray(L"assets")){
        auto asset=item.GetObject();
        auto name=str(asset,L"name");
        bool sums=name==L"SHA256SUMS.txt";
        if(!sums && !(name.starts_with(L"MadodraOverlay-") && name.ends_with(L"-win64.zip") &&
                       name.size()>View(L"MadodraOverlay--win64.zip").size()))continue;
        auto& dest=sums?result.sums:result.zip;
        auto url=str(asset,L"browser_download_url");
        auto size=asset.GetNamedNumber(L"size");
        require(!dest.size && safeName(name) && allowedUpdateUrl(url) &&
                url==Str(releasePage)+L"download/"+tag+L"/"+name &&
                size>0 && size<=double(sums?sumsLimit:zipLimit) && size==std::floor(size),
                "배포 파일의 주소 또는 크기가 잘못되었습니다.");
        dest={url,{},uint64_t(size)};
        if(!sums)result.filename=name;
    }
    require(result.zip.size && result.sums.size,"Windows ZIP 또는 SHA256SUMS.txt가 없습니다.");
    return result;
}
Str parseSha256Sums(View text,View filename){
    Str hash;
    std::wistringstream lines{Str(text)};
    for(Str line;std::getline(lines,line);){
        if(line.ends_with('\r'))line.pop_back();
        if(line.size()<66 || (line[64]!=' ' && line[64]!='\t'))continue;
        auto start=line.find_first_not_of(L" \t",64);
        if(start==Str::npos)continue;
        if(line[start]=='*')++start;
        if(View(line).substr(start)!=filename)continue;
        require(hash.empty(),"SHA-256 항목이 중복됩니다.");
        hash=line.substr(0,64);
        require(hash.find_first_not_of(L"0123456789abcdefABCDEF")==Str::npos,"SHA-256 형식 오류");
        for(auto& c:hash)if(c>=L'A' && c<=L'F')c+=32;
    }
    require(!hash.empty(),"ZIP에 맞는 SHA-256 항목이 없습니다.");
    return hash;
}

namespace {
using Http=http::Handle;
Http session(){
    Http handle(WinHttpOpen((L"MadodraOverlay/"+Str(appVersion)).c_str(),WINHTTP_ACCESS_TYPE_NO_PROXY,
                            nullptr,nullptr,WINHTTP_FLAG_ASYNC));
    winrt::check_pointer(handle.get());
    http::secureProtocols(handle.get());
    winrt::check_bool(WinHttpSetTimeouts(handle.get(),8000,8000,8000,8000));
    return handle;
}
}
namespace update {
// Takes an unsent async request. Tests supply a local response without changing production URL policy.
Str receiveResponse(HINTERNET req,const Cancel& stop,bool metadata,const Receive& receive,Clock::time_point deadline){
    require(!stop(),"업데이트를 취소했습니다.");
    auto wait=[&](HttpState& state,DWORD status){
        state.wait(status,stop,std::min(deadline,Clock::now()+8s));
        require(Clock::now()<deadline,"업데이트 전송 시간이 초과되었습니다.");
    };
    auto accept=metadata?L"Accept: application/vnd.github+json\r\n":L"Accept: application/octet-stream\r\n";
    auto state=HttpState::startGet(req,accept,wait);
    auto code=http::status(req);
    if(!metadata && (code==301 || code==302 || code==303 || code==307 || code==308)){
        Str location(16385,0);DWORD bytes=DWORD(location.size()*sizeof(wchar_t));
        winrt::check_bool(WinHttpQueryHeaders(req,WINHTTP_QUERY_LOCATION,nullptr,location.data(),&bytes,nullptr));
        location.resize(bytes/sizeof(wchar_t));
        require(!location.empty(),"리디렉션 주소 오류");
        return location;
    }
    require(code==200,"GitHub 응답 오류 · 잠시 후 다시 확인하세요.");
    receive(req,[&]{return state->read(req,wait);});
    return {};
}
}
namespace {
void get(HINTERNET client,Str url,const Cancel& stop,Clock::duration limit,const update::Receive& receive){
    const bool metadata=url==latestRelease;
    const auto deadline=Clock::now()+limit;
    for(unsigned hop=0;;++hop){
        require(!stop() && Clock::now()<deadline,"업데이트 전송을 중지했습니다.");
        auto parsed=parseUrl(url,hop);
        require(parsed && (metadata==(parsed->host==L"api.github.com")),"허용되지 않은 업데이트 주소입니다.");
        Http connection(WinHttpConnect(client,parsed->host.c_str(),443,0));
        winrt::check_pointer(connection.get());
        Http request(WinHttpOpenRequest(connection.get(),L"GET",parsed->path.c_str(),nullptr,nullptr,nullptr,
                                        WINHTTP_FLAG_SECURE|WINHTTP_FLAG_ESCAPE_DISABLE));
        winrt::check_pointer(request.get());
        url=update::receiveResponse(request.get(),stop,metadata,receive,deadline);
        if(url.empty())return;
    }
}
}
UpdateInfo checkForUpdate(Cancel stop){
    auto client=session();
    auto fetch=[&](const Str& url,size_t limit){
        std::string text;
        get(client.get(),url,stop,30s,[&](HINTERNET,const setup::AsyncRead& read){
            for(;;){
                auto block=read();
                if(block.empty())break;
                require(block.size()<=limit-text.size(),"업데이트 정보 크기 초과");
                text.append(reinterpret_cast<const char*>(block.data()),block.size());
            }
        });
        require(url==latestRelease || text.size()==limit,"SHA256SUMS.txt 크기가 일치하지 않습니다.");
        return wide(text);
    };
    auto info=parseReleaseJson(JsonObject::Parse(fetch(latestRelease,jsonLimit)));
    if(info.available)info.zip.sha256=parseSha256Sums(fetch(info.sums.url,size_t(info.sums.size)),info.filename);
    return info;
}

Str mergeGlossaryText(const Str& official,const Str& previous,Str* conflicts){
    std::map<Str,Str> translations;
    std::set<Str> comments,seenOld;
    Str result;
    if(conflicts)conflicts->clear();
    bool cast=false;
    auto append=[&](const Str& text,bool old){
        std::wistringstream lines(text);
        // A section is state in GlossaryMatcher, not a deduplicable comment.
        // Emit its header only when carrying over content from that section.
        Str section;
        if(old && cast)section=L"# === 추가 용어 ===";
        for(Str line;std::getline(lines,line);){
            if(line.ends_with('\r'))line.pop_back();
            auto clean=trim(line);
            if(line.starts_with(L"# ===")){
                if(old){section=line;continue;}
                cast=line.contains(L"등장인물");
            }else if(clean.starts_with('#')){
                if(!comments.insert(clean).second && old)continue;
            }else{
                auto pos=clean.find(L"=>");
                auto source=pos==Str::npos?Str{}:trim(clean.substr(0,pos));
                auto dest=pos==Str::npos?Str{}:trim(clean.substr(pos+2));
                if(!source.empty() && !dest.empty() && !source.contains(L"<|") && !dest.contains(L"<|")){
                    if(old && !seenOld.insert(source).second)continue;
                    auto [it,added]=translations.emplace(source,dest);
                    if(!added){
                        if(old && conflicts && it->second!=dest)*conflicts+=line+L"\r\n";
                        continue;
                    }
                }else if(old)continue;
            }
            if(!section.empty()){result+=section+L"\r\n";section.clear();}
            result+=line+L"\r\n";
        }
    };
    append(official,false);append(previous,true);
    return result;
}

namespace {
constexpr auto stageName=L"update_staging",backupName=L"update_backup";
constexpr auto marker=L".madodra-update",markerTmp=L".madodra-update.tmp",transactionName=L"transaction";
constexpr auto approvalFence=L"awaiting-approval";
constexpr View stageToken=L"madodra-staging-v1\n",completedToken=L"madodra-complete-v1\n";
constexpr auto conflictName=L"madoka_exedra.conflicts.txt";
bool existsPlain(const Path& path,bool directory){
    auto flags=GetFileAttributesW(path.c_str());
    if(flags==INVALID_FILE_ATTRIBUTES){
        if(GetLastError()==ERROR_FILE_NOT_FOUND || GetLastError()==ERROR_PATH_NOT_FOUND)return false;
        winrt::throw_last_error();
    }
    require(!(flags&FILE_ATTRIBUTE_REPARSE_POINT) && bool(flags&FILE_ATTRIBUTE_DIRECTORY)==directory,
            "업데이트 경로가 잘못되었거나 연결된 폴더입니다.");
    return true;
}
void checkRoot(const Path& base){
    require(base.is_absolute() && base!=base.root_path() && base==base.lexically_normal() &&
            existsPlain(base,true) && fs::canonical(base)==base,"업데이트 대상 경로 오류");
}
Str eventToken(){
    std::array<UCHAR,16> bytes{};
    check_hresult(BCryptGenRandom(nullptr,bytes.data(),DWORD(bytes.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    Str token;
    for(auto n:bytes)token+=std::format(L"{:02x}",n);
    return token;
}
void createPrivateDirectory(const Path& dir){
    winrt::check_bool(CreateDirectoryW(dir.c_str(),nullptr));
}
void writeNew(const Path& path,View text,decltype(&FlushFileBuffers) flush=FlushFileBuffers){
    auto data=utf(text);
    auto file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    winrt::handle handle(file);
    DWORD written{};
    winrt::check_bool(WriteFile(file,data.data(),DWORD(data.size()),&written,nullptr));
    require(written==data.size() && flush(file),"업데이트 파일 저장 실패");
}
bool tokenMatches(const Path& dir,View expected){
    const auto file=dir/marker;
    return existsPlain(file,false) && fs::file_size(file)==expected.size() && readFile(file)==expected;
}
bool legacyStage(const Path& dir){
    // Older downloaders wrote an empty ownership flag at the staging root.
    // It is never evidence of a completed transaction.
    return dir.filename()==stageName && existsPlain(dir/marker,false) && fs::file_size(dir/marker)==0;
}
bool ownedStage(const Path& dir){return tokenMatches(dir,stageToken) || legacyStage(dir);}
bool completeTransaction(const Path& dir){
    return !existsPlain(dir/approvalFence,false) && tokenMatches(dir,completedToken);
}
void publishMarker(const Path& dir,View token,decltype(&FlushFileBuffers) flush=FlushFileBuffers,
                   const std::function<void(const Path&)>& beforePublish={}){
    auto tmp=dir/markerTmp;
    if(existsPlain(tmp,false))winrt::check_bool(DeleteFileW(tmp.c_str()));
    try{
        writeNew(tmp,token,flush);
        if(beforePublish)beforePublish(tmp);
        winrt::check_bool(MoveFileExW(tmp.c_str(),(dir/marker).c_str(),
                                     MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
    }catch(...){
        DeleteFileW(tmp.c_str());
        throw;
    }
}
// Serialize ownership of this one random name, not the whole installation.
// A crashed initializer releases its kernel handle automatically.
winrt::handle reserveInit(View nonce){
    auto name=Str(L"Global\\MadodraOverlay.StageInit.")+Str(nonce);
    winrt::handle lease(CreateEventW(nullptr,TRUE,FALSE,name.c_str()));
    if(GetLastError()==ERROR_ALREADY_EXISTS)return {};
    return lease;
}

// An initializer can only have created its single temporary or published
// file. Never recurse, follow a link or remove a sibling's other contents.
void discardInit(const Path& dir,bool allowPublished,bool transaction=false){
    if(!existsPlain(dir,true))return;
    Path file;
    for(const auto& entry:fs::directory_iterator(dir)){
        if(!file.empty())return;
        file=entry.path();
        if(!existsPlain(file,false))return;
        auto name=file.filename();
        if(name==(transaction?L"plan.tmp":markerTmp))continue;
        if(!allowPublished || name!=(transaction?L"replacing.txt":marker))return;
        if(!transaction && !tokenMatches(dir,stageToken))return;
    }
    if(!file.empty())winrt::check_bool(DeleteFileW(file.c_str()));
    winrt::check_bool(RemoveDirectoryW(dir.c_str()));
}

void cleanupStageStarts(const Path& stage){
    if(stage.filename()!=stageName)return;
    constexpr View prefix=L"update_staging.init.";
    for(const auto& entry:fs::directory_iterator(stage.parent_path())){
        auto name=entry.path().filename().wstring();
        if(!name.starts_with(prefix))continue;
        View suffix=View(name).substr(prefix.size());
        auto dot=suffix.find('.');
        if(!dot || dot>10 || suffix.front()=='0' ||
           suffix.substr(0,dot).find_first_not_of(L"0123456789")!=View::npos)continue;
        auto nonce=suffix.substr(dot+1);
        if(nonce.size()!=32 || nonce.find_first_not_of(L"0123456789abcdef")!=View::npos)continue;
        // Unrelated or inaccessible lookalikes cannot block a fresh update.
        if(auto lease=reserveInit(nonce))
            (void)attempt([&]{discardInit(entry.path(),true);});
    }
    // Older builds exposed the fixed path before writing its marker.
    // A published marker always belongs to the ordinary ownership checks.
    if(existsPlain(stage,true) && !existsPlain(stage/marker,false))
        discardInit(stage,false);
}

template<class Initialize>
void createFresh(const Path& dir,Initialize initialize){
    auto nonce=eventToken();
    auto lease=reserveInit(nonce);
    require(bool(lease),"업데이트 준비 폴더를 예약하지 못했습니다.");
    auto tmp=dir;
    tmp+=std::format(L".init.{}.{}",GetCurrentProcessId(),nonce);
    createPrivateDirectory(tmp);
    try{
        initialize(tmp);
        // Never replace a destination that appeared while publishing.
        winrt::check_bool(MoveFileExW(tmp.c_str(),dir.c_str(),MOVEFILE_WRITE_THROUGH));
    }catch(...){
        if(!attempt([&]{discardInit(tmp,true,dir.filename()==transactionName);}))
            diag::warn(L"update",L"Initializer cleanup deferred");
        throw;
    }
}
void finishApproval(const Path& backup){
    require(tokenMatches(backup,completedToken),"업데이트 완료 기록이 올바르지 않습니다.");
    if(existsPlain(backup/approvalFence,false))winrt::check_bool(DeleteFileW((backup/approvalFence).c_str()));
}
void completeRollback(const Path& backup){
    update::publishCompletion(backup);
    finishApproval(backup);
}
bool bundled(View path){
    // Only ship the documentation images reviewed by release-common.ps1.
    static constexpr View screenshots[]={
        L"docs/screenshots/01_story.jpg",L"docs/screenshots/02_battle_command.jpg",
        L"docs/screenshots/03_battle_skill.jpg",L"docs/screenshots/04_party_formation.jpg",
        L"docs/screenshots/05_character_profile.jpg",L"docs/screenshots/06_settings.png",
        L"docs/screenshots/07_setup.png",L"docs/screenshots/08_update.png",L"docs/screenshots/09_external.png"
    };
    if(std::ranges::find(screenshots,path)!=std::end(screenshots))return true;
    if(path.size()>=View(conflictName).size() &&
       CompareStringOrdinal(path.data()+path.size()-View(conflictName).size(),int(View(conflictName).size()),
                            conflictName,-1,TRUE)==CSTR_EQUAL)return false;
    return path==exeName || path==L"README.md" || path==L"LICENSE" || path==L"THIRD_PARTY_LICENSES.md" ||
        path==glossaryRelative || path.starts_with(L"ocr_gpu/") || path.starts_with(L"runtime/plamo3-fast/");
}
std::vector<Path> payloadFiles(const Path& payload){
    require(existsPlain(payload,true),"업데이트 파일이 없습니다.");
    std::vector<Path> files;
    uint64_t total=0;
    for(auto& entry:fs::recursive_directory_iterator(payload)){
        auto path=entry.path();
        auto flags=GetFileAttributesW(path.c_str());
        require(flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_REPARSE_POINT),"업데이트 경로 오류");
        require(safeName(path.filename().native()),"업데이트 파일 이름 오류");
        if(flags&FILE_ATTRIBUTE_DIRECTORY)continue;
        auto relative=path.lexically_relative(payload);
        auto size=entry.file_size();
        require(size<=(1ull<<30)-total && files.size()<4096,"업데이트 파일 크기 초과");
        total+=size;
        if(bundled(relative.generic_wstring()))files.push_back(relative);
        else if(!relative.has_parent_path()){
            auto extension=relative.extension().wstring();
            for(auto& c:extension)if(c>=L'A' && c<=L'Z')c+=32;
            require(extension!=L".dll" && extension!=L".exe","예상하지 않은 실행 파일이 있습니다.");
        }
    }
    for(auto name:{exeName,L"LICENSE",L"THIRD_PARTY_LICENSES.md",L"README.md",glossaryRelative,fastGlossary,
                   L"ocr_gpu/madodra_ocr_gpu.dll",L"ocr_gpu/onnxruntime.dll",L"ocr_gpu/DirectML.dll",
                   L"runtime/plamo3-fast/plamo3-madoka.cmd",L"runtime/plamo3-fast/plamo3_engine.dll",
                   L"runtime/plamo3-fast/portable_cuda.py",L"runtime/plamo3-fast/plamo3_engine_py.py",
                   L"runtime/plamo3-fast/plamo3_tokenizer.py",L"runtime/plamo3-fast/python/python312._pth",
                   L"runtime/plamo3-fast/plamo3_server.py",L"runtime/plamo3-fast/python/python.exe"}){
        auto relative=Path(name).make_preferred();
        require(std::ranges::find(files,relative)!=files.end() && fs::file_size(payload/relative),
                "필수 업데이트 파일이 누락되었습니다.");
    }
    for(auto file:update::ocrAssets){
        auto relative=Path(file).make_preferred();
        require(std::ranges::find(files,relative)!=files.end() && fs::file_size(payload/relative),
                "필수 OCR 파일이 누락되었습니다.");
    }
    require(setup::x64Image(payload/exeName) && setup::x64Image(payload/L"ocr_gpu/madodra_ocr_gpu.dll") &&
            setup::x64Image(payload/L"runtime/plamo3-fast/plamo3_engine.dll"),
            "올바른 Windows x64 배포판이 아닙니다.");
    std::ranges::sort(files);
    auto exe=std::ranges::find(files,Path(exeName));
    // Install the recovery entry point before any resource it may have
    // to roll back, including when the original app predates journals.
    std::rotate(files.begin(),exe,exe+1);
    return files;
}
void removeOwned(const Path& dir){
    if(!existsPlain(dir,true))return;
    const bool disposable=dir.filename()==stageName?ownedStage(dir):completeTransaction(dir);
    if(!disposable)return;
    // Never recurse through junctions, even if a leftover tree has been altered.
    std::vector<Path> directories;
    for(auto& item:fs::recursive_directory_iterator(dir)){
        auto path=item.path();
        auto flags=GetFileAttributesW(path.c_str());
        require(flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_REPARSE_POINT),"업데이트 정리 경로 오류");
        if(flags&FILE_ATTRIBUTE_DIRECTORY)directories.push_back(path);
        else if(path!=dir/marker)fs::remove(path);
    }
    for(auto it=directories.rbegin();it!=directories.rend();++it)fs::remove(*it);
    fs::remove(dir/marker);fs::remove(dir);
}
winrt::handle launch(const Path& image,const Str& arguments,const Path& cwd){
    Str command=L"\""+image.wstring()+L"\" "+arguments;
    STARTUPINFOW startup{sizeof(STARTUPINFOW)};
    PROCESS_INFORMATION process{};
    winrt::check_bool(CreateProcessW(image.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,cwd.c_str(),&startup,&process));
    CloseHandle(process.hThread);
    return winrt::handle(process.hProcess);
}
}
void update::publishCompletion(const Path& directory,decltype(&FlushFileBuffers) flush){
    publishMarker(directory,completedToken,flush);
}
void cleanupUpdate(const Path& base,bool retry) noexcept{
    for(int i=0;;++i){
        try{
            checkRoot(base);
            auto backup=base/backupName;
            if(existsPlain(backup,true) && !completeTransaction(backup))return;
            auto stage=base/stageName;
            if(existsPlain(stage,true) && existsPlain(stage/transactionName,true) &&
               !completeTransaction(stage/transactionName))return;
            cleanupStageStarts(stage);
            removeOwned(backup);
            if(ownedStage(stage))removeOwned(stage/transactionName);
            removeOwned(stage);
            return;
        }catch(...){
            if(!retry || i>=30){diag::warn(L"update",L"Cleanup deferred");return;}
            Sleep(100);
        }
    }
}
void stageUpdateArchive(const Path& archive,const Path& payload,const std::atomic_bool& stop){
    require(existsPlain(archive,false) && fs::file_size(archive)<=zipLimit,"ZIP 크기 초과");
    createPrivateDirectory(payload);
    setup::extractArchive(archive,payload,setup::Package::Overlay,stop);
    payloadFiles(payload);
    require(!stop,"업데이트를 취소했습니다.");
}
void update::createStaging(const Path& stage,const std::function<void(const Path&)>& beforePublish){
    checkRoot(stage.parent_path());
    cleanupStageStarts(stage);
    createFresh(stage,[&](const Path& tmp){
        publishMarker(tmp,stageToken,FlushFileBuffers,beforePublish);
        require(tokenMatches(tmp,stageToken),"업데이트 준비 폴더 표시 오류");
    });
}
void downloadUpdate(const Path& base,const UpdateInfo& info,const std::atomic_bool& stop,const SetupCallback& notify){
    checkRoot(base);
    require(info.available && isNewerVersion(info.latestVersion) && info.zip.size && info.zip.size<=zipLimit &&
            info.zip.sha256.size()==64 && allowedUpdateUrl(info.zip.url) &&
            info.zip.url.starts_with(Str(releasePage)+L"download/"),"업데이트 정보를 다시 확인하세요.");
    cleanupUpdate(base);
    require(!existsPlain(base/backupName,true),"이전 업데이트 백업이 남아 있습니다. update_backup 폴더를 확인하세요.");
    auto stage=base/stageName,archive=stage/L"package.zip";
    update::createStaging(stage);
    try{
        auto client=session();
        get(client.get(),info.zip.url,[&]{return stop.load();},15min,[&](HINTERNET req,const setup::AsyncRead& read){
            setup::receiveFile(req,archive,info.zip,stop,notify,read);
        });
        if(notify)notify({L"SHA-256 확인 완료 · 압축 해제 중",info.zip.size,info.zip.size});
        stageUpdateArchive(archive,stage/L"payload",stop);
    }catch(...){cleanupUpdate(base);throw;}
}
winrt::handle launchUpdater(const Path& base){
    checkRoot(base);
    auto stage=base/stageName,payload=stage/L"payload";
    require(existsPlain(stage,true) && existsPlain(payload,true) && setup::x64Image(payload/exeName) &&
            existsPlain(base/exeName,false),"업데이트 경로 오류");
    JsonObject manifest;
    put(manifest,L"target",base.native());put(manifest,L"payload",payload.native());
    writeNew(stage/L"manifest.json",manifest.Stringify());
    return launch(payload/exeName,L"--apply-update \""+base.wstring()+L"\"",base);
}

namespace {
struct ReplacementStillRunning {};
[[noreturn]] void reportBackup(const Path& backup){
    throw std::runtime_error("복구가 완료되지 않았습니다. 백업을 보존해 주세요. "+utf(backup.native()));
}
constexpr auto ackPrefix=L"Local\\MadodraOverlay.UpdateAck.";
constexpr auto commitPrefix=L"Local\\MadodraOverlay.UpdateCommit.";
constexpr auto confirmedPrefix=L"Local\\MadodraOverlay.UpdateCommitConfirmed.";
constexpr auto cleanupPrefix=L"Local\\MadodraOverlay.UpdateCleanupReady.";
constexpr DWORD handshakeTimeout=15000;
void waitForChildSignal(HANDLE child,HANDLE signal,const char* error,DWORD timeout=handshakeTimeout){
    // Exit takes priority if both handles are signalled before the wait begins.
    HANDLE events[]{child,signal};
    require(WaitForMultipleObjects(DWORD(std::size(events)),events,FALSE,timeout)==WAIT_OBJECT_0+1,error);
}
winrt::handle createEvent(const Str& name){
    winrt::handle event(CreateEventW(nullptr,TRUE,FALSE,name.c_str()));
    require(event && GetLastError()!=ERROR_ALREADY_EXISTS,"업데이트 확인 이벤트를 만들지 못했습니다.");
    return event;
}
}
bool acknowledgeUpdate(const Str& token){
    winrt::handle ack(OpenEventW(EVENT_MODIFY_STATE,FALSE,(ackPrefix+token).c_str()));
    winrt::handle commit(OpenEventW(SYNCHRONIZE,FALSE,(commitPrefix+token).c_str()));
    winrt::handle confirmed(OpenEventW(EVENT_MODIFY_STATE,FALSE,(confirmedPrefix+token).c_str()));
    winrt::handle cleanup(OpenEventW(SYNCHRONIZE,FALSE,(cleanupPrefix+token).c_str()));
    require(ack && commit && confirmed && cleanup && SetEvent(ack.get()),"업데이트 시작을 확인하지 못했습니다.");
    require(WaitForSingleObject(commit.get(),handshakeTimeout)==WAIT_OBJECT_0 && SetEvent(confirmed.get()),
            "업데이트 완료를 확인하지 못했습니다.");
    // The published marker stays provisional until this child receives
    // the handoff. A failed release always leaves rollback discoverable.
    require(WaitForSingleObject(cleanup.get(),handshakeTimeout)==WAIT_OBJECT_0,
            "업데이트 거래 기록을 확인하지 못했습니다. 앱을 다시 실행하세요.");
    finishApproval(root/backupName);
    return true;
}
#include "update_journal.h"

namespace {
std::optional<Plan> pendingPlan(const Path& base){
    auto backup=base/backupName,stage=base/stageName;
    const bool active=existsPlain(backup,true);
    const bool staged=existsPlain(stage,true) && existsPlain(stage/transactionName,true);
    if(!active && !staged)return {};
    checkRoot(base);
    require(!active || !staged,"업데이트 복구 기록이 중복되었습니다.");
    if(staged){
        require(ownedStage(stage),"업데이트 준비 폴더가 잘못되었습니다.");
        backup=stage/transactionName;
    }
    if(completeTransaction(backup))return {};
    if(existsPlain(backup/journalName,false)){
        auto plan=readPlan(base,backup);
        if(plan.phase!=L"preparing"){
            if(!staged || plan.finalizing() || !existsPlain(backup/L"new/0",false))return plan;
            // Nothing was ever installed. Only the staging directory changed.
        }
    }else{
        if(!existsPlain(stage,true) || !ownedStage(stage))reportBackup(backup);
        for(const auto& entry:fs::directory_iterator(backup))
            if((entry.path().filename()!=L"plan.tmp" && entry.path().filename()!=markerTmp) ||
               !existsPlain(entry.path(),false))reportBackup(backup);
    }
    completeRollback(backup);
    cleanupUpdate(base);
    return {};
}
}
bool update::recoverInterrupted(const Path& base){
    auto plan=pendingPlan(base);
    if(!plan)return false;
    restoreTransaction(base,plan->container,*plan);
    return true;
}

bool update::beginRecovery(const Path& base){
    auto plan=pendingPlan(base);
    if(!plan)return false;
    const auto& backup=plan->container;
    if(plan->finalizing()?!existsPlain(backup/L"old/0",false):
                          existsPlain(backup/L"new"/std::to_wstring(plan->imageSlot),false)){
        // The mapped executable is still (or already) the original. A
        // completed rename was verified against the journal in readPlan.
        restoreTransaction(base,backup,*plan);
        cleanupUpdate(base);
        return false;
    }
    // The staged updater is the very same image as this replacement.
    // Reuse it so even failed launches and retries leave no helper copies.
    auto stage=base/stageName,payload=stage/L"payload",helper=payload/exeName;
    require(existsPlain(stage,true) && ownedStage(stage) && existsPlain(payload,true) &&
            existsPlain(helper,false) && setup::fileSha256(base/exeName)==setup::fileSha256(helper),
            "복구 실행 파일을 확인할 수 없습니다. update_backup을 보존하세요.");
    launch(helper,L"--recover-update",base);
    return true;
}

// The handoff owns the commit point. No fallible journal work follows
// a successful release of the replacement process.
static void applyTransaction(const Path& base,const std::function<void(const Str&)>& commitUpdate){
    checkRoot(base);
    auto stage=base/stageName,payload=stage/L"payload",backup=base/backupName;
    require(existsPlain(stage,true) && existsPlain(base/exeName,false),"설치 경로 오류");
    auto files=payloadFiles(payload);
    struct Change {Path relative;bool existed;std::optional<Str> merged;};
    std::vector<Change> changes;
    std::vector<Path> created;
    std::set<Path> planned;
    // Plan conflict files and missing parents without changing the live tree.
    for(auto& relative:files){
        Path parent;
        for(auto& part:relative.parent_path()){
            parent/=part;
            if(!existsPlain(base/parent,true) && planned.insert(parent).second)created.push_back(parent);
        }
        auto& change=changes.emplace_back(relative,existsPlain(base/relative,false),std::nullopt);
        auto source=payload/relative;
        auto name=relative.generic_wstring();
        if(change.existed && (name==glossaryRelative || name==fastGlossary)){
            require(fs::file_size(source)<=(16u<<20) && fs::file_size(base/relative)<=(16u<<20),"용어집 크기 초과");
            Str conflicts;
            change.merged=mergeGlossaryText(readFile(source),readFile(base/relative),&conflicts);
            if(!conflicts.empty()){
                auto sibling=relative.parent_path()/conflictName;
                bool existed=existsPlain(base/sibling,false);
                Str history;
                if(existed){
                    require(fs::file_size(base/sibling)<=(32u<<20),"용어집 충돌 기록 크기 초과");
                    history=readFile(base/sibling);
                    if(!history.empty() && !history.ends_with('\n'))history+=L"\r\n";
                }
                changes.emplace_back(sibling,existed,history+L"# 업데이트에서 공식 번역으로 교체된 이전 용어입니다. 필요한 번역을 복원하세요.\r\n"+conflicts);
            }
        }
    }
    Str entries;
    for(auto& dir:created)entries+=L"D "+dir.generic_wstring()+L"\n";
    for(auto& change:changes)entries+=(change.existed?L"R ":L"A ")+change.relative.generic_wstring()+L"\n";
    require(!existsPlain(backup,true) && ownedStage(stage),"업데이트 백업 경로 오류");
    const auto active=backup;
    backup=stage/transactionName;
    // A backup's ownership record is the preparing journal, never a
    // completion marker. Publish it before its fixed name becomes visible.
    createFresh(backup,[&](const Path& tmp){publishPlan(tmp,L"preparing",entries);});
    bool applying=false;
    try{
        createPrivateDirectory(backup/L"new");
        createPrivateDirectory(backup/L"dirs");
        for(size_t i=0;i<created.size();++i)createPrivateDirectory(backup/L"dirs"/std::to_wstring(i));
        entries.clear();
        for(auto& dir:created)entries+=L"D "+dir.generic_wstring()+L"\n";
        size_t slot=0;
        for(auto& change:changes){
            auto ready=backup/L"new"/std::to_wstring(slot++);
            auto previous=backup/change.relative;
            if(change.existed){
                fs::create_directories(previous.parent_path());
                winrt::check_bool(CopyFileW((base/change.relative).c_str(),previous.c_str(),TRUE));
            }
            entries+=(change.existed?L"R ":L"A ")+change.relative.generic_wstring();
            if(change.existed)entries+=L" "+fingerprint(previous);
            entries+=L"\n";
            if(change.merged)writeNew(ready,*change.merged);
            else winrt::check_bool(CopyFileW((payload/change.relative).c_str(),ready.c_str(),TRUE));
        }
        publishPlan(backup,L"applying",entries);
        require(readPlan(base,backup).imageSlot==0,"업데이트 실행 파일 교체 순서 오류");
        slot=0;
        for(auto& change:changes){
            auto ready=backup/L"new"/std::to_wstring(slot++);
            winrt::check_bool(MoveFileExW(ready.c_str(),(base/change.relative).c_str(),
                MOVEFILE_WRITE_THROUGH|(change.existed?MOVEFILE_REPLACE_EXISTING:0)));
            if(slot==1){
                // Before this point a legacy binary can discard staging.
                // After the EXE move the new binary recognizes both locations.
                applying=true;
                winrt::check_bool(MoveFileExW(backup.c_str(),active.c_str(),MOVEFILE_WRITE_THROUGH));
                backup=active;
                // Consume directory slots too, so a crash immediately after
                // the EXE swap cannot remove a folder created by the user.
                for(size_t i=0;i<created.size();++i){
                    auto dir=backup/L"dirs"/std::to_wstring(i);
                    winrt::check_bool(MoveFileExW(dir.c_str(),(base/created[i]).c_str(),MOVEFILE_WRITE_THROUGH));
                }
            }
        }
        writeNew(backup/approvalFence,L"");
        // Full backup hashing is finished before the child even launches.
        const auto verified=readPlan(base,backup);
        commitUpdate(update::journalText(verified.phase,verified.records));
    }catch(const ReplacementStillRunning&){
        reportBackup(backup);
    }catch(...){
        if(applying)restoreTransaction(base,backup,readPlan(base,backup));
        else{
            // No live move succeeded. Keep failures confined to staging.
            if(existsPlain(backup/journalName,false))readPlan(base,backup);
            completeRollback(backup);
            removeOwned(backup);
        }
        throw;
    }
}
void applyStagedUpdate(const Path& base,const std::function<void()>& restart){
    applyTransaction(base,[&](const Str&){
        if(restart)restart();
        update::publishCompletion(base/backupName);
        finishApproval(base/backupName);
    });
}
namespace {
INT_PTR CALLBACK failureDialog(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(suppressMenu(msg,wp))return TRUE;
    if(msg==WM_INITDIALOG){
        if(!diag::excludeFromCapture(h,L"update-error"))EndDialog(h,0);
        else SetDlgItemTextW(h,204,reinterpret_cast<const wchar_t*>(lp));
        return TRUE;
    }
    if(msg==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL)){EndDialog(h,0);return TRUE;}
    return FALSE;
}
}
int runUpdater(HINSTANCE instance,const Path& target,const Path& executable,const wchar_t* mutexName,BeforeCommit beforeCommit){
    winrt::handle mutex;
    bool owned=false;
    try{
        checkRoot(target);
        auto stage=target/stageName,payload=stage/L"payload",manifest=stage/L"manifest.json";
        require(existsPlain(stage,true) && existsPlain(payload,true) && ownedStage(stage) &&
                existsPlain(payload/exeName,false) && executable==payload/exeName &&
                fs::canonical(executable)==executable && existsPlain(manifest,false) && fs::file_size(manifest)<65536,
                "업데이트 실행 경로가 올바르지 않습니다.");
        auto json=JsonObject::Parse(readFile(manifest));
        require(str(json,L"target")==target.native() && str(json,L"payload")==payload.native(),"업데이트 대상이 일치하지 않습니다.");
        mutex.attach(CreateMutexW(nullptr,FALSE,mutexName));
        winrt::check_bool(bool(mutex));
        auto result=WaitForSingleObject(mutex.get(),15000);
        owned=result==WAIT_OBJECT_0 || result==WAIT_ABANDONED;
        require(owned,"앱 종료를 기다리는 시간이 초과되었습니다.");
        auto image=target/exeName;
        require(existsPlain(image,false),"기존 실행 파일이 없습니다.");
        auto until=Clock::now()+10s;
        auto waitUntilReleased=[&](const Path& file){
            for(;;){
                auto handle=CreateFileW(file.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                if(handle!=INVALID_HANDLE_VALUE){CloseHandle(handle);break;}
                require(Clock::now()<until,"기존 앱을 완전히 종료해 주세요.");
                Sleep(100);
            }
        };
        waitUntilReleased(image);
        auto gpu=target/L"ocr_gpu";
        if(existsPlain(gpu,true) && existsPlain(payload/L"ocr_gpu",true)){
            for(auto& entry:fs::directory_iterator(payload/L"ocr_gpu")){
                auto dll=gpu/entry.path().filename();
                if(dll.extension()==L".dll" && existsPlain(dll,false))waitUntilReleased(dll);
            }
        }
        const auto token=eventToken();
        auto ack=createEvent(ackPrefix+token);
        auto commit=createEvent(commitPrefix+token);
        auto confirmed=createEvent(confirmedPrefix+token);
        auto cleanup=createEvent(cleanupPrefix+token);
        winrt::handle child;
        applyTransaction(target,[&](const Str& verifiedJournal){
            auto backup=target/backupName;
            // Keep the singleton handle open during handoff, so ordinary launches
            // still take the existing-instance path even between the two owners.
            winrt::check_bool(ReleaseMutex(mutex.get()));
            owned=false;
            try{
                child=launch(image,L"--post-update-cleanup "+token,target);
                // First-use DirectML graph compilation can exceed a commit handshake.
                waitForChildSignal(child.get(),ack.get(),"새 앱이 시작되지 않아 이전 버전으로 복구합니다.",45000);
                auto inspection=beforeCommit?beforeCommit(target,child.get(),false):winrt::handle{};
                winrt::check_bool(SetEvent(commit.get()));
                waitForChildSignal(child.get(),confirmed.get(),"새 앱의 업데이트 완료 응답이 없어 이전 버전으로 복구합니다.");
                if(beforeCommit)beforeCommit(target,child.get(),true);
                // Compare only the bounded, previously verified journal on
                // this short timer. Recovery rehashes every backup on error.
                auto journal=backup/journalName;
                require(existsPlain(journal,false) && fs::file_size(journal)==verifiedJournal.size() &&
                        readFile(journal)==verifiedJournal,"업데이트 승인 중 복구 기록이 변경되었습니다.");
                auto requireLive=[&]{
                    require(WaitForSingleObject(child.get(),0)==WAIT_TIMEOUT,"승인 중 새 앱이 종료되었습니다.");
                };
                requireLive();
                update::publishCompletion(backup);
                requireLive();
                winrt::check_bool(SetEvent(cleanup.get()));
            }catch(...){
                // Only the child we just created can still be loading the new image.
                if(child && WaitForSingleObject(child.get(),0)!=WAIT_OBJECT_0){
                    TerminateProcess(child.get(),ERROR_TIMEOUT);
                    if(WaitForSingleObject(child.get(),10000)!=WAIT_OBJECT_0)throw ReplacementStillRunning{};
                }
                auto wait=WaitForSingleObject(mutex.get(),10000);
                owned=wait==WAIT_OBJECT_0 || wait==WAIT_ABANDONED;
                if(!owned)throw ReplacementStillRunning{};
                // The child has not removed approvalFence. If the provisional
                // marker is locked, recovery will retry its removal next launch.
                throw;
            }
        });
        return 0;
    }catch(...){
        auto message=L"업데이트에 실패했습니다. "+errorText();
        if(mutex){
            if(!attempt([&]{writeNew(target/stageName/L"update-error.txt",message);}))
                OutputDebugStringW(L"Cannot save update failure log");
            if(owned)ReleaseMutex(mutex.get());
        }
        OutputDebugStringW(message.c_str());
        if(instance)DialogBoxParamW(instance,MAKEINTRESOURCEW(102),nullptr,failureDialog,reinterpret_cast<LPARAM>(message.c_str()));
        return 1;
    }
}
}
