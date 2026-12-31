#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "test_frames.h"

namespace md {
namespace {
struct GpuTiming {
    double prepareMs{},scanMs{};
    int prepares{},scans{};
};
thread_local GpuTiming gpuTiming;
}
TimedOcr& TestSuite::preparedOcr(const Str& backend,const Str& model){
    // Only pool the checkout runtime. Missing-directory and worker tests
    // must exercise real initialization and replacement independently.
    Str tier;
    if(backend!=L"winrt")
        tier=model==L"auto"?ocrChoice(backend).previewTier:Str(ocrModelChoice(model).tier);
    auto [it,inserted]=engines.try_emplace(std::pair{backend,tier});
    auto& engine=it->second;
    if(inserted || (backend!=L"winrt" && (!engine.accelerated() || engine.tier!=tier))){
        engine.prepare(backend,root/L"ocr_gpu",model);
        if(engine.accelerated() || backend==L"winrt")engine.notice.clear();
    }else{
        engine.resetState();
        engine.requestedModel=model;
    }
    return engine;
}
void TimedOcr::prepare(const Str& backend,const Path& directory,const Str& model){
    auto start=Clock::now();
    Ocr::prepare(backend,directory,model);
    if(accelerated() && adapter!=L"ONNX (CPU)"){
        gpuTiming.prepareMs+=ms(start);
        ++gpuTiming.prepares;
    }
}
Result<Blocks> TimedOcr::scan(const Frame& frame,Rect view,const Config& config,bool ui,bool skills,NarrationScan mode){
    const bool measure=accelerated() && adapter!=L"ONNX (CPU)";
    auto start=Clock::now();
    auto result=Ocr::scan(frame,view,config,ui,skills,mode);
    if(measure){
        gpuTiming.scanMs+=ms(start);
        ++gpuTiming.scans;
    }
    return result;
}
void TestSuite::storyShort(){
    if(!replayInputs({dir/L"vid_story6",dir/L"story_shaa_raw_2026-12-30.jpg"}))return;
    {
        auto f=OwnedFrame::load(dir/L"story_shaa_raw_2026-12-30.jpg");
        const auto v=f.view();
        const auto band=storyLayout(cfg,f,v).regions[1].pixels(v);
        auto upper=band;
        upper.h/=2;
        const auto ink=storyBaselineInk(f,upper);
        test(ink.x==898 && ink.right()==1103,L"Measured double exclamation ink span");
        auto retry=[&](Rect primary,Str text,float confidence){
            Blocks rows{{BlockKind::Dialogue,primary,L"シャーッ!!",{},{primary}}};
            rows.front().confidence=.94f;
            int calls=0;
            recoverStoryHead(f,v,band,rows,[&](const Frame&,Rect){
                ++calls;
                int h=v.h/27;
                Rect box{896-ink.x+2*h,912-v.y-v.h*831/1000+h,209,50};
                Block b{BlockKind::Dialogue,box,text,{},{box}};
                b.confidence=confidence;
                return Blocks{b};
            });
            require(calls==1 && rows.size()==1,"Expected a single overlapping story retry");
            return rows.front();
        };
        const Rect covered{894,912,210,50},tall{894,899,212,76},clipped{894,912,197,50};
        auto extra=retry(covered,L"シャーッ!!!",.66f);
        test(extra.ja==L"シャーッ!!" && extra.box==covered && extra.confidence==.94f,
             L"Weak punctuation cannot extend a covered span");
        auto shorter=retry(tall,L"シャーッ!",.97f);
        test(shorter.ja==L"シャーッ!!" && shorter.box==tall && shorter.confidence==.94f,
             L"Better fit cannot truncate the original punctuation");
        auto wider=retry(clipped,L"シャーッ!!",.90f);
        test(wider.ja==L"シャーッ!!" && wider.box.right()==1105 && wider.lines.size()==1 &&
             wider.lines.front()==wider.box && wider.confidence==.94f,
             L"Same reading repairs clipped erase bounds without reducing confidence");
        auto weak=retry(clipped,L"シャーッ!!!",.66f);
        test(weak.ja==L"シャーッ!!" && weak.box==clipped,L"Weak punctuation rejected even at a clipped edge");
        auto fringe=retry({894,912,208,50},L"シャーッ!!!",.99f);
        test(fringe.ja==L"シャーッ!!",L"One antialiased edge pixel cannot justify an extra glyph");
    }
    {
        auto f=OwnedFrame::load(dir/L"story_nn_translated_2026-12-30.jpg");
        const auto v=f.view();
        auto layout=storyLayout(cfg,f,v);
        const auto band=layout.regions[1].pixels(v);
        auto upper=band;
        upper.h/=2;
        const auto ink=storyBaselineInk(f,upper);
        const int h=v.h/27;
        auto protect=[&](Rect primary,Str candidate,float confidence,bool improved=false){
            Blocks rows{{BlockKind::Dialogue,primary,L"ん…？",{},{primary}}};
            rows.front().confidence=.94f;
            int calls=0;
            recoverStoryHead(f,v,band,rows,[&](const Frame& input,Rect){
                ++calls;
                Rect box{938,913,120,56};
                if(&input!=&f){
                    box.x-=ink.x-2*h;
                    box.y-=v.y+v.h*831/1000-h;
                }
                Block b{BlockKind::Dialogue,box,candidate,{},{box}};
                b.confidence=confidence;
                return Blocks{b};
            });
            return calls==1 && rows.size()==1 && rows[0].ja==L"ん…？" &&
                   rows[0].box==(improved?united(Rect{938,913,120,56},ink):primary) &&
                   rows[0].confidence==(improved?confidence:.94f);
        };
        test(protect({934,932,128,90},L"ん…？",.90f),L"Overlapping retry across midpoint is not a new line");
        test(protect({934,932,128,90},L"ん…？",.96f,true),L"Better fit replaces the same oversized span exactly once");
        test(protect({943,911,111,55},L"別の人",.72f),L"Weak unrelated retry preserves valid primary");
        test(protect({943,911,111,55},L"別の人",.99f),L"Confidence alone cannot replace a different reading");
        test(protect({943,911,111,55},L"ん…？",.70f),L"Weak duplicate never displaces valid primary");

        auto state=std::make_unique<ScanState>();
        auto& tracker=state->dialogue;
        auto now=Clock::now();
        auto sig=storyHashes(f,v,layout);
        tracker.observeStory(sig,now,true);
        Blocks plate{{BlockKind::Speaker,{889,830,220,55},L"杏子＆さやか",{}}};
        auto confirm=[&](const Blocks& rows,const Config& config){
            return tracker.confirmRead(rows,false,NarrationScan::Skip,f,v,config,false,now);
        };
        test(!confirm(plate,layout),L"Speaker-only turn spends its single retry");
        bool accepted=true;
        for(int i=0;i<50;++i){
            sig[3][0]^=1;
            tracker.observeStory(sig,now,false);
            now+=100ms;
            accepted&=tracker.storyPass(f,v,layout,false,now).has_value() && confirm(plate,layout);
        }
        test(accepted,L"50 episode-title toggles cannot rearm a consumed body retry");
        sig[1].fill(255);
        tracker.observeStory(sig,now,false);
        test(!confirm(plate,layout),L"Changed body rearms the name-only retry");
        tracker.cancelPending();
        tracker.display.publish(plate,false,false,now);
        tracker.dirtyStory(now);
        bool pending=!confirm({},layout);
        now+=70ms;
        test(pending && tracker.storyPass(f,v,layout,false,now) && confirm({},layout) &&
             !tracker.pendingLower(),L"Empty turn confirms in two reads without a third pass");
        tracker.dirtyStory(now);
        test(confirm({{BlockKind::EpisodeTitle,{},L"第1章",{}}},layout),L"Title-only read never requests a body retry");
        auto custom=layout;
        custom.regions[1]={.16,.791,.10,.149};
        tracker.dirtyStory(now);
        test(confirm(plate,custom),L"Customized band excludes default dialogue ink");
    }
    const Str emiri=L"ガサガサってやつ！",cry=L"シャーッ!!",rena=L"いつ！\nどこから連れてきたのよ！",reaction=L"ん…？";
    for(auto tier:{L"v6m",L"5s"}){
        auto& engine=preparedOcr(replayGpu(),tier);
        const Str label=engine.tier+L" short dialogue / ";
        test(engine.accelerated(),label+engine.adapter);
        auto read=[&](const Frame& f,const Str& expected,const Str& id){
            const auto v=f.view();
            auto layout=storyLayout(cfg,f,v);
            auto rows=engine.scan(f,v,layout,false,false,NarrationScan::Skip).value();
            auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
            const bool complete=body!=rows.end() && body->ja==expected &&
                body->lines.size()==size_t(1+std::ranges::count(expected,L'\n'));
            test(complete,label+id+L" / "+(body==rows.end()?L"(missing)":body->ja));
            if(expected==cry){
                int end=v.x+scaledInt(2118,v.w,3840);
                test(complete && body->box.right()>=end && body->lines.front().right()>=end &&
                     std::ranges::any_of(rows,[](const Block& b){return b.kind==BlockKind::Speaker && b.ja==L"？？？";}),
                     label+id+L" / full plate and both exclamations covered");
            }
            return rows;
        };
        auto shot=[&](Str name,const Str& expected){
            read(OwnedFrame::load(dir/(L"story_"+name+L"_2026-12-30.jpg")),expected,name);
        };
        const auto koma=dir/L"story_mami_ruby_koma_2027-01-01.jpg";
        if(hasFixture(koma)){
            auto f=OwnedFrame::load(koma);
            auto v=f.view();
            auto rows=engine.scan(f,v,storyLayout(cfg,f,v),false,false,NarrationScan::Skip).value();
            auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
            test(body!=rows.end() && body->lines.size()==2 && !body->ruby.empty() &&
                 body->ja.contains(L"独楽回し") && body->ja.contains(L"\n迷ってしまうわね") &&
                 std::ranges::none_of(rows,[](const Block& row){return row.ja.contains(L"こま");}),
                 label+L"mami / two-kana ruby over 独楽 / "+(body==rows.end()?L"(missing)":body->ja));
        }
        shot(L"emiri_gasagasa_raw",emiri);
        shot(L"shaa_raw",cry);
        shot(L"rena_itsu_raw",rena);
        shot(L"rika_kou_raw",L"マーケットのためにも\nねっ？");
        shot(L"yuki_speaker_leak_raw",L"にゃん");
        shot(L"rika_itaita_raw",L"いたいた、レナちゃん！");
        shot(L"nn_translated",reaction);
        // 30 fps, 22.54.36 (Emiri) and 00.18.35 (other turns). Observe
        // the blank beat and typewriter frames before the first diamond.
        auto frame=[&](int n){return OwnedFrame::load(dir/L"vid_story6"/std::format(L"{:05}.png",n));};
        auto replay=[&](std::initializer_list<int> before,int onset,int settled,int later,const Str& expected){
            auto state=std::make_unique<ScanState>();
            auto& tracker=state->dialogue;
            auto start=Clock::now();
            auto observe=[&](const Frame& f,int n){
                auto v=f.view();
                auto layout=storyLayout(cfg,f,v);
                auto t=start+std::chrono::milliseconds((n-*before.begin())*1000/30);
                tracker.observeFrame(f,v,layout,t,n==*before.begin(),false,false,false);
                return t;
            };
            for(int n:before){
                auto f=frame(n);
                auto t=observe(f,n);
                test(!tracker.storyPass(f,f.view(),storyLayout(cfg,f,f.view()),false,t),
                     label+std::to_wstring(n)+L" / no premature scan");
            }
            auto full=frame(onset);
            observe(full,onset);
            read(full,expected,std::to_wstring(onset));
            auto f=frame(settled);
            auto t=observe(f,settled);
            auto v=f.view();
            auto layout=storyLayout(cfg,f,v);
            auto passNow=tracker.storyPass(f,v,layout,false,t);
            auto rows=read(f,expected,std::to_wstring(settled));
            test(passNow && tracker.confirmRead(rows,false,*passNow,f,v,layout,false,t),
                 label+std::to_wstring(settled)+L" / settled scan without mouse");
            tracker.display.publish(rows,false,false,t);
            observe(f,settled+4);
            test(!tracker.pendingLower(),label+L"stable frame does not repeatedly scan");
            read(frame(later),expected,std::to_wstring(later));
            // Force a transient name-only result on the very same pixels.
            tracker.dirtyStory(t+200ms);
            std::erase_if(rows,[](auto& b){return b.kind==BlockKind::Dialogue;});
            auto retry=t+300ms;
            test(!tracker.confirmRead(rows,false,NarrationScan::Skip,f,v,layout,false,retry) &&
                 !tracker.storyPass(f,v,layout,false,retry+79ms) &&
                 tracker.storyPass(f,v,layout,false,retry+80ms) &&
                 tracker.confirmRead(rows,false,NarrationScan::Skip,f,v,layout,false,retry+80ms) &&
                 !tracker.pendingLower(),label+std::to_wstring(settled)+L" / one bounded name-only retry");
        };
        replay({62421},62426,62429,62450,emiri);
        replay({14098,14104,14106},14110,14113,14500,cry);
        replay({7873},7877,7880,8000,rena);
        replay({23990},23993,23996,24000,reaction);
    }
}
void TimedOcr::report(){
    if(gpuTiming.prepares)output(std::format(L"GPU OCR  prepare_ms={:.3f} ({}) scan_ms={:.3f} ({})",
        gpuTiming.prepareMs,gpuTiming.prepares,gpuTiming.scanMs,gpuTiming.scans));
    gpuTiming={};
}
void fixture(const Path& path, bool ui) {
    OwnedFrame f(1600, 900);
    for (int y = 0; y < f.h; ++y)
        for (int x = 0; x < f.w; ++x) {
            double glow = std::exp(-std::pow((x - 820.) / 650, 2) - std::pow((y - 210.) / 440, 2));
            int l = int(glow * 100 + 21);
            f.data[y * f.w + x] = 0xff000000 | ((l + 8) << 16) | ((l + 7) << 8) | (l + 41);
        }
    Canvas c(f);
    for (int i = 0; i < 11; ++i) {
        int x = 60 + i * 146;
        c.panel({x, 60, 116, 732}, 0x20242a40, 0x48e6d6ae, 58);
        c.panel({x + 10, 75, 96, 706}, 0x15fff9e5, 0x40e6d6ae, 48);
    }
    for (int i = 0; i < 200; ++i) {
        int d = 1 + i % 5;
        c.panel({(i * 971) % 1600, (i * 83) % 900, d, d}, 0x60fff7cf, 0, 2);
    }
    auto jp = [&](Rect r, Str s, float size, UINT32 color = 0xfff8f6ed) {
        require(c.text(r, s, L"Yu Gothic UI", size, color), "Fixture text overflow");
    };
    if (ui) {
        c.panel({70, 52, 1460, 796}, 0xb0111424, 0x80d7c7a3, 20);
        jp({430, 88, 740, 68}, L"魔法少女の記憶", 42);
        const Str cards[] = {L"メインクエスト", L"魔法少女", L"イベント", L"ショップ", L"ミッション", L"プレゼント"};
        for (int i = 0; i < 6; ++i) {
            int x = 127 + (i % 3) * 460, y = 214 + i / 3 * 247;
            c.panel({x, y, 426, 211}, 0xcf303349, 0x88d1bc96, 16);
            c.panel({x + 181, y + 26, 64, 64}, 0x40414263, 0xffecd6a0, 32);
            c.panel({x + 194, y + 39, 38, 38}, 0x608c88b1, 0xffe7d8b7, 19);
            c.panel({x + 18, y + 117, 390, 73}, i % 2 ? 0xffe4dccc : 0xff27283b, 0x80d3bb94, 36);
            jp({x + 18, y + 117, 390, 73}, cards[i], 34, i % 2 ? 0xff222333 : 0xfff6f7fb);
        }
        jp({600, 730, 400, 58}, L"編成を変更する", 31);
    } else {
        c.panel({0, 17, 586, 60}, 0xdf151721, 0, 5);
        jp({35, 18, 460, 55}, L"魔法少女の記憶", 33);
        for (int i = 0; i < 370; ++i) {
            int a = std::min(220, i * 2);
            c.panel({0, 530 + i, 1600, 1}, (UINT32(a) << 24) | 0x090b15, 0, 0);
        }
        c.panel({535, 687, 122, 1}, 0x99edd6ac, 0, 0);
        c.panel({943, 687, 122, 1}, 0x99edd6ac, 0, 0);
        jp({500, 656, 600, 61}, L"鹿目まどか", 33);
        jp({286, 711, 1028, 62}, L"私には大切な友達がいます。", 39);
        jp({286, 774, 1028, 62}, L"一緒に帰りましょう。", 39);
    }
    c.finish();
    f.save(path);
}

void TestSuite::video(TimedOcr& session) {
    bubbleReplay(session);
    wchar_t video[MAX_PATH]{};
    auto videoLength = GetEnvironmentVariableW(L"MADODRA_VIDEO_V2", video, MAX_PATH);
    if (videoLength && videoLength < MAX_PATH) {
        SceneRouter deployed;
        deployed.open(root / L"ocr_gpu");
        Str report;
        for (auto part : {L"a", L"b", L"c", L"d"}) {
            auto folder = Path(video) / (Str(L"v2_") + part) / L"frames_4k";
            for (auto& item : fs::directory_iterator(folder)) {
                if (item.path().extension() != L".png") continue;
                auto id = item.path().stem().wstring();
                auto shot = OwnedFrame::load(item.path());
                auto area = viewport(shot.w, shot.h);
                auto begin = Clock::now();
                auto hud = SceneRouter::anchors(shot, area);
                auto elapsed = ms(begin);
                auto front = foreground(shot, area);
                auto pred = deployed.infer(shot, area);
                deployed.reset();
                deployed.combine(hud, pred);
                auto routed = deployed.combine(hud, pred);
                report += id + L" " + std::to_wstring(int(hud)) + L" " + std::to_wstring(front.bounds.w) + L" " +
                          std::to_wstring(elapsed) + L" " + std::to_wstring(pred ? int(pred->kind) : -1) + L" " +
                          std::to_wstring(pred ? pred->confidence : 0) + L" " + std::to_wstring(int(routed)) + L"\n";
                if (id == L"1232") test(hud == SceneKind::Story, L"v2 story 1232");
                if (id == L"1315") test(hud == SceneKind::BattleCommand, L"v2 command 1315");
                if (id == L"2367") test(hud == SceneKind::BattleAction, L"v2 action 2367");
                if (id == L"2419") test(hud == SceneKind::BattleAction, L"v2 ultimate 2419");
                if (id == L"0932" || id == L"2024") test(routed == SceneKind::MenuPopup, L"v2 party menu " + id);
                if (id == L"k082") test(routed == SceneKind::MenuPopup, L"v2 gift menu glint k082");
                if (id == L"k153" || id == L"1632" || id == L"2010") test(front.bounds.w > 0, L"v2 modal " + id);
                if (!std::wstring_view(L"k050 k592 k316 0932 1009 1210 1276 1461 1632 2024 2268 2297").contains(id))
                    continue;
                if (id == L"1210" && shot.w == 3840 && shot.h == 2160) {
                    Blocks dual{{BlockKind::Ui, {541, 354, 514, 90}, L"キンギンザイホウ", {}},
                                {BlockKind::Ui, {2723, 357, 586, 80}, L"どこでそんな言葉を", {}}};
                    filterForeground(shot, area, dual);
                    test(dual.size() == 1 && dual.front().box.x > area.w / 2,
                         L"v2 dual 1210 equally confident lines");
                }
                auto result = session.scan(shot, area, cfg, true, id == L"1276");
                Str all;
                if (result)
                    for (auto& b : *result) all += L"[" + b.ja + L"]";
                report += all + L"\n";
                saveFile(dir / L"router-frames.txt", report);
                bool validFrame = result && !all.empty();
                if (id == L"1210")
                    validFrame &= hud == SceneKind::MapExplore && all.contains(L"どこでそんな言葉を") &&
                                  all.contains(L"覚えてきたのかな？") && !all.contains(L"キンギン") &&
                                  !all.contains(L"マンカン");
                if (id == L"2297")
                    validFrame &=
                        front.toast && all.contains(L"メイン") && !all.contains(L"戦闘") && !all.contains(L"スギル");
                if (id == L"k592")
                    validFrame &= !all.contains(L"灶") && !all.contains(L"XXX") && !all.contains(L"路103");
                if (id == L"1461")
                    validFrame &= front.close && all.contains(L"美樹さやか") && !all.contains(L"美樹寸");
                if (id == L"k050") validFrame &= all.contains(L"回強化する") && !all.contains(L"回強化す]");
                if (id == L"1009")
                    validFrame &= all.contains(L"ナマエのセンタク") && !all.contains(L"ナマエのセンタ]");
                if (id == L"1276") validFrame &= hud == SceneKind::BattleAction && all.contains(L"ダメージ");
                if (id == L"2268") validFrame &= all.contains(L"サークル・オブ・ファイア\n伊吹れいら");
                if (id == L"2024") validFrame &= all.contains(L"[パーティ]") && !all.contains(L"čパーテ");
                if (id == L"2024" || id == L"0932" || id == L"2268")
                    validFrame &= !all.contains(L"スパーティ") && result &&
                                  std::ranges::count_if(*result, [](auto& b) { return b.lines.size() == 2; }) >= 5;
                test(validFrame, L"v2 OCR " + id);
            }
        }
        saveFile(dir / L"router-frames.txt", report);
    }else recordSkip(L"optional Video 2 frames / MADODRA_VIDEO_V2 unset");
}

void TestSuite::ocrFixtures(){
    fixture(dir / L"story.png", false);
    fixture(dir / L"menu.png", true);
}

void TestSuite::rubyGuards(){
    {
        OwnedFrame f(1544,720);
        const auto view=f.view();
        const auto layout=Config{}.layout(true);
        const auto speaker=layout.regions[0].pixels(view);
        Blocks rows;
        appendDetection(f,rows,{749,499,46,16},L"???",.95f,false,false);
        appendDetection(f,rows,{608,533,326,33},L"魔法少女の経験そのもので",.95f,false,false);
        appendDetection(f,rows,{610,588,245,32},L"彼女たちが生きた証",.51f,false,false);
        test(rows.size()==2,L"Desktop PP-OCR keeps its confidence threshold");
        appendDetection(f,rows,{610,588,245,32},L"彼女たちが生きた証",.95f,false,false);
        removeRuby(rows,RubyMode::Story,speaker);
        std::optional<Block> name,body;
        test(selectStory(f,view,layout,speaker,rows,name,body) && name && body &&
             body->ja==L"魔法少女の経験そのもので\n彼女たちが生きた証" && body->lines.size()==2,
             L"Cinematic speaker and two dialogue baselines survive ruby filtering");
    }
    for(int h:{28,32}){
        Blocks distant={{BlockKind::Dialogue,{880,436-4-h,160,h},L"ありがとう",{}},
                        {BlockKind::Dialogue,{672,436,576,52},L"これからもよろしくね先生",{}}};
        auto combined=narration(distant,{0,0,1920,1080});
        test(combined.size()==1 && combined[0].ruby.empty() &&
             combined[0].ja==L"ありがとう\nこれからもよろしくね先生",
             L"Centered kana is unrelated to distant kanji / h="+std::to_wstring(h));
        removeRuby(distant);
        test(distant.size()==2 && distant[1].ruby.empty(),
             L"Hiragana ruby requires kanji under the reading / h="+std::to_wstring(h));
        Blocks kanaOnly={{BlockKind::Dialogue,{880,436-4-h,160,h},L"ありがとう",{}},
                         {BlockKind::Dialogue,{726,436,468,52},L"これからもよろしくね",{}}};
        auto kept=narration(kanaOnly,{0,0,1920,1080});
        test(kept.size()==1 && kept[0].ruby.empty() &&
             kept[0].ja==L"ありがとう\nこれからもよろしくね",
             L"Keep mixed-height centered hiragana dialogue / h="+std::to_wstring(h));
        removeRuby(kanaOnly);
        test(kanaOnly.size()==2 && kanaOnly[1].ruby.empty(),
             L"Keep mixed-height hiragana dialogue / h="+std::to_wstring(h));
    }
    // Centered positive fixture: kanji lies strictly beneath the centered reading with no unrelated kanji.
    Blocks centeredKanji={{BlockKind::Dialogue,{850,400,220,32},L"じょうちょうせい",{}},
                          {BlockKind::Dialogue,{726,436,468,52},L"これは冗長性のことだよ",{}}};
    auto centered=narration(centeredKanji,{0,0,1920,1080});
    test(centered.size()==1 && centered[0].ruby.size()==1 && centered[0].ja==L"これは冗長性のことだよ",
         L"Centered hiragana reading over directly aligned kanji");
    removeRuby(centeredKanji);
    test(centeredKanji.size()==1 && centeredKanji[0].ruby.size()==1 && centeredKanji[0].ja==L"これは冗長性のことだよ",
         L"Relaxed ruby height over directly aligned kanji");
    // Left-aligned dialogue fixture matching real game layout.
    Blocks leftKanji={{BlockKind::Dialogue,{100,100,220,32},L"じょうちょうせい",{}},
                      {BlockKind::Dialogue,{100,136,620,52},L"冗長性が備わっているだろうけど",{}}};
    removeRuby(leftKanji);
    test(leftKanji.size()==1 && leftKanji[0].ruby.size()==1 && leftKanji[0].ja==L"冗長性が備わっているだろうけど",
         L"Left-aligned padded hiragana ruby stripped over kanji");
}
void TestSuite::ocr() {
    rubyGuards();
    auto runVideo6=[&](TimedOcr& session){
        const bool ranSoak=(selected(L"ocr") || selected(L"ocr.video6")) && video6(session);
        // Explicit soak selection remains independent of the external V6
        // keyframes. Do not duplicate the checks or skips from auditModels.
        if(ranSoak || filters.empty() || !selected(L"ocr.soak"))return;
        ReplayFrames replay(L"soak",77);
        for(Str tier:{L"5s",L"v6m"}){
            auto& active=preparedOcr(replayGpu(),tier);
            test(active.accelerated() && active.tier==(tier==L"5s"?L"5S":L"v6M"),L"Active soak tier "+tier);
            soak(active,tier,replay);
        }
        logLine(replay.report());
    };
    if(!selected(L"ocr")){
        if(!fs::exists(root/L"ocr_gpu/madodra_ocr_gpu.dll") || ocrChoices().size()<=2){
            recordSkip(L"GPU OCR and replay cases / runtime or GPU absent");
            return;
        }
        auto& session=preparedOcr(replayGpu());
        test(session.accelerated() && !session.tier.empty(),L"Dynamic PP-OCR "+session.tier+L" / "+session.adapter);
        runVideo6(session);
        if(selected(L"ocr.video7"))video7();
        return;
    }
    test(clean(L"魔 法 少 女") == L"魔法少女" && clean(L"MP +10%") == L"MP +10%" && !japanese(L"123!"),
         L"Japanese cleanup");
    test(!uiLabel(L"十・") && !uiLabel(L"☆十。") && uiLabel(L"次") && uiLabel(L"魔法少女"),
         L"Single glyph after punctuation removal");
    Blocks ruby = {
        {BlockKind::Ui, {20, 10, 51, 12}, L"まほう", {}}, {BlockKind::Ui, {145, 10, 51, 12}, L"別", {}}, {BlockKind::Ui, {18, 25, 85, 31}, L"魔法", {}}};
    removeRuby(ruby);
    test(ruby.size() == 2 && ruby[0].ja == L"別", L"Ruby height ratio and x-overlap");
    Blocks hiraRuby = {
        {BlockKind::Dialogue, {100, 100, 220, 32}, L"じょうちょうせい", {}},
        {BlockKind::Dialogue, {100, 136, 620, 52}, L"冗長性が備わっているだろうけど", {}},
        {BlockKind::Dialogue, {100, 20, 420, 52}, L"もちろん、工学的に何重もの", {}}};
    removeRuby(hiraRuby);
    test(hiraRuby.size() == 2 && hiraRuby[0].ja == L"冗長性が備わっているだろうけど" && hiraRuby[0].ruby.size() == 1 &&
             hiraRuby[1].ja == L"もちろん、工学的に何重もの",
         L"Padded hiragana ruby is stripped while normal dialogue lines remain");
    Blocks hiraLines = {
        {BlockKind::Dialogue, {100, 80, 300, 48}, L"ありがとう", {}},
        {BlockKind::Dialogue, {100, 134, 420, 52}, L"これからもよろしくね", {}}};
    removeRuby(hiraLines);
    test(hiraLines.size() == 2 && hiraLines[1].ruby.empty(),
         L"Equal-height hiragana dialogue line is never stripped as ruby");
    ocrFixtures();
    auto f = OwnedFrame::load(dir / L"story.png");
    auto view = f.rect();
    {
        Ocr missing;
        missing.prepare(L"auto", scratch / L"absent");
        auto fallback = missing.scan(f, view, cfg, false);
        test(!missing.accelerated() && missing.notice.contains(L"Windows") && fallback && !fallback->empty(),
             L"Missing OCR runtime falls back to real Windows Japanese OCR");
        if (fs::exists(root / L"ocr_gpu/madodra_ocr_gpu.dll") && ocrChoices().size() > 2) {
            auto& session=preparedOcr(replayGpu());
            test(session.accelerated() && !session.tier.empty(),
                 L"Dynamic PP-OCR " + session.tier + L" / " + session.adapter);
            auto verify = [&](Str filename, bool ui, std::initializer_list<Str> expected) {
                Path path = root / L"refs/jp" / filename;
                if (!fs::exists(path)) {recordSkip(L"missing OCR fixture / "+filename);return;}
                auto owner = fixtureFrame(path);
                const auto& image = *owner;
                auto area = viewport(image.w, image.h);
                auto layout = cfg.layout(!ui && image.cinema(area), !ui && image.film(area));
                auto first = session.scan(image, area, layout, ui);
                bool good = session.accelerated() && first && (first->empty() == (expected.size() == 0));
                if (first)
                    for (auto& value : expected) good &= std::ranges::find(*first, value, &Block::ja) != first->end();
                test(good, L"PP-OCR " + session.tier + L" " + filename + (ui ? L" UI" : L" story"));
                if (good && ui && image.w == 3840 && image.h == 2160 &&
                    (filename.ends_with(L"220500.png") || filename.ends_with(L"221050.png"))) {
                    using Range = std::pair<int, int>;
                    std::vector<Range> keys =
                        filename.ends_with(L"220500.png")
                            ? std::vector<Range>{{1266, 1460}, {1762, 1965}, {2267, 2626},
                                                 {2689, 2765}, {3015, 3202}, {3503, 3667}}
                            : std::vector<Range>{{818, 940},   {1296, 1442}, {1909, 2103}, {2462, 2538},
                                                 {2788, 3147}, {3210, 3286}, {3481, 3557}};
                    for (auto& b : *first) b.ko = L"번역";
                    OwnedFrame layer(image.w, image.h);
                    bool cleanBar = draw(layer, image, *first, layout, area);
                    for (auto [left, right] : keys)
                        for (int y = 2050; y < 2150; ++y)
                            for (int x = left; x < right; ++x) cleanBar &= layer.data[size_t(y) * layer.w + x] == 0;
                    test(cleanBar, L"No keycap, AUTO or mouse pixel touched / " + filename);
                }
                if (good && !first->empty()) {
                    // A new episode heading can occupy the last recognition batch on the first pass.
                    auto second = session.scan(image, area, layout, ui);
                    auto start = Clock::now();
                    auto cached = session.scan(image, area, layout, ui);
                    test(second && cached && StoryDisplay::identity(*first) == StoryDisplay::identity(*second) &&
                             StoryDisplay::identity(*first) == StoryDisplay::identity(*cached) && session.reused > 0,
                         L"Stable OCR batch reuse " + std::to_wstring(ms(start)) + L" ms");
                }
            };
            verify(L"live-cutscene-wakatta.jpg", false, {L"milt", L"わかった"});
            verify(L"live-cutscene-aq2.jpg", false, {L"A-Q", L"記憶の光を集めて\n何か感じることはあったかい？"});
            verify(L"live-cutscene-aq.jpg", false, {L"A-Q", L"記憶の光が\nだいぶ集まってきたみたいだね"});
            verify(L"live-bubble-aq.jpg", false, {});
            verify(L"live-bubble-aq.jpg", true, {L"ある程度\n記憶の光が集まったみたいだね"});
            verify(L"live-result-katakana.jpg", true,
                   {L"インビジブル・アサシン\n加賀見まさら", L"ルクス☆マギカ\n鹿目まどか",
                    L"キラ盛りビーム\n綾野梨花", L"ソウル・サルベーション\n五十鈴れん",
                    L"このはのキオク\n静海このは"});
            verify(L"live-pictura-rankup.jpg", true,
                   {L"ピュエラピクトゥーラ Rank UP", L"獲得報酬", L"画面をタップして次へ", L"次へ"});
            verify(L"스크린샷 2026-12-26 220500.png", false,
                   {L"美樹さやか", L"え〜っ!?\n何それ？", L"夢の中で逢った、ような… Episode5"});
            for (auto id : {L"220450", L"221233", L"221050", L"221052", L"221056"})
                verify(Str(L"스크린샷 2026-12-26 ") + id + L".png", false, {});
            verify(L"스크린샷 2026-12-26 221050.png", true, {L"ターゲット変更", L"倍速", L"スキル切替"});
            verify(L"스크린샷 2026-12-26 220500.png", true,
                   {L"会話ログ", L"UI非表示", L"早送り", L"スキップ", L"次へ"});
            verify(L"live-cutscene-aq2.jpg", true, {L"早送り", L"スキップ", L"次へ"});
            verify(L"스크린샷 2026-12-26 221316.png", true,
                   {L"Lv.1 | 消費SP 1", L"閉じる",
                    L"敵単体に120％の無属性ダメージを与え、隣接する敵に\n90％の無属性ダメージを与える。\n攻撃対象に10"
                    L"0％の確率で裂傷(40%/2ターン)を付与し、"});
            video(session);
            video4Frames(session);
            runVideo6(session);
            video7();
            auto& restored=preparedOcr(replayGpu());
            video5Frames(restored);
            if (GetEnvironmentVariableW(L"MADODRA_VIDEO_V4",nullptr,0)) finalFrames(restored);
            else recordSkip(L"optional Video 4 frames / MADODRA_VIDEO_V4 unset");
            auto& onnx=preparedOcr(L"cpu",L"v5");
            auto cpu = onnx.scan(f, view, cfg, false);
            test(onnx.accelerated() && onnx.tier == L"v5" && onnx.adapter == L"ONNX (CPU)" && cpu &&
                     !cpu->empty(),
                 L"ONNX CPU backend runs Japanese OCR without DirectML");
            // Exercise a real release on the same object, then retire it.
            onnx.prepare(L"winrt");
            test(!onnx.accelerated() && onnx.tier.empty() && onnx.adapter.contains(L"Windows"),
                 L"Switch to Windows OCR releases session");
            engines.erase({L"cpu",L"v5"});
            workerModelSwitch();
        }else recordSkip(L"GPU OCR and replay cases / runtime or GPU absent");
    }
}

void TestSuite::winrtOcr() {
    if(!selected(L"ocr"))ocrFixtures();
    auto f = OwnedFrame::load(dir / L"story.png");
    auto view = f.rect();
    auto h = f.hash(view, false);
    test(!Frame::changed(h, f.hash(view, false), false) &&
             Frame::changed(h, OwnedFrame::load(dir / L"menu.png").hash(view, false), false),
         L"Change detector");
    {
        OwnedFrame large(3840, 2160);
        std::fill(large.data.begin(), large.data.end(), 0xff303040);
        auto beginHash = Clock::now();
        auto sample = large.hash(cfg.regions[1].pixels(large.rect()), true);
        auto elapsed = ms(beginHash);
        auto band = large.data.begin() + int(.911 * large.h) * large.w;
        std::fill_n(band, large.w, 0xff040404);
        test(large.cinema(large.rect()) && sample.front() == 0 && cfg.layout(true).regions[0].y < .68,
             L"4K cinema / ROI hash " + std::to_wstring(elapsed) + L" ms");
        Canvas canvas(large);
        canvas.text({700, 300, 900, 128}, L"魔法少女の記憶", L"Yu Gothic UI", 76, 0xfff6f7fb);
        canvas.finish();
        auto& largeOcr=preparedOcr(L"winrt");
        auto before = Clock::now();
        auto found = largeOcr.scan(large, large.rect(), cfg, true);
        test(found && std::ranges::any_of(
                          *found, [](auto& b) { return b.ja.contains(L"魔法") && b.box.x > 700 && b.box.y >= 300; }),
             L"4K to 1080p UI OCR + native coordinates " + std::to_wstring(ms(before)) + L" ms");
    }
    auto& ocr=preparedOcr(L"winrt");
    auto read = ocr.scan(f, view, cfg, false);
    {
        auto refs = root / L"refs/jp";
        auto inspect = [&](const Frame& image, bool ui) {
            auto v = viewport(image.w, image.h);
            auto conf = cfg.layout(!ui && image.cinema(v), !ui && image.film(v));
            conf.autoUi = true;
            auto result = ocr.scan(image, v, conf, ui);
            require(bool(result), "Live OCR regression failed");
            Str text;
            for (auto& b : *result) text += b.ja + L"\n";
            return text;
        };
        if (hasFixture(refs / L"live-result-katakana.jpg")) {
            auto text = inspect(*fixtureFrame(refs / L"live-result-katakana.jpg"), true);
            bool all = true;
            for (auto pair :
                 {L"インビジブル・アサシン\n加賀見まさら", L"ルクス☆マギカ\n鹿目まどか", L"キラ盛りビーム\n綾野梨花",
                  L"ソウル・サルベーション\n五十鈴れん", L"このはのキオク\n静海このは"})
                all &= text.contains(pair);
            test(all, L"Result titles and names / ソウル・サルベーション");
        }
        if (hasFixture(refs / L"live-bubble-aq.jpg")) {
            auto owner = fixtureFrame(refs / L"live-bubble-aq.jpg");
            const auto& image = *owner;
            test(inspect(image, false).empty(), L"Map floor does not hijack story");
            test(inspect(image, true).contains(L"ある程度\n記憶の光が集まったみたいだね"),
                 L"A-Q light bubble / two full lines");
            auto partialFrame = image;
            auto r = image.speechPanel(image.rect());
            for (int y = r.y; y < r.bottom(); ++y)
                for (int x = r.x + r.w / 4; x < r.right(); ++x) partialFrame.data[y * image.w + x] = 0xffe4ddd3;
            UiObserver snap;
            snap.begin(partialFrame, partialFrame.hash(image.rect(), false),
                       {{BlockKind::Ui, Roi{.628, .21, .049, .028}.pixels(image.rect()), L"記憶の", {}}});
            test(snap.observeGrowth(image), L"Real thin bubble strokes beyond partial OCR bounds");
        }
        if (hasFixture(refs / L"live-cutscene-aq.jpg")) {
            auto owner = fixtureFrame(refs / L"live-cutscene-aq.jpg");
            const auto& image = *owner;
            test(image.cinema(image.rect()) && !image.film(image.rect()) &&
                     inspect(image, false) == L"A-Q\n記憶の光が\nだいぶ集まってきたみたいだね\n",
                 L"Thin letterbox / A-Q / wide-spaced dialogue");
        }
        for (auto id : {L"220450", L"221233", L"221123", L"220048"}) {
            auto path = refs / (Str(L"스크린샷 2026-12-26 ") + id + L".png");
            if (!fs::exists(path)) {recordSkip(L"missing WinRT fixture / "+path.filename().wstring());continue;}
            auto text = inspect(*fixtureFrame(path), Str(id) == L"221123" || Str(id) == L"220048");
            test(Str(id) == L"221123"   ? text.contains(L"ソウル・サルベーション\n五十鈴れん")
                 : Str(id) == L"220048" ? text.contains(L"デイリーミッションを")
                                        : text.empty(),
                 Str(L"4K map / small captions ") + id);
        }
    }
    Str detected;
    if (read)
        for (auto& b : *read) detected += b.ja + L" ";
    else
        detected = read.error().message;
    test(detected.find(L"まどか") != Str::npos && detected.find(L"大切") != Str::npos &&
             detected.find(L"一緒") != Str::npos,
         L"WinRT ja OCR  " + detected);
    auto withoutDialogue = f;
    std::fill(withoutDialogue.data.begin() + 600 * f.w, withoutDialogue.data.end(), 0xff141723);
    auto empty = ocr.scan(withoutDialogue, view, cfg, false);
    auto off = cfg;
    off.episode = false;
    auto disabled = ocr.scan(f, view, off, false);
    auto hasTitle = [](auto& value) {
        return value && std::ranges::any_of(*value, [](auto& b) { return b.kind == BlockKind::EpisodeTitle; });
    };
    test(hasTitle(read) && empty && empty->empty() && disabled && !hasTitle(disabled),
         L"Episode title gated on dialogue / setting");
    auto menuCfg = cfg;
    menuCfg.autoUi = true;
    auto menuStory = ocr.scan(OwnedFrame::load(dir / L"menu.png"), view, menuCfg, false);
    test(menuStory && menuStory->empty(), L"Bottom menu action does not enable story or title in automatic mode");
    if (read && !read->empty()) {
        cfg.original = true;
        for (auto& b : *read)
            if (b.kind == BlockKind::Dialogue)
                b.ko = L"소중한 친구들과 함께라면 어떤 일이 있어도 괜찮을 거예요.\n힘들 때도 서로 도와주기로 "
                       L"약속했어요.\n이제 우리 모두 집으로 돌아가요.\n내일도 다시 만나요.";
        OwnedFrame layer(f.w, f.h);
        test(draw(layer, f, *read, cfg), L"DirectWrite 4-line fit + Japanese");
    }
}
}
