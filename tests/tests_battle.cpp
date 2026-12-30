#include "test_frames.h"
#include "translation.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"

namespace md {
namespace {
Frame battleHud(bool keyboard, bool single, CommandSelection active) {
    Frame f(1920, 1080);
    std::fill(f.data.begin(), f.data.end(), 0xff271d27);
    auto paint = [&](Rect r, uint32_t color) {
        for (int y = r.y; y < r.bottom(); ++y)
            std::fill_n(f.data.begin() + y * f.w + r.x, r.w, color);
    };
    for (int x = 195; x < 1080; x += 216) paint({x, 963, 82, 10}, 0xff8dda51);
    for (int y = 150; y < 720; y += 72) paint({40, y, 52, 20}, 0xffedebeb);
    if (keyboard) {
        auto cap = [&](int x, int w) { paint({x, 1030, w, 34}, 0xfffff3da); };
        for (int x : {1396, 1606, 1741}) cap(x, 35);
        if (active != CommandSelection::None) {
            cap(single ? 716 : 410, 58);
            if (!single) cap(650, 70);
            cap(956, 94);
            cap(1232, 36);
        }
    }
    if (active != CommandSelection::None) {
        int cx = active == CommandSelection::Attack ? 1582 : 1778;
        int cy = active == CommandSelection::Attack ? 886 : 798;
        for (int y = -104; y <= 104; ++y)
            for (int x = -104; x <= 104; ++x) {
                int r = x * x + y * y;
                if (r >= 96 * 96 && r <= 104 * 104) f.data[(cy + y) * f.w + cx + x] = 0xfffffada;
            }
    }
    return f;
}
}

void TestSuite::battleRefresh() {
    using enum SceneKind;
    using enum CommandSelection;
    auto now = Clock::time_point{} + 20s;
    for (bool keyboard : {true, false}) {
        for (auto selection : {Attack, Skill, None}) {
            bool matches = true;
            for (bool single : {true, false}) {
                auto f = battleHud(keyboard, single, selection);
                matches &= SceneRouter::anchors(f, f.rect()) == (selection == None ? BattleAction : BattleCommand);
            }
            test(matches, Str(keyboard ? L"Keyboard (both enemy counts) " : L"Controller (no keycaps) ") +
                              (selection == Attack ? L"attack" : selection == Skill ? L"skill" : L"action"));
        }
    }
    auto a = battleHud(true, true, Attack);
    auto b = battleHud(true, true, Skill);
    auto keysOnly = a;
    std::fill(keysOnly.data.begin() + 610 * keysOnly.w, keysOnly.data.begin() + 940 * keysOnly.w, 0xff271d27);
    test(commandSelection(keysOnly, keysOnly.rect()) == None &&
             SceneRouter::anchors(keysOnly, keysOnly.rect()) == BattleCommand,
         L"Single-target keyboard strip keeps Commands during Tab animation between rings");
    Block shield{3, {1700, 635, 150, 38}, L"☆シールド", {}};
    Block normal{3, {1540, 924, 84, 30}, L"通常攻擊", {}};
    test(cleanUiLine(shield) && shield.ja == L"シールド" && shield.box.x > 1700 &&
             cleanUiLine(normal) && normal.ja == L"通常攻撃", L"Shield ornament and attack OCR use clean labels");
    auto tab = [&](const Frame& before, const Frame& after) {
        ScanState state;
        state.route = ScanRoute::Commands;
        state.initialized = state.anchors.showingUi = true;
        state.anchors.screen = before.hash(before.rect(), false);
        // The only translated box is a fixed guide. The ring alone must invalidate it.
        auto guide=Roi{.411,.955,.073,.023}.pixels(before.rect());
        state.anchors.ui.begin(before, state.anchors.screen, {{3, guide, L"スキル切替", L"스킬 전환"}});
        state.scheduler.automatic.lastStarted = now - 100ms;
        auto hash = after.hash(after.rect(), false);
        bool skip = false;
        return !state.anchors.ui.stale(before, state.anchors.screen, UiPhase::displayed, true) &&
               state.observeUi(after, after.rect(), hash, now, false, skip) && state.anchors.ui.selectionChanged &&
               !state.scheduleRefresh(now, state.discontinuity(after, hash, false)) && state.scheduler.automatic.due(now);
    };
    test(tab(a, b) && tab(b, a), L"Tab changes selection immediately despite 900 ms auto cooldown");
    {
        ScanState state;
        state.route = ScanRoute::Commands;
        bool skip = false;
        auto observe = [&](const Frame& frame) {
            return state.observeUi(frame, frame.rect(), frame.hash(frame.rect(), false), now, false, skip);
        };
        observe(a);
        state.initialized = true;
        for (int i = 0; i < 2; ++i) {
            state.scheduler.automatic.pending = false;
            state.scheduler.automatic.lastStarted = now;
            state.clearAfterScan(true, now);
        }
        bool asleep = !state.scheduler.automatic.pending && !state.anchors.showingUi && !observe(a) && !observe(keysOnly);
        test(asleep && observe(b) && !state.scheduleRefresh(now, false) && state.uiDue(now),
             L"Tab rearms Commands after two empty scans and a ring animation gap");
    }
    for (auto route : {ScanRoute::Full, ScanRoute::Commands, ScanRoute::Skills}) {
        ScanState state;
        state.route = route;
        state.initialized = state.anchors.showingUi = true;
        state.anchors.screen = a.hash(a.rect(), false);
        // A compact local label on the old rim disappears on the next frame.
        // One changing control out of three is a local refresh (<50%).
        state.anchors.ui.begin(a, state.anchors.screen, {{3, {1678, 879, 8, 14}, L"通常攻撃", L"일반 공격"},
                                        {3, {810,1031,100,28}, L"スキル切替", L"스킬 전환"},
                                        {3, {1396,1030,35,34}, L"倍速", L"배속"}});
        auto hash = b.hash(b.rect(), false);
        bool skip = false;
        bool changed = state.observeUi(b, b.rect(), hash, now, false, skip);
        bool kept = !state.scheduleRefresh(now, state.discontinuity(b, hash, false)) &&
                    !state.scheduleRefresh(now + 300ms, false) && state.scheduler.automatic.due(now + 400ms);
        bool retry = !state.scheduleRefresh(now + 410ms, false, true) && state.scheduler.automatic.due(now + 410ms);
        auto cut = state.anchors.screen;
        cut.fill(240);
        bool hard = (state.scheduleRefresh(now, state.discontinuity(b, cut, false)) == (route != ScanRoute::Skills)) &&
                    state.scheduleRefresh(now, state.discontinuity(b, hash, true));
        bool empty = state.clearAfterScan(true, now);
        if (route == ScanRoute::Skills) empty = !empty && state.anchors.showingUi && state.clearAfterScan(true, now + 180ms);
        test(changed && kept && retry && hard && empty && !state.anchors.showingUi,
             L"Local refresh retains layer, hard change and confirmed empty clear / " + std::to_wstring(int(route)));
    }
    for (bool panel : {false,true}) {
        ScanState state;
        state.route=ScanRoute::Commands;
        state.initialized=state.anchors.showingUi=true;
        state.anchors.screen=a.hash(a.rect(),false);
        state.anchors.ui.begin(a,state.anchors.screen,{{3,{1678,879,8,14},L"通常攻撃",{}},{3,{810,1031,100,28},L"スキル切替",{}}});
        auto hash=b.hash(b.rect(),false);
        bool skip=false;
        test(state.observeUi(b,b.rect(),hash,now,panel,skip) && state.anchors.ui.selectionChanged &&
             state.anchors.ui.replaced && state.discontinuity(b,hash,false),
             panel ? L"Panel change preserves half-layer invalidation" : L"Ring change preserves half-layer invalidation");
    }
    Cache cache(scratch / L"swap-cache.json");
    Blocks mixed{{3, {}, L"戦闘スキル", L"전투 스킬"}, {3, {}, L"シールド", {}}};
    std::vector<size_t> paints;
    auto swap = translateUi(mixed, cache, [](auto&, auto&) { return Str(L"실드"); }, [] { return false; },
                            [&](const Blocks& visible) { paints.push_back(visible.size()); }, 2, true);
    test(swap && paints == std::vector<size_t>{2}, L"Replacement publishes once after cached and new labels are ready");
    {
        ScanState state;
        state.anchors.showingUi = true;
        state.anchors.ui.begin(a, {}, {{3, {810, 1031, 100, 28}, L"スキル切替", L"스킬 전환"}});
        UiAttempt request;
        Blocks missing{{3, {320, 450, 100, 40}, L"未翻訳", {}}};
        request.candidate.begin(b, {}, missing);
        auto failed = translateUi(missing, cache, [](auto&, auto&) -> Str { throw std::runtime_error("offline"); },
                                  [] { return false; }, [&](const Blocks&) { request.commit(state); }, 1, true);
        bool clear = !request.finish(state, missing, now);
        test(!failed && clear && !request.published && state.scheduler.automatic.due(now + 900ms) &&
                 state.anchors.ui.stale(b, {}, UiPhase::displayed, true) && state.anchors.ui.selectionChanged,
             L"All failed replacement requests signal clear and retry without committing candidate");
    }

    // The 60 fps qa/battle and qa/clips fixtures were intentionally deleted before v8.1.0.
    // No 60 fps backup exists. The baseline is two skips here and one in tests_clips.cpp.
    // Do not reconstruct from 30 fps AV1 archives. Their 33.3 ms cadence shifts command dismissal in 3/742 samples.
    const auto frames = dir / L"battle";
    auto real = [&](int id) { return Frame::load(frames / L"real" / (std::to_wstring(id) + L".jpg")); };
    if (hasFixture(frames / L"real/22093.jpg")) {
        auto left = real(22085), right = real(22093);
        if (left.w == 3840 && left.h == 2160 && right.rect() == left.rect()) {
            test(tab(left, right) && tab(right, left), L"4K video 2208.5 to 2209.3 / single target Tab and reverse");
            for (auto id : {21950, 21965, 21990, 22020, 22030, 22085, 22093, 22095}) {
                auto f = real(id);
                auto expected = id == 21990 || id == 22030 || id == 22095 ? BattleAction : BattleCommand;
                bool ok = SceneRouter::anchors(f, f.rect()) == expected;
                if (f.w == 3840 && f.h == 2160 && (id == 21950 || id == 21965 || id == 22085 || id == 22093)) {
                    std::fill(f.data.begin() + 2030 * f.w, f.data.end(), 0xff202020);
                    ok &= SceneRouter::anchors(f, f.rect()) == BattleCommand;
                }
                test(ok, L"Video 2 4K battle HUD / " + std::to_wstring(id));
            }
        }
    }
    // Optional 100 ms replay samples and reference captures. Record raw
    // anchor decisions separately from the model so the HUD can be audited.
    if (hasFixture(frames / L"10660.jpg") && hasFixture(frames / L"22095.jpg")) {
        Str report;
        auto inspect = [&](const Path& path,const Frame& f) {
            auto v = viewport(f.w, f.h);
            auto hud = SceneRouter::anchors(f, v);
            report += path.stem().wstring() + L"," + std::to_wstring(int(hud)) + L"," +
                      std::to_wstring(int(commandSelection(f, v))) + L"\n";
            return hud;
        };
        // Independently annotated command intervals, in tenths of a second.
        constexpr std::pair<int,int> commands[] = {
            {10679,10707}, {10723,10740}, {10771,10786}, {10801,10814}, {10914,10932},
            {10965,10990}, {11025,11026}, {11056,11063}, {11095,11110}, {11149,11154},
            {11204,11206}, {11229,11231}, {11246,11250}, {21945,21978}, {22015,22023}, {22077,22094}};
        constexpr std::pair<int,int> actionStrip[] = {
            {10660,10678}, {10708,10722}, {10741,10770}, {10787,10800}, {10815,10911},
            {10933,10964}, {10991,11024}, {11027,11055}, {11064,11094}, {11155,11201},
            {11207,11228}, {11232,11245}, {21979,22009}, {22062,22076}, {22095,22095}};
        bool timeline = true;
        int actions = 0;
        auto sample = [&](int i){return frames / (std::to_wstring(i) + L".jpg");};
        for (auto [first, last] : {std::pair{10660,11250}, std::pair{21945,22095}}) {
            ReplayFrames sequence(first,last+1,sample);
            for (int i = first; i <= last; ++i) {
                bool command = std::ranges::any_of(commands, [i](auto t) { return i>=t.first && i<=t.second; });
                auto hud = inspect(sample(i),*sequence.next());
                timeline &= (hud == BattleCommand) == command;
                if (hud == BattleAction && std::ranges::any_of(actionStrip,[i](auto t){return i>=t.first && i<=t.second;}))
                    ++actions;
            }
        }
        test(timeline, L"Video 2 command timeline / 742 samples at 100 ms");
        test(actions == 431, L"R/T/M-only battle actions / " + std::to_wstring(actions));
        bool correct = true;
        std::vector<Path> refs;
        for (auto& file : fs::directory_iterator(root / L"refs/jp"))
            if (file.path().extension() == L".png" || file.path().extension() == L".jpg") refs.push_back(file.path());
        ReplayFrames shots(refs);
        for (const auto& file : refs) {
            auto name = file.stem().wstring();
            bool command = name.ends_with(L"221050") || name.ends_with(L"221636");
            correct &= (inspect(file,*shots.next()) == BattleCommand) == command;
        }
        saveFile(frames / L"anchors.csv", report);
        test(correct, L"Battle command exclusivity across Japanese screenshots");
    }
}
}
