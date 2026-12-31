#include "translation.h"
#include "tests.h"
#include "setup_downloader.h"
#include "setup_window.h"
#include "overlay_window.h"
#include "tray_pill.h"
#include "download_fixtures.h"
#include <format>

namespace md {
namespace {
using namespace setup;
using namespace std::string_literals;
using namespace fixtures;
void archiveTests(TestSuite& suite,const Path& dir){
    std::atomic_bool stop=false;
    Path archive=dir/L"fixture.whl",dest=dir/L"out";fs::create_directory(dest);
    auto extract=[&](Package kind){return attempt([&]{extractArchive(archive,dest,kind,stop);});};
    zipFile(archive,{{"nvidia/cu13/bin/x64/cudart64_13.dll"},{"evil.dll"},{"llama-server.exe"},{"nvidia/cuda.py"}});
    suite.test(extract(Package::CudaRuntime) && readFile(dest/L"cudart64_13.dll")==L"hello" &&
         !fs::exists(dest/L"evil.dll") && !fs::exists(dest/L"llama-server.exe") && !fs::exists(dest/L"cuda.py"),
         L"Wheel STORE / package-scoped flat extraction");
    std::string fixed="\xcb\x48\xcd\xc9\xc9\x07\x00"s;
    std::string dynamic="\xed\xc4\x39\x01\x00\x00\x08\x04\xa0\xac\xe7\xd3\xbf\x82\x29\xdc"
                        "\x60\x20\xd5\xb3\x91\x24\x49\x92\x24\x49\x92\xf4\xd9\x01"s;
    zipFile(archive,{{"bin/cublas64_13.dll",fixed,8},{"bin/cublasLt64_13.dll",dynamic,8,5000,0x4b0411c6}});
    suite.test(extract(Package::Cublas) && readFile(dest/L"cublas64_13.dll")==L"hello" &&
        fs::file_size(dest/L"cublasLt64_13.dll")==5000,L"Wheel DEFLATE / fixed and dynamic Huffman / CRC");
    zipFile(archive,{{"bin/llama-server.exe",fixed,8},{"bin/llama.dll"},{"ggml-vulkan.dll"},{"ggml-evil.exe"},
                     {"mtmd.dll"},{"libomp.dll"},{"llama-server-impl.dll"},{"llama-common.dll"},{"cublas64_13.dll"}});
    suite.test(extract(Package::Vulkan) && fs::exists(dest/L"llama-server.exe") && fs::exists(dest/L"ggml-vulkan.dll") &&
        !fs::exists(dest/L"ggml-evil.exe") && fs::exists(dest/L"llama-server-impl.dll") && fs::exists(dest/L"mtmd.dll") &&
        fs::exists(dest/L"libomp.dll") && fs::exists(dest/L"llama-common.dll"),L"Vulkan allowlist / EXE and its DLLs");
    zipFile(archive,{{"ggml-base.dll"},{"ggml-evil.dll"}});
    suite.test(!extract(Package::Vulkan) && !fs::exists(dest/L"ggml-evil.dll") && !fs::exists(dest/L"ggml-base.dll"),
               L"Reject ggml-evil.dll before extracting mixed package");
    for(auto path:{"../evil.dll","C:\\evil.dll","/etc/evil","\\share\\evil","folder/../llama.dll","bad:stream"}){
        zipFile(archive,{{"ggml-base.dll"},{path}});
        suite.test(!extract(Package::Vulkan) && !fs::exists(dest/L"ggml-base.dll"),L"ZIP path rejected / "+wide(path));
    }
    zipFile(archive,{{"ggml-base.dll"},{"root\0evil"s}});
    suite.test(!extract(Package::Vulkan),L"ZIP NUL rejected");
    zipFile(archive,{{"ggml-base.dll","hello",0,5,0x3610a686,0120777u<<16}});
    suite.test(!extract(Package::Vulkan),L"ZIP symlink rejected");
    zipFile(archive,{{"ggml-base.dll",fixed,8,0x7fffffffu}});
    suite.test(!extract(Package::Vulkan),L"ZIP bomb size rejected");
    zipFile(archive,{{"ggml-base.dll",fixed,8,4}});
    suite.test(!extract(Package::Vulkan) && !fs::exists(dest/L"ggml-base.dll"),L"DEFLATE cannot exceed declared size");
    zipFile(archive,{{"ggml-base.dll"},{"ggml-cpu-x64.dll",fixed,8,5,1}});
    suite.test(!extract(Package::Vulkan) && !fs::exists(dest/L"ggml-base.dll") && !fs::exists(dest/L"ggml-cpu-x64.dll"),
               L"ZIP CRC failure cleans entire staged extraction");
    zipFile(archive,{{"ggml-base.dll"},{"dir/ggml-base.dll"}});
    suite.test(!extract(Package::Vulkan),L"ZIP duplicate flattened output rejected");
    zipFile(archive,{{"ggml-base.dll","\x07",8}});
    suite.test(!extract(Package::Vulkan) && !fs::exists(dest/L"ggml-base.dll"),L"Reserved DEFLATE block rejected");
}
void fixtureImage(const Path& path){
    // Header-only fixtures. No executable code or dependence on the host CUDA installation.
    IMAGE_DOS_HEADER dos{};dos.e_magic=IMAGE_DOS_SIGNATURE;dos.e_lfanew=sizeof(dos);
    IMAGE_NT_HEADERS64 nt{};nt.Signature=IMAGE_NT_SIGNATURE;
    nt.FileHeader.Machine=IMAGE_FILE_MACHINE_AMD64;
    nt.FileHeader.SizeOfOptionalHeader=sizeof(nt.OptionalHeader);
    nt.FileHeader.NumberOfSections=1;
    if(path.extension()==L".dll")nt.FileHeader.Characteristics=IMAGE_FILE_DLL;
    nt.OptionalHeader.Magic=IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    IMAGE_SECTION_HEADER section{};
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(&dos),sizeof(dos));
    out.write(reinterpret_cast<const char*>(&nt),sizeof(nt));
    out.write(reinterpret_cast<const char*>(&section),sizeof(section));
    require(out.good(),"runtime fixture");
}
void runtimeTests(TestSuite& suite,const Path& dir){
    using enum SetupBackend;
    std::atomic_bool cancel=false;
    auto vk=dir/vulkanDirectory,local=dir/cudaDirectory,cu=local/L"bin/x64",stage=dir/L"stage";
    fs::create_directories(vk);fs::create_directories(cu);fs::create_directory(stage);
    fixtureImage(vk/L"llama-server.exe");
    suite.test(!hasCompleteVulkanRuntime(vk) && !probeHardware(dir).hasLocalLlamaServer,
        L"Vulkan lone server is incomplete");
    saveFile(vk/L"keep.txt",L"unrelated");
    for(auto name:vulkanFiles)fixtureImage(stage/name);
    saveFile(stage/L"ggml-evil.dll",L"not a dependency");
    publishRuntime(stage,vk,LlamaCppVulkan,cancel);
    suite.test(std::size(vulkanFiles)==24 && hasCompleteVulkanRuntime(vk) && !fs::exists(vk/L"ggml-evil.dll") &&
               readFile(vk/L"keep.txt")==L"unrelated",L"Vulkan staged b13504 repair replaces partial install only");
    bool complete=true;
    for(auto name:vulkanFiles){
        fs::rename(vk/name,stage/name);
        complete&=!hasCompleteVulkanRuntime(vk);
        fs::rename(stage/name,vk/name);
    }
    suite.test(complete,L"All 24 b13504 manifest files required individually");
    saveFile(vk/L"ggml-vulkan.dll",L"damaged");
    suite.test(!hasCompleteVulkanRuntime(vk),L"Damaged Vulkan DLL prompts repair");

    fixtureImage(cu/cudaFiles[0]);
    suite.test(!hasCompleteCuda13Runtime(cu),L"CUDA one of three dependencies incomplete");
    for(auto name:cudaFiles)fixtureImage(stage/name);
    publishRuntime(stage,cu,Plamo3Fast,cancel);
    suite.test(hasCompleteCuda13Runtime(cu),L"CUDA staged repair replaces existing file without collision");

    auto fakeFast=dir/L"plamo3-fast",toolkits=dir/L"toolkits",empty=dir/L"empty";
    auto available=[&](const Path& cuda){return cudaAvailable(empty,fakeFast,cuda,toolkits);};
    suite.test(available(local) && cudaAvailable(local,fakeFast,empty,toolkits),L"CUDA_PATH and local managed bin/x64");
    Str oldPath(GetEnvironmentVariableW(L"PATH",nullptr,0),0);
    auto n=GetEnvironmentVariableW(L"PATH",oldPath.data(),DWORD(oldPath.size()));
    oldPath.resize(n);
    winrt::check_bool(SetEnvironmentVariableW(L"PATH",cu.c_str()));
    auto onlyPath=attempt([&]{return available(empty);});
    winrt::check_bool(SetEnvironmentVariableW(L"PATH",oldPath.empty()?nullptr:oldPath.c_str()));
    suite.test(onlyPath && !*onlyPath,L"CUDA DLLs available only on PATH are ignored");
    auto mixed=dir/L"mixed",partial=mixed/L"v13.2/bin/x64",other=mixed/L"v13.4/bin";
    auto mixedAvailable=[&]{return cudaAvailable(empty,fakeFast,empty,mixed);};
    fs::create_directories(partial);
    fs::create_directories(other);
    fixtureImage(partial/cudaFiles[0]);
    fixtureImage(other/cudaFiles[1]);
    suite.test(!mixedAvailable(),L"Partial toolkits must cover all CUDA dependencies");
    fixtureImage(other/cudaFiles[2]);
    suite.test(mixedAvailable(),L"Clean partial CUDA toolkits can complement each other");
    saveFile(partial/cudaFiles[2],L"broken");
    suite.test(!mixedAvailable(),L"Corrupt CUDA sibling excludes the entire directory");
    fixtureImage(other/cudaFiles[0]);
    suite.test(mixedAvailable(),L"Complete clean toolkit remains usable beside a corrupt one");
    fs::create_directories(toolkits/L"v13.5/bin");
    for(auto name:cudaFiles)fixtureImage(toolkits/L"v13.5/bin"/name);
    suite.test(available(empty),L"CUDA Toolkit v*/bin recognized");
    fs::create_directory(fakeFast);
    fixtureImage(fakeFast/L"plamo3_engine.dll");
    for(auto name:cudaFiles)fixtureImage(fakeFast/name);
    for(auto name:cudaFiles){
        saveFile(fakeFast/name,L"broken");
        suite.test(!cudaAvailable(local,fakeFast,empty,empty),
                   L"Corrupt engine sibling blocks a complete managed CUDA runtime / "+wide(name));
        suite.test(!available(empty),
                   L"Corrupt engine sibling blocks a complete alternate CUDA toolkit / "+wide(name));
        fixtureImage(fakeFast/name);
    }
    suite.test(cudaAvailable(empty,fakeFast,empty,empty),L"CUDA engine sibling DLLs recognized");

    // Simulate a sharing violation after replacements have already started.
    for(auto name:cudaFiles)fixtureImage(stage/name);
    saveFile(cu/cudaFiles[0],L"old");
    fs::rename(cu/cudaFiles[1],dir/L"removed-for-rollback");
    auto handle=CreateFileW((cu/cudaFiles[2]).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    require(handle!=INVALID_HANDLE_VALUE,"locked fixture");
    winrt::handle lock(handle);
    auto repair=attempt([&]{publishRuntime(stage,cu,Plamo3Fast,cancel);});
    lock.close();
    suite.test(!repair && readFile(cu/cudaFiles[0])==L"old" && !fs::exists(cu/cudaFiles[1]) && fs::exists(cu/cudaFiles[2]),
        L"Locked DLL rolls back replaced and newly created files");
    suite.test(!attempt([&]{publishRuntime(empty,cu,Plamo3Fast,cancel);}) && readFile(cu/cudaFiles[0])==L"old",
        L"Incomplete staging does not touch live CUDA files");
    for(auto name:cudaFiles)fixtureImage(stage/name);
    publishRuntime(stage,cu,Plamo3Fast,cancel);
    suite.test(hasCompleteCuda13Runtime(cu),L"CUDA retry repairs damaged DLLs after lock release");
}
void publicationCancellationTests(TestSuite& suite,const Path& work){
    using enum SetupBackend;
    auto previous=[](const Path& live){
        return readFile(live/cudaFiles[0])==L"previous" && !fs::exists(live/cudaFiles[1]) &&
               readFile(live/cudaFiles[2])==L"last";
    };
    auto backup=[](const Path& live){
        for(auto& entry:fs::directory_iterator(live))
            if(entry.is_directory() && entry.path().filename().native().starts_with(L".setup-"))return entry.path();
        return Path{};
    };
    std::atomic_bool cancel=true;
    auto before=work/L"cancel-before";
    suite.test(!attempt([&]{publishRuntime(work,before,Plamo3Fast,cancel);}) && !fs::exists(before),
               L"Cancellation before publication creates no runtime directory");

    auto stage=work/L"cancel-stage",live=work/L"cancel-target";
    fs::create_directory(stage);fs::create_directory(live);
    saveFile(live/cudaFiles[0],L"previous");saveFile(live/cudaFiles[2],L"last");
    for(auto name:cudaFiles)fixtureImage(stage/name);
    cancel=false;
    bool backedUp=false;
    auto interrupted=attempt([&]{
        publishRuntime(stage,live,Plamo3Fast,cancel,[&](const SetupProgress&){
            auto path=backup(live);
            backedUp=!path.empty() && readFile(path/cudaFiles[0])==L"previous";
            cancel=true;
        });
    });
    suite.test(!interrupted && backedUp && previous(live) && hasCompleteCuda13Runtime(stage) && backup(live).empty(),
               L"Cancellation during backup replaces zero files and removes backup staging");
    for(size_t after:{size_t{2},std::size(cudaFiles)}){
        for(auto name:cudaFiles)fixtureImage(stage/name);
        cancel=false;
        auto stopped=attempt([&]{
            publishRuntime(stage,live,Plamo3Fast,cancel,[&](const SetupProgress&){
                if(!fs::exists(stage/cudaFiles[after-1]))cancel=true;
            });
        });
        suite.test(!stopped && cancel && stopped.error().message.contains(L"취소") && previous(live) &&
                   backup(live).empty(),L"Rollback on cancellation after replacement "+std::to_wstring(after));
    }

    // Stage the same DLL set with a real pending model, then retire it
    // through the same late-cancel and settings paths as the setup dialog.
    for(int step=0;step<4;++step){
        auto models=work/(L"combined-"+std::to_wstring(step));
        auto incoming=models/L"incoming",model=models/L"test.gguf";
        fs::create_directories(incoming);
        saveFile(model,L"old");
        for(auto name:cudaFiles)fixtureImage(incoming/name);
        cancel=false;
        bool observed=false;
        {
            ModelUpdates updates(models);
            saveFile(updates.track(model,sha256("new"),3,false),L"new");
            auto transfer=attempt([&]{
                auto noLinks=[](LPCWSTR,LPCWSTR,LPSECURITY_ATTRIBUTES)->BOOL{return FALSE;};
                updates.prepare(cancel,[&](const SetupProgress& info){
                    if(step==0 && info.status==L"기존 모델 백업 중")cancel=true;
                },noLinks);
                updates.stageRuntime(incoming,live,Plamo3Fast,cancel);
            });
            if(step==1)cancel=true;
            bool deferred=previous(live) && readFile(model)==L"old";
            winrt::handle lock;
            if(step==2){
                auto raw=CreateFileW(model.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
                require(raw!=INVALID_HANDLE_VALUE,"Lock model during final publication");
                lock.attach(raw);
            }
            auto result=finishSetup(std::move(transfer),cancel,[&]{
                updates.apply([&]{
                    observed=hasCompleteCuda13Runtime(live) && readFile(model)==L"new" && !backup(live).empty();
                    throw std::runtime_error("Settings commit failed");
                });
            });
            suite.test(deferred && !result && (step>=2 || cancel) && observed==(step==3) && previous(live) &&
                       readFile(model)==L"old",L"Model cancel or failed commit preserves runtime / "+std::to_wstring(step));
        }
        suite.test(backup(live).empty(),L"Staged runtime retired after model failure / "+std::to_wstring(step));
    }
    {
        auto models=work/L"double-failure",model=models/L"main.gguf";
        auto incoming=models/L"incoming",target=models/L"live";
        fs::create_directories(incoming);
        fs::create_directory(target);
        for(auto name:cudaFiles)fixtureImage(incoming/name);
        saveFile(target/cudaFiles[0],L"old dll");
        saveFile(model,L"old model");
        cancel=false;
        winrt::handle heldModel,heldRuntime;
        Path modelBackup,runtimeBackup;
        Str message;
        {
            ModelUpdates updates(models);
            auto source=updates.track(model,sha256("new"),3,false);
            modelBackup=source.parent_path();
            saveFile(source,L"new");
            updates.prepare(cancel);
            updates.stageRuntime(incoming,target,Plamo3Fast,cancel);
            runtimeBackup=backup(target);
            auto hold=[](const Path& path){
                auto raw=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
                require(raw!=INVALID_HANDLE_VALUE,"Deny replacement during rollback");
                return winrt::handle(raw);
            };
            auto result=attempt([&]{updates.apply([&]{
                heldModel=hold(model);
                heldRuntime=hold(target/cudaFiles[0]);
                throw std::runtime_error("config save rejected");
            });});
            require(!result,"Double rollback failure should be reported");
            message=result.error().message;
        }
        suite.test(!runtimeBackup.empty() && message.contains(L"config save rejected") &&
                   message.contains(L"모델 복구 실패 (Win32") && message.contains(L"런타임 복구 실패 (Win32") &&
                   message.contains(modelBackup.native()) && message.contains(runtimeBackup.native()) &&
                   readFile(modelBackup/L"main.gguf.previous")==L"old model" &&
                   readFile(runtimeBackup/cudaFiles[0])==L"old dll",
                   L"Simultaneous model and DLL restore failures retain both backups, reasons and paths");
    }
    // Deny DELETE sharing on the new DLL so restoring the original must fail.
    for(auto name:cudaFiles)fixtureImage(stage/name);
    cancel=false;
    winrt::handle locked;
    auto recovery=attempt([&]{
        publishRuntime(stage,live,Plamo3Fast,cancel,[&](const SetupProgress&){
            if(fs::exists(stage/cudaFiles[0]))return;
            auto h=CreateFileW((live/cudaFiles[0]).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
            require(h!=INVALID_HANDLE_VALUE,"rollback failure fixture");
            locked.attach(h);
            cancel=true;
        });
    });
    locked.close();
    auto retained=backup(live);
    suite.test(cancel && !recovery && !retained.empty() && recovery.error().message.contains(L"복구 실패") &&
               recovery.error().message.contains(retained.wstring()) && readFile(retained/cudaFiles[0])==L"previous",
               L"Rollback failure supersedes cancellation and retains the previous DLL");
    bool called=false;
    auto ui=finishSetup(recovery,cancel,[&]{called=true;});
    suite.test(!recovery && !ui && !called && ui.error().message==recovery.error().message &&
               !retained.empty() && ui.error().message.contains(retained.wstring()),
               L"Setup completion preserves the recovery path over a pending cancel");
    auto late=finishSetup({},true,[&]{called=true;});
    suite.test(!late && !called && late.error().message.contains(L"취소"),
               L"Cancel after a successful transfer still suppresses config apply");
}

void applyTests(TestSuite& suite,const Path& work){
    auto dir=work/L"revalidate",vk=dir/vulkanDirectory;
    fs::create_directories(vk);
    for(auto name:vulkanFiles)fixtureImage(vk/name);
    Config current;
    auto file=dir/L"config.json";
    current.save(file);
    auto prior=readFile(file);
    InstalledServer selected{SetupBackend::LlamaCppVulkan,SetupModel::Two};
    bool probed=probeHardware(dir).hasLocalLlamaServer;
    fs::rename(vk/L"ggml-vulkan.dll",dir/L"withdrawn.dll");
    auto result=finishSetup({},false,[&]{applySetup(dir,current,selected);});
    suite.test(probed && !result && result.error().message.contains(L"Vulkan") && !current.installed &&
               readFile(file)==prior && !fs::exists(dir/L"config.json.tmp"),
               L"Missing Vulkan DLL between initial probe and apply leaves memory and config untouched");
    fs::rename(dir/L"withdrawn.dll",vk/L"ggml-vulkan.dll");
    auto repaired=finishSetup({},false,[&]{applySetup(dir,current,selected);});
    Config loaded;loaded.load(file);
    suite.test(repaired && current.installed==selected && loaded.installed==selected,
               L"Successful revalidation saves only the requested scratch config");
    auto saved=readFile(file);
    {
        auto base=work/L"post-commit",incoming=base/L"incoming",live=base/vulkanDirectory;
        fs::create_directories(incoming);
        fs::create_directories(live);
        for(auto name:vulkanFiles)fixtureImage(incoming/name);
        saveFile(live/vulkanFiles[0],L"old dll");
        auto model=base/L"main.gguf";
        saveFile(model,L"old");
        Config settings;
        settings.save(base/L"config.json");
        ModelUpdates updates(base);
        saveFile(updates.track(model,sha256("new"),3,false),L"new");
        std::atomic_bool stop=false;
        updates.prepare(stop);
        updates.stageRuntime(incoming,live,SetupBackend::LlamaCppVulkan,stop);
        bool refreshed=false;
        Str warning;
        auto committed=finishSetup({},false,[&]{
            updates.apply([&]{applySetup(base,settings,selected);});
        },[&]{
            RuntimeLease released;
            refreshed=true;
            throw std::runtime_error("glossary sync failed");
        },&warning);
        Config persisted;persisted.load(base/L"config.json");
        suite.test(committed && refreshed && warning.contains(L"glossary sync failed") &&
                   persisted.installed==selected && settings.installed==selected &&
                   readFile(model)==L"new" && hasCompleteVulkanRuntime(live),
                   L"Post-commit refresh failure preserves saved config, model and runtime");
    }
    auto noLauncher=attempt([&]{applySetup(dir,current,{SetupBackend::Plamo3Fast,SetupModel::Eight});});
    suite.test(!noLauncher && noLauncher.error().message.contains(L"Fast") &&
               current.installed==selected && readFile(file)==saved,
               L"Missing selected Fast launcher also blocks config apply");
}

void glossaryPathTests(TestSuite& suite,const Path& work){
    using enum SetupBackend;
    auto base=work/L"glossary-routing",fast=base/L"runtime/plamo3-fast/multi-arch";
    auto local=base/glossaryRelative,launcher=fast/glossaryRelative;
    fs::create_directories(local.parent_path());fs::create_directories(launcher.parent_path());
    saveFile(fast/L"plamo3-madoka.cmd",L"rem test fixture only");
    Config selected;selected.installed=InstalledServer{Plamo3Fast,SetupModel::Two};
    auto both=[&](const Path& expected){
        return glossaryPath(base,fast,Plamo3Fast)==expected && glossaryPath(base,fast,LlamaCppVulkan)==expected;
    };
    suite.test(both(local),L"Absent glossaries use the portable creation path");
    saveFile(launcher,L"猫 => 런처\n");
    suite.test(both(launcher),L"Vulkan can fall back to the sole launcher glossary");
    saveFile(local,L"猫 => 휴대용\n");
    suite.test(configuredGlossaryPath(base,selected)==launcher && glossaryPath(base,fast,Plamo3Fast)==launcher,
               L"Fast selects its exact launcher glossary when both files exist");
    selected.installed->backend=LlamaCppVulkan;
    suite.test(configuredGlossaryPath(base,selected)==local && glossaryPath(base,fast,LlamaCppVulkan)==local,
               L"Vulkan prefers the portable glossary when both files exist");
    struct Restore {
        Path saved=glossaryFile();
        ~Restore(){setActiveGlossary(std::nullopt);setConfiguredGlossary(std::move(saved));}
    } restore;
    setConfiguredGlossary(launcher);setActiveGlossary(launcher);
    setConfiguredGlossary(local);
    auto active=glossaryFile();
    suite.test(active==launcher && glossaryLabel(L"猫")==L"런처" && appendTerm(active,L"犬",L"개") &&
               glossaryLabel(L"犬")==L"개" && !readFile(local).contains(L"犬"),
               L"Pending Vulkan leaves active Fast edits and OCR on the launcher file");
    setActiveGlossary(std::nullopt);
    suite.test(glossaryFile()==local && glossaryLabel(L"猫")==L"휴대용" && glossaryLabel(L"犬").empty(),
               L"Stopping Fast switches glossary and invalidates cached terms");
    fs::rename(launcher,base/L"saved-launcher.txt");
    suite.test(both(local),L"Fast falls back to the sole portable glossary");
}
void fastLauncherTests(TestSuite& suite,const Path& work){
    using enum SetupModel;
    auto base=work/L"Fast setup & terms",legacy=work/L"legacy 8B";
    auto arch=base/L"runtime/plamo3-fast/blackwell";
    auto script=arch/L"plamo3-madoka.cmd",fallback=legacy/L"plamo3-madoka.cmd";
    auto portable=base/glossaryRelative,local=arch/glossaryRelative;
    auto cuda=base/cudaDirectory/L"bin/x64";
    for(auto dir:{portable.parent_path(),local.parent_path(),legacy,cuda})fs::create_directories(dir);
    for(auto name:cudaFiles)fixtureImage(cuda/name);
    saveFile(fallback,L"rem legacy fixture only");
    saveFile(portable,L"猫 => 고양이\n");
    Config cfg;
    // Resolve before any setup has been saved, even with a real legacy file.
    fs::create_directories(legacy/L"glossaries");
    saveFile(legacy/glossaryRelative,L"猫 => 레거시\n");
    for(auto bundled:{base/L"runtime/plamo3-fast",base/L"plamo3-fast"}){
        fs::create_directories(bundled/L"glossaries");
        auto cmd=bundled/L"plamo3-madoka.cmd",terms=bundled/glossaryRelative;
        saveFile(cmd,L"rem bundled fixture");
        auto launch=fastLaunchCommand(base,cfg,legacy);
        suite.test(launch.commandLine.contains(cmd.make_preferred().wstring()) && launch.terms==portable &&
                   configuredGlossaryPath(base,cfg)==portable,L"Before setup prefer bundled launcher and root glossary");
        saveFile(terms,L"猫 => 번들\n");
        suite.test(fastLaunchCommand(base,cfg,legacy).terms==terms && configuredGlossaryPath(base,cfg)==terms,
                   L"Before setup editor and launcher both prefer bundled terms over legacy");
        fs::remove(cmd);
    }
    auto external=fastLaunchCommand(base,cfg,legacy);
    suite.test(external.commandLine.contains(fallback.wstring()) && external.terms==portable &&
               configuredGlossaryPath(base,cfg)==portable && fs::is_regular_file(legacy/glossaryRelative),
               L"Removing bundled CMD keeps editor and external Fast launch on root glossary");
    saveFile(script,L"rem compatible fixture only");
    auto choice=[](SetupModel model){return InstalledServer{SetupBackend::Plamo3Fast,model,true};};
    applySetup(base,cfg,choice(Two),legacy);
    auto command=fastLaunchCommand(base,cfg,legacy);
    auto suffix=[](Path file){return L" --glossary \""+file.make_preferred().wstring()+L"\"\"";};
    suite.test(cfg.installed==choice(Two) && command.terms==portable && command.commandLine.ends_with(suffix(portable)) &&
               command.commandLine.contains(modelFilename(Two)) && !command.commandLine.contains(legacy.wstring()),
               L"Compatible Fast command passes quoted portable glossary after launcher defaults");
    saveFile(local,L"猫 => 런처\n");
    auto own=fastLaunchCommand(base,cfg,legacy);
    suite.test(own.terms==local && own.commandLine.ends_with(suffix(local)),
               L"Fast command uses launcher glossary when both files exist");
    Config light=cfg;light.installed=choice(Small);
    suite.test(fastLaunchCommand(base,light,legacy).commandLine.contains(modelFilename(Small)),
               L"Compatible Fast launcher accepts 0.8B primary");

    // The selected build vanishes after the probe, before Apply or a later restart.
    fs::rename(script,arch/L"disabled.txt");
    auto file=base/L"config.json";
    auto before=readFile(file);
    suite.test(fastDirectory(base,true,legacy)==legacy && fs::is_regular_file(fallback),
               L"Only the legacy Blackwell launcher remains after removal");
    for(auto model:{Two,Small}){
        auto desired=choice(model);
        Config current=cfg;
        auto save=attempt([&]{applySetup(base,current,desired,legacy);});
        suite.test(!save && save.error().message.contains(L"8B") && current.installed==cfg.installed &&
                   readFile(file)==before && !fs::exists(base/L"config.json.tmp"),
                   L"Legacy Fast fallback blocks application / "+modelFilename(model));
        Config restart;restart.installed=desired;
        auto launch=attempt([&]{return fastLaunchCommand(base,restart,legacy);});
        suite.test(!launch && launch.error().message.contains(L"8B"),
                   L"Legacy Fast fallback blocks server launch / "+modelFilename(model));
    }
    auto eight=choice(Eight);eight.draft=true;
    applySetup(base,cfg,eight,legacy);
    Config saved;saved.load(file);
    auto allowed=fastLaunchCommand(base,saved,legacy);
    suite.test(saved.installed==eight && allowed.terms==portable && allowed.commandLine.contains(fallback.wstring()) &&
               allowed.commandLine.contains(modelFilename(Eight)) && allowed.commandLine.contains(modelFilename(Small)) &&
               allowed.commandLine.ends_with(suffix(portable)),L"Legacy Fast accepts 8B primary with 0.8B draft");
    suite.test(fastLaunchCommand(base,Config{},legacy).commandLine.ends_with(suffix(portable)),
               L"Original unconfigured launcher also forwards the portable glossary");
    fs::remove(legacy/glossaryRelative);
    auto unsafeBase=work/L"unsafe%TEMP%";
    suite.test(!attempt([&]{fastLaunchCommand(unsafeBase,saved,legacy);}),
               L"Fast rejects command expansion in a portable glossary path");
}
void backendTests(TestSuite& suite,const Path& dir){
    Config next;Status status;
    next.installed=InstalledServer{SetupBackend::LlamaCppVulkan,SetupModel::Two};
    status.online=true;status.activeServer=SetupBackend::Plamo3Fast;
    suite.test(status.serverName(next)==L"plamo3-madoka" && status.pendingNotice(next)==L"llama.cpp (다음 시작 시 변경 예정)",
               L"Active Fast backend remains visible while Vulkan is pending");
    status.activeServer=SetupBackend::LlamaCppVulkan;
    suite.test(status.serverName(next)==L"llama.cpp" && status.pendingNotice(next).empty(),
               L"Vulkan server started and pending notice cleared");
    status.activeServer.reset();
    suite.test(status.serverName(next)==L"외부 서버",L"External server identity is not inferred from pending config");
    auto local=glossaryPath(dir,dir/L"absent",SetupBackend::LlamaCppVulkan);
    suite.test(local==dir/glossaryRelative,L"Portable glossary path without legacy Fast runtime");
    fs::create_directories(local.parent_path());
    saveFile(local,L"まどか => 마도카\n鹿目まどか => 카나메 마도카\nほむら => 호무라\n猫 => 고양이\n"
                   L"草 => <|plamo:tag|>bad\n#猫 => skip\n");
    GlossaryMatcher dictionary(readFile(local));
    History history{{L"ほむら",L"호무라"}};
    auto words=[&](const Str& input,bool ui){
        return payload(input,history,ui,&dictionary).GetNamedObject(L"chat_template_kwargs");
    };
    auto entries=words(L"鹿目まどかと草",false).GetNamedArray(L"glossary");
    suite.test(entries.Size()==2 && str(entries.GetObjectAt(0),L"source")==L"鹿目まどか" &&
               str(entries.GetObjectAt(0),L"target")==L"카나메 마도카" && str(entries.GetObjectAt(1),L"source")==L"ほむら",
               L"Vulkan chat_template_kwargs glossary / longest match, history, no reserved tokens");
    auto separate=words(L"鹿目まどかとまどか",true).GetNamedArray(L"glossary");
    suite.test(separate.Size()==2 && str(separate.GetObjectAt(0),L"source")==L"まどか" &&
               str(separate.GetObjectAt(1),L"source")==L"鹿目まどか",
               L"Vulkan UI glossary keeps standalone shorter aliases in file order and omits history");
    suite.test(!words(L"犬",true).HasKey(L"glossary") &&
               !payload(L"ほむら",history).GetNamedObject(L"chat_template_kwargs").HasKey(L"glossary"),
               L"Empty match and Fast requests have no glossary override");
}
void windowTests(TestSuite& suite,const HardwareProbe& hw){
    auto instance=GetModuleHandleW(nullptr);
    Status status;
    TrayPill tray(suite.cfg,status);tray.event=[](UINT){};tray.notice=[](Str){};
    tray.create(instance,true);auto pill=tray.handle();
    OverlayWindow overlay;overlay.create(instance,pill);
    SettingsWindow settings(suite.cfg,status);settings.createHidden(instance);
    auto termsWindow=CreateDialogParamW(instance,MAKEINTRESOURCEW(101),pill,glossaryDialog,0);
    SendMessageW(pill,WM_RBUTTONUP,0,0);
    HWND popup=nullptr;
    while((popup=FindWindowExW(nullptr,popup,L"Madodra.Menu",nullptr))){
        DWORD pid{};GetWindowThreadProcessId(popup,&pid);if(pid==GetCurrentProcessId())break;
    }
    auto instanceIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
    for(auto scale:{100u,125u,150u}){
        unsigned dpi=scale*96/100;
        SetupWindow dialog;
        dialog.createHidden(instance,settings.window,hw);
        auto h=dialog.handle();
        auto suffix=std::to_wstring(scale);
        auto png=suite.scratch/(L"setup_"+suffix+L".png");
        RECT roomy{0,0,1920,1080};
        dialog.preview(png,dpi,&roomy);
        settings.preview(suite.scratch/(L"settings_"+suffix+L".png"),dpi,&roomy);
        RECT tall{};
        winrt::check_bool(GetWindowRect(settings.window,&tall));
        RECT shortWork{0,0,1366,728},outer{};
        settings.preview(suite.scratch/(L"settings_compact_"+suffix+L".png"),dpi,&shortWork);
        bool inside=GetWindowRect(settings.window,&outer) && outer.left>=0 && outer.top>=0 &&
                    outer.right<=shortWork.right && outer.bottom<=shortWork.bottom;
        for(auto field:{settings.src,settings.dst}){
            RECT box{};
            inside&=GetWindowRect(field,&box) && box.top>=outer.top && box.bottom<=outer.bottom &&
                    box.left>=outer.left && box.right<=outer.right && box.right>box.left;
        }
        suite.test(inside,L"Settings actions and edits fit 1366x728 work area / "+suffix+L"%");
        if(dpi==144){
            int clicked=0;
            settings.command=[&](int id){clicked=id;};
            auto px=[&](int value){return MulDiv(value,settings.dpi,96);};
            SendMessageW(settings.window,WM_LBUTTONUP,0,MAKELPARAM(px(723),px(504)));
            settings.command={};
            suite.test(inside && tall.bottom-tall.top>728 && settings.dpi<dpi && clicked==openLogs,
                       L"Same 150% DPI tall to short transition keeps log folder action visible and clickable");
            for(auto event:{WM_DISPLAYCHANGE,WM_SETTINGCHANGE}){
                settings.displayEvent(WM_EXITSIZEMOVE,0,false,dpi,&roomy);
                settings.displayEvent(WM_SIZE,SIZE_MINIMIZED,true,dpi,&roomy);
                settings.displayEvent(event,event==WM_SETTINGCHANGE?SPI_SETWORKAREA:0,true,dpi,&shortWork);
                RECT before{},after{};
                bool deferred=GetWindowRect(settings.window,&before) && before.bottom-before.top>728 && settings.dpi==dpi;
                settings.displayEvent(WM_SIZE,SIZE_RESTORED,false,dpi,&shortWork);
                bool restored=GetWindowRect(settings.window,&after) && after.top>=shortWork.top &&
                              after.bottom<=shortWork.bottom && after.left>=shortWork.left && after.right<=shortWork.right &&
                              after.bottom-after.top==outer.bottom-outer.top && settings.dpi<dpi;
                suite.test(deferred && restored,event==WM_DISPLAYCHANGE?
                           L"Minimized settings defer display change until same-DPI restore":
                           L"Minimized settings defer work-area change until same-DPI restore");
            }
            for(auto message:{WM_EXITSIZEMOVE,WM_DISPLAYCHANGE}){
                SetWindowPos(settings.window,nullptr,0,0,320,200,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                SendMessageW(settings.window,message,0,0);
                RECT resized{};
                suite.test(GetWindowRect(settings.window,&resized) && resized.right-resized.left>320 &&
                           resized.bottom-resized.top>200,message==WM_EXITSIZEMOVE?
                           L"Moving settings rechecks monitor work area":L"Display change rechecks settings work area");
            }
        }
        auto image=OwnedFrame::load(png);
        auto icon=reinterpret_cast<HICON>(SendMessageW(h,WM_GETICON,ICON_SMALL,0));
        suite.test(image.w==MulDiv(640,dpi,96) && image.h==MulDiv(566,dpi,96) && icon && instanceIcon &&
             reinterpret_cast<HICON>(GetClassLongPtrW(h,GCLP_HICON))==instanceIcon &&
             reinterpret_cast<HICON>(GetClassLongPtrW(settings.window,GCLP_HICON))==instanceIcon,
             L"Settings and setup layout + icon 1 / "+suffix+L"%");
        auto action=GetDlgItem(h,SetupWindow::installId);
        auto consent=GetDlgItem(h,SetupWindow::consentId);
        EnableWindow(h,FALSE);
        MSG enter{consent,WM_KEYDOWN,VK_RETURN},escape{h,WM_KEYDOWN,VK_ESCAPE};
        suite.test(!dialog.dispatch(enter) && !dialog.dispatch(escape) && dialog.handle()==h && !IsWindowEnabled(action),
                   L"Disabled setup ignores child Enter and window Escape");
        EnableWindow(h,TRUE);
        bool disabled=action && consent && !IsWindowEnabled(action);
        SendMessageW(consent,BM_CLICK,0,0);
        bool enabled=IsWindowEnabled(action)!=FALSE;
        SendMessageW(consent,BM_CLICK,0,0);
        suite.test(disabled && enabled && !IsWindowEnabled(action),L"Setup consent gates install / "+suffix+L"%");
        if(dpi==144){
            RECT workArea{0,0,1366,728},windowRect{},installRect{},cancelRect{};
            dialog.preview(suite.scratch/L"setup_150_compact.png",dpi,&workArea);
            GetWindowRect(h,&windowRect);GetWindowRect(action,&installRect);
            GetWindowRect(GetDlgItem(h,IDCANCEL),&cancelRect);
            auto fits=[&](RECT r){return r.top>=0 && r.bottom<=728 && r.left>=0 && r.right<=1366 && r.bottom>r.top;};
            suite.test(windowRect.bottom-windowRect.top<=728 && fits(windowRect) && fits(installRect) && fits(cancelRect),
                       L"Setup and both actions inside 1366x728 work area at 150% DPI");
            suite.logLine(std::format(L"Compact 150% outer {}x{} install bottom {} cancel bottom {}",
                   windowRect.right-windowRect.left,windowRect.bottom-windowRect.top,installRect.bottom,cancelRect.bottom));
        }
        for(auto [handle,label]:std::initializer_list<std::pair<HWND,const wchar_t*>>{
            {pill,L"tray"},{overlay.handle(),L"overlay"},{settings.window,L"settings"},{termsWindow,L"glossary"},
            {popup,L"popup"},{h,L"setup"}}){
            DWORD affinity=0;
            suite.test(handle && GetWindowDisplayAffinity(handle,&affinity) && affinity==0x11,
                       Str(L"WDA 0x11 / ")+label+L" / "+suffix+L"%");
        }
    }
    DestroyWindow(termsWindow);DestroyWindow(pill);
    MSG quitMessage{};PeekMessageW(&quitMessage,nullptr,WM_QUIT,WM_QUIT,PM_REMOVE);
}
}

void TestSuite::downloader(){
    using enum SetupModel;
    using enum SetupBackend;
    auto work=scratch/std::format(L"downloader-{}",GetTickCount64());fs::create_directories(work);
    constexpr uint64_t GiB=1ull<<30;
    for(uint64_t bytes:{0ull,128ull<<20,2*GiB,3*GiB-1,3*GiB,3960ull<<20}){
        HardwareProbe probe;
        probe.vramBytes=bytes;
        for(auto model:{Small,Two,Eight}){
            const bool cpu=model==Small && bytes<3*GiB;
            const auto args=llamaServerArgs(model,probe,8);
            test(useCpuForSmallLlama(probe,model)==cpu &&
                 args.contains(modelFilename(model)) &&
                 args.contains(cpu?L" -ngl 0 --device none -t 4 --ctx-size":L" -ngl 99 --ctx-size") &&
                 args.contains(L"--device")==cpu && args.contains(L" -t ")==cpu,
                 std::format(L"llama.cpp / {} bytes / {}",bytes,modelFilename(model)));
        }
    }
    for(auto [threads,count]:{std::pair{0u,2}, {2u,2}, {12u,6}, {16u,8}, {64u,8}})
        test(llamaServerArgs(Small,{},threads).contains(std::format(L" -t {} ",count)),
             std::format(L"Game CPU budget / {} logical threads",threads));
    auto profile=[&](const wchar_t* name,unsigned gib,int major,int minor,int version,bool dlls,bool llama,
                     SetupBackend backend,SetupModel model,bool blackwell,bool needsCuda,bool needsVulkan){
        HardwareProbe hw{name,gib*GiB,major>0,major,minor,version,dlls,llama};
        auto rec=recommendSetup(hw);
        test(rec.backend==backend && rec.model==model && rec.blackwell==blackwell && rec.needsCudaRuntime==needsCuda &&
             rec.needsVulkanServer==needsVulkan && rec.canDraft==(backend==Plamo3Fast && gib>=12),
             Str(L"GPU recommendation / ")+name);
    };
    profile(L"RTX 5070 Ti",16,12,0,13000,true,false,Plamo3Fast,Eight,true,false,false);
    profile(L"RTX 5070 Ti missing runtime",16,12,0,13000,false,false,Plamo3Fast,Eight,true,true,false);
    profile(L"RTX 4060",8,8,9,13000,false,false,Plamo3Fast,Two,false,true,false);
    profile(L"GTX 1650",4,7,5,13000,true,false,Plamo3Fast,Small,false,false,false);
    profile(L"A100 sm_80",40,8,0,13000,true,false,LlamaCppVulkan,Eight,false,false,true);
    profile(L"H100 sm_90",80,9,0,13000,true,false,LlamaCppVulkan,Eight,false,false,true);
    profile(L"GTX 1080",8,6,1,13000,true,false,LlamaCppVulkan,Two,false,false,true);
    profile(L"RX 7800 XT",16,0,0,0,false,true,LlamaCppVulkan,Eight,false,false,false);
    profile(L"Intel Arc",6,0,0,0,false,false,LlamaCppVulkan,Two,false,false,true);
    profile(L"RTX 3080 driver 12",10,8,6,12999,true,false,LlamaCppVulkan,Eight,false,false,true);
    profile(L"RTX 3080 driver 13",10,8,6,13000,true,false,Plamo3Fast,Eight,false,false,false);
    for(auto host:{L"huggingface.co",L"cdn-lfs.huggingface.co",L"cdn-lfs-us-1.huggingface.co",
        L"cdn-lfs-eu-1.huggingface.co",L"cas-bridge.xethub.hf.co",L"pypi.org",L"files.pythonhosted.org",
        L"api.github.com",L"github.com",L"objects.githubusercontent.com",L"release-assets.githubusercontent.com"})
        test(allowedUrl(Str(L"https://")+host+L":443/artifact?a=b",8),Str(L"HTTPS allowed / ")+host);
    for(auto url:{L"http://github.com/",L"https://evil.net",L"https://huggingface.co.evil.com",
        L"https://huggingface.co@evil.com",L"https://u@pypi.org",L"https://github.com:80",L"ftp://github.com",
        L"https://github.com:444/",L"https://github.com\\@evil.net",L"https://github.com#evil",L"https://127.0.0.1/",
        L"https://us.aws.cdn.hf.co/file",L"//github.com/file",L"https://github.com\r\nHost: evil"})
        test(!allowedUrl(url),Str(L"Disallowed URL / ")+Str(url).substr(0,Str(url).find(L'\r')));
    test(!allowedUrl(L"https://github.com/a",9),L"Reject ninth redirect");
    test(allowedUrl(L"https://us.aws.cdn.hf.co/model",1,true) &&
        !allowedUrl(L"https://us.aws.cdn.hf.co/model",0,true) &&
        !allowedUrl(L"https://us.aws.cdn.hf.co/model",1,false) &&
        !allowedUrl(L"https://us.aws.cdn.hf.co.evil.net/model",1,true),L"HF CDN only for model redirects");
    std::atomic_bool stop=false;
    test(!attempt([&]{installSetup(work,{{Plamo3Fast,Eight},false,false},stop,{});}) && fs::is_empty(work),
         L"Missing consent blocks all network and file changes");
    {
        auto mainFile=work/L"main.gguf",draftFile=work/L"draft.gguf";
        saveFile(mainFile,L"old");
        {
            ModelUpdates pending(work);
            saveFile(pending.track(mainFile,sha256("new"),3,false),L"new");
            test(readFile(mainFile)==L"old",L"Model download leaves live files untouched while runtime is pending");
        }
        ModelUpdates pending(work);
        saveFile(pending.track(mainFile,sha256("new"),3,false),L"new");
        saveFile(pending.track(draftFile,sha256("verified"),8,false),L"verified");
        bool replaced=false;
        pending.prepare(stop);
        auto result=attempt([&]{pending.apply([&]{
            replaced=readFile(mainFile)==L"new";
            throw std::runtime_error("Settings failure");
        });});
        test(!result && replaced && readFile(mainFile)==L"old" && readFile(draftFile)==L"verified",
             L"Failed apply restores old models and retains verified additions");
    }
    for(bool cancelCopy:{true,false}){
        auto target=work/L"copy-model.gguf";
        std::string bytes(4*1024*1024,'A');
        std::ofstream(target,std::ios::binary).write(bytes.data(),std::streamsize(bytes.size()));
        ModelUpdates models(work);
        auto staged=models.track(target,sha256("new"),3,false);
        saveFile(staged,L"new");
        std::atomic_bool cancelled=false;
        const auto uiThread=GetCurrentThreadId();
        bool copied=false,preparedCopy=false;
        std::jthread worker([&]{
            auto noLinks=[](LPCWSTR,LPCWSTR,LPSECURITY_ATTRIBUTES)->BOOL{return FALSE;};
            preparedCopy=bool(attempt([&]{models.prepare(cancelled,[&](const SetupProgress& info){
                if(info.status==L"기존 모델 백업 중" && info.bytesDone){
                    copied=GetCurrentThreadId()!=uiThread && info.bytesTotal==bytes.size();
                    if(cancelCopy)cancelled=true;
                }
            },noLinks);}));
        });
        worker.join();
        bool applied=false;
        auto publish=attempt([&]{models.apply([&]{applied=true;throw std::runtime_error("rollback");});});
        test(copied && !publish && preparedCopy==!cancelCopy && applied==!cancelCopy && cancelled==cancelCopy &&
             fileSha256(target)==sha256(bytes),cancelCopy?L"Worker cancels non-hardlink model backup before UI apply":
                                                        L"Worker prepares fallback copy for UI rollback");
    }
    for(bool reused:{false,true})for(bool missing:{false,true}){
        ModelUpdates models(work);
        auto target=work/L"main.gguf",draft=work/L"draft.gguf";
        saveFile(draft,L"good");
        saveFile(models.track(target,sha256("new"),3,false),L"new");
        auto source=models.track(draft,sha256("good"),4,reused);
        if(!reused)saveFile(source,L"good");
        if(missing)fs::remove(source);else saveFile(source,L"evil");
        bool saved=false;
        test(!attempt([&]{models.prepare(stop);models.apply([&]{saved=true;});}) && !saved && readFile(target)==L"old",
             std::format(L"Tampered model rejects entire set / reused={} deleted={}",reused,missing));
    }
    auto hf=JsonObject::Parse(LR"({"id":"pfnet/plamo-3-translate-8b-GGUF","siblings":[{"rfilename":"plamo-3-translate-8b-Q4_K_M.gguf","lfs":{"size":5280445728,"sha256":"94e5d3f91b421f7c8900ddaac27b11a19f7441426c954bbb25a2fd60a1640187"}}]})");
    test(modelAsset(hf,Eight).size==5280445728ull && !attempt([&]{modelAsset(hf,Two);}),
        L"HF repository + filename binding and 64-bit LFS size");
    auto wheel=JsonObject::Parse(LR"({"urls":[{"filename":"nvidia_cublas-13.11.0.59-py3-none-win_amd64.whl","url":"https://files.pythonhosted.org/packages/abc/nvidia_cublas-13.11.0.59-py3-none-win_amd64.whl","size":123,"digests":{"sha256":"d588500dea1bbb55139862456cfb9d869c984ffd408a28f04351a47f19eec3b0"}}]})");
    test(runtimeAsset(wheel,Package::Cublas).size==123 && !attempt([&]{runtimeAsset(wheel,Package::CudaRuntime);}),
        L"PyPI exact CUDA 13 package and wheel platform");
    auto github=JsonObject::Parse(LR"({"assets":[{"name":"llama-b13504-bin-win-vulkan-x64.zip","size":31038366,"browser_download_url":"https://github.com/ggml-org/llama.cpp/releases/download/b13504/llama-b13504-bin-win-vulkan-x64.zip","digest":"sha256:f3901a2d52d93a5f22b30925da3c676938cd695b7c7534fba349d97ea161a608"}]})");
    test(runtimeAsset(github,Package::Vulkan).size==31038366,L"GitHub Vulkan x64 release bound to pinned SHA-256");
    github.GetNamedArray(L"assets").GetObjectAt(0).Remove(L"digest");
    test(!attempt([&]{runtimeAsset(github,Package::Vulkan);}),L"Missing GitHub digest fails closed");
    auto file=work/L"data.gguf",legacyPart=work/L"data.gguf.part",stale=work/L"data.gguf.1234.5678.part";
    auto currentPart=[&]()->Path{
        for(auto& entry:fs::directory_iterator(work)){
            auto name=entry.path().filename().wstring();
            if(name.starts_with(std::format(L"data.gguf.{}.",GetCurrentProcessId())) && name.ends_with(L".part"))
                return entry.path();
        }
        return {};
    };
    saveFile(legacyPart,L"interrupted");saveFile(stale,L"older download");
    saveFile(work/L"data.gguf.notes.part",L"unrelated");
    saveFile(file,L"old");
    Path part;
    uint64_t received=0;int updates=0;bool good=true;
    auto passDownload=attempt([&]{mockTransfer(file,false,stop,[&](const SetupProgress& info){
        if(!updates)part=currentPart();
        good&=info.bytesDone>received && info.bytesTotal==1000000 && info.speedBps>0 && fs::exists(part);
        received=info.bytesDone;
        if(!updates++)good&=readFile(file)==L"old";
    });});
    test(passDownload && good && received==1000000 && updates>1 && !fs::exists(part) && fs::file_size(file)==received,
         L"WinHTTP loopback / atomic replace, multi-chunk BCrypt and progress"+(passDownload?Str{}:passDownload.error().message));
    test(passDownload && !fs::exists(legacyPart) && !fs::exists(stale) && !part.empty() &&
         currentPart().empty() && readFile(work/L"data.gguf.notes.part")==L"unrelated",
         L"Retry cleans legacy and unique stale partials only");
    saveFile(file,L"untouched");
    auto tamper=attempt([&]{mockTransfer(file,true,stop,{});});
    test(!tamper && tamper.error().message.find(L"SHA-256")!=Str::npos && readFile(file)==L"untouched" && currentPart().empty(),
         L"Single-byte tamper preserves destination and removes partial");
    Path cancelledPart;saveFile(stale,L"interrupted");
    test(!attempt([&]{mockTransfer(file,false,stop,[&](const SetupProgress&){cancelledPart=currentPart();stop=true;});}) && stop &&
         readFile(file)==L"untouched" && currentPart().empty() && !fs::exists(stale),
         L"In-flight cancellation preserves destination and removes partial");
    test(!cancelledPart.empty() && cancelledPart!=part,L"Per-attempt temporary names are unique");
    stop=false;
    auto began=Clock::now();
    auto stalled=attempt([&]{mockTransfer(file,false,stop,{},false,30s,true);});
    test(!stalled && stop && stalled.error().message.contains(L"취소") && Clock::now()-began<2s &&
         readFile(file)==L"untouched" && currentPart().empty(),
         L"Setup cancellation interrupts a stalled WinHTTP read and closes the request");
    archiveTests(*this,work);
    runtimeTests(*this,work);
    publicationCancellationTests(*this,work);
    applyTests(*this,work);
    glossaryPathTests(*this,work);
    fastLauncherTests(*this,work);
    backendTests(*this,work);
    Config installed;
    installed.installed=InstalledServer{LlamaCppVulkan,Two};
    auto command=serverArguments(installed);
    test(command.starts_with(L"--host 127.0.0.1 --port 18082 --model \"models\\plamo-3-translate-2b-Q4_K_M.gguf\" -ngl 99 --ctx-size 4096 --parallel 4"),
         L"Vulkan loopback server arguments");
    auto langs=payload(L"猫",{}).GetNamedObject(L"chat_template_kwargs");
    test(str(langs,L"source_lang")==L"ja" && str(langs,L"target_lang")==L"ko",L"llama.cpp Japanese to Korean template");
    installed.save(work/L"config.json");
    Config loaded;loaded.load(work/L"config.json");
    test(loaded.installed==installed.installed && serverArguments(loaded)==command,L"Setup configuration round trip in scratch");
    for(unsigned port:{8080u,8081u,18083u}){
        installed.managedPort=port;
        test(!attempt([&]{serverArguments(installed);}),L"Vulkan port blocked / "+std::to_wstring(port));
    }
    installed.managedPort=18082;installed.host=L"http://0.0.0.0:18082";
    test(!attempt([&]{serverArguments(installed);}),L"Vulkan wildcard bind blocked");
    loaded.installed=InstalledServer{Plamo3Fast,Eight,true,true};
    test(serverArguments(loaded).ends_with(L"--draft \"models\\plamo-3-translate-0.8b-Q4_K_M.gguf\""),
         L"Fast explicit draft model path");
    auto hw=probeHardware(scratch);
    logLine(std::format(L"GPU  {} · sm_{}{} · driver {} · DLL {} · scratch {}",hw.gpu,hw.major,hw.minor,
                       hw.cuDriverVersion,hw.hasAllThreeCuda13Dlls,scratch.wstring()));
    windowTests(*this,hw);
}
}
