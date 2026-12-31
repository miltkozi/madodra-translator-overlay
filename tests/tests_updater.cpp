#include "tests.h"
#include "download_fixtures.h"
#include "settings_window.h"
#include "window_painter.h"
#include "update_window.h"
#include <format>

namespace md {
// Linked only into MadodraTests. Delay the staged parent's commit until the
// replacement has exhausted its real timeout, then let the normal send run.
winrt::handle testBeforeCommit(const Path& base,HANDLE child,bool confirmed){
    if(confirmed){
        if(fs::exists(base/L"delay-finalization") && WaitForSingleObject(child,22000)==WAIT_OBJECT_0 &&
           !fs::exists(base/L"update_backup/.madodra-update"))
            saveFile(base/L"exited-after-confirm",L"observed");
        return {};
    }
    if(fs::exists(base/L"lock-inspection")){
        auto raw=CreateFileW((base/L"update_backup/replacing.txt").c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
        require(raw!=INVALID_HANDLE_VALUE,"Cannot hold final inspection");
        winrt::handle held(raw);
        require(WaitForSingleObject(child,0)==WAIT_TIMEOUT,"Expected live child");
        saveFile(base/L"live-during-inspection",L"observed");
        return held;
    }
    if(!fs::exists(base/L"delay-commit"))return {};
    DWORD code{};
    auto backup=base/L"update_backup";
    if(WaitForSingleObject(child,22000)==WAIT_OBJECT_0 && GetExitCodeProcess(child,&code) && code==1 &&
       !fs::exists(backup/L".madodra-update") && readFile(backup/L"LICENSE")==L"old license" &&
       readFile(base/L"LICENSE")==L"hello")
        saveFile(base/L"exited-before-commit",L"observed");
    return {};
}
namespace {
using namespace fixtures;
constexpr auto executable=L"MadodraOverlay.exe";
constexpr auto fastTerms=L"runtime/plamo3-fast/glossaries/madoka_exedra.txt";

void metadataTests(TestSuite& suite){
    for(auto version:{L"v8.0.1",L"8.1.0",L"v9.0.0",L"8.10.22"})
        suite.test(isNewerVersion(version,L"8.0.0"),L"Newer stable version "+Str(version));
    for(auto version:{L"v8.0.0",L"v7.9.9"})suite.test(!isNewerVersion(version,L"8.0.0"),L"Same or older "+Str(version));
    for(auto version:{L"",L"v8",L"8.1",L"v8.1.2-beta.1",L"8.00.1",L"9..1",L"9.1.2.3",L"1.0.0 ",L"4294967296.1.1"})
        suite.test(!parseVersion(version),L"Reject invalid stable version "+Str(version));
    Str zip=L"MadodraOverlay-v10-win64.zip",tag=L"v10.0.0";
    auto prefix=Str(releasePage)+L"download/"+tag+L"/";
    suite.test(allowedUpdateUrl(latestRelease) && allowedUpdateUrl(prefix+zip),L"Pinned repository and release URL");
    for(auto host:{L"objects.githubusercontent.com",L"release-assets.githubusercontent.com",L"github-releases.githubusercontent.com"}){
        auto url=L"https://"+Str(host)+L":443/github-production-release-asset/abc?id=1&sig=a%2Fb";
        suite.test(!allowedUpdateUrl(url) && allowedUpdateUrl(url,1) && allowedUpdateUrl(url,3) && !allowedUpdateUrl(url,4),
                   L"Only redirected GitHub assets / "+Str(host));
    }
    for(auto url:{L"http://github.com/x",L"https://user@github.com/a",L"https://github.com/other/releases/download/v9/zip",
                  L"https://api.github.com/repos/miltkozi/madodra-translator-overlay/releases/latest?token=a",
                  L"https://github.com.evil.test/a",L"https://evil.test/a",L"https://objects.githubusercontent.com:444/a",
                  L"https://objects.githubusercontent.com/../a",L"https://objects.githubusercontent.com/%2e%2e/a",
                  L"https://objects.githubusercontent.com/a?access_token=secret",L"https://user@objects.githubusercontent.com/a"})
        suite.test(!allowedUpdateUrl(url) && !allowedUpdateUrl(url,1),L"Reject untrusted URL / "+Str(url));
    suite.test(!allowedUpdateUrl(prefix+L"../a") && !allowedUpdateUrl(prefix+zip+L"?user=u") &&
        !allowedUpdateUrl(latestRelease,1),L"Reject traversal, credentials and redirects to metadata");
    auto release=[&]{
        JsonObject json;
        flag(json,L"draft",false);flag(json,L"prerelease",false);put(json,L"tag_name",tag);
        put(json,L"html_url",Str(releasePage)+L"tag/"+tag);put(json,L"body",Str(8191,L'a')+L"🌸ok");
        JsonArray assets;
        for(auto& name:{zip,Str(L"SHA256SUMS.txt")}){
            JsonObject asset;put(asset,L"name",name);num(asset,L"size",128);
            put(asset,L"browser_download_url",prefix+name);assets.Append(asset);
        }
        json.SetNamedValue(L"assets",assets);return json;
    };
    auto info=parseReleaseJson(release());
    suite.test(info.available && info.latestVersion==L"10.0.0" && info.filename==zip &&
        info.notes.size()==8192 && info.notes.ends_with(L"…") && info.zip.sha256.empty(),L"Release identity / safe UTF-16 summary");
    for(auto key:{L"draft",L"prerelease"}){
        auto json=release();flag(json,key,true);
        suite.test(!attempt([&]{return parseReleaseJson(json);}),L"Skip "+Str(key));
    }
    for(unsigned i:{0u,1u}){
        auto json=release();json.GetNamedArray(L"assets").RemoveAt(i);
        suite.test(!attempt([&]{return parseReleaseJson(json);}),L"Missing ZIP or checksums");
        json=release();num(json.GetNamedArray(L"assets").GetObjectAt(i),L"size",i?65537:536870913);
        suite.test(!attempt([&]{return parseReleaseJson(json);}),L"Reject oversized asset");
    }
    auto json=release();
    put(json.GetNamedArray(L"assets").GetObjectAt(0),L"browser_download_url",prefix+L"another.zip");
    suite.test(!attempt([&]{return parseReleaseJson(json);}),L"Release filename must match URL");
    Str digest(64,'A'),line=digest+L"  "+zip+L"\r\n";
    suite.test(parseSha256Sums(digest+L" *other\n"+line,zip)==Str(64,'a'),L"Exact checksum and filename");
    for(auto bad:{Str(),line+line,digest+L"  "+zip+L".bak",digest.substr(1)+L"  "+zip,Str(64,'g')+L" *"+zip})
        suite.test(!attempt([&]{return parseSha256Sums(bad,zip);}),L"Reject ambiguous or invalid checksum");

    tag=L"v8.2.1";
    prefix=Str(releasePage)+L"download/"+tag+L"/";
    zip=L"MadodraOverlay-v8.2.1-win64.zip";
    Str apk=L"MadodraOverlay-v8.2.1-android.apk";
    auto dual=release();
    JsonObject android;put(android,L"name",apk);num(android,L"size",256);
    put(android,L"browser_download_url",prefix+apk);dual.GetNamedArray(L"assets").Append(android);
    auto windows=parseReleaseJson(dual);
    auto sums=Str(64,L'a')+L"  "+zip+L"\n"+Str(64,L'b')+L"  "+apk+L"\n";
    suite.test(windows.filename==zip && parseSha256Sums(sums,windows.filename)==Str(64,L'a'),
               L"Dual-platform release selects Windows ZIP and its checksum");
}
void downloadTests(TestSuite& suite,const Path& work){
    auto file=work/L"package.zip",part=work/L"package.zip.part";
    std::atomic_bool stop=false;
    uint64_t bytes=0;
    mockTransfer(file,false,stop,[&](const SetupProgress& p){
        require(fs::exists(part) && p.bytesDone>bytes && p.speedBps>0,"update progress");
        bytes=p.bytesDone;
    },true);
    suite.test(bytes==1000000 && fs::file_size(file)==bytes && !fs::exists(part),L"Async loopback / verified SHA-256");
    fs::remove(file);
    auto tamper=attempt([&]{mockTransfer(file,true,stop,{},true);});
    suite.test(!tamper && tamper.error().message.contains(L"SHA-256") && !fs::exists(file) && !fs::exists(part),
               L"Tampered download removed");
    suite.test(!attempt([&]{mockTransfer(file,false,stop,[&](auto&){stop=true;},true);}) && stop &&
        !fs::exists(part) && !fs::exists(file),L"Cancel transfer / no partial");
    stop=false;
    auto expired=attempt([&]{mockTransfer(file,false,stop,{},true,0ms);});
    suite.test(!expired && !fs::exists(part) && !fs::exists(file),L"Total transfer deadline applies even on a live connection");
    auto stage=work/L"empty-stage";
    auto marker=attempt([&]{update::createStaging(stage,[](const Path& tmp){
        saveFile(tmp,L"partial");throw std::runtime_error("marker failure");
    });});
    suite.test(!marker && !fs::exists(stage),L"Marker creation failure leaves no unowned empty stage");
    update::createStaging(stage);
    suite.test(fs::exists(stage/L".madodra-update"),L"Staging retry after marker failure");
}
void stagingTests(TestSuite& suite,const Path& work){
    auto base=work/L"stage-retry",stage=base/L"update_staging";
    fs::create_directory(base);
    auto published=stage/L".madodra-update",partial=stage/L".madodra-update.tmp";
    auto prefix=L"update_staging.init."+std::to_wstring(GetCurrentProcessId())+L".";
    Path building;
    Str token;
    bool privateWrite=false;
    update::createStaging(stage,[&](const Path& file){
        building=file.parent_path();
        token=readFile(file);
        privateWrite=building.parent_path()==base && building.filename().native().starts_with(prefix) &&
                     !fs::exists(stage) && !token.empty() && file.filename()==partial.filename();
        cleanupUpdate(base);
        privateWrite&=fs::exists(file) && !fs::exists(stage);
    });
    suite.test(privateWrite && !fs::exists(building) && readFile(published)==token && !fs::exists(partial),
               L"Staging becomes visible with marker and cleanup ignores an active initializer");
    cleanupUpdate(base);
    for(bool leftover:{false,true}){
        fs::create_directory(stage);
        if(leftover)saveFile(partial,L"partial");
        update::createStaging(stage);
        suite.test(readFile(published)==token && !fs::exists(partial),
                   leftover?L"Retry replaces legacy partial-marker-only staging":L"Retry replaces empty legacy staging");
        cleanupUpdate(base);
    }
    auto orphan=[&](wchar_t digit){return base/(prefix+Str(32,digit));};
    for(auto digit:L"12345")if(digit)fs::create_directory(orphan(digit));
    saveFile(orphan('2')/partial.filename(),L"incomplete");
    saveFile(orphan('3')/published.filename(),token);
    saveFile(orphan('4')/published.filename(),L"unrecognized");
    saveFile(orphan('5')/published.filename(),token);
    saveFile(orphan('5')/L"personal.txt",L"mine");
    auto unrelated=base/L"update_staging.init.personal";
    fs::create_directory(unrelated);
    cleanupUpdate(base);
    suite.test(!fs::exists(orphan('1')) && !fs::exists(orphan('2')) && !fs::exists(orphan('3')) &&
               fs::exists(orphan('4')/published.filename()) && readFile(orphan('5')/L"personal.txt")==L"mine" &&
               fs::exists(unrelated),L"Only abandoned initializer shells with exact names and known contents are removed");

    fs::create_directory(stage);
    saveFile(stage/L"personal.txt",L"preserve");
    saveFile(partial,L"keep this too");
    cleanupUpdate(base);
    Path rejected;
    auto failed=attempt([&]{update::createStaging(stage,[&](const Path& file){rejected=file.parent_path();});});
    suite.test(!failed && !rejected.empty() && !fs::exists(rejected) && !fs::exists(published) &&
               readFile(stage/L"personal.txt")==L"preserve" && readFile(partial)==L"keep this too",
               L"Unmarked user staging survives cleanup and rename collision with no initializer leak");
}
void glossaryTests(TestSuite& suite){
    Str conflicts;
    auto merged=mergeGlossaryText(
        L"# === 등장인물 ===\n既存 => 공식\n# === 메뉴 ===\n同一 => 동일",
        L"# === 등장인물 ===\n既存 => 이전\n花咲こはる => 코하루\n# === 메뉴 ===\n同一 => 동일\n画面表示設定 => 설정",&conflicts);
    GlossaryMatcher matcher(merged);
    suite.test(matcher.speakerMatch(L"花咲こはろ")==L"花咲こはる" &&
               matcher.speakerMatch(L"画面表示設置")==L"画面表示設置",L"Retain cast and non-cast section context across repeated headers");
    suite.test(merged.contains(L"既存 => 공식") && !merged.contains(L"既存 => 이전") &&
               conflicts==L"既存 => 이전\r\n",L"Official translation wins, only differing old terms archived");
    auto unclassified=mergeGlossaryText(L"# === 등장인물 ===\n既存 => 공식",L"画面表示設定 => 설정");
    suite.test(GlossaryMatcher(unclassified).speakerMatch(L"画面表示設置")==L"画面表示設置",
        L"Unsectioned additions cannot inherit the last official cast section");
}
ZipEntry stored(std::string name,std::string data){
    unsigned crc=~0u;
    for(unsigned char c:data){
        crc^=c;
        for(int i=0;i<8;++i)crc=(crc>>1)^((crc&1)?0xedb88320u:0u);
    }
    auto size=unsigned(data.size());
    return {std::move(name),std::move(data),0,size,~crc};
}
std::string binary(const Path& path){
    std::ifstream file(path,std::ios::binary);
    require(file.good(),"missing PE fixture");
    return {std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
}
Str replacement(const Path& backup,const Path& relative){
    return L"R "+relative.generic_wstring()+L" "+std::to_wstring(fs::file_size(backup/relative))+
           L":"+setup::fileSha256(backup/relative)+L"\n";
}
void processTests(TestSuite& suite,const Path& work,const Path& payload){
    // Run the same updater and replacement entry points in the self-test binary.
    // Its hidden desktop avoids hotkeys, external requests and the user's mutex.
    wchar_t module[32768]{};
    winrt::check_bool(GetModuleFileNameW(nullptr,module,DWORD(std::size(module))));
    for(bool firstOnly:{true,false}){
        // Start a normal installed image after a crash following the EXE move.
        // The recovery helper must wait until that image is no longer mapped.
        auto base=work/(firstOnly?L"first move":L"relaunch"),backup=base/L"update_backup";
        fs::create_directory(base);
        update::createStaging(base/L"update_staging");
        auto active=backup;
        if(firstOnly)backup=base/L"update_staging/transaction";
        fs::create_directories(backup/L"new");
        fs::create_directory(base/L"update_staging/payload");
        fs::copy_file(module,base/L"update_staging/payload"/executable);
        fs::copy_file(module,base/executable);
        saveFile(backup/executable,L"old executable");
        saveFile(backup/L"LICENSE",L"old license");
        saveFile(base/L"LICENSE",firstOnly?L"old license":L"mixed");
        if(firstOnly)saveFile(backup/L"new/1",L"pending license");
        auto exeRecord=replacement(backup,executable),licenseRecord=replacement(backup,L"LICENSE");
        saveFile(backup/L"replacing.txt",update::journalText(L"applying",firstOnly?
                 exeRecord+licenseRecord:licenseRecord+exeRecord));
        backup=active;
        STARTUPINFOW startup{sizeof(STARTUPINFOW)};
        PROCESS_INFORMATION pi{};
        winrt::check_bool(CreateProcessW((base/executable).c_str(),nullptr,nullptr,nullptr,FALSE,0,
                                         nullptr,base.c_str(),&startup,&pi));
        CloseHandle(pi.hThread);
        winrt::handle child(pi.hProcess);
        auto deadline=Clock::now()+15s;
        while(!fs::exists(backup/L".madodra-update") && Clock::now()<deadline)Sleep(25);
        suite.test(WaitForSingleObject(child.get(),1000)==WAIT_OBJECT_0 &&
                   fs::exists(backup/L".madodra-update") && readFile(base/executable)==L"old executable" &&
                   readFile(base/L"LICENSE")==L"old license" && (!firstOnly || fs::exists(backup/L"new/1")),
                   firstOnly?L"First upgrade interrupted after EXE only recovers on normal launch":
                             L"Normal relaunch recovers a legacy executable-last journal");
        cleanupUpdate(base,true);
    }
    enum class Scenario { badConfig,badOcr,badCrt,inspection,lateCommit,lateFinalize,success,unknownProvider,invalidRegion };
    for(auto scenario:{Scenario::badConfig,Scenario::badOcr,Scenario::badCrt,Scenario::inspection,Scenario::lateCommit,Scenario::lateFinalize,Scenario::success,
                       Scenario::unknownProvider,Scenario::invalidRegion}){
        const bool delayed=scenario==Scenario::lateCommit;
        const bool inspection=scenario==Scenario::inspection;
        const bool lateFinalize=scenario==Scenario::lateFinalize;
        auto base=work/(lateFinalize?L"late finalization":inspection?L"final inspection":scenario==Scenario::badCrt?L"bad CRT":scenario==Scenario::badOcr?L"bad OCR":delayed?L"late commit":scenario==Scenario::success?L"ack success":
            scenario==Scenario::unknownProvider?L"unknown provider":scenario==Scenario::invalidRegion?L"invalid region":L"ack failure");
        auto stage=base/L"update_staging",backup=base/L"update_backup",next=stage/L"payload";
        fs::create_directory(base);
        update::createStaging(stage);
        fs::copy(payload,next,fs::copy_options::recursive);
        fs::copy_file(module,next/executable,fs::copy_options::overwrite_existing);
        saveFile(base/executable,L"old executable");
        saveFile(base/L"LICENSE",L"old license");
        fs::create_directory(base/L"glossaries");
        saveFile(base/glossaryRelative,L"A => previous");
        Str config=scenario==Scenario::badConfig?L"{":
            scenario==Scenario::unknownProvider?LR"({"translation_provider":"future","future_data":[1,2]})":
            scenario==Scenario::invalidRegion?LR"({"translation_provider":"azure_translator","azure_region":"bad region"})":L"{}";
        if(scenario!=Scenario::badConfig){
            auto settings=JsonObject::Parse(config);
            put(settings,L"ocr_backend",replayGpu());
            put(settings,L"ocr_model",L"v5");
            config=Str(settings.Stringify());
            for(const Path& name:update::ocrAssets){
                if(scenario==Scenario::badOcr && name==L"ocr_gpu/models/rec.onnx")continue;
                fs::copy_file(root/name,next/name,fs::copy_options::overwrite_existing);
            }
            wchar_t programs[MAX_PATH]{};
            require(GetEnvironmentVariableW(L"ProgramFiles",programs,MAX_PATH)>0,"Program Files unavailable");
            auto redist=Path(programs)/L"Microsoft Visual Studio/2022/Community/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT";
            for(auto dll:{L"msvcp140.dll",L"msvcp140_1.dll",L"vcruntime140.dll",L"vcruntime140_1.dll"}){
                auto source=root/L"ocr_gpu"/dll;
                fs::copy_file(fs::exists(source)?source:redist/dll,next/L"ocr_gpu"/dll,fs::copy_options::overwrite_existing);
            }
            if(scenario==Scenario::badCrt){
                std::fstream binaryDll(next/L"ocr_gpu/msvcp140_1.dll",std::ios::binary|std::ios::in|std::ios::out);
                binaryDll.seekp(-1,std::ios::end);
                auto offset=binaryDll.tellp();
                auto value=binaryDll.get();
                binaryDll.seekp(offset);binaryDll.put(char(value^1));
                require(binaryDll.good(),"Cannot alter CRT test byte");
            }
            for(auto name:{L"onnxruntime.dll",L"DirectML.dll"})
                fs::copy_file(root/L"ocr_gpu"/name,next/L"ocr_gpu"/name,fs::copy_options::overwrite_existing);
        }
        saveFile(base/L"config.json",config);
        if(delayed)saveFile(base/L"delay-commit",L"");
        if(inspection)saveFile(base/L"lock-inspection",L"");
        if(lateFinalize)saveFile(base/L"delay-finalization",L"");
        auto child=launchUpdater(base);
        require(WaitForSingleObject(child.get(),85000)==WAIT_OBJECT_0,"staged updater timeout");
        DWORD code{};
        winrt::check_bool(GetExitCodeProcess(child.get(),&code));
        auto until=Clock::now()+6s;
        if(!delayed && !inspection && !lateFinalize && scenario!=Scenario::badConfig && scenario!=Scenario::badOcr && scenario!=Scenario::badCrt){
            // Cleanup runs in the replacement after commit, possibly after updater exit.
            while(Clock::now()<until){
                auto file=CreateFileW((base/executable).c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
                if(file!=INVALID_HANDLE_VALUE){
                    CloseHandle(file);
                    if(!fs::exists(stage) && !fs::exists(backup))break;
                }
                Sleep(30);
            }
            suite.test(!code && !fs::exists(stage) && !fs::exists(backup) && setup::x64Image(base/executable) &&
                       readFile(base/L"LICENSE")==L"hello" && readFile(base/L"config.json")==config,
                       L"Two-process handoff / preserve config and confirm startup / "+base.filename().wstring());
        }else{
            if(lateFinalize)suite.test(code==1 && fs::exists(base/L"exited-after-confirm") &&
                      fs::exists(backup/L"restore.log") && readFile(base/executable)==L"old executable" &&
                      readFile(stage/L"update-error.txt").contains(L"승인 중 새 앱이 종료"),
                      L"Child exit after confirm cannot commit a dead replacement");
            if(inspection)suite.test(fs::exists(base/L"live-during-inspection") &&
                    fs::exists(backup/L".madodra-update") && readFile(backup/L"restore.log").contains(L"0\tMadodraOverlay.exe"),
                    L"Transient final inspection failure unwinds child and singleton before rollback");
            if(delayed)suite.test(fs::exists(base/L"exited-before-commit") &&
                                  fs::exists(stage/L"update-error.txt") &&
                                  readFile(stage/L"update-error.txt").contains(L"완료 응답"),
                                  L"Late commit / child timed out after ACK with backup still protected");
            suite.test(code==1 && readFile(base/executable)==L"old executable" && readFile(base/L"LICENSE")==L"old license" &&
                       readFile(base/glossaryRelative)==L"A => previous" && readFile(base/L"config.json")==config &&
                       !fs::exists(base/L"ocr_gpu") && !fs::exists(base/L"runtime") && !fs::exists(base/L"README.md") &&
                       !fs::exists(base/L"docs") &&
                       !fs::exists(base/L"glossaries/madoka_exedra.conflicts.txt") && fs::exists(backup/executable) &&
                       fs::exists(stage/L"update-error.txt"),delayed?
                       L"Two-process handoff / late commit without receipt rolls back every change":
                       scenario==Scenario::badCrt?L"One byte CRT modification rejects the update and rolls back":
                       scenario==Scenario::badOcr?L"Two-process handoff / OCR initialization failure rolls back":
                       L"Two-process handoff / failed config load restores every change");
        }
    }
}
void completionFailureTests(TestSuite& suite,const Path& work){
    for(int scenario=0;scenario<4;++scenario){
        auto base=work/(L"completion-"+std::to_wstring(scenario)),backup=base/L"update_backup";
        fs::create_directories(backup/L"new");
        auto published=backup/L".madodra-update",tmp=backup/L".madodra-update.tmp";
        saveFile(backup/executable,L"old exe");
        saveFile(base/executable,L"new exe");
        saveFile(backup/L"replacing.txt",update::journalText(L"applying",replacement(backup,executable)));
        if(scenario==0){
            auto failFlush=[](HANDLE)->BOOL{SetLastError(ERROR_DISK_FULL);return FALSE;};
            auto write=attempt([&]{update::publishCompletion(backup,failFlush);});
            suite.test(!write && !fs::exists(tmp) && !fs::exists(published),
                       L"Failed marker flush removes temporary and never publishes a partial completion");
            saveFile(tmp,L"power loss");
        }else if(scenario==1 || scenario==2){
            saveFile(published,scenario==1?L"":L"not a completion token");
        }else{
            saveFile(backup/L"awaiting-approval",L"");
            update::publishCompletion(backup);
            auto raw=CreateFileW(published.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
            require(raw!=INVALID_HANDLE_VALUE,"Lock provisional completion");
            winrt::handle held(raw);
            auto blocked=attempt([&]{update::recoverInterrupted(base);});
            cleanupUpdate(base);
            suite.test(!blocked && fs::exists(published) && fs::exists(backup/L"awaiting-approval") &&
                       readFile(backup/executable)==L"old exe" && readFile(base/executable)==L"new exe",
                       L"Denied marker removal keeps rollback fenced and backup intact");
        }
        cleanupUpdate(base);
        suite.test(fs::exists(backup/executable) && update::recoverInterrupted(base) &&
                   readFile(base/executable)==L"old exe" && !fs::exists(tmp) && !fs::exists(backup/L"awaiting-approval") &&
                   fs::file_size(published)>0 && !update::recoverInterrupted(base),
                   L"Uncommitted marker recovers on retry / "+std::to_wstring(scenario));
        cleanupUpdate(base);
        suite.test(!fs::exists(backup),L"Validated completion permits cleanup");
    }
}
void unswappedGlossaryTests(TestSuite& suite,const Path& work){
    for(int step=0;step<3;++step){
        auto base=work/(L"edited-glossary-"+std::to_wstring(step)),backup=base/L"update_backup";
        fs::create_directories(backup/L"glossaries");
        fs::create_directories(backup/L"new");
        fs::create_directory(base/L"glossaries");
        saveFile(backup/executable,L"original exe");
        saveFile(backup/glossaryRelative,L"original terms");
        saveFile(base/executable,step==2?L"original exe":L"replacement");
        saveFile(base/glossaryRelative,L"edited after interruption");
        saveFile(base/L"LICENSE",L"user addition");
        auto records=replacement(backup,executable)+replacement(backup,glossaryRelative)+L"A LICENSE\n";
        if(!step){
            saveFile(backup/L"new/1",L"not installed");
            saveFile(backup/L"new/2",L"not installed");
            saveFile(backup/L"replacing.txt",update::journalText(L"applying",records));
        }else{
            // The finalizing snapshot must remain authoritative after slot cleanup.
            fs::remove(backup/L"new");
            fs::create_directory(backup/L"old");
            if(step==1)fs::copy_file(backup/executable,backup/L"old/0");
            saveFile(backup/L"replacing.txt",update::journalText(L"finalizing",L"S 100\n"+records));
        }
        suite.test(update::recoverInterrupted(base) && readFile(base/executable)==L"original exe" &&
                   readFile(base/glossaryRelative)==L"edited after interruption" && readFile(base/L"LICENSE")==L"user addition" &&
                   readFile(backup/L"replacing.txt").contains(L"S 100\n") && fs::exists(backup/L".madodra-update"),
                   L"EXE-only recovery preserves unswapped edits / "+std::to_wstring(step));
    }
}
void rollbackIntegrity(TestSuite& suite,const Path& work){
    for(int scenario=0;scenario<8;++scenario){
        auto base=work/(L"integrity-"+std::to_wstring(scenario)),backup=base/L"update_backup";
        fs::create_directories(backup/L"new");
        fs::create_directories(backup/L"glossaries");
        fs::create_directory(base/L"glossaries");
        saveFile(backup/executable,L"old image");
        saveFile(backup/glossaryRelative,L"old terms");
        const auto records=replacement(backup,executable)+replacement(backup,glossaryRelative)+L"A LICENSE\n";
        bool finishing=scenario>=4;
        saveFile(backup/L"replacing.txt",update::journalText(finishing?L"finalizing":L"applying",records));
        saveFile(base/executable,scenario>=5?L"old image":L"new image");
        saveFile(base/glossaryRelative,finishing?L"old terms":L"new terms");
        if(!finishing){
            saveFile(base/L"LICENSE",L"addition");
            auto damaged=backup/(scenario<2?executable:glossaryRelative);
            saveFile(damaged,scenario%2?L"corrupted":L"x");
            auto rejected=attempt([&]{update::recoverInterrupted(base);});
            suite.test(!rejected && readFile(base/executable)==L"new image" && readFile(base/glossaryRelative)==L"new terms" &&
                       readFile(base/L"LICENSE")==L"addition" && !fs::exists(backup/L".madodra-update"),
                       std::format(L"Damaged EXE or glossary prevents all rollback writes / {}",scenario));
            continue;
        }
        fs::create_directory(backup/L"old");
        if(scenario==4)fs::copy_file(backup/executable,backup/L"old/0");
        if(scenario==6)saveFile(base/executable,L"bad image");
        if(scenario==7)saveFile(base/glossaryRelative,L"bad terms");
        if(scenario<6){
            bool done=update::recoverInterrupted(base);
            suite.test(done && !fs::exists(backup/L"old/0") && readFile(base/executable)==L"old image" &&
                       fs::exists(backup/L".madodra-update") && readFile(backup/L"restore.log").contains(L"0\tMadodraOverlay.exe"),
                       scenario==4?L"Resume just before final EXE restore":L"Resume just after final EXE restore");
            cleanupUpdate(base);
            suite.test(!fs::exists(backup),L"Completed rollback is disposable");
        }else{
            suite.test(!attempt([&]{update::beginRecovery(base);}) && !fs::exists(backup/L".madodra-update"),
                       L"Missing final slot requires verified restored image and glossary");
        }
    }
}
void interruptedTests(TestSuite& suite,const Path& work){
    for(int step=0;step<3;++step){
        auto install=work/(L"preparing-"+std::to_wstring(step));
        auto previous=install/L"update_backup",staging=install/L"update_staging";
        fs::create_directories(previous);
        update::createStaging(staging);
        saveFile(install/executable,L"untouched");
        if(step==1)saveFile(previous/L"plan.tmp",L"partial");
        if(step==2){
            saveFile(previous/L"replacing.txt",update::journalText(L"preparing",L"R MadodraOverlay.exe\n"));
            fs::create_directory(previous/L"new");
            saveFile(previous/executable,L"partial backup");
        }
        suite.test(!update::beginRecovery(install) && !fs::exists(previous) && !fs::exists(staging) &&
                   readFile(install/executable)==L"untouched",L"Interrupted preparation safely discarded "+std::to_wstring(step));
    }
    const auto base=work/L"interrupted",backup=base/L"update_backup",stage=base/L"update_staging";
    fs::create_directories(backup/L"new");
    update::createStaging(stage);
    saveFile(backup/L"LICENSE",L"original");
    saveFile(backup/executable,L"original exe");
    saveFile(base/L"LICENSE",L"mixed");
    saveFile(base/executable,L"untouched");
    saveFile(base/L"README.md",L"addition");
    saveFile(backup/L"new/2",L"not moved");
    auto exeRecord=replacement(backup,executable);
    saveFile(backup/L"replacing.txt",update::journalText(L"applying",replacement(backup,L"LICENSE")+L"A README.md\n"+exeRecord));
    cleanupUpdate(base);
    suite.test(fs::exists(stage) && fs::exists(backup/L"LICENSE"),L"Interrupted transaction keeps staging and backup");
    auto journal=backup/L"replacing.txt";
    auto original=readFile(journal);
    auto corrupt=original;
    corrupt[corrupt.find(L"R LICENSE")]=L'A';
    auto wrongCount=original;wrongCount[wrongCount.find(L"count=")+6]=L'9';
    for(auto& invalid:{corrupt,wrongCount,update::journalText(L"applying",L"A LICENSE\nA README.md\n"+exeRecord),
                       update::journalText(L"applying",L"A README.md\n"+exeRecord)}){
        saveFile(journal,invalid);
        auto rejected=attempt([&]{update::recoverInterrupted(base);});
        cleanupUpdate(base);
        suite.test(!rejected && !fs::exists(backup/L".madodra-update") && fs::exists(stage) &&
                   readFile(backup/L"LICENSE")==L"original" && readFile(base/L"LICENSE")==L"mixed" &&
                   readFile(base/L"README.md")==L"addition",L"Reject checksum, count and backup mismatches before mutation");
    }
    saveFile(journal,original);
    {
        auto held=CreateFileW((base/L"LICENSE").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        require(held!=INVALID_HANDLE_VALUE,"Hold recovery target");
        winrt::handle lock(held);
        auto blocked=attempt([&]{update::recoverInterrupted(base);});
        suite.test(!blocked && !fs::exists(backup/L"restore.tmp") && !fs::exists(backup/L".madodra-update") &&
                   readFile(backup/L"LICENSE")==L"original" && readFile(base/L"LICENSE")==L"mixed",
                   L"Failed rollback removes temporary copy and retains journal and original");
    }
    auto raw=CreateFileW((base/L"LICENSE").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    require(raw!=INVALID_HANDLE_VALUE,"Lock interrupted file");
    std::jthread release([held=winrt::handle(raw)]()mutable{Sleep(350);held.close();});
    auto start=Clock::now();
    bool recovered=update::recoverInterrupted(base);
    bool logged=false;
    for(auto& e:fs::directory_iterator(backup))if(e.path().extension()==L".log"){
        auto log=readFile(e.path());
        logged=log.contains(L"0\tLICENSE") && log.contains(L"0\tREADME.md");
    }
    suite.test(recovered && Clock::now()-start>=250ms && logged && readFile(base/L"LICENSE")==L"original" &&
               !fs::exists(base/L"README.md") && readFile(base/executable)==L"untouched" &&
               !update::recoverInterrupted(base),L"Recovery retries sharing violations and replays only consumed moves once");
    cleanupUpdate(base);
    fs::create_directories(backup/L"new");
    saveFile(backup/executable,L"original exe");
    saveFile(backup/L"replacing.txt",update::journalText(L"applying",L"A ../outside\n"+exeRecord));
    suite.test(!attempt([&]{update::recoverInterrupted(base);}) && readFile(base/executable)==L"untouched" &&
               !fs::exists(backup/L".madodra-update"),L"Invalid recovery plan rejected before first mutation");
}
void archiveTests(TestSuite& suite,const Path& work,const Path& exe){
    auto archive=work/L"release.zip";
    std::atomic_bool stop=false;
    unsigned index=0;
    for(auto& entry:std::vector<ZipEntry>{{"../evil"},{"/evil"},{"a\\..\\evil"},{"C:/x"},{"bad\nfile"},{"x/CON.txt"},
        {"link","hello",0,5,0x3610a686,0120777u<<16},{"bomb","xx",8,(1u<<30)+1}}){
        auto out=work/std::to_wstring(++index);
        fs::create_directory(out);
        zipFile(archive,{{"LICENSE"},entry});
        suite.test(!attempt([&]{setup::extractArchive(archive,out,setup::Package::Overlay,stop);}) &&
            fs::is_empty(out) && !fs::exists(work/L"evil"),L"Reject unsafe ZIP before writes / "+std::to_wstring(index));
    }
    std::vector<ZipEntry> files{
        stored("MadodraOverlay.exe",binary(exe)),stored("ocr_gpu/madodra_ocr_gpu.dll",binary(root/L"ocr_gpu/madodra_ocr_gpu.dll")),
        {"README.md"},{"LICENSE"},{"THIRD_PARTY_LICENSES.md"},{"ocr_gpu/onnxruntime.dll"},{"ocr_gpu/DirectML.dll"},
        {"docs/screenshots/09_external.png"},{"docs/screenshots/01_story.jpg"},{"docs/screenshots/unrelated.png"},
        {"runtime/plamo3-fast/plamo3_server.py"},{"runtime/plamo3-fast/python/python.exe"},
        {"runtime/plamo3-fast/portable_cuda.py"},{"runtime/plamo3-fast/plamo3_engine_py.py"},
        {"runtime/plamo3-fast/plamo3_tokenizer.py"},{"runtime/plamo3-fast/python/python312._pth"},
        {"runtime/plamo3-fast/plamo3-madoka.cmd"},
        stored("runtime/plamo3-fast/plamo3_engine.dll",binary(root/L"ocr_gpu/madodra_ocr_gpu.dll")),
        stored(utf(glossaryRelative),"A => new\nB => b"),stored(utf(fastTerms),"A => new\nB => b")
    };
    for(auto asset:update::ocrAssets)files.push_back({utf(asset)});
    auto install=work/L"install",stage=install/L"update_staging",payload=stage/L"payload";
    fs::create_directories(install);update::createStaging(stage);
    zipFile(archive,files);stageUpdateArchive(archive,payload,stop);
    suite.test(fs::is_regular_file(payload/executable),L"Root ZIP / valid x64 PE and required files");
    processTests(suite,work,payload);
    for(auto name:{"ocr_gpu/models/dict.txt","ocr_gpu/models_v6_medium/rec.onnx","ocr_gpu/models_5s/det.onnx",
                   "ocr_gpu/scene_cls.onnx","runtime/plamo3-fast/plamo3-madoka.cmd","runtime/plamo3-fast/plamo3_engine.dll",
                   "runtime/plamo3-fast/portable_cuda.py","runtime/plamo3-fast/plamo3_engine_py.py",
                   "runtime/plamo3-fast/plamo3_tokenizer.py","runtime/plamo3-fast/plamo3_server.py",
                   "runtime/plamo3-fast/python/python312._pth"}){
        auto missing=files;
        require(std::erase_if(missing,[&](const ZipEntry& item){return item.name==name;})==1,"Missing file fixture mismatch");
        zipFile(archive,missing);
        suite.test(!attempt([&]{stageUpdateArchive(archive,work/std::to_wstring(++index),stop);}),
                   L"Reject missing required file "+wide(name));
    }
    auto invalid=files;
    for(auto& item:invalid)if(item.name.ends_with("plamo3_engine.dll"))item=stored(item.name,"not a PE");
    zipFile(archive,invalid);
    suite.test(!attempt([&]{stageUpdateArchive(archive,work/L"bad-fast",stop);}),L"Reject damaged Fast x64 DLL");
    for(auto& f:files)f.name="MadodraOverlay-v9-win64/"+f.name;
    zipFile(archive,files);stageUpdateArchive(archive,work/L"wrapped",stop);
    suite.test(fs::is_regular_file(work/L"wrapped"/executable),L"Normalize single top-level directory");
    files.front()={"MadodraOverlay-v9-win64/MadodraOverlay.exe"};zipFile(archive,files);
    suite.test(!attempt([&]{stageUpdateArchive(archive,work/L"bad-image",stop);}),L"Reject invalid executable");
    files.erase(files.begin());zipFile(archive,files);
    suite.test(!attempt([&]{stageUpdateArchive(archive,work/L"missing",stop);}),L"Reject missing executable");
    auto real=root/L"dist"/(L"MadodraOverlay-v"+Str(appVersion)+L"-win64.zip");
    if(fs::is_directory(real.parent_path())){
        require(fs::is_regular_file(real),"Current appVersion release ZIP missing");
        stageUpdateArchive(real,work/L"packaged",stop);
        suite.test(fs::is_regular_file(work/L"packaged"/fastTerms),L"Packager compatibility / "+real.filename().wstring());
        fs::remove_all(work/L"packaged");
    }
    for(auto name:{glossaryRelative,fastTerms}){
        fs::create_directories((install/name).parent_path());
        saveFile(install/name,L"# user\nA => old\nC => custom\nC => duplicate");
    }
    auto conflict=install/L"glossaries/madoka_exedra.conflicts.txt";
    auto fastConflict=install/L"runtime/plamo3-fast/glossaries/madoka_exedra.conflicts.txt";
    saveFile(conflict,L"earlier => preserved");
    std::map<Path,fs::file_time_type> preserved;
    for(auto name:{L"config.json",L"cache.json",L"models/dummy.gguf",L"runtime/cuda13/cudart64_13.dll",
        L"runtime/llama-vulkan/llama-server.exe",L"screenshots/a.png",L"logs/overlay.log",L"update_backup/unrelated.txt"}){
        auto path=install/name;
        if(!Str(name).starts_with(L"update_backup")){
            fs::create_directories(path.parent_path());saveFile(path,L"personal");
            preserved.emplace(path,fs::last_write_time(path));
        }
        fs::create_directories((payload/name).parent_path());saveFile(payload/name,L"unexpected");
    }
    auto unchanged=[&]{
        return std::ranges::all_of(preserved,[](auto& item){
            return fs::last_write_time(item.first)==item.second && readFile(item.first)==L"personal";
        });
    };
    auto image=install/executable;
    saveFile(image,L"old image");saveFile(install/L"LICENSE",L"old license");
    auto locked=CreateFileW(image.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    require(locked!=INVALID_HANDLE_VALUE,"lock target exe");
    winrt::handle lock(locked);
    auto failed=attempt([&]{applyStagedUpdate(install);});
    lock.close();
    auto restored=[&]{
        return readFile(image)==L"old image" && readFile(install/L"LICENSE")==L"old license" &&
            !fs::exists(install/L"README.md") && !fs::exists(install/L"ocr_gpu") &&
            readFile(install/fastTerms).contains(L"A => old") && readFile(conflict)==L"earlier => preserved" &&
            !fs::exists(fastConflict) && unchanged();
    };
    suite.test(!failed && restored() && !fs::exists(install/L"update_backup"),
               L"Locked executable leaves no legacy-blocking backup");
    auto busy=CreateFileW((install/L"LICENSE").c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
    require(busy!=INVALID_HANDLE_VALUE,"Hold existing license during preparation");
    lock.attach(busy);
    failed=attempt([&]{applyStagedUpdate(install);});
    lock.close();
    suite.test(!failed && restored() && !fs::exists(install/L"update_backup") && !fs::exists(stage/L"transaction"),
               L"First-upgrade preparation failure leaves no backup outside staging");
    auto held=CreateFileW((install/L"LICENSE").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    require(held!=INVALID_HANDLE_VALUE,"Lock first resource");
    lock.attach(held);
    failed=attempt([&]{applyStagedUpdate(install);});
    lock.close();
    auto plan=install/L"update_backup";
    suite.test(!failed && restored() && !fs::exists(plan/L"new/0") && fs::exists(plan/L"new/1") &&
               readFile(plan/L"replacing.txt").contains(replacement(plan,executable)+replacement(plan,L"LICENSE")),
               L"First move installs recovery image before locked resource and rolls back");
    fs::remove_all(plan);
    bool launched=false;
    failed=attempt([&]{applyStagedUpdate(install,[&]{
        launched=setup::x64Image(image);throw std::runtime_error("simulate restart failure");
    });});
    suite.test(!failed && launched && restored(),L"Restart failure rolls back even the executable");
    fs::remove_all(install/L"update_backup");
    failed=attempt([&]{applyStagedUpdate(install,[&]{
        saveFile(install/L"ocr_gpu/keep.txt",L"outside writer");
        throw std::runtime_error("rollback directory occupied");
    });});
    auto backup=install/L"update_backup";
    suite.test(!failed && failed.error().message.contains(backup.native()) && !fs::exists(backup/L".madodra-update") &&
        readFile(backup/executable)==L"old image" && readFile(backup/L"LICENSE")==L"old license" &&
        readFile(install/L"ocr_gpu/keep.txt")==L"outside writer",L"Directory rollback failure reports and retains complete backup");
    fs::remove(install/L"ocr_gpu/keep.txt");
    suite.test(setup::x64Image(image) && update::recoverInterrupted(install) && restored(),
               L"Retry keeps recovery-capable image until the rest of rollback succeeds");
    fs::remove_all(backup);
    applyStagedUpdate(install);
    suite.test(readFile(install/L"docs/screenshots/09_external.png")==L"hello" &&
               readFile(install/L"docs/screenshots/01_story.jpg")==L"hello" &&
               !fs::exists(install/L"docs/screenshots/unrelated.png"),L"Update only reviewed README screenshots");
    suite.test(unchanged() && setup::x64Image(image) && readFile(install/L"LICENSE")==L"hello" &&
               readFile(install/L"update_backup"/executable)==L"old image" &&
               !fs::exists(install/L"update_backup/unrelated.txt"),L"Preserve all user files and non-bundled runtimes");
    for(auto name:{glossaryRelative,fastTerms})
        suite.test(readFile(install/name)==L"A => new\r\nB => b\r\n# user\r\nC => custom\r\n",L"Merged "+Str(name));
    suite.test(readFile(conflict).starts_with(L"earlier => preserved") && readFile(conflict).contains(L"A => old") &&
               readFile(fastConflict).contains(L"공식 번역") && readFile(fastConflict).contains(L"A => old"),
               L"Both conflict files retain previous translations and existing history");
    cleanupUpdate(install);
    suite.test(unchanged() && !fs::exists(stage) && !fs::exists(install/L"update_backup"),L"Cleanup only owned folders");
    fs::create_directory(install/L"update_backup");saveFile(install/L"update_backup/keep",L"unrecovered");
    cleanupUpdate(install);
    suite.test(fs::exists(install/L"update_backup/keep"),L"Keep interrupted backups");
}

void windowTests(TestSuite& suite,const Path& work){
    auto instance=GetModuleHandleW(nullptr);
    UpdateWindow updateWindow;
    updateWindow.createHidden(instance);
    auto h=updateWindow.handle();
    DWORD affinity{};
    suite.test(GetWindowDisplayAffinity(h,&affinity) && affinity==0x11 && !IsWindowEnabled(GetDlgItem(h,103)) &&
        (GetWindowLongPtrW(GetDlgItem(h,104),GWL_STYLE)&ES_READONLY),L"Update capture exclusion / protected notes / disabled install");
    Status status;
    Config settingsConfig;
    const auto configPath=work/L"legacy-obs.json";
    constexpr auto legacy=LR"({"obs_overlay":true,"obs_port":6000,"managed_port":18082,"original":true})";
    saveFile(configPath,legacy);
    settingsConfig.load(configPath);
    suite.test(settingsConfig.obsOverlay && settingsConfig.obsPort==18089 && settingsConfig.original &&
               readFile(configPath)==legacy,L"Updated settings recover a blocked OBS port without rewriting user config");
    SettingsWindow settings(settingsConfig,status);
    settings.createHidden(instance);
    settings.command=[](int){};
    for(auto area:{RECT{0,0,2560,1440},RECT{0,0,1366,728}}){
        for(unsigned scale:{96u,120u,144u}){
            updateWindow.layout(scale,&area);
            RECT client{},outer{};
            GetClientRect(h,&client);GetWindowRect(h,&outer);
            std::vector<RECT> rects;
            bool good=outer.bottom<=area.bottom && outer.right<=area.right;
            for(auto child=GetWindow(h,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
                RECT box{},hit{};
                GetWindowRect(child,&box);MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&box),2);
                good&=box.left>=0 && box.top>=0 && box.right<=client.right && box.bottom<=client.bottom && !IsRectEmpty(&box);
                for(auto other:rects)good&=!IntersectRect(&hit,&other,&box);
                rects.push_back(box);
            }
            status.updateAvailable=area.right==1366;status.latestVersion=L"10.12.34";
            settings.preview(work/L"settings.png",scale,&area);
            suite.test(good && rects.size()==5,std::format(L"Settings + update layout {}x{} at {} DPI",area.right,area.bottom,scale));
        }
    }
    settingsConfig.font=L"Noto Sans KR";
    settingsConfig.scale=1.5;
    settingsConfig.obsOverlay=true;
    RECT desktop{0,0,2560,1440};
    for(unsigned dpi:{96u,120u,144u,168u,192u}){
        settings.preview(work/L"settings.png",dpi,&desktop);
        ui::MemoryDC surface;
        ui::Painter painter{surface.dc,settings.dpi};
        auto area=painter.area(SettingsWindow::fontPreview);
        ui::GdiObject font(CreateFontW(-painter.px(int(17*settingsConfig.scale)),0,0,0,FW_BOLD,0,0,0,
            DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,settingsConfig.font.c_str()));
        ui::Selection selected(surface.dc,font.handle);
        TEXTMETRICW metrics{};
        suite.test(settings.dpi==dpi && SettingsWindow::fontPreview.h>=36 &&
                   GetTextMetricsW(surface.dc,&metrics) && metrics.tmHeight<area.bottom-area.top,
                   std::format(L"Settings preview / Noto Sans KR 150% fits with bottom padding at {} DPI",dpi));
    }
    MSG esc{h,WM_KEYDOWN,VK_ESCAPE};
    suite.test(updateWindow.dispatch(esc) && !updateWindow.handle(),L"Esc closes updater");
}
void audit(TestSuite& suite,const Path& exe){
    auto raw=CreateFileW(exe.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    require(raw!=INVALID_HANDLE_VALUE,"build image missing");
    winrt::handle file(raw);
    winrt::handle mapping(CreateFileMappingW(raw,nullptr,PAGE_READONLY|SEC_IMAGE_NO_EXECUTE,0,0,nullptr));
    winrt::check_bool(bool(mapping));
    std::unique_ptr<void,decltype(&UnmapViewOfFile)> view(MapViewOfFile(mapping.get(),FILE_MAP_READ,0,0,0),UnmapViewOfFile);
    auto base=static_cast<const uint8_t*>(winrt::check_pointer(view.get()));
    auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    auto& header=nt->OptionalHeader;
    auto delay=header.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    suite.test(!delay.Size && !delay.VirtualAddress && header.SizeOfStackReserve==(1u<<20),L"PE / zero delay imports / 1 MiB stack");
    auto descriptor=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base+header.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    int count=0,banned=0;
    for(;descriptor->Name;++descriptor){
        auto thunk=reinterpret_cast<const IMAGE_THUNK_DATA64*>(base+descriptor->OriginalFirstThunk);
        for(;thunk->u1.AddressOfData;++thunk){
            if(IMAGE_SNAP_BY_ORDINAL64(thunk->u1.Ordinal))continue;
            std::string_view name=reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base+thunk->u1.AddressOfData)->Name;
            ++count;
            for(auto forbidden:{"OpenProcess","ReadProcessMemory","WriteProcessMemory","VirtualAllocEx","CreateRemoteThread",
                "SetWindowsHookEx","SendInput","keybd_event","mouse_event","InjectTouchInput","InjectSyntheticPointerInput"})
                if(name.starts_with(forbidden))++banned;
        }
    }
    suite.test(count>0 && !banned,std::format(L"PE / {} imports, {} forbidden",count,banned));
}
}
void TestSuite::updater(){
    {
        update::Approval approval;
        approval.begin();
        int dispatched=0;
        auto command=[&]{approval.dispatch([&]{++dispatched;});};
        command();
        auto failed=attempt([&]{approval.complete([&]{command();require(!approval.pending(),"rollback");});});
        test(!failed && approval.pending() && !dispatched,L"Pending and failed handoffs block writes and modal commands");
        approval.complete(command);
        command();
        test(!approval.pending() && dispatched==1,L"Only commands after the commit receipt can run");
    }
    auto work=scratch/L"updater";
    fs::create_directories(work);
    wchar_t module[32768]{};
    winrt::check_bool(GetModuleFileNameW(nullptr,module,DWORD(std::size(module))));
    auto exe=Path(module).parent_path()/executable;
    if(selected(L"updater")){
        metadataTests(*this);
        downloadTests(*this,work);
        stagingTests(*this,work);
        glossaryTests(*this);
        completionFailureTests(*this,work);
        unswappedGlossaryTests(*this,work);
        rollbackIntegrity(*this,work);
        interruptedTests(*this,work);
        archiveTests(*this,work,exe);
    }
    windowTests(*this,work);
    audit(*this,exe);
    fs::remove_all(work);
}
}
