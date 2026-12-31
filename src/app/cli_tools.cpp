#include "ui_ocr.h"
#include "ocr.h"
#include "translation.h"
#include "story_tracker.h"
#include "ui_layout.h"
#include "cli_tools.h"
#include "settings_window.h"
#include <dxgi1_4.h>

namespace md {
int tests(std::span<const Str>);
void applyLocalOverride(Config& cfg,const std::optional<Str>& endpoint,std::optional<unsigned> port){
    if(endpoint || port){
        if(port){
            validateEndpoint(L"http://127.0.0.1:"+std::to_wstring(*port));
            cfg.managedPort=*port;
        }
        cfg.host=endpoint.value_or(localUrl);
        cfg.copyTranslation(Config{});
        cfg.localOverride=true;
    }
    validateEndpoint(cfg.host);
}
BlockKind previewKind(double value) {
    require(std::isfinite(value) && value>=0 && value<=4 && std::trunc(value)==value, "Invalid label type");
    return static_cast<BlockKind>(value);
}

// DXGI reports this process's local video memory, independent of other applications.
std::map<Str, UINT64> videoMemory() {
    std::map<Str, UINT64> values;
    com_ptr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void()))) return values;
    for (UINT i = 0;; ++i) {
        com_ptr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, adapter.put()))) break;
        DXGI_ADAPTER_DESC1 desc{};
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        auto a = adapter.try_as<IDXGIAdapter3>();
        if (a && SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
            SUCCEEDED(a->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            values[Str(desc.Description) + L" #" + std::to_wstring(i)] = info.CurrentUsage;
    }
    return values;
}

