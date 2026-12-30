#include "frame_observations.h"
#include "translation.h"
#include "video6.h"

namespace md {
namespace {
using namespace std::chrono_literals;

bool hasText(const Blocks& rows,std::wstring_view key){
    return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(key);});
}

void textChecks(TestSuite& suite){
    for(auto [source,expected]:std::initializer_list<std::pair<Str,Str>>{
        {L"SPが常ません",L"SPが足りません"},{L"SPが常りません",L"SPが足りません"},
        {L"SPが足女ません",L"SPが足りません"},{L"SPが足かません",L"SPが足りません"},
        {L"SPが足ません",L"SPが足りません"},{L"次ヘ",L"次へ"},{L"防御カアップ",L"防御力アップ"}}){
        auto actual=source;
        repairLabel(actual);
        suite.test(actual==expected,L"V6 soak exact control "+source);
    }
    Str speaker=L"凪星之ら",prose=speaker;
    repairSpeaker(speaker);
    repairDialogue(prose);
    suite.test(speaker==L"凪星そらな" && prose==L"凪星之ら" &&
               stripSpeaker(L"나기보시 소라나：어떻게 된 거야?",L"凪星之ら：",L"どういうこと？")==L"어떻게 된 거야?",
               L"V6 soak canonical speaker echo, plate-only repair");
    Str diving=L"ダイビシグの時間、スカイダイビシグ、ダイビシグスーツ";
    repairDialogue(diving);
    suite.test(diving==L"ダイビングの時間、スカイダイビシグ、ダイビシグスーツ",L"V6 soak diving token boundaries");
    for(Str key:{L"体攻撃",L"つRankの報酬によって解放されます",L"Rankの報酬によって解放されます",
                 L"トRankはピュエラ",L"トRańkはピュエラ",L"クエストRańkはピュエラ"}){
        Block b{BlockKind::Ui,{3084,1443,239,76},key,{}};
        suite.test(!cleanUiLine(b,1,{0,0,3840,2160},true),L"V6 soak reject broken action or rank "+key);
    }
    for(auto [ja,ko]:std::initializer_list<std::pair<Str,Str>>{
        {L"単体無ダメージ",L"단일 대상 무속성 피해"},
        {L"単体火ダメージ",L"단일 대상 화염 피해"},
        {L"単体水ダメージ",L"단일 대상 물 피해"},
        {L"単体木ダメージ",L"단일 대상 나무 피해"},
        {L"単体光ダメージ",L"단일 대상 빛 피해"},
        {L"単体闇ダメージ",L"단일 대상 어둠 피해"},
        {L"隣接木ダメージ",L"인접 대상 나무 피해"},
        {L"隣接光ダメージ",L"인접 대상 빛 피해"},
        {L"一括で削る",L"한 번에 긁기"},
        {L"オススメ交換",L"추천 교환"},
        {L"今日の合計連数",L"오늘 뽑은 횟수"},
        {L"これまでの合計連数",L"누적 뽑기 횟수"},
        {L"交換数",L"교환 수량"},
        {L"擬像遷移",L"모상 전이"},
        {L"エリュルン",L"에류룬"},
        {L"防御カアップ",L"방어력 상승"},
        {L"防御力アップ",L"방어력 상승"},
        {L"ボクとあの子の火星ぶらり旅",L"나와 그 아이의 화성 산책 여행"}}){
        suite.test(glossaryLabel(ja)==ko,L"V6 soak glossary "+ja);
    }
    for(Str line:{L"（ええっ!? どういうこと？",L"「ひょっとして"}){
        ScanState state;
        auto t=Clock::time_point{}+10s;
        state.dialogue.dirtyStory(t-210ms);
        Blocks rows{{BlockKind::Dialogue,{1253,1743,1111,105},line,{}}};
        suite.test(!state.dialogue.holdIncomplete(rows,false,t) && state.dialogue.holdIncomplete(rows,true,t) &&
                   !state.dialogue.storyPass(t+199ms,210,false) && state.dialogue.storyPass(t+200ms,210,false) &&
                   state.dialogue.storyPass(t+35ms,210,true) && !state.dialogue.holdIncomplete(rows,true,t+200ms) &&
                   !unclosedDialogue(L"（ええっ!?\nひょっとして…）"),L"V6 soak one bracket retry or diamond "+line);
    }
}

