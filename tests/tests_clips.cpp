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
    saveFile(folder / L"c1-ocr.txt", report);
    test(cleared && words.contains(L"どこで") && words.contains(L"わからない") && words.contains(L"迷うけど") &&
             words.contains(L"嬉しいだろう"), L"C1 F580-642 clear at F596 and read both brief left replies");
    test(clean && !words.empty(), L"C1 active speech plus all three guides without railing or dim text");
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
    Path source = LR"(F:\workspace\LLM\plamo3_engine\server\glossaries\madoka_exedra.txt)";
    if (hasFixture(glossary) && hasFixture(source)) {
        auto terms = readFile(glossary);
        bool ok = terms == readFile(source);
        for (auto term : {L"キオク => 기억", L"入手順 => 획득순", L"クイックメニュー => 퀵 메뉴",
                          L"編成枠の切替 => 편성 슬롯 전환", L"編成確認 => 편성 확인", L"必殺技 => 필살기",
                          L"キャンセル => 취소", L"MAX値 => MAX 수치", L"能力解放 => 능력 해방",
                          L"金銀財宝 => 금은보화", L"不老不死 => 불로불사", L"満漢全席 => 만한전석"})
            ok &= terms.contains(term);
        test(ok, L"Runtime and source glossaries match including menu terms and wishes");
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

    // The 60 fps qa/clips and qa/battle fixtures were intentionally deleted before v8.1.0.
    // No 60 fps backup exists. The baseline is one skip here and two in tests_battle.cpp.
    // Do not reconstruct from 30 fps AV1 archives. Their 33.3 ms cadence shifts command dismissal in 3/742 samples.
    auto clips = dir / L"clips";
    if (!hasFixture(clips / L"913.jpg")) return;
    auto load = [&](const Str& id) { return OwnedFrame::load(clips / (id + L".jpg")); };
    auto hud = [&](const Str& id) {
        auto f = load(id);
        return SceneRouter::anchors(f, f.rect());
    };
    test(hud(L"913") == MenuPopup && hud(L"1213.5") == MapExplore && hud(L"2203.5") == BattleAction,
         L"4K home 913 / corridor 1213.5 / ultimate 2203.5");
    int home = 0, map = 0;
    std::vector<Path> windows;
    for (auto& file : fs::directory_iterator(clips)) {
        auto id = file.path().stem().wstring();
        if (file.path().extension() != L".jpg") continue;
        if (id.starts_with(L"912.233-") || id.starts_with(L"1212.233-")) windows.push_back(file.path());
    }
    ReplayFrames samples(windows);
    for (const auto& path : windows) {
        auto f = samples.next();
        auto kind = SceneRouter::anchors(*f,f->rect());
        if (path.stem().wstring().starts_with(L"912.233-")) home += kind == MenuPopup;
        else map += kind == MapExplore;
    }
    test(home == 29 && map == 33, L"Complete 15 Hz home (29) and map (33) windows avoid Skills");
    if (hasFixture(clips / L"action-235.jpg")) {
        auto sample = [&](int tick) {
            auto number = std::to_wstring(1000 + tick).substr(1);
            return clips / (L"action-" + number + L".jpg");
        };
        bool steady = true;
        int cuts = 0;
        constexpr int ticks[]{124,158,256,262,268,274,280,286,292,452,458,466,470};
        ReplayFrames actions(0,int(std::size(ticks))*2,[&](int i){return sample(ticks[i/2]/2-1+i%2);});
        for (size_t i=0;i<std::size(ticks);++i) {
            auto prior = actions.next(), current = actions.next();
            const auto& before = *prior, &after = *current;
            ScanState state;
            prime(state, before, ScanRoute::Skills);
            auto hash = after.hash(after.rect(), false);
            cuts += Frame::sceneCut(state.anchors.screen, hash, 25);
            steady &= !state.discontinuity(after, hash, false) && state.discontinuity(after, hash, true);
        }
        test(steady && cuts > 0, L"All 13 same-route effect intervals keep Skills / actual cuts " + std::to_wstring(cuts));
    }
    {
        auto film = load(L"1198.5"), scene = load(L"1198.9");
        presentStory(film.film(film.rect()), film.cinema(film.rect()));
        test(story.dialogue.display.showingFilm && !scene.film(scene.rect()) &&
                 story.dialogue.expireStoryLayout(scene.film(scene.rect()), scene.cinema(scene.rect()), now),
             L"4K 1198.5 to 1198.9 immediate film exit");
    }
    {
        auto right = load(L"1210.1"), left = load(L"1210.5");
        auto r = right.dualBubble(right.rect()), l = left.dualBubble(left.rect());
        ScanState state;
        prime(state, right, ScanRoute::Map);
        Blocks boxes{{BlockKind::Ui,r,L"右",{}}, {BlockKind::Ui,l,L"左",{}}, {BlockKind::Ui,{1833,319,129,54},L"柵の誤読",{}}};
        filterForeground(left, left.rect(), boxes);
        test(r.w && l.w && r.x > right.w/2 && l.right() < left.w/2 &&
                 boxes.size() == 1 && boxes.front().ja == L"左" &&
                 !state.discontinuity(right, state.anchors.screen, false) && state.discontinuity(left, state.anchors.screen, false),
             L"4K active bubble crop excludes railing and immediately drops the dim speaker");
    }
    for (auto [a,b] : {std::pair{L"1153.9",L"1154.1"}, std::pair{L"2298.93",L"2299.1"}}) {
        auto initial = load(a), modal = load(b);
        ScanState state;
        prime(state, initial, ScanRoute::Full);
        auto hash = modal.hash(modal.rect(), false);
        bool fade = state.anchors.ui.snapshot().newModal(modal);
        bool clear = state.scheduleRefresh(now, state.discontinuity(modal,hash,false), fade);
        state.route = ScanRoute::Skills;
        test(fade && clear && state.anchors.showingUi && state.scheduler.automatic.due(now) &&
                 state.discontinuity(modal,hash,false), Str(L"Late close mark immediately invalidates Full and Skills / ") + b);
    }
}
}
