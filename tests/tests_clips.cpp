#include "test_frames.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"

namespace md {
void TestSuite::bubbleReplay(TimedOcr& session) {
    auto folder = dir / L"final-signoff";
    if (!hasFixture(folder / L"c1-321.jpg")) return;
    ScanState state;
    state.route = ScanRoute::Map;
    bool skip = false, cleared = false, clean = true;
    Str report, words;
    ReplayFrames sequence(290,322,[&](int i){return folder / (L"c1-" + std::to_wstring(i) + L".jpg");});
    for (int i = 290; i <= 321; ++i) {
        auto owner = sequence.next();
        const auto& frame = *owner;
        auto now = Clock::time_point{} + std::chrono::milliseconds(i * 1000 / 15);
        auto view = frame.rect();
        auto hash = frame.hash(view, false);
        clean &= SceneRouter::anchors(frame, view) == SceneKind::MapExplore || i >= 320;
        bool change = state.anchors.observePanel(frame, frame.speechPanel(view));
        bool visual = state.observeUi(frame, view, hash, now, change, skip);
        bool hard = state.anchors.showingUi && state.discontinuity(frame, hash, false);
        if (!state.initialized || hard || visual) {
            if (state.scheduleRefresh(now, hard, i == 290)) {
                state.anchors.showingUi = false;
                if (i == 298) cleared = true;
            }
        }
        state.anchors.screen = hash;
        state.initialized = true;
        report += L"F" + std::to_wstring(2*i) + (change ? L" change" : L" stable") + (hard ? L" clear" : L"");
        if (state.uiDue(now)) {
            state.scheduler.automatic.start(now);
            auto rows = session.scan(frame, view, cfg, true);
            auto active = frame.dualBubble(view);
            Str text;
            if (rows) {
                for (auto& b : *rows) {
                    text += L"[" + b.ja + L"]";
                    clean &= guideRow(b.box, view) || inside(b.box, active);
                    if (b.ja == L"早送り") clean &= b.box.x > frame.w*72/100 && b.box.right() < frame.w*78/100 &&
                                                       b.box.w >= frame.w/30;
                    if (b.ja == L"スキップ") clean &= b.box.x > frame.w*83/100 && b.box.right() < frame.w*91/100;
                    if (b.ja == L"次へ") clean &= b.box.x > frame.w*95/100;
                }
                state.anchors.ui.begin(frame, hash, *rows);
                state.anchors.showingUi = !rows->empty();
            }
            clean &= !text.contains(L"中中") && text.contains(L"[早送り]") && text.contains(L"[スキップ]") &&
                     text.contains(L"[次へ]");
            words += text;
            report += L" OCR " + text;
        }
        report += L"\n";
    }
    saveFile(scratch / L"c1-ocr.txt", report);
    test(cleared && words.contains(L"どこで") && words.contains(L"わからない") && words.contains(L"迷うけど") &&
             words.contains(L"嬉しいだろう"), L"C1 F580-642 clear at F596 and read both brief left replies");
    test(clean && !words.empty(), L"C1 active speech plus all three guides without railing or dim text");
}

namespace {
constexpr auto waveSource=L"refs/video/MadokaExedra 2026.12.27 - 18.35.38.05.mp4";
constexpr auto waveOptions=L"-an -sn -vf scale=960:540:in_color_matrix=bt709:in_range=tv:out_range=pc,format=rgb24 "
                           L"-fps_mode passthrough -compression_level 1 -threads 3 -start_number 0 -n";

struct WaveStage {
    Path path;
    bool published=false;
    explicit WaveStage(const Path& folder):path(folder){
        require(fs::create_directory(path),"Could not create a new replay staging directory");
    }
    WaveStage(const WaveStage&)=delete;
    void publish(const Path& manifest,const Str& contents){
        // The private generation directory is on the same volume as the
        // destination. Both saveFile's scratch file and this rename source
        // are unique to this writer and cleaned by the guard on failure.
        auto temporary=path/L"manifest.tmp";
        saveFile(temporary,contents);
        winrt::check_bool(MoveFileExW(temporary.c_str(),manifest.c_str(),
                                      MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
        published=true;
    }
    ~WaveStage(){
        if(!published){
            std::error_code ec;
            fs::remove_all(path,ec);
            if(ec)output(L"Unable to clean replay staging folder: "+path.filename().wstring());
        }
    }
};

// Pin just the generation we opened, without denying another writer the
// right to atomically replace the manifest while this reader is active.
Str readWaveManifest(const Path& path){
    winrt::file_handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
                                        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(!file)return {};
    std::array<char,4096> buffer{};
    DWORD bytes{};
    if(!ReadFile(file.get(),buffer.data(),DWORD(buffer.size()),&bytes,nullptr) || bytes>=buffer.size())return {};
    return decodeUtf8({buffer.data(),bytes});
}

void runExtractor(Str command,DWORD timeout=300000){
    wchar_t exe[32768]{};
    require(!_wsearchenv_s(L"ffmpeg.exe",L"PATH",exe,std::size(exe)) && *exe,"Need ffmpeg for missing QA frames");
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    PROCESS_INFORMATION info{};
    winrt::check_bool(CreateProcessW(exe,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,
                                    root.c_str(),&startup,&info));
    winrt::handle process(info.hProcess),thread(info.hThread);
    auto status=WaitForSingleObject(process.get(),timeout);
    if(status!=WAIT_OBJECT_0){
        // A timeout can race normal exit. In either case wait for the child
        // to release every PNG before WaveStage removes the private directory.
        const bool terminated=TerminateProcess(process.get(),ERROR_CANCELLED)!=FALSE;
        const auto exited=WaitForSingleObject(process.get(),5000);
        require(exited==WAIT_OBJECT_0,terminated?"FFmpeg exit was not confirmed within 5 seconds":
                                              "FFmpeg termination failed and exit could not be confirmed");
        throw std::runtime_error(status==WAIT_TIMEOUT?"FFmpeg timeout":"FFmpeg wait failed");
    }
    DWORD code{};
    require(GetExitCodeProcess(process.get(),&code) && !code,"Continuous HUD replay extraction failed");
}

void checkExtractorCleanup(TestSuite& suite){
    auto stage=suite.scratch/L"extract-timeout";
    auto result=attempt([&]{
        WaveStage temporary(stage);
        saveFile(stage/L"partial.png",L"incomplete");
        runExtractor(L"ffmpeg.exe -nostdin -v error -re -f lavfi -i color=size=16x16:rate=1 -t 5 -f null -",0);
    });
    suite.test(!result && result.error().message==L"FFmpeg timeout" && !fs::exists(stage),
               L"FFmpeg timeout confirms termination before cleaning partial frames");
    auto failed=attempt([&]{
        WaveStage temporary(stage);
        temporary.publish(suite.scratch,L"invalid destination");
    });
    suite.test(!failed && !fs::exists(stage),L"Failed manifest replacement removes the writer's private files");
}
}

// A manifest names one complete immutable generation. Legacy flat PNGs and
// incomplete generations cannot be mixed into a replay after a source change.
std::vector<Path> waveFrames(std::wstring_view name,int seconds,int count){
    auto source=root/waveSource,folder=root/L"build/qa/wave34";
    require(fs::is_regular_file(source) && fs::file_size(source)>0,"Missing V5 recording for continuous replay");
    auto manifest=folder/(Str(name)+L".manifest");
    auto options=std::format(L"-nostdin -v error -threads 6 -ss {} -i \"{}\" -frames:v {} {}",
                             seconds,waveSource,count,waveOptions);
    auto signature=[&]{
        return std::format(L"source={}\nbytes={}\nmtime={}\nseek_seconds={}\nframes={}\noptions={}\ngeneration=",
                           waveSource,fs::file_size(source),fs::last_write_time(source).time_since_epoch().count(),
                           seconds,count,options);
    };
    auto expected=signature();
    auto generationPath=[&](const Str& id){return folder/(Str(name)+L"-"+id);};
    auto frames=[&](const Path& path){
        std::vector<Path> paths;
        for(int i=0;i<count;++i)paths.push_back(path/std::format(L"{:03}.png",i));
        return paths;
    };
    auto complete=[](const std::vector<Path>& paths){
        return std::ranges::all_of(paths,[](const Path& file){return fs::is_regular_file(file) && fs::file_size(file)>0;});
    };
    {
        auto saved=attempt([&]{return readWaveManifest(manifest);});
        if(saved && saved->starts_with(expected)){
            auto id=saved->substr(expected.size());
            if(!id.empty() && id.size()<=48 && id.find_first_not_of(L"0123456789-")==Str::npos){
                auto paths=frames(generationPath(id));
                if(complete(paths))return paths;
            }
        }
    }
    fs::create_directories(folder);
    auto id=std::format(L"{}-{}",GetCurrentProcessId(),GetTickCount64());
    WaveStage stage(generationPath(id));
    auto outputPath=stage.path/L"%03d.png";
    runExtractor(std::format(L"ffmpeg.exe {} \"{}\"",options,outputPath.wstring()));
    auto paths=frames(stage.path);
    require(complete(paths) && signature()==expected,"Missing frames or recording changed during extraction");
    stage.publish(manifest,expected+id);
    return paths;
}

void TestSuite::clipRegressions() {
    using enum SceneKind;
    auto now = Clock::time_point{} + 20s;
    auto prime = [&](ScanState& state, const Frame& f, ScanRoute route) {
        state.route = route;
        state.initialized = state.anchors.showingUi = true;
        state.anchors.screen = f.hash(f.rect(), false);
        state.anchors.ui.begin(f, state.anchors.screen, {});
        state.scheduler.automatic.start(now - 80ms,AutoScan::Start::PreservePending);
    };
    auto label = [](Str text) {
        Block b{BlockKind::Ui, {40, 20, 220, 48}, std::move(text), {}};
        return cleanUiLine(b) ? b.ja : Str{};
    };
    test(label(L"中中中中中").empty() && label(L"口口口口…").empty() && label(L"一一一一").empty() &&
             label(L"今は……まだーーー！") == L"今は……まだーーー！" && label(L"中中中中でも") == L"中中中中でも",
         L"Repeated railing glyphs are rejected without altering sentences");
    OwnedFrame bar(1920, 1080);
    auto inventoryLabel = [&](Str text, int x, int y) {
        Blocks lines{{BlockKind::Ui, {x, y, 120, 32}, label(text), {}}};
        arrangeUi(bar, bar.rect(), lines);
        return lines.empty() ? Str{} : lines.front().ja;
    };
    test(inventoryLabel(L"3キオク", 72, 144) == L"キオク" && inventoryLabel(L"8キオク", 72, 144) == L"キオク" &&
             inventoryLabel(L"13キオク", 72, 144) == L"13キオク" && inventoryLabel(L"3キオク", 750, 144) == L"3キオク" &&
             inventoryLabel(L"3キオク", 72, 500) == L"3キオク" && label(L"3キオクを集める") == L"3キオクを集める",
         L"Only the upper-left inventory tab strips a single-digit icon");
    for (int width : {10, 12, 14}) {
        std::vector<UINT32> src(width * 2), dst(width / 2);
        UINT32 seed = 17;
        for (auto& pixel : src) pixel = (seed = seed * 1664525u + 1013904223u);
        halfRow(src.data(), src.data() + width, dst);
        auto pixels = reinterpret_cast<const BYTE*>(src.data());
        auto result = reinterpret_cast<const BYTE*>(dst.data());
        bool exact = true;
        for (int i = 0; i < width * 2; ++i) {
            int k = i / 4 * 8 + i % 4, j = k + 4 * width;
            exact &= result[i] == (pixels[k] + pixels[k + 4] + pixels[j] + pixels[j + 4] + 2) / 4;
        }
        test(exact, L"BGRA half-row rounded box average including tail / " + std::to_wstring(width));
    }
    for (auto [phase, percent] : {std::pair{UiPhase::displayed, 25}, {UiPhase::autoRequest, 30},
                                  {UiPhase::manualRequest, 35}}) {
        ScanState state;
        state.anchors.ui.begin(bar, {}, {});
        Frame::Hash changed{};
        auto limit = changed.size() * percent / 100;
        std::fill_n(changed.begin(), limit, uint8_t{240});
        bool kept = !state.discontinuity(bar, changed, false, phase) && !(state.anchors.changes=state.anchors.ui.observe(bar, changed, phase)).stale;
        changed[limit] = 240;
        test(kept && state.discontinuity(bar, changed, false, phase) && (state.anchors.changes=state.anchors.ui.observe(bar, changed, phase)).stale,
             L"Request and snapshot agree at scene-cut threshold " + std::to_wstring(percent));
    }
    {
        auto bubble = [](bool left) {
            OwnedFrame f(960, 540);
            for (int y = 68; y < 144; ++y)
                std::fill_n(f.data.begin() + y * f.w + (left ? 104 : 644), 210, 0xfff9f3e5);
            return f;
        };
        auto left = bubble(true), right = bubble(false);
        ScanState state;
        state.selectRoute(MapExplore, false, true);
        state.anchors.ui.begin(right, {}, {});
        UiAttempt attempt;
        attempt.candidate.begin(left, {}, {});
        auto inflight = [&](const Frame& f) {
            return state.discontinuity(f, {}, false, UiPhase::manualRequest, &attempt.current(state));
        };
        test(state.route == ScanRoute::Full && !state.discontinuity(right, {}, false) &&
                 state.discontinuity(left, {}, false) && inflight(right) && !inflight(left),
             L"Manual Full monitors displayed and in-flight speech panels independently");
    }
    Blocks guides{{BlockKind::Ui,{1384,1027,277,41},L"Mクイックメニュ",{}},
                  {BlockKind::Ui,{500,1027,279,41},L"クイックメニ",{}}};
    splitGuides(bar, bar.rect(), guides);
    test(guides.size() == 2 && guides[0].ja == L"クイックメニュー" && guides[1].ja == guides[0].ja,
         L"Guide completes both quick-menu truncations before measuring captions");
    {
        auto terms=reviewedTerms();
        bool ok=true;
        for (auto term : {L"キオク => 기억", L"入手順 => 획득순", L"クイックメニュー => 퀵 메뉴",
                          L"編成枠の切替 => 편성 슬롯 전환", L"編成確認 => 편성 확인", L"必殺技 => 필살기",
                          L"キャンセル => 취소", L"MAX値 => MAX 수치", L"能力解放 => 능력 해방",
                          L"金銀財宝 => 금은보화", L"不老不死 => 불로불사", L"満漢全席 => 만한전석",
                          L"キンギンザイホウ => 금은보화", L"フロウフシ => 불로불사", L"マンカンゼンセキ => 만한전석"})
            ok &= terms.contains(term);
        test(ok, L"Reviewed menu terms and wishes");
    }
    ScanState story;
    auto presentStory = [&](bool film, bool cinema) {
        story.route = ScanRoute::Dialogue;
        story.dialogue.display.commit({{BlockKind::Dialogue, L"台詞"}}, now);
        story.dialogue.display.setLayer({{BlockKind::Dialogue,{250,900,280,60},L"台詞",L"대사"}}, film, cinema);
    };
    presentStory(true, true);
    test(!story.dialogue.expireStoryLayout(true, false, now) && story.dialogue.expireStoryLayout(false, false, now) &&
             story.dialogue.pendingLower() && story.dialogue.stableSince() == now && story.dialogue.display.layer.empty() && !story.dialogue.display.inStory() &&
             !story.dialogue.expireStoryLayout(false, false, now), L"Film mask expires once at movie exit before debounce");
    presentStory(false, true);
    test(story.dialogue.expireStoryLayout(false, false, now) && story.dialogue.display.layer.empty(),
         L"Cinematic shift invalidates the old story geometry");

    if(!replayInputs({dir/L"v5-replay",dir/L"vid_204116",dir/L"v4-final",dir/L"final-signoff",
                      root/L"refs/video",root/L"build/qa/v8-soak"}))return;
    auto load=[&](const wchar_t* name){
        auto image=OwnedFrame::load(dir/name);
        require(image.w==3840 && image.h==2160,"Expected native 4K clip");
        return image;
    };
    auto checkClip=[&](const Str& label,auto check){
        if(auto result=attempt(check);!result)test(false,label+L" / "+result.error().message);
    };
    for(auto [path,kind]:{std::pair{L"v5-replay/c02_008.png",MenuPopup},
                          {L"v5-replay/c05_100.png",MapExplore},
                          {L"v5-replay/c04_089.png",BattleAction}})checkClip(path,[&]{
        auto frame=load(path);
        test(SceneRouter::anchors(frame,frame.rect())==kind,Str(L"4K clip / ")+path);
    });
    if(strictTests())checkExtractorCleanup(*this);
    checkClip(L"Home sequence",[&]{
        auto paths=waveFrames(L"home",384,64);
        ReplayFrames replay(paths);
        int stable=0;
        for(size_t i=0;i<paths.size();++i){
            auto f=replay.next();
            stable+=f->w==960 && f->h==540 && guideLayout(*f,f->rect())==GuideLayout::Home &&
                    SceneRouter::anchors(*f,f->rect())==MenuPopup;
        }
        test(stable==64,L"Continuous Home HUD / 64 native 30 Hz observations");
    });
    checkClip(L"Map sequence",[&]{
        ReplayFrames replay(8006,8087,[](int id){
            return root/L"build/qa/v8-soak"/(L"seq-"+std::to_wstring(id)+L".png");
        });
        int stable=0;
        for(int id=8006;id<=8086;++id){
            auto f=replay.next();
            stable+=f->w==3840 && f->h==2160 && SceneRouter::anchors(*f,f->rect())==MapExplore;
        }
        test(stable==81,L"Continuous 4K map speech / F8006 through F8086");
    });
    checkClip(L"Film exit",[&]{
        auto film=load(L"vid_204116/640.png");
        auto scene=load(L"v4-final/1594.png");
        presentStory(film.film(film.rect()),film.cinema(film.rect()));
        test(story.dialogue.display.showingFilm && !scene.film(scene.rect()) &&
             story.dialogue.expireStoryLayout(false,scene.cinema(scene.rect()),now),L"4K film exit retires subtitles");
    });
    checkClip(L"C1 dual speaker",[&]{
        auto frame=[&](int id){return OwnedFrame::load(dir/L"final-signoff"/(L"c1-"+std::to_wstring(id)+L".jpg"));};
        auto right=frame(297),left=frame(299);
        auto r=right.dualBubble(right.rect()),l=left.dualBubble(left.rect());
        ScanState state;
        prime(state,right,ScanRoute::Map);
        Blocks boxes{{BlockKind::Ui,r,L"右",{}},{BlockKind::Ui,l,L"左",{}},
                     {BlockKind::Ui,{1833,319,129,54},L"柵の誤読",{}}};
        filterForeground(left,left.rect(),boxes);
        test(r.w && l.w && r.x>right.w/2 && l.right()<left.w/2 && boxes.size()==1 && boxes.front().ja==L"左" &&
             !state.discontinuity(right,state.anchors.screen,false) && state.discontinuity(left,state.anchors.screen,false),
             L"C1 active bubble excludes railing and drops dim speaker");
    });
    for(auto id:{L"v5-replay/c07_077.png",L"v5-replay/c07_104.png"})checkClip(id,[&]{
        auto initial=load(L"v5-replay/c07_033.png"),modal=load(id);
        ScanState state;
        prime(state,initial,ScanRoute::Full);
        auto hash=modal.hash(modal.rect(),false);
        bool fade=state.anchors.ui.snapshot().newModal(modal);
        bool clear=state.scheduleRefresh(now,state.discontinuity(modal,hash,false),fade);
        state.route=ScanRoute::Skills;
        test(fade && clear && state.anchors.showingUi && state.scheduler.automatic.due(now) && state.discontinuity(modal,hash,false),
             Str(L"Reward arrival invalidates Full and Skills / ")+id);
    });
    checkClip(L"Ultimate effects",[&]{
        // Pair independently annotated ultimate effects. These are distinct
        // HUD-preserving transitions, not reconstructed timeline samples.
        constexpr const wchar_t* effects[]{
            L"v5-replay/c04_088.png",L"v5-replay/c04_089.png",L"v5-replay/c04_130.png",
            L"v5-replay/c04_145.png",L"v5-replay/c04_326.png",L"v5-replay/c04_328.png"};
        int cuts=0;
        for(size_t i=0;i<std::size(effects);++i){
            auto before=load(effects[i]);
            test(SceneRouter::anchors(before,before.rect())==BattleAction,Str(L"Effect HUD / ")+effects[i]);
            for(size_t j=i+1;j<std::size(effects);++j){
                auto after=load(effects[j]);
                ScanState state;
                prime(state,before,ScanRoute::Skills);
                auto hash=after.hash(after.rect(),false);
                cuts+=Frame::sceneCut(state.anchors.screen,hash,25);
                test(!state.discontinuity(after,hash,false) && state.discontinuity(after,hash,true),
                     std::format(L"Same-route effect vs switch / {} to {}",i,j));
            }
        }
        test(cuts>0,L"Real cinematic pairs include a large scene cut");
    });
}
}