void postScroll(TestSuite& suite,const Frame& f,const Blocks& rows,const Str& tier){
    bool all=true;
    for(auto [x,y,name]:std::initializer_list<std::tuple<int,int,Str>>{
            {1968,596,L"エンハンスグロウ"},{2706,596,L"プリズムストーン"},{3446,596,L"プリズムストーン"},
            {1968,1500,L"プリズムジェム"},{2706,1500,L"プリズムジェム"},{3446,1500,L"プリズムオーブ"}}){
        all&=std::ranges::count_if(rows,[&](const Block& b){
            return b.ja==name && b.singleLine && inside(b.box,{x-60,y-25,120,50});
        })==1;
    }
    suite.test(all,L"V6 all six post-scroll products "+tier);
    Blocks cards;
    for(auto row:rows)if(row.ja==L"プリズムストーン" && row.box.y<750){
        row.ko=glossaryLabel(row.ja);
        cards.push_back(row);
    }
    OwnedFrame layer(f.w,f.h);
    bool valid=cards.size()==2 && draw(layer,f,cards,suite.cfg);
    int ink=0,missed=0;
    for(int x:{2706,3446})for(int j=563;j<=625;++j)for(int i=x-260;i<x+260;++i){
        size_t n=size_t(j)*f.w+i;
        if(luminance(f.pixels()[n])<205)continue;
        ++ink;
        missed+=(layer.pixels()[n]>>24)<220;
    }
    suite.test(valid && ink>6000 && !missed,L"V6 post-scroll Prism Stone "+tier+L" missed "+
               std::to_wstring(missed)+L" of "+std::to_wstring(ink));
}

void delayedTitle(TestSuite& suite,TimedOcr& engine,const Str& tier,ReplayFrames& replay){
    // Private pixels are deliberately overwritten to exercise borrowed DIB reuse.
    auto live=*replay.get(suite.dir/L"v6-C02/66.png"),gone=*replay.get(suite.dir/L"v6-C02/158.png");
    auto v=live.rect();
    auto pending=engine.scan(live,v,storyLayout(suite.cfg,live,v),false).value();
    StoryDisplay display;
    display.layer=pending;
    display.rememberInk(live,v);
    auto t=Clock::time_point{}+10s;
    auto original=pending;
    auto titles=snapshotTitles(live,pending);
    bool stayed=!display.validatePendingTitle(titles,live,pending,t);
    // Simulate capture() reusing a borrowed DIB, without a previously
    // displayed title that could mask the lost source baseline.
    FrameAnalysis analysis;
    auto borrowed=analysis.borrow(live);
    auto snapshot=snapshotTitles(borrowed,original);
    auto rows=original;
    std::ranges::copy(gone.data,live.data.begin());
    StoryDisplay clean;
    suite.test(clean.validatePendingTitle(snapshot,borrowed,rows,t) && !hasText(rows,L"Episode") && hasText(rows,L"でもさ"),
               L"V7 title snapshot survives borrowed DIB reuse "+tier);
    bool retired=display.retireTitle(gone,t+100ms);
    bool removed=display.validatePendingTitle(titles,gone,pending,t+200ms);
    suite.test(stayed && retired && removed && pending.size()+1==original.size() &&
               hasText(pending,L"でもさ") && !hasText(pending,L"Episode") &&
               display.validatePendingTitle(titles,gone,original,t+1200ms),
               L"V6 delayed translation cannot restore a retired title "+tier);
}

