#include "settings_window.h"
#include "overlay_window.h"
#include "tray_pill.h"
#include "tests.h"
#include "app_controller.h"
#include "ui_ocr.h"

namespace md {
namespace {
// Map shipped images without running their initializers. Check both thunk
// tables, resolving ordinal imports against the actual export name table.
struct Image {
    HMODULE handle;
    const BYTE* base;
    explicit Image(const Path& path):
        handle(LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_AS_IMAGE_RESOURCE)),
        base(reinterpret_cast<const BYTE*>(reinterpret_cast<uintptr_t>(handle)&~uintptr_t(3))){
        winrt::check_pointer(handle);
    }
    Image(const Image&)=delete;
    ~Image(){FreeLibrary(handle);}
    template<class T>const T* at(size_t offset)const{return reinterpret_cast<const T*>(base+offset);}
    DWORD directory(int index)const{
        auto pe=at<IMAGE_NT_HEADERS>(at<IMAGE_DOS_HEADER>(0)->e_lfanew);
        require(pe->Signature==IMAGE_NT_SIGNATURE && pe->OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC,
                "Expected a PE32+ image");
        return pe->OptionalHeader.DataDirectory[index].VirtualAddress;
    }
};

std::string exportName(const char* module,DWORD ordinal){
    auto local=root/L"ocr_gpu"/module;
    wchar_t system[MAX_PATH]{};
    require(GetSystemDirectoryW(system,MAX_PATH)!=0,"Missing system directory");
    Image image(fs::exists(local)?local:Path(system)/module);
    auto rva=image.directory(IMAGE_DIRECTORY_ENTRY_EXPORT);
    require(rva!=0,"Ordinal import has no export directory");
    auto dir=image.at<IMAGE_EXPORT_DIRECTORY>(rva);
    auto indices=image.at<WORD>(dir->AddressOfNameOrdinals);
    auto namesByIndex=image.at<DWORD>(dir->AddressOfNames);
    for(DWORD i=0;i<dir->NumberOfNames;++i)
        if(indices[i]+dir->Base==ordinal)return image.at<char>(namesByIndex[i]);
    throw std::runtime_error("Unresolved ordinal import");
}

void checkImports(const Path& file){
    Image image(file);
    constexpr std::string_view blocked[]{"OpenProcess","ReadProcessMemory","WriteProcessMemory","VirtualAllocEx",
        "CreateRemoteThread","SetWindowsHookEx","SendInput","keybd_event","mouse_event","InjectTouchInput",
        "InjectSyntheticPointerInput"};
    unsigned normal=0,delay=0,ordinals=0;
    auto inspect=[&](DWORD dll,DWORD table,unsigned& count){
        require(table!=0,"Missing import name table");
        auto module=image.at<char>(dll);
        for(auto t=image.at<IMAGE_THUNK_DATA>(table);t->u1.AddressOfData;++t){
            ++count;
            std::string fn;
            if(IMAGE_SNAP_BY_ORDINAL(t->u1.Ordinal)){
                auto ordinal=DWORD(IMAGE_ORDINAL(t->u1.Ordinal));
                fn=exportName(module,ordinal);
                output(wide(module)+L" #"+std::to_wstring(ordinal)+L" -> "+wide(fn));
                ++ordinals;
            }else fn=image.at<IMAGE_IMPORT_BY_NAME>(t->u1.AddressOfData)->Name;
            for(auto name:blocked)require(!fn.starts_with(name),"Forbidden PE import");
        }
    };
    if(auto rva=image.directory(IMAGE_DIRECTORY_ENTRY_IMPORT))
        for(auto d=image.at<IMAGE_IMPORT_DESCRIPTOR>(rva);d->Name;++d)
            inspect(d->Name,d->OriginalFirstThunk?d->OriginalFirstThunk:d->FirstThunk,normal);
    if(auto rva=image.directory(IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT))
        for(auto d=image.at<IMAGE_DELAYLOAD_DESCRIPTOR>(rva);d->DllNameRVA;++d){
            require((d->Attributes.AllAttributes&1)!=0,"Unsupported delay import");
            inspect(d->DllNameRVA,d->ImportNameTableRVA,delay);
        }
    output(file.filename().wstring()+L" normal="+std::to_wstring(normal)+L" delay="+std::to_wstring(delay)+
           L" ordinals="+std::to_wstring(ordinals));
}
}
void TestSuite::workerModelSwitch(){
    // Run the real worker without attaching a game or starting the server.
    // Its status can only change when prepareOcr has actually finished.
    if(ocrModels(root/L"ocr_gpu",0,4096,L"5s").filename()!=L"models_5s"){
        recordSkip(L"worker switch / Hybrid 5S unavailable");
        return;
    }
    AppController controller;
    controller.cfg.cache=(scratch/L"worker-model.json").wstring();
    controller.cfg.ocrBackend=L"auto";
    controller.cfg.ocrModel=L"v5";
    controller.startThread(nullptr,false);
    auto readyTier=[&](const Str& wanted){
        auto until=Clock::now()+40s;
        Str note,tier,status;
        while(Clock::now()<until){
            controller.take(note,tier,status);
            if(tier==wanted && status.contains(wanted))return true;
            std::this_thread::sleep_for(30ms);
        }
        return false;
    };
    bool first=readyTier(L"v5");
    controller.cfg.ocrModel=L"5s";
    controller.update({},false,false);
    Str message,tier,status;
    controller.take(message,tier,status);
    bool invalidated=tier.empty() && status.empty();
    bool switched=readyTier(L"5S");
    controller.shutdown();
    test(first && invalidated && switched,L"Worker replaces v5 with 5S on the same backend and drops the old badge");
}