namespace {
void mock(Blocks& blocks) {
    const std::map<Str, Str> samples = {
        {L"早乙女和子", L"사오토메 카즈코"},
        {L"〈数日後…〉", L"〈며칠 후…〉"},
        {L"マギカストーン×10", L"마기카 스톤 × 10"},
        {L"マギカストーン×20", L"마기카 스톤 × 20"},
        {L"鹿目まどか", L"카나메 마도카"},
        {L"魔法少女の記憶", L"마법소녀의 기억"},
        {L"milt", L"milt"},
        {L"わかった", L"알겠어."},
        {L"美樹さやか", L"미키 사야카"},
        {L"記憶の光を集めて\n何か感じることはあったかい？", L"기억의 빛을 모으면서\n뭔가 느낀 게 있었니?"},
        {L"え〜っ!?\n何それ？", L"에엣!?\n그게 뭐야?"},
        {L"夢の中で逢った、ような… Episode5", L"꿈속에서 만난 듯한… Episode 5"},
        {L"ピュエラピクトゥーラ Rank UP", L"푸엘라 픽투라 랭크 상승"},
        {L"獲得報酬", L"획득 보상"},
        {L"画面をタップして次へ", L"화면을 탭하여 다음으로"},
        {L"次", L"다음"},
        {L"スキップ", L"건너뛰기"},
        {L"早送り", L"빨리 감기"},
        {L"A-Q", L"A-Q"},
        {L"第3階層", L"제3층"},
        {L"次へ", L"다음"},
        {L"UI非表示", L"UI 숨기기"},
        {L"会話ログ", L"대화 기록"},
        {L"敵情報", L"적 정보"},
        {L"倍速", L"배속"},
        {L"スキル切替", L"스킬 전환"},
        {L"ターゲット変更", L"목표 변경"},
        {L"スキル詳細", L"스킬 상세"},
        {L"一時停止", L"일시 정지"},
        {L"単体攻撃", L"단일 공격"},
        {L"戦闘スキル", L"전투 스킬"},
        {L"シールド", L"실드"},
        {L"通常攻撃", L"일반 공격"},
        {L"ある程度\n記憶の光が集まったみたいだね", L"기억의 빛이\n어느 정도 모인 것 같네."},
        {L"記憶の光が\nだいぶ集まってきたみたいだね", L"기억의 빛이\n제법 많이 모인 것 같네."},
        {L"インビジブル・アサシン\n加賀見まさら", L"인비저블 어새신\n카가미 마사라"},
        {L"ルクス☆マギカ\n鹿目まどか", L"룩스☆마기카\n카나메 마도카"},
        {L"キラ盛りビーム\n綾野梨花", L"반짝반짝 빔\n아야노 리카"},
        {L"ソウル・サルベーション\n五十鈴れん", L"소울 살베이션\n이스즈 렌"},
        {L"このはのキオク\n静海このは", L"코노하의 기억\n시즈미 코노하"},
        {L"3章スタート", L"3장 시작"},
        {L"メインクエスト", L"메인 퀘스트"},
        {L"インビジブル・アサシン", L"인비저블 어새신"}, {L"加賀見まさら", L"카가미 마사라"},
        {L"ルクス☆マギカ", L"룩스☆마기카"}, {L"キラ盛りビーム", L"반짝반짝 빔"}, {L"綾野梨花", L"아야노 리카"},
        {L"ソウル・サルベーション", L"소울 살베이션"}, {L"五十鈴れん", L"이스즈 렌"},
        {L"絶対自壊演舞", L"절대자괴연무"}, {L"八雲みたま", L"야쿠모 미타마"},
        {L"1回引く", L"1회 뽑기"}, {L"10回引く", L"10회 뽑기"}, {L"★4以上1体確定", L"★4 이상 1명 확정"},
        {L"★5確率60%", L"★5 확률 60%"}, {L"選択したキオク獲得まで", L"선택한 기억 획득까지"},
        {L"ピックアップ獲得まで", L"픽업 획득까지"}, {L"10ptごとに継続！", L"10pt마다 계속!"},
        {L"スクラッチ", L"스크래치"}, {L"次のポイント", L"다음 지점"}, {L"戻る", L"뒤로"},
        {L"なんの話だい？", L"무슨 이야기야?"}, {L"あと2日23時間", L"2일 23시간 남음"},
        {L"封入★5は2025クリスマスキオクのみ！\nボーナスガチャは封入する★5キオクを4種から\n開催期間2027/01/04 11:59まで",
         L"★5는 2025 크리스마스 기억만 등장!\n보너스 뽑기에 포함될 ★5 기억을 4종 중에서\n개최 기간 2027/01/04 11:59까지"},
        {L"アキナ・アビオラ・アジューニカの新限定キオク\nが封入＆提供割合アップ！\n開催期間2027/01/04 11:59まで",
         L"아키나 아비올라 아주니카의 신규 한정 기억\n등장 및 출현 확률 상승!\n개최 기간 2027/01/04 11:59까지"},
        {L"推奨", L"추천"}, {L"パーティ", L"파티"}, {L"デイリー", L"데일리"},
        {L"期間限定", L"기간 한정"}, {L"チャレンジ", L"챌린지"}, {L"挑戦", L"도전"},
        {L"階層移動", L"층 이동"}, {L"前のポイント", L"이전 지점"}, {L"記憶の光詳細", L"기억의 빛 상세"},
        {L"クエスト選択", L"퀘스트 선택"}, {L"ガチャの切替", L"뽑기 전환"},
        {L"鹿目まどか\nルクス☆マギカ", L"카나메 마도카\n룩스☆마기카"},
        {L"9月16日\n10:45\nエンジェル・ラダー\n高度5万キロメートル地点\n高軌道ステーション　月行き出発ゲート\nシュガースター船内",
         L"9월 16일\n10:45\n엔젤 래더\n고도 5만 킬로미터 지점\n고궤도 정거장 달행 출발 게이트\n슈가스타 선내"},
        {L"9月18日\n9:33\n月軌道上\n高度500キロメートル地点", L"9월 18일\n9:33\n달 궤도상\n고도 500킬로미터 지점"},
        {L"魔法少女", L"마법소녀"},
        {L"イベント", L"이벤트"},
        {L"ショップ", L"상점"},
        {L"光の間", L"빛의 방"},
        {L"編成", L"편성"},
        {L"育成", L"육성"},
        {L"キオク", L"기억"},
        {L"入手順", L"획득순"},
        {L"クイックメニュー", L"퀵 메뉴"},
        {L"メニュー", L"메뉴"},
        {L"移動", L"이동"},
        {L"見つけたもの", L"발견한 것"},
        {L"ミッション", L"미션"},
        {L"プレゼント", L"선물"},
        {L"編成を変更する", L"편성 변경"},
        {L"私には大切な友達がいます。\n一緒に帰りましょう。", L"내게는 소중한 친구가 있어요.\n함께 돌아가요."},
        {L"私には大切な友達がいます。\n一緒に帰りましよう。", L"내게는 소중한 친구가 있어요.\n함께 돌아가요."}};
    for (auto& b : blocks) {
        if (!b.ko.empty()) continue;
        auto it = samples.find(b.ja);
        b.ko = it != samples.end() ? it->second
                                   : (b.kind == BlockKind::Speaker   ? L"화자"
                                      : b.kind == BlockKind::Dialogue ? L"이곳에 번역된 대사가 표시됩니다."
                                                    : L"미리보기");
    }
}
}