void checkCommandInk(TestSuite& suite,const Frame& f,const Blocks& rows,const Str& tier,bool attack){
    const Str command=attack?L"通常攻撃":L"戦闘スキル";
    auto match=[&](const Block& b){return b.ja==command && b.box.y>1600;};
    auto it=std::ranges::find_if(rows,match);
    // Independent source bounds, deliberately outside the compact slots.
    Rect ink=attack?Rect{3030,1908,265,55}:Rect{3400,1713,308,54};
    OwnedFrame layer(f.w,f.h);
    bool drawn=it!=rows.end() && std::ranges::count_if(rows,match)==1 && !it->ko.empty() &&
               draw(layer,f,{*it},suite.cfg);
    int bright=0,missed=0;
    for(int y=ink.y;y<ink.bottom();++y)for(int x=ink.x;x<ink.right();++x){
        auto i=size_t(y)*f.w+x;
        if(luminance(f.pixels()[i])<=205)continue;
        ++bright;
        missed+=(layer.pixels()[i]>>24)<220;
    }
    suite.test(drawn && bright>3000 && !missed,L"V6 expanded command coverage "+command+L" "+tier+
               L" missed "+std::to_wstring(missed)+L" of "+std::to_wstring(bright));
}

bool cleanBarrierSlots(const Blocks& rows){
    if(std::ranges::count(rows,L"バリア付与",&Block::ja)!=6)return false;
    for(auto [x,y]:std::initializer_list<std::pair<int,int>>{
            {1384,1288},{1430,1428},{566,1548},{998,1548},{1862,1548},{2294,1548}}){
        if(std::ranges::count_if(rows,[&](const Block& b){
            return b.ja==L"バリア付与" && b.lines.size()==1 && inside(b.box,{x-26,y-14,52,28});
        })!=1)return false;
    }
    bool ring=false,key=false;
    for(auto& b:rows){
        if(b.ja==L"バリア" && inside(b.box,{3480,1240,230,110}))ring=true;
        if(b.ja==L"必殺技" && b.lines.size()==1 && b.box.x>=1332 && b.box.y>=1300 && b.box.bottom()<1395)key=true;
        if(b.ja!=L"バリア" && b.ja!=L"バリア付与" && b.ja!=L"必殺技" &&
           b.ja!=L"通常攻撃" && b.ja!=L"戦闘スキル" && b.ja!=L"倍速" && b.ja!=L"一時停止")return false;
    }
    return ring && key;
}

void checkKeycap(TestSuite& suite,const Frame& frame,Blocks rows,const Str& tier){
    // Native keycap outline, including the dark numeral and its rounded corners.
    constexpr Rect key{1260,1315,74,74};
    bool above=false;
    for(auto& b:rows){
        if(b.ja==L"バリア付与"){
            b.ko=L"배리어 부여";
            if(b.box.y<key.y)above=b.box.bottom()<key.y && b.lines.size()==1 && b.lines.front()==b.box;
        }
        if(b.ja==L"必殺技")b.ko=L"필살기";
        if(b.ja==L"バリア")b.ko=L"배리어";
    }
    OwnedFrame layer(frame.w,frame.h);
    bool rendered=draw(layer,frame,rows,suite.cfg);
    int bright=0,covered=0;
    for(int y=key.y;y<key.bottom();++y)for(int x=key.x;x<key.right();++x){
        size_t pos=size_t(y)*frame.w+x;
        bright+=luminance(frame.pixels()[pos])>=199;
        covered+=(layer.pixels()[pos]>>24)!=0;
    }
    suite.test(above && rendered && bright==4163 && !covered &&
               std::ranges::any_of(layer.data,[](UINT32 px){return (px>>24)>220;}),
               L"V6 full layer over key 3 "+tier+L" alpha pixels "+std::to_wstring(covered)+
               L" / "+std::to_wstring(bright)+L" bright source pixels");
}