void TestSuite::storage() {
    {
        auto base = scratch / L"tiers", mobile = base / L"models", medium = base / L"models_v6_medium";
        test(ocrModels(base, 0, 16384) == mobile, L"Missing v6 directory selects v5");
        fs::create_directories(medium);
        for (auto file : {L"det.onnx", L"rec.onnx"}) saveFile(medium / file, L"fixture");
        test(ocrModels(base, 0, 16384) == mobile, L"Missing v6 dictionary selects v5");
        saveFile(medium / L"dict.txt", L"fixture");
        test(ocrModels(base, 0, 8192) == medium && ocrModels(base, 1, 16384) == medium,
             L"8192 MiB and above selects v6M");
        test(ocrModels(base, 1, 8191) == mobile && ocrModels(base, -1, 16384) == mobile,
             L"CPU and smaller GPUs select v5");
        Config preview;
        preview.ocrBackend=L"winrt";preview.ocrModel=L"v6m";
        test(previewOcrTier(preview).empty(),L"Windows OCR preview has no model badge");
        preview.ocrBackend=L"cpu";preview.ocrModel=L"v6s";
        fs::create_directories(mobile);
        for(auto name:{L"det.onnx",L"rec.onnx",L"dict.txt"})saveFile(mobile/name,L"fixture");
        saveFile(base/L"madodra_ocr_gpu.dll",L"metadata only");
        test(previewOcrTier(preview,base)==L"v5",L"Missing requested model previews actual v5 fallback");
        test(ocrModels(base,0,8192,L"5s")==mobile && ocrModels(base,0,8192,L"v6s")==mobile,
             L"Absent explicit OCR models fall back to v5");
        for(auto folder:{L"models_5s",L"models_v6_small"}){
            fs::create_directories(base/folder);
            for(auto file:{L"det.onnx",L"rec.onnx",L"dict.txt"})saveFile(base/folder/file,L"fixture");
        }
        test(ocrModels(base,1,4096)==base/L"models_5s" && ocrModels(base,1,8192)==medium &&
             ocrModels(base,-1,0)==mobile,L"OCR Auto selects 5S, v6M or CPU v5");
        test(ocrModels(base,0,4096,L"v6m")==medium && ocrModels(base,0,16384,L"5s")==base/L"models_5s" &&
             ocrModels(base,0,4096,L"v6s")==base/L"models_v6_small" && ocrModels(base,0,16384,L"v5")==mobile,
             L"OCR model override independent of GPU capacity");
        Config selected,loaded;
        auto file=scratch/L"model.json";
        bool ok=ocrModelChoice(L"auto",-1).value==L"v5" && ocrModelChoice(L"v5",1).value==L"auto";
        selected.ocrBackend=L"gpu#1";
        for(auto value:{L"auto",L"v6m",L"5s",L"v6s",L"v5"}){
            selected.ocrModel=value;
            selected.save(file);
            loaded.load(file);
            ok&=loaded.sameOcr(selected);
            loaded.ocrModel=ocrModelChoice(value,1).value;
            ok&=!loaded.sameOcr(selected);
        }
        test(ok,L"Model selector roundtrip, wrap and reload on model-only changes");
        for(auto json:{L"{}",LR"({"ocr_model":"unknown"})"}){
            saveFile(file,json);
            loaded.ocrModel=L"5s";
            loaded.load(file);
            test(loaded.ocrModel==L"auto",Str(L"Legacy or invalid OCR model defaults to auto / ")+json);
        }
    }
    {
        bool roundtrip = copy.ocrBackend == L"auto" && !validBackend(L"gpu#-1") && !validBackend(L"gpu:");
        for (auto backend : {L"auto", L"winrt", L"cpu", L"gpu#1", L"gpu:NVIDIA GeForce GTX 1650"}) {
            Config selected, loaded;
            selected.ocrBackend = backend;
            selected.save(scratch / L"ocr.json");
            loaded.load(scratch / L"ocr.json");
            roundtrip &= loaded.ocrBackend == backend;
        }
        test(roundtrip, L"OCR backend selection and persistence");
        auto& choices = ocrChoices();
        bool unique = choices.size() >= 2;
        for (auto& choice : choices) {
            unique &= std::ranges::count(choices, choice.value, &OcrChoice::value) == 1;
            if (choice.index >= 0) unique &= ocrChoice(L"gpu#" + std::to_wstring(choice.index)).value == choice.value;
        }
        test(unique && ocrChoice(L"auto", -1).value == L"winrt" && ocrChoice(L"winrt", 1).value == L"auto",
             L"Unique adapters and selector wraparound / " + choices.front().label);
    }
    bool scale = true;
    for (int h : {720, 1080, 1440})
        for (int dpi : {96, 120, 144}) {
            auto view = viewport(MulDiv(h * 16 / 9, dpi, 96), MulDiv(h, dpi, 96));
            for (auto r : copy.regions) {
                auto px = r.pixels(view);
                scale &= Roi::ratio(px, view).pixels(view) == px && std::abs(px.y - r.y * view.h) < 1;
            }
        }
    test(scale && viewport(2560, 1080) == Rect{320, 0, 1920, 1080} && viewport(1920, 1200) == Rect{0, 60, 1920, 1080},
         L"ROI / DPI / letterbox / config");
    test(!attempt([] { Roi{.1, .1, .00001, .1}.pixels({0, 0, 1280, 720}); }), L"Subpixel manual rectangle rejected");
    test(serverArguments(cfg) == L"--port 18082 --slots 4 --max-ctx 4096", L"Four-slot server arguments");
    copy.savedEndpoint = copy.host;
    copy.savedPort = copy.managedPort;
    copy.host = L"http://127.0.0.1:19195";
    copy.managedPort = 19195;
    copy.save(cfgPath);
    Config reload;
    reload.load(cfgPath);
    test(reload.host == cfg.host && reload.managedPort == cfg.managedPort && reload.serverSlots == 4 &&
             reload.serverCtx == 4096,
         L"Session overrides do not change saved server endpoint");
    {
        Path path = scratch / L"probe.json";
        saveFile(path, L"malformed");
        Cache probeCache(path, 20000, true);
        probeCache.set(L"test", L"value");
        probeCache.flush(true);
        test(!probeCache.writable && !probeCache.recovered && readFile(path) == L"malformed" &&
                 !fs::exists(scratch / L"probe.json.corrupt"),
             L"Idle probe cannot repair or modify a malformed cache");
        Cache updates(scratch / L"lru.json", 2);
        updates.set(L"a", L"first");
        updates.set(L"b", L"second");
        updates.set(L"a", L"updated");
        updates.set(L"c", L"third");
        updates.flush(true);
        Cache persisted(scratch / L"lru.json", 2);
        test(updates.size() == 2 && updates.get(L"a") == L"updated" && updates.get(L"b").empty() &&
                 persisted.get(L"a") == L"updated" && persisted.get(L"c") == L"third",
             L"LRU update preserves node and promotes it before eviction");
    }
    auto cachePath = scratch / L"cache.json";
    {
        Cache c(cachePath, 2);
        c.set(L"a", L"가");
        c.set(L"b", L"나");
        c.get(L"a");
        c.set(L"c", L"다");
        c.flush(true);
    }
    Cache c(cachePath, 2);
    test(c.get(L"b").empty() && c.get(L"a") == L"가", L"LRU persistence");
    {
        auto saved = readFile(cachePath);
        winrt::handle exclusive(CreateFileW(cachePath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        Cache locked(cachePath);
        exclusive.close();
        locked.set(L"x", L"y");
        locked.flush(true);
        test(!locked.writable && !locked.recovered && !attempt([&] { locked.clear(); }) &&
                 readFile(cachePath) == saved,
             L"Sharing violation never overwrites a valid cache");
    }
    auto corrupt = scratch / L"corrupt.json";
    saveFile(corrupt, L"[[\"a\",\"b\"],42]");
    Cache repaired(corrupt);
    test(repaired.recovered && repaired.size() == 0, L"Partial corrupt cache discarded");
    test(readFile(scratch / L"corrupt.json.corrupt") == readFile(corrupt), L"Malformed cache backup");
    repaired.set(L"ja", L"ko");
    repaired.flush(true);
    test(Cache(corrupt).get(L"ja") == L"ko", L"Recovered cache remains writable");
    repaired.clear();
    test(Cache(corrupt).size() == 0, L"Clear cache persisted");
    auto invalid = scratch / L"invalid.txt";
    {
        std::ofstream bad(invalid, std::ios::binary);
        bad << "\xc0\xaf";
    }
    test(!attempt([&] { appendTerm(invalid, L"日本語", L"한국어"); }) && fs::file_size(invalid) == 2,
         L"Invalid UTF-8 rejected before append");
    auto gl = scratch / L"terms.txt";
    saveFile(gl, L"# test");
    test(appendTerm(gl, L"まどか", L"마도카") && !appendTerm(gl, L"まどか", L"중복") &&
             readFile(gl).find(L"まどか => 마도카") != Str::npos,
         L"Glossary append / duplicate prevention");
    {
        std::atomic_int added = 0;
        auto insert = [&] {
            if (appendTerm(gl, L"名前", L"이름")) ++added;
        };
        {
            std::jthread a(insert), b(insert);
        }
        test(added == 1, L"Concurrent glossary duplicate prevention");
        auto control = CreateWindowExW(0, L"EDIT", L"", WS_POPUP | ES_AUTOHSCROLL, 0, 0, 100, 20, nullptr, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
        winrt::check_pointer(control);
        bool protectedEdit = SetWindowDisplayAffinity(control, WDA_EXCLUDEFROMCAPTURE) != FALSE;
        test(protectEdit(control) && suppressMenu(WM_CONTEXTMENU, 0) && suppressMenu(WM_SYSCOMMAND, SC_KEYMENU),
             L"EDIT protection and native menu suppression");
        SendMessageW(control, WM_IME_STARTCOMPOSITION, 0, 0);
        bool ime = composing(control) && (SendMessageW(control, WM_GETDLGCODE, VK_RETURN, 0) & DLGC_WANTALLKEYS);
        SendMessageW(control, WM_IME_ENDCOMPOSITION, 0, 0);
        test(ime && !composing(control), L"IME composition keeps Enter and Tab");
        test(!confirmDelay(240ms) && confirmDelay(250ms) && !confirmDelay(4s), L"Cache deletion confirmation window");
        SetWindowTextW(control, Str(512, L'字').c_str());
        bool rejected = !attempt([&] { return fieldText(control); });
        SetWindowTextW(control, Str(511, L'字').c_str());
        bool full = fieldText(control).size() == 511;
        DestroyWindow(control);
        test(protectedEdit && rejected && full, L"Protected hidden edit / no 512-character truncation");
    }
}

void TestSuite::requests() {
    Cache c(scratch / L"requests.json");
    History history;
    Server server(cfg.host);
    {
        Blocks speakerOnly = {{0, {}, L"milt", {}}};
        PendingWrites writes;
        History temp;
        auto okStage = translate(speakerOnly, server, c, temp, 4, [] { return false; }, &writes);
        test(okStage && writes.size() == 1 && writes[0].second == L"milt" && c.get(L"ui|milt").empty(),
             L"Stale story drops staged cache writes");
    }
    for (int i = 0; i < 6; ++i) {
        auto s = L"こんにちは" + std::to_wstring(i);
        c.set(L"story|まどか：" + s, L"안녕");
        c.set(L"ui|まどか", L"마도카");
        Blocks blocks = {{0, {}, L"まどか", {}}, {1, {}, s, {}}};
        auto res = translate(blocks, server, c, history, 4, [] { return false; });
        require(res.has_value(), "Cached translation test failed");
    }
    auto body = payload(L"今", history);
    auto m = body.GetNamedArray(L"messages");
    bool ok = m.Size() == 9 && history.front().first.ends_with(L"2") && history.back().second == L"마도카：안녕";
    for (UINT32 i = 0; i < m.Size(); ++i) ok &= str(m.GetObjectAt(i), L"role") == ((i % 2) ? L"assistant" : L"user");
    test(ok && body.GetNamedBoolean(L"cache_prompt") && body.GetNamedArray(L"stop").Size() == 2,
         L"Plamo payload / rolling history (cache only)");
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr,exe,DWORD(std::size(exe)));
    std::vector<Path> shipped{exe};
    auto overlayImage=root/L"build/MadodraOverlay.exe";
    if(hasFixture(overlayImage))shipped.push_back(overlayImage);
    if(fs::exists(root/L"ocr_gpu")){
        for(auto& item:fs::recursive_directory_iterator(root/L"ocr_gpu")){
            auto ext=item.path().extension().wstring();
            if(!_wcsicmp(ext.c_str(),L".dll") || !_wcsicmp(ext.c_str(),L".exe"))shipped.push_back(item.path());
        }
    }else recordSkip(L"OCR runtime PE audit / ocr_gpu absent");
    for(auto& file:shipped){
        auto checked=attempt([&]{checkImports(file);});
        test(checked.has_value(),L"PE normal and delay imports / "+file.filename().wstring()+
             (checked?Str{}:L" / "+checked.error().message));
    }
    test(stripSpeaker(L"오전 10:30", L"まどか：", L"午前十時半") == L"오전 10:30" &&
         stripSpeaker(L"23：59", L"23：", L"深夜") == L"23：59" &&
         stripSpeaker(L"주의: 휴식 시간", L"まどか：", L"休憩時間") == L"주의: 휴식 시간" &&
         stripSpeaker(L"히카리： 안녕", L"ひかり：", L"こんにちは", L"히카리")==L"안녕",
         L"Fresh dialogue keeps numeric delimiters and unrelated labels");
    test(stripSpeaker(L"오전 10:30", L"まどか：", L"午前10:30") == L"오전 10:30" &&
             stripSpeaker(L"마도카： 오전 10:30", L"まどか：", L"午前十時半") == L"오전 10:30" &&
             !attempt([] { stripSpeaker(L"마도카:", L"まどか：", L"はい"); }),
         L"Speaker prefix / timestamp / empty translation");
    auto length = JsonObject::Parse(LR"({"choices":[{"finish_reason":"length","message":{"content":"잘린"}}]})");
    auto trunc = attempt([&] { c.set(L"bad", parseResponse(length)); });
    test(!trunc && c.get(L"bad").empty(), L"Truncated translation never cached");
    auto filtered =
        JsonObject::Parse(LR"({"choices":[{"finish_reason":"content_filter","message":{"content":"거부"}}]})");
    test(!attempt([&] { parseResponse(filtered); }), L"Non-stop finish status rejected");
    auto custom = cfg;
    custom.host = L"http://127.0.0.1:18555";
    bool connectOnly = !managedEndpoint(custom);
    custom.managedPort = 18555;
    test(connectOnly && !managedEndpoint(custom) && !attempt([&]{Server rejected(custom.host);}) &&
         !attempt([&]{serverArguments(custom);}) && managedEndpoint(cfg), L"Server and managed port allowlist");
    test(!attempt([] { validateEndpoint(L"http://127.0.0.1:8081"); }) &&
             !attempt([] { validateEndpoint(L"http://127.0.0.1:8080"); }),
         L"Port guard (offline)");
    auto uiBody = payload(L"設定", history, true);
    test(uiBody.GetNamedArray(L"messages").Size() == 1 && uiBody.GetNamedNumber(L"max_tokens") <= 32,
         L"UI budget and no history");
    Cache parallel(scratch / L"parallel.json");
    parallel.set(L"ui|設定", L"설정");
    {
        Blocks colorNames = {{3, {}, L"赤色", {}}, {3, {}, L"黄色", {}}, {3, {}, L"青色", {}}};
        std::atomic_int active{}, high{};
        auto limited = translateUi(
            colorNames, parallel,
            [&](const Str&, const Cancel&) {
                int n = ++active;
                high = std::max(n, high.load());
                Sleep(8);
                --active;
                return Str(L"색");
            },
            [] { return false; }, {}, 1);
        test(limited && high == 1, L"UI pool respects a single server slot");
    }
    Blocks work;
    for (auto s : {L"設定", L"魔法少女", L"確認", L"戻る", L"魔法少女", L"記憶"}) work.push_back({3, {}, s, {}});
    std::atomic_int requests{}, busy{}, peak{};
    std::vector<size_t> progress;
    bool cachedFirst = false;
    auto pooled = translateUi(
        work, parallel,
        [&](const Str& s, const Cancel&) {
            ++requests;
            int n = ++busy;
            int prev = peak;
            while (n > prev && !peak.compare_exchange_weak(prev, n)) {
            }
            std::this_thread::sleep_for(s == L"確認" ? 85ms : 10ms);
            --busy;
            return L"번역 " + s;
        },
        [] { return false; },
        [&](const Blocks& readyBoxes) {
            if (progress.empty()) cachedFirst = requests == 0 && readyBoxes.size() == 1;
            progress.push_back(readyBoxes.size());
        });
    test(pooled && cachedFirst && peak > 1 && requests == 4 && work[1].ko == work[4].ko && progress.size() >= 3 &&
             progress.back() == work.size(),
         L"Parallel UI / dedup / cache-first / progressive updates");
    Blocks partial = {{3, {}, L"設定", {}}, {3, {}, L"成功", {}}, {3, {}, L"失敗", {}}};
    size_t kept = 0;
    auto mixed = translateUi(
        partial, parallel,
        [](auto& text, const Cancel&) {
            if (text == L"失敗") throw winrt::hresult_error(E_FAIL);
            return Str(L"성공");
        },
        [] { return false; }, [&](const Blocks& shown) { kept = shown.size(); });
    test(!mixed && kept == 2 && parallel.get(L"ui|成功") == L"성공" && parallel.get(L"ui|失敗").empty(),
         L"Single UI failure retains cached and successful labels");
    std::atomic_bool abortAfterReply = false;
    Blocks late = {{3, {}, L"遅延", {}}};
    auto afterReply = translateUi(
        late, parallel,
        [&](auto&, const Cancel&) {
            abortAfterReply = true;
            return Str(L"늦음");
        },
        [&] { return abortAfterReply.load(); });
    test(afterReply && parallel.get(L"ui|遅延").empty(), L"Cancellation after worker reply prevents cache insertion");
    bool grew = false;
    Blocks partialText = {{3, {}, L"記憶の", {}}};
    auto growing = translateUi(
        partialText, parallel, [](auto&, const Cancel&) { return Str(L"기억의"); }, [&] { return grew; },
        [&](auto&) { grew = true; });
    test(growing && grew && parallel.get(L"ui|記憶の").empty(),
         L"Growth during render discards pending UI cache writes");
    auto cancelStart = Clock::now();
    Blocks stopped = {{3, {}, L"中止", {}}};
    auto cancelled = translateUi(
        stopped, parallel,
        [](const Str&, const Cancel& stop) {
            while (!stop()) std::this_thread::sleep_for(1ms);
            return Str{};
        },
        [&] { return ms(cancelStart) > 35; });
    test(cancelled && ms(cancelStart) < 500 && parallel.get(L"ui|中止").empty(),
         L"Pool cancellation leaves no partial cache entry");
}
}