int cli(const std::vector<Str>& args, const Config& cfg) {
    if (args[0] == L"--self-test") return tests(std::span<const Str>(args).subspan(1));
    if (args.size() == 1 && args[0] == L"--test-fast-launch") {
        // Exercise the actual launch planner without starting or stopping a server.
        auto launch = fastLaunchCommand(root, cfg);
        JsonObject result;
        put(result, L"command", launch.commandLine);
        put(result, L"terms", launch.terms.wstring());
        put(result, L"editor", glossaryFile().wstring());
        output(Str(result.Stringify()));
        return 0;
    }
    if (args[0] == L"--test-settings-gui") {
        require(args.size() == 2 || args.size() == 3, "Specify output PNG and optional DPI");
        unsigned dpi = args.size() == 3 ? std::stoul(args[2]) : 144;
        require(dpi >= 96 && dpi <= 384, "Invalid settings preview DPI");
        Status info;
        SettingsWindow settings(cfg, info);
        info.ocrTier = previewOcrTier(cfg);
        settings.preview(args[1], dpi);
        return 0;
    }
    Path input, preview, labelsPath;
    bool ui = false, live = false, benchmark = false, hasLabels = false;
    auto backend = cfg.ocrBackend;
    for (size_t i = 0; i < args.size(); ++i) {
        auto key = args[i];
        if (key == L"--translate") {
            live = true;
            continue;
        }
        if (key == L"--benchmark") {
            benchmark = true;
            continue;
        }
        require(++i < args.size(), "Missing argument");
        if (key == L"--test-image")
            input = args[i];
        else if (key == L"--ocr-backend") {
            require(validBackend(args[i]), "Invalid OCR backend");
            backend = args[i];
        } else if (key == L"--labels") {
            hasLabels = true;
            labelsPath = args[i];
        } else if (key == L"--out")
            preview = args[i];
        else if (key == L"--mode") {
            require(args[i] == L"story" || args[i] == L"ui", "Use story or ui");
            ui = args[i] == L"ui";
        } else
            throw std::runtime_error("Unknown option");
    }
    require(!hasLabels || !live,"Manual preview cannot use --translate");
    require(!hasLabels || !labelsPath.empty(),"Empty --labels path");
    require(!input.empty() && !preview.empty() && (!fs::exists(preview) || !fs::equivalent(input, preview)),
            "Use --test-image input.png --out preview.png");
    auto began = Clock::now();
    auto f = OwnedFrame::load(input);
    auto view = viewport(f.w, f.h);
    JsonObject summary;
    JsonArray boxes;
    bool cinema = !ui && cfg.cinematic && f.cinema(view);
    auto layout = ui?cfg:storyLayout(cfg,f,view);
    flag(summary, L"cinema", cinema || layout.subtitles);
    flag(summary, L"film", layout.subtitles);
    auto before = videoMemory();
    auto t = Clock::now();
    Ocr engine;
    engine.prepare(backend,root/L"ocr_gpu",cfg.ocrModel);
    num(summary, L"ocr_init_ms", ms(t));
    t = Clock::now();
    auto result = engine.scan(f, view, layout, ui);
    if (!result) throw std::runtime_error(utf(result.error().message));
    auto& blocks = *result;
    num(summary, L"ocr_ms", ms(t));
    t = Clock::now();
    put(summary, L"ocr_backend", engine.requested);
    put(summary, L"ocr_adapter", engine.adapter);
    put(summary, L"ocr_model", engine.tier.empty() ? L"winrt" : engine.tier);
    put(summary, L"ocr_status", engine.notice);
    num(summary, L"inference_ms", engine.inferenceMs);
    num(summary, L"reused_batches", engine.reused);
    if (benchmark) {
        std::array<double, 5> repeated{};
        for (auto& elapsed : repeated) {
            auto start = Clock::now();
            auto again = engine.scan(f, view, layout, ui);
            elapsed = ms(start);
            require(again && StoryDisplay::identity(*again) == StoryDisplay::identity(blocks),
                    "Inconsistent repeated OCR");
        }
        std::ranges::sort(repeated);
        num(summary, L"repeat_median_ms", repeated[2]);
        num(summary, L"repeat_reused_batches", engine.reused);
    }
    JsonObject allocation;
    for (auto& [name, bytes] : videoMemory())
        if (before.contains(name))
            num(allocation, name.c_str(), (double(bytes) - double(before.at(name))) / 1048576.);
    summary.SetNamedValue(L"vram_delta_mib", allocation);
    t = Clock::now();
    bool translated = false;
    const bool showGuides=!ui && (!layout.subtitles || playerStrip(guideLayout(f,view))) && SceneRouter::anchors(f,view)==SceneKind::Story;
    Blocks guides,obstacles;
    if(ui)splitResultLabels(f,view,blocks);
    if (live) {
        Server server(cfg);
        if (server.healthy()) {
            Cache cache(root / cfg.cache, 20000, true);
            if(showGuides)guides=storyGuides(f,view,&cache,server.cacheKeys());
            History h;
            const auto batch=ui?server.beginBatch(blocks):Str{};
            auto r =
                ui ? translateUi(
                         blocks, cache, [&](auto& s, auto& cancel) { return server.translate(s, {}, cancel, true,batch); },
                         [] { return false; }, {}, cfg.serverSlots,false,server.cacheKeys())
                   : translate(blocks, server, cache, h, cfg.turns, [] { return false; },nullptr,{},cfg.serverSlots);
            if (r)
                translated = true;
            else {
                put(summary, L"warning", r.error().message);
                if (ui && std::ranges::any_of(blocks, [](auto& b) { return !b.ko.empty(); })) {
                    translated = true;
                    flag(summary, L"partial", true);
                    obstacles=blocks;
                    std::erase_if(blocks, [](auto& b) { return b.ko.empty(); });
                }
            }
        } else
            put(summary, L"warning", L"Server offline, mock preview");
    }
    if (!translated) mock(blocks);
    if(showGuides){
        if(guides.empty())guides=storyGuides(f,view);
        blocks.append_range(guides);
    }
    if (!labelsPath.empty()) {
        JsonArray detected;
        for (auto& b : blocks) {
            auto o = roiJson(Roi::ratio(b.box, f.rect()));
            put(o, L"text", b.ja);
            detected.Append(o);
        }
        summary.SetNamedValue(L"ocr", detected);
        flag(summary, L"manual_preview", true);
        blocks.clear();
        for (auto v : JsonArray::Parse(readFile(labelsPath))) {
            auto o = v.GetObject();
            auto box = o.GetNamedArray(L"box");
            Roi r{box.GetNumberAt(0), box.GetNumberAt(1), box.GetNumberAt(2), box.GetNumberAt(3)};
            require(r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x + r.w <= 1 && r.y + r.h <= 1,
                    "Invalid preview box");
            auto kind = previewKind(o.GetNamedNumber(L"kind", int(BlockKind::Ui)));
            auto b = r.pixels(f.rect());
            require(b.w > 0 && b.h > 0, "Empty preview box");
            blocks.push_back({kind, b, L"", str(o, L"ko"), {b}});
        }
    }
    flag(summary, L"translated", translated);
    num(summary, L"translation_ms", ms(t));
    t = Clock::now();
    for (auto& b : blocks) {
        JsonObject o;
        put(o, L"type", b.kind == BlockKind::Ui ? L"ui" : names[b.kind == BlockKind::EpisodeTitle ? 3 : size_t(b.kind)]);
        put(o, L"ja", b.ja);
        put(o, L"ko", b.ko);
        o.SetNamedValue(L"box", roiJson(Roi::ratio(b.box, f.rect())));
        boxes.Append(o);
    }
    OwnedFrame layer(f.w, f.h);
    bool fit = draw(layer, f, blocks, layout,{},obstacles);
    for (size_t i = 0; i < f.data.size(); ++i) {
        auto s = layer.data[i];
        int inv = 255 - (s >> 24);
        UINT32 v = 0xff000000;
        for (int j : {0, 8, 16})
            v |= std::min(255u, ((s >> j) & 255) + (((f.data[i] >> j) & 255) * inv + 127) / 255) << j;
        f.data[i] = v;
    }
    num(summary, L"render_ms", ms(t));
    flag(summary, L"fit", fit);
    f.save(preview);
    summary.SetNamedValue(L"boxes", boxes);
    num(summary, L"total_ms", ms(began));
    output(Str(summary.Stringify()));
    return fit ? 0 : 1;
}
}