void checkShieldScale(TestSuite& suite,TimedOcr& engine,const Frame& frame,const Str& tier){
    for(int width:{640,1920,3840}){
        auto f=width==frame.w?frame.clone():scaled6(frame,width);
        auto v=f.rect();
        auto slots=barrierSlots(f,v);
        bool correct=slots.size()==6;
        for(auto [x,y]:std::initializer_list<std::pair<int,int>>{
                {1384,1288},{1430,1428},{566,1548},{998,1548},{1862,1548},{2294,1548}}){
            auto target=hudBox(v,x-18,y-15,x+18,y+15);
            correct&=std::ranges::count_if(slots,[&](Rect r){return inside(r,target);})==1;
        }
        auto rows=engine.scan(f,v,storyLayout(suite.cfg,f,v),true).value();
        correct&=std::ranges::count(rows,L"バリア付与",&Block::ja)==6;
        for(auto slot:slots)correct&=std::ranges::count_if(rows,[&](const Block& row){
            return row.ja==L"バリア付与" && inside(row.box,slot);
        })==1;
        suite.test(correct,L"V6 six distinct shield positions and labels "+tier+L" "+std::to_wstring(width)+
                   L" slots "+std::to_wstring(slots.size())+L" labels "+
                   std::to_wstring(std::ranges::count(rows,L"バリア付与",&Block::ja)));
    }

    // F16805 has one raw detection covering two separate recipients.
    // Simulate a crop failure for either member and verify the old label
    // pair remains intact until both replacement crops can be read.
    Rect pair{309,1506,858,89};
    for(int missing:{0,1}){
        Blocks rows{{BlockKind::Ui,pair,L"バリア付与バリア付与",{},{pair}}};
        int attempts=0;
        recoverUiRegions(frame,frame.rect(),rows,[&](const Frame&,Rect r){
            if(!inside(r,pair))return Blocks{};
            ++attempts;
            if((r.x>700)==bool(missing))return Blocks{};
            return Blocks{{BlockKind::Ui,r,L"バリア付与",{},{r}}};
        });
        suite.test(attempts==2 && rows.size()==1 && rows.front().box==pair &&
                   rows.front().ja==L"バリア付与バリア付与",L"V6 preserve unresolved status pair "+std::to_wstring(missing));
    }
}

void checkAdvanceScale(TestSuite& suite,TimedOcr& engine,const Frame& frame,const Str& tier){
    for(int width:{320,384,480,1920,3840}){
        auto f=width==frame.w?frame.clone():scaled6(frame,width);
        auto v=f.rect();
        auto rows=engine.scan(f,v,storyLayout(suite.cfg,f,v),true).value();
        auto exact=[&](const Str& text,Rect expected){
            auto it=std::ranges::find(rows,text,&Block::ja);
            return it!=rows.end() && it->box==expected && it->lines.size()==1 &&
                   it->lines.front()==expected && !it->ko.empty();
        };
        bool valid=exact(L"次へ",hudBox(v,3196,2054,3318,2134)) &&
                   exact(L"スキップ",hudBox(v,3574,2054,3810,2134));
        suite.test(valid,L"V6 complete scaled Enter and Y "+tier+L" / "+std::to_wstring(width));
    }
}

void replayTyping(TestSuite& suite,TimedOcr& engine,const Str& tier,const Path& folder,int width,ReplayFrames& replay){
    if(!fs::exists(folder/L"map-74.png")){
        suite.recordSkip(L"Map typing frames / tools/extract_soak_fixtures.ps1");
        return;
    }
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    ScanState state;
    auto start=Clock::time_point{}+10s,next=start;
    bool routed=true,partial=false,fullWidth=true,skip=false;
    int first=-1,eligible=-1;
    Str log;
    // Advance the real controller clock at 25 ms, including polls that
    // see the same source frame. Check the quiet interval before row two.
    std::vector<Path> files;
    for(int i=0;i<=74;++i)files.push_back(folder/(L"map-"+std::to_wstring(i)+L".png"));
    replay.sequence(std::move(files));
    for(int i=0;i<=74;++i){
        auto owner=replay.next();
        if(width==320)owner=replay.map320(owner);
        const Frame& f=*owner;
        auto v=f.rect();
        auto hash=f.hash(v,false);
        while((next-start)*30<std::chrono::seconds(i+1)){
            auto now=next;
            next+=std::chrono::milliseconds(suite.cfg.pollMs(true));
            auto scene=router.classify(f,v);
            bool switched=state.selectRoute(scene,router.provisional(),false);
            auto panel=f.speechPanel(v);
            if(i>=32 && i<=66){
                routed&=state.route==ScanRoute::Map && panel.w>0;
                fullWidth&=f.speechInkBounds(panel).right()>=MulDiv(1460,v.w,3840);
            }
            bool change=state.anchors.observePanel(f,panel);
            bool visual=state.observeUi(f,v,hash,now,change,skip);
            bool hard=switched || (state.anchors.showingUi && state.discontinuity(f,hash,false));
            if(!state.initialized || hard || visual)
                if(state.scheduleRefresh(now,hard,state.anchors.front.toast))state.anchors.showingUi=false;
            state.initialized=true;
            state.anchors.screen=hash;
            if(state.route!=ScanRoute::Map || !state.uiDue(now) || skip)continue;
            if(i>=20 && panel.w && eligible<0)eligible=i;
            state.scheduler.automatic.start(now);
            auto rows=engine.scan(f,v,suite.cfg,true).value();
            log+=L"\n"+std::to_wstring(i);
            bool body=false;
            std::array<bool,2> lines{};
            for(auto& b:rows){
                log+=L" | "+b.ja;
                body|=inside(b.box,hudBox(v,480,310,1470,550));
                for(Rect line:b.lines){
                    lines[0]|=inside(line,hudBox(v,480,310,1470,438));
                    lines[1]|=inside(line,hudBox(v,480,438,1470,550));
                }
            }
            if(body){
                bool complete=hasText(rows,L"早く記憶の光を手に入れたいな") && hasText(rows,L"急にできる気がしてきた！");
                // The 320px fixture checks publication time and both
                // baselines. Native OCR also checks every source glyph.
                partial|=!lines[0] || !lines[1] || (width==3840 && !complete);
                if(first<0)first=i;
            }
            if(!rows.empty()){
                state.anchors.ui.begin(f,hash,rows);
                state.anchors.showingUi=true;
            }
        }
    }
    auto id=tier+L"-"+std::to_wstring(width);
    saveFile(suite.scratch/(L"typing-"+id+L".txt"),log);
    suite.test(routed && fullWidth && eligible>=60 && eligible<=74,
               L"V6 Map typing first eligible "+id+L" F"+std::to_wstring(eligible));
    suite.test(!partial && first>=60 && first<=74,
               L"V6 Map typing no partial publication "+id+L" first F"+std::to_wstring(first));
}

