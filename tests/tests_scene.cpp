#include "cli_tools.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "test_frames.h"

namespace md {
void TestSuite::sceneModel() {
    {
        using enum SceneKind;
        SceneRouter router;
        OwnedFrame blank(1280, 720);
        auto area = blank.rect();
        test(!router.open(scratch) && router.classify(blank, area) == Transition,
             L"router missing model / black transition");
        std::fill(blank.data.begin(), blank.data.end(), 0xff565656);
        test(router.classify(blank, area) == MenuPopup &&
                 router.combine(Unknown, Prediction{Story, .79f}) == MenuPopup &&
                 router.combine(Story, Prediction{MenuPopup, .75f}) == Story &&
                 router.combine(MapExplore, Prediction{Story, .52f}) == MapExplore &&
                 router.combine(Unknown, Prediction{BattleAction, .8f}) == MenuPopup &&
                 router.combine(Unknown, Prediction{BattleAction, .8f}) == BattleAction &&
                 router.combine(Unknown, Prediction{BattleAction, .7f}) == MenuPopup,
             L"router confidence + two consecutive predictions");
        test(router.combine(BattleCommand, Prediction{Story, .99f}) == BattleCommand &&
                 router.combine(MenuPopup, Prediction{Story, .99f}) == MenuPopup &&
                 router.combine(Transition, Prediction{Story, .99f}) == Transition &&
                 routeFor(Transition, true) == ScanRoute::Pause && routeFor(Story) == ScanRoute::Dialogue &&
                 routeFor(BattleAction) == ScanRoute::Skills && routeFor(BattleAction, true) == ScanRoute::Full &&
                 routeFor(MapExplore) == ScanRoute::Map && routeFor(BattleCommand) == ScanRoute::Commands &&
                 routeFor(Unknown) == ScanRoute::Full,
             L"router priority / manual and automatic routes");
        if (hasFixture(root / L"ocr_gpu/onnxruntime.dll")) {
            // 384x216 ONNX Identity graph with fixed logits for MapExplore.
            // This differs from the original classifier's 224x128 input.
            constexpr unsigned char graph[]{
                0x08, 0x08, 0x3a, 0x93, 0x01, 0x0a, 0x1a, 0x0a, 0x06, 0x73, 0x63, 0x6f, 0x72, 0x65, 0x73, 0x12,
                0x06, 0x6c, 0x6f, 0x67, 0x69, 0x74, 0x73, 0x22, 0x08, 0x49, 0x64, 0x65, 0x6e, 0x74, 0x69, 0x74,
                0x79, 0x12, 0x0e, 0x72, 0x6f, 0x75, 0x74, 0x65, 0x72, 0x5f, 0x66, 0x69, 0x78, 0x74, 0x75, 0x72,
                0x65, 0x2a, 0x28, 0x08, 0x01, 0x08, 0x06, 0x10, 0x01, 0x42, 0x06, 0x73, 0x63, 0x6f, 0x72, 0x65,
                0x73, 0x4a, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                0x00, 0x20, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5a, 0x21, 0x0a, 0x05, 0x69,
                0x6e, 0x70, 0x75, 0x74, 0x12, 0x18, 0x0a, 0x16, 0x08, 0x01, 0x12, 0x12, 0x0a, 0x02, 0x08, 0x01,
                0x0a, 0x02, 0x08, 0x03, 0x0a, 0x03, 0x08, 0xd8, 0x01, 0x0a, 0x03, 0x08, 0x80, 0x03, 0x62, 0x18,
                0x0a, 0x06, 0x6c, 0x6f, 0x67, 0x69, 0x74, 0x73, 0x12, 0x0e, 0x0a, 0x0c, 0x08, 0x01, 0x12, 0x08,
                0x0a, 0x02, 0x08, 0x01, 0x0a, 0x02, 0x08, 0x06, 0x42, 0x02, 0x10, 0x0d};
            std::ofstream(scratch / L"scene_cls.onnx", std::ios::binary)
                .write(reinterpret_cast<const char*>(graph), sizeof graph);
            saveFile(scratch / L"scene_labels.txt", L"wrong");
            bool reject = !router.open(scratch);
            saveFile(scratch / L"scene_labels.txt",
                     L"story\nbattle_command\nbattle_action\nmap_explore\nmenu_popup\ntransition\n");
            test(reject && router.open(scratch) && router.classify(blank, area) == MenuPopup &&
                     router.classify(blank, area) == MapExplore,
                 L"router ORT CPU 384x216 RGB input / six logits / label order");
            // Alter this fixture in memory, never the deployed classifier.
            auto loadVariant = [&](auto mutate) {
                std::vector<unsigned char> bytes(std::begin(graph), std::end(graph));
                mutate(bytes);
                std::ofstream(scratch / L"scene_cls.onnx", std::ios::binary)
                    .write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
                return router.open(scratch);
            };
            test(!loadVariant([](auto& b) { b[95] = 'I'; }) && !router.diagnostic.empty() &&
                     !loadVariant([](auto& b) { b[25] = b[130] = 'L'; }),
                 L"Reject incorrect input and output tensor names at open");
            test(!loadVariant([](auto& b) {
                b[52] = b[147] = 2;
                b[54] = b[151] = 3;
            }) && !loadVariant([](auto& b) { b[56] = b[141] = 6; }),
                 L"Reject [2,3] or int32 logits before inference");
            test(!loadVariant([](auto& b) {
                // A second input with a distinct name.
                auto extra = std::vector<unsigned char>(b.begin() + 91, b.begin() + 126);
                extra[4] = 'z';
                b.insert(b.begin() + 126, extra.begin(), extra.end());
                b[3] += 35;
            }) && !loadVariant([](auto& b) {
                // The scores initializer is also exposed as a second output.
                auto extra = std::vector<unsigned char>(b.begin() + 126, b.begin() + 152);
                std::copy_n("scores", 6, extra.begin() + 4);
                b.insert(b.begin() + 152, extra.begin(), extra.end());
                b[3] += 26;
            }),
                 L"Reject multiple input or output tensors");
            bool bad = loadVariant([](auto& b) {
                b[69] = 0xc0;
                b[70] = 0x7f;
            }); // first float is NaN
            test(bad && !router.infer(blank, area) && router.diagnostic.contains(L"Non-finite") &&
                     router.classify(blank, area) == MenuPopup,
                 L"Non-finite logits fall back once before argmax");
        }
        bool clean = true;
        for (auto s : {L"XXXXX", L"xxxx", L"xXX", L"路103", L"油加灶田"}) {
            Block line{BlockKind::Ui, {}, s, {}};
            clean &= !cleanUiLine(line);
        }
        for (auto [src, dst] :
             std::initializer_list<std::pair<Str, Str>>{{L"X推奨", L"推奨"},
                                                        {L"滋推奨", L"推奨"},
                                                        {L"スパーティ", L"パーティ"},
                                                        {L"čパーティ", L"パーティ"},
                                                        {L"Aパーティ", L"パーティ"},
                                                        {L"ガ\"チャ", L"ガチャ"},
                                                        {L"ヘルプ°", L"ヘルプ"},
                                                        {L"+バトル情報", L"バトル情報"},
                                                        {L"バフノデバフ", L"バフ / デバフ"},
                                                        {L"AreaBossポイントにフいて", L"AreaBossポイントについて"}}) {
            Block line{BlockKind::Ui, {40, 70, 300, 45}, src, {}};
            clean &= cleanUiLine(line) && line.ja == dst;
        }
        test(clean, L"router rarity pips / decorative prefixes / clipped scroll text");
        Blocks rows{{BlockKind::Ui, {60, 320, 195, 37}, L"強化す", {}},   {BlockKind::Ui, {315, 319, 210, 36}, L"ナマエのセンタ", {}},
                    {BlockKind::Ui, {316, 360, 32, 36}, L"ク", {}},       {BlockKind::Ui, {60, 359, 32, 36}, L"る", {}},
                    {BlockKind::Ui, {720, 360, 32, 36}, L"ク", {}},       {BlockKind::Ui, {820, 319, 97, 36}, L"優し", {}},
                    {BlockKind::Ui, {820, 362, 143, 36}, L"い性格。", {}}};
        arrangeUi(blank, area, rows);
        test(rows.size() == 3 && rows[0].ja == L"強化する" && rows[1].ja == L"ナマエのセンタク" &&
                 rows[2].ja == L"優しい性格。",
             L"router column boundaries / adjacent kana only");
        Blocks log{{BlockKind::Ui, {}, L"美樹寸やか", {}}};
        GlossaryMatcher namesLexicon(L"美樹さやか => 미키 사야카\n");
        test(namesLexicon.normalize(log.front().ja, true) == L"美樹さやか",
             L"router conversation speaker correction");
        bool installed =
            hasFixture(root / L"ocr_gpu/scene_cls.onnx") && hasFixture(root / L"ocr_gpu/scene_labels.txt");
        auto initialVideo = videoMemory();
        SceneRouter deployed;
        if (installed) {
            bool loaded = deployed.open(root / L"ocr_gpu");
            auto [width, height] = deployed.inputSize();
            test(loaded && width == 448 && height == 256,
                 L"MobileNetV3-Small / CPU EP " + std::to_wstring(width) + L"x" + std::to_wstring(height));
            std::array<double, 9> times{};
            deployed.infer(blank, area);
            for (auto& value : times) {
                auto begin = Clock::now();
                auto pred = deployed.infer(blank, area);
                value = pred ? ms(begin) : 1000;
            }
            std::ranges::sort(times);
            test(times[4] < 10., L"MobileNetV3 CPU median " + std::to_wstring(times[4]) + L" ms");
        }
        for (auto [file, expected] :
             std::initializer_list<std::pair<Str, SceneKind>>{{L"live-cutscene-aq.jpg", Story},
                                                              {L"live-bubble-aq.jpg", MapExplore},
                                                              {L"스크린샷 2026-12-26 220500.png", Story},
                                                              // Collapsed Main header vs. expanded episode lists.
                                                              {L"스크린샷 2026-12-26 220336.png", MapExplore},
                                                              {L"스크린샷 2026-12-26 220450.png", MenuPopup},
                                                              {L"스크린샷 2026-12-26 221233.png", MenuPopup},
                                                              {L"스크린샷 2026-12-26 221050.png", BattleCommand}}) {
            Path path = root / L"refs/jp" / file;
            if (!hasFixture(path)) continue;
            auto owner = fixtureFrame(path);
            const auto& ref = *owner;
            auto crop = viewport(ref.w, ref.h);
            test(SceneRouter::anchors(ref, crop) == expected && deployed.classify(ref, crop) == expected,
                 L"router HUD " + file);
            if (installed) {
                auto t = Clock::now();
                auto p = deployed.infer(ref, crop);
                auto elapsed = ms(t);
                float sum = 0;
                if (p)
                    for (auto value : p->probabilities) sum += value;
                test(p && abs(sum - 1.f) < .0001f && p->confidence == std::ranges::max(p->probabilities) &&
                         p->probabilities[size_t(p->kind)] == p->confidence,
                     L"router CPU " + file + L" " + std::to_wstring(elapsed) + L" ms class " +
                         std::to_wstring(p ? int(p->kind) : -1) + L" p=" + std::to_wstring(p ? p->confidence : 0.f));
            }
        }
        if (installed) {
            auto finalVideo = videoMemory();
            test(std::ranges::all_of(
                     initialVideo,
                     [&](auto& kv) { return finalVideo.contains(kv.first) && finalVideo.at(kv.first) <= kv.second; }),
                 L"router CPU scene model / 0 MiB local VRAM increase");
        }
    }
}

void TestSuite::routing() {
    using enum SceneKind;
    // Video 3 at 528 s: opening the drawer leaves the map keycaps unchanged.
    for (int height : {720, 1080, 2160}) {
        OwnedFrame map(height * 16 / 9, height);
        auto classify = [&] { return SceneRouter::anchors(map, map.rect()); };
        auto fill = [&](int x, int y, int w, int h, UINT32 color) {
            auto r = Roi{x / 1920., y / 1080., w / 1920., h / 1080.}.pixels(map.rect());
            for (int row = r.y; row < r.bottom(); ++row)
                std::fill_n(map.data.begin() + row * map.w + r.x, r.w, color);
        };
        bool correct = true;
        for (bool alternate : {false, true}) {
            std::fill(map.data.begin(), map.data.end(), 0xff303030);
            auto key = [&](int x) { fill(x, 1030, 24, 30, 0xfffafafa); };
            if (alternate) {
                for (int x : {1340, 1420, 1720, 1800}) key(x);
            } else {
                for (int x : {378, 957, 1745}) key(x);
                fill(20, 8, 695, 100, 0xffaaaaaa);
            }
            correct &= classify() == MapExplore;
            fill(772, 295, 2, 210, 0xff909090);
            correct &= classify() == MapExplore; // Short glint.
            fill(772, 295, 2, 600, 0xff909090);
            correct &= classify() == MenuPopup;
            fill(760, 295, 26, 600, 0xff909090);
            correct &= classify() == MapExplore; // Bright scenery without a narrow border.
        }
        test(correct, L"Episode drawer overrides both map key layouts only with a sustained rail / " +
                          std::to_wstring(height));
    }
    SceneRouter router;
    ScanState state;
    auto apply = [&](SceneKind hud, std::optional<Prediction> prediction = {}, bool manual = false) {
        auto scene = router.combine(hud, prediction);
        return state.selectRoute(scene, router.provisional(), manual);
    };
    auto now = Clock::now();
    apply(Story);
    state.dialogue.display.commit({{BlockKind::Dialogue, L"またね"}}, now);
    bool stayed =
        !apply(Unknown, Prediction{Story, .98f}) && router.provisional() && state.route == ScanRoute::Dialogue;
    test(stayed && !apply(Unknown, Prediction{Story, .98f}) && !router.provisional() && state.dialogue.display.inStory(),
         L"HUD story survives first CNN-only frame");
    test(!apply(Unknown, Prediction{MenuPopup, .1f}) && state.route == ScanRoute::Dialogue && apply(MenuPopup) &&
             state.route == ScanRoute::Full && !storyAllowed(MenuPopup) && !storyAllowed(BattleCommand),
         L"Uncertain story defers to OCR but confirmed popup blocks stale commit");
    apply(Story);
    test(apply(Transition) && state.route == ScanRoute::Pause && !storyAllowed(Transition),
         L"Immediate transition even from story");
    router.reset();
    state.reset();
    apply(Unknown, Prediction{MapExplore, .87f}, true);
    state.anchors.showingUi = true;
    OwnedFrame scene(1280, 720);
    auto hash = scene.hash(scene.rect(), false);
    state.anchors.ui.begin(scene, hash, {{BlockKind::Ui, {42, 22, 110, 35}, L"地図", {}}});
    test(!apply(Unknown, Prediction{MapExplore, .87f}, true) && !(state.anchors.changes=state.anchors.ui.observe(scene, hash, UiPhase::displayed)).stale &&
             state.route == ScanRoute::Full && apply(Transition, {}, true),
         L"Alt+T stationary full scan ignores classifier settling");
    state.reset();
    apply(BattleAction);
    auto view = scene.rect();
    auto paint = [&](Rect r) {
        for (int y = r.y; y < r.bottom(); ++y)
            for (int x = r.x; x < r.right(); ++x)
                if ((x / 7 + y / 6) % 3 == 0) scene.data[y * scene.w + x] = 0xffffffff;
    };
    paint(skillAreas[0].pixels(view));
    state.anchors.skills.changed(scene, view, now);
    state.anchors.skills.started(now);
    state.anchors.showingUi = true;
    auto upper = state.anchors.skills.baseline[0];
    paint(skillAreas[1].pixels(view));
    test(!state.anchors.skills.changed(scene, view, now + 179ms) && state.anchors.skills.changed(scene, view, now + 180ms) &&
             state.anchors.skills.baseline[0] == upper && !state.anchors.skills.changed(scene, view, now + 181ms),
         L"New ultimate detected with persistent upper banner after cooldown");
    state.anchors.skills.remember({{BlockKind::Ui, {550, 114, 200, 30}, L"ペネトランスサジッタ", L"기술"}}, view);
    Blocks menu{{BlockKind::Ui, {550, 114, 72, 30}, L"ペネ", {}}};
    bool hadBanner = state.anchors.skills.banner.displayed.has_value();
    apply(MenuPopup);
    state.anchors.skills.restore(menu, view, now);
    test(hadBanner && menu.front().ja == L"ペネ" && menu.front().ko.empty() && menu.front().box.w == 72,
         L"Menu never inherits detached battle text or geometry");
    Blocks bar{{BlockKind::Ui, {886, 687, 31, 26}, L"ターゲット変更", {}}};
    splitGuides(scene, view, bar);
    test(bar.size() == 1 && bar.front().box.x >= 886 && bar.front().box.right() <= 917,
         L"Guide fallback stays inside OCR box");
    // The same seven-column keycap gap must protect both sides of the
    // 63-column edge-match threshold, including the OCR-width fallback.
    auto safeGuide = [&](int columns, bool mixed) {
        OwnedFrame strip(view.w, view.h);
        std::fill(strip.data.begin(), strip.data.end(), 0xff171721);
        for (int y = 687; y < 712; ++y) std::fill_n(strip.data.begin() + y * view.w + 835, 29, 0xffeadbbe);
        for (int y = 696; y < 703; ++y) std::fill_n(strip.data.begin() + y * view.w + 871, columns, 0xffffffff);
        int start = mixed ? 835 : 877;
        Blocks words{{BlockKind::Ui, {start, 686, 935 - start, 27}, mixed ? L"QEターゲット変更" : L"ターゲット変更", {}}};
        splitGuides(strip, view, words);
        for (auto& word : words) word.ko = L"대상";
        OwnedFrame layer(view.w, view.h);
        bool safe = words.size() == 1 && words.front().box.x >= std::max(start, 871) &&
                    draw(layer, strip, words, cfg, view);
        bool painted = false;
        for (int y = 680; y < 718; ++y) {
            for (int x = 835; x < 871; ++x) safe &= !layer.data[y * view.w + x];
            for (int x = 877; x < 935; ++x) painted |= layer.data[y * view.w + x] != 0;
        }
        return safe && painted;
    };
    test(safeGuide(62, true), L"Narrow 62-column fallback preserves keycap gap and paints zero keycap pixels");
    test(safeGuide(62, false), L"Narrow 62-column fallback stays inside caption OCR boundary");
    test(safeGuide(64, true), L"Merged guide finds internal gap and paints zero keycap pixels");
    test(safeGuide(64, false), L"Matched guide stays inside caption OCR boundary");
    GlossaryMatcher cast(L"攻撃する => 공격\n第1章開始 => 시작\n# === 주요 등장인물 ===\n美樹さやか => 사야카\n"
                         L"暁美ほむら => 호무라\nキュゥべえ => 큐베\n# === 시스템 ===\n移動する => 이동");
    test(cast.normalize(L"攻撃しろ\n第2章開始\n移動しろ", true) == L"攻撃しろ\n第2章開始\n移動しろ" &&
             cast.normalize(L"美樹寸やか\n美樹さやも\n暁美ほむち\nキュゥベえ\nキュウベえ", true) ==
                 L"美樹さやか\n美樹さやか\n暁美ほむら\nキュゥべえ\nキュゥべえ",
         L"Cast-only glossary substitutions preserve verbs and chapter numbers");
    GlossaryMatcher lexicon(L"第1章開始 => 1\n第１話 => 1\n美樹さやか => 사야카\n戦闘開始 => 시작");
    test(lexicon.normalize(L"第2章開始\n第２話\n戦闘終了\n戦闘開示\n美樹寸やか", true) ==
             L"第2章開始\n第２話\n戦闘終了\n戦闘開示\n美樹さやか",
         L"Glossary guard preserves numbers and ordinary labels");
    Block weak{BlockKind::Ui, {}, L"断片文字", {}};
    test(!cleanUiLine(weak, .56f), L"Low-confidence UI recrop rejects clipped CJK");
    OwnedFrame paired(1280, 720);
    auto bright = Roi{.60, .14, .29, .14}.pixels(view);
    for (int y = bright.y; y < bright.bottom(); ++y)
        std::fill_n(paired.data.begin() + y * paired.w + bright.x, bright.w, 0xfff4ecdd);
    Blocks inactive{{BlockKind::Ui, {167, 120, 155, 28}, L"非表示", {}}};
    filterForeground(paired, view, inactive);
    test(inactive.empty(), L"Suppress dim speech even when active OCR is empty");
}
}