void checkMapDelay(TestSuite& suite,const Frame& f,int id){
    auto v=f.rect();
    ScanState state;
    state.route=ScanRoute::Map;
    bool skip=false;
    auto t=Clock::time_point{}+10s;
    bool panel=state.anchors.observePanel(f,f.speechPanel(v));
    state.observeUi(f,v,f.hash(v,false),t,panel,skip);
    state.scheduleRefresh(t,false);
    suite.test(state.anchors.panel.w && !state.uiDue(t+164ms) && state.uiDue(t+165ms),
               L"V6 soak map bubble waits through typing "+std::to_wstring(id));
}

bool singleLineBack(const Frame& f,const Blocks& rows,const Config& cfg){
    auto back=std::ranges::find(rows,L"戻る",&Block::ja);
    if(back==rows.end())return false;
    auto b=*back;
    b.ko=L"돌아가기";
    OwnedFrame layer(f.w,f.h);
    if(!draw(layer,f,{b},cfg))return false;
    int top=f.h,bottom=0,left=f.w,right=0;
    for(int y=b.box.y;y<b.box.bottom();++y)for(int x=b.box.x;x<b.box.right();++x){
        auto p=layer.data[size_t(y)*layer.w+x];
        if(p!=0xfff6f7fb && p!=0xff1c1e26)continue;
        top=std::min(top,y);bottom=std::max(bottom,y);
        left=std::min(left,x);right=std::max(right,x);
    }
    return bottom>top && right-left>3*(bottom-top) && bottom-top<b.box.h/2;
}
void filmExit(TestSuite& suite,const Path& path){
    auto film=OwnedFrame::load(path/L"48999.png"),gone=OwnedFrame::load(path/L"49012.png");
    ScanState state;
    Blocks words{{BlockKind::Dialogue,{1367,1842,1112,191},L"あなたたちを放っておいてまで\n優先することじゃなかったわ",{}}};
    auto t=Clock::time_point{}+20s;
    state.dialogue.display.setLayer(words,true,false);
    state.dialogue.display.commit(StoryDisplay::identity(words),t);
    bool exit=state.dialogue.expireStoryLayout(false,false,t+40ms);
    Blocks old{{BlockKind::Dialogue,{1431,1841,1006,186},L"あなたたちを放ってあいてまで\n優先することじゃなかったわ",{}}};
    state.dialogue.display.filterFilmEcho(gone,old,t+500ms);
    state.dialogue.display.filterFilmEcho(film,words,t+500ms);
    suite.test(exit && old.empty() && !words.empty(),L"V6 film exit rejects repeated fragment without fresh contrast");
}
}

void TestSuite::soak(TimedOcr& engine,const Str& tier,ReplayFrames& replay){
    auto folder=dir/L"soak";
    if(!fs::exists(folder/L"53999.png")){
        recordSkip(L"V6 soak frames / tools/extract_soak_fixtures.ps1");
        return;
    }
    if(tier==L"5s"){
        textChecks(*this);
        filmExit(*this,folder);
    }
    if(hasFixture(dir/L"v6-C02/158.png"))delayedTitle(*this,engine,tier,replay);
    Str log;
    auto scan=[&](const Frame& f,int id,bool ui=true){
        auto v=f.rect();
        auto rows=engine.scan(f,v,storyLayout(cfg,f,v),ui).value();
        log+=L"\n"+std::to_wstring(id);
        for(auto& b:rows)log+=L" | "+b.ja+L" ["+std::to_wstring(b.box.x)+L","+std::to_wstring(b.box.y)+
            L" "+std::to_wstring(b.box.w)+L"x"+std::to_wstring(b.box.h)+L"]";
        return rows;
    };
    auto load=[&](int id){return fixtureFrame(folder/(std::to_wstring(id)+L".png"));};
    const auto now=Clock::time_point{}+10s;
    if(hasFixture(dir/L"4285.png")){
        auto f=OwnedFrame::load(dir/L"4285.png");
        postScroll(*this,f,scan(f,4285),tier);
    }
    for(int id:{38976,39249,53979,39010,53940,53999}){
        auto fOwner=load(id);
        const auto& f=*fOwner;
        auto rows=scan(f,id);
        ScanState state;
        state.anchors.showingUi=true;
        state.scheduler.automatic.start(now,AutoScan::Start::PreservePending);
        state.anchors.front=foreground(f,f.rect());
        bool reject=state.rejectMixedMenu(rows,f.rect(),now);
        bool mixed=id==38976 || id==39249 || id==53979;
        test(!rows.empty() && reject==mixed && (!reject || (!state.anchors.showingUi && !state.uiDue(now+114ms) &&
             state.uiDue(now+115ms))),L"V6 soak Full crossfade recovery "+std::to_wstring(id)+L" "+tier);
    }
    for(int id:{33111,34420}){
        auto fOwner=load(id);
        const auto& f=*fOwner;
        ScanState state;
        state.dialogue.display.storyEndedAt=now;
        test(state.canScanUi(f,f.rect(),now+115ms) && !state.canScanUi(*load(34316),f.rect(),now+115ms) &&
             hasText(scan(f,id),L"スキップ"),L"V6 soak operation confirmation exception "+std::to_wstring(id)+L" "+tier);
    }
    for(int id:{54,49473})checkMapDelay(*this,*load(id),id);
    auto dropdown=scan(*load(38260),38260);
    bool card=std::ranges::any_of(dropdown,[](const Block& b){
        return b.ja.starts_with(L"ソウル・サルベーション") && b.box.x>=2300 && b.box.right()<=2910;
    });
    bool section=std::ranges::any_of(dropdown,[](const Block& b){
        return b.ja==L"キオクレンタル" && b.box.x>=2890 && b.box.right()<=3250;
    });
    test(card && section && hasText(dropdown,L"自動編成") && std::ranges::none_of(dropdown,[](const Block& b){
        return b.box.y>950 && b.box.y<1160 && b.box.x<2760 && b.box.right()>3010;
    }),L"V6 soak dropdown divider "+tier);
    auto condition=scan(*load(35965),35965);
    test(singleLineBack(*load(35965),condition,cfg),L"V6 soak single-line Korean Back "+tier);
    auto skip=std::ranges::find(condition,L"スキップ",&Block::ja);
    test(skip!=condition.end() && skip->lines.size()==1 && hasText(condition,L"条件パーティ"),
         L"V6 soak skip button independent of requirement "+tier);
    auto attackFrameOwner=load(17190);
    const auto& attackFrame=*attackFrameOwner;
    auto battle=scan(attackFrame,17190);
    checkCommandInk(*this,attackFrame,battle,tier,true);
    test(std::ranges::count_if(battle,[](const Block& b){
        return b.ja==L"通常攻撃" && b.box.y>1750;
    })==1,L"V6 soak one regular attack button "+tier);
    auto skillFrameOwner=load(16805);
    const auto& skillFrame=*skillFrameOwner;
    auto ultimate=scan(skillFrame,16805);
    checkCommandInk(*this,skillFrame,ultimate,tier,false);
    checkKeycap(*this,skillFrame,ultimate,tier);
    checkShieldScale(*this,engine,skillFrame,tier);
    test(cleanBarrierSlots(ultimate),L"V6 clean barrier slots and ultimate key "+tier);
    test(std::ranges::any_of(ultimate,[](const Block& b){return b.ja==L"必殺技" && b.lines.size()==1;}) &&
         std::ranges::none_of(ultimate,[](const Block& b){return b.ja.contains(L'\n') && b.ja.contains(L"付与");}),
         L"V6 soak isolated ultimate and status "+tier);
    auto eventOwner=load(39010);
    const auto& event=*eventOwner;
    Blocks titles{{BlockKind::Ui,{1500,300,1000,88},L"ボクとあの子の火星ぶらり旅",{}},
                  {BlockKind::Ui,{1500,600,1000,176},L"ボクとあの子の\n火星ぶらり旅",{}}};
    finishUi(event,event.rect(),titles,false);
    test(std::ranges::count(titles,L"나와 그 아이의 화성 산책 여행",&Block::ko)==2,
         L"V6 soak consistent event caption across wrapping "+tier);
    auto guide=scan(*load(36724),36724);
    checkAdvanceScale(*this,engine,*load(36724),tier);
    auto next=std::ranges::find(guide,L"次へ",&Block::ja);
    auto advance=std::ranges::find(guide,L"スキップ",&Block::ja);
    test(guide.size()==2 && next!=guide.end() && next->box.x>=3180 && next->box.right()<=3330 &&
         next->box.w>=100 && next->box.y>=2040 && advance!=guide.end() && advance->box.x>=3560 &&
         advance->box.right()<=3820 && advance->box.w>=210 && advance->box.y>=2040,
         L"V6 complete Enter and Y captions outside keycaps "+tier);
    test(!hasText(guide,L"次ヘ") && std::ranges::none_of(guide,[](const Block& b){
        return b.box.y>=2040 && b.box.w<16;
    }),L"V6 soak no keycap sliver "+tier);
    auto diving=scan(*load(28334),28334,false);
    test(hasText(diving,L"ダイビングの時間"),L"V6 soak diving narration "+tier);
    for(int id:{34345,34445}){
        auto rows=scan(*load(id),id,false);
        test(hasText(rows,L"凪星そらな") && hasText(rows,L"ひょっとしてひょっとすると…）"),
             L"V6 soak completed bracket and speaker "+std::to_wstring(id)+L" "+tier);
    }
    auto broken=scan(*load(20382),20382);
    test(!hasText(broken,L"Rankの報酬") && !hasText(broken,L"トRańk") && !hasText(broken,L"トRark"),L"V6 soak rank corruption "+tier);
    {
        auto f=*load(19710);
        auto rows=scan(f,19710);
        UiObserver state;
        UiChangeSet stateChange;
        state.begin(f,f.hash(f.rect(),false),rows);
        auto title=std::ranges::find_if(rows,[&](const Block& b){return rankHeading(b,f.rect());});
        if(title!=rows.end())for(int y=title->box.y;y<title->box.bottom();++y)
            std::fill_n(f.data.begin()+size_t(y)*f.w+title->box.x,title->box.w,0xff24242au);
        test(title!=rows.end() && hasText(rows,L"クエストRankは") &&
             (stateChange=state.observe(f,f.hash(f.rect(),false),UiPhase::displayed)).stale && stateChange.replaced,
             L"V6 soak rank description expires with heading "+tier);
    }
    saveFile(scratch/(L"soak-"+tier+L".txt"),log);
    for(int width:{320,3840})replayTyping(*this,engine,tier,folder,width,replay);
}
}
