#include "cache.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include "test_frames.h"

namespace md {
namespace {
Path recordings(){
    wchar_t value[MAX_PATH]{};
    auto n=GetEnvironmentVariableW(L"MADODRA_VIDEO_V5",value,MAX_PATH);
    if(n && n<MAX_PATH)return value;
    for(auto project:{root,root.parent_path()}){
        auto path=project.parent_path()/L"madodra-scene-cls/scratch";
        if(fs::exists(path/L"v5_a/keyframes"))return path;
    }
    return {};
}
Fixture load5(const Str& id){
    auto folder=recordings()/(L"v5_"+id.substr(0,1))/L"keyframes";
    for(auto& item:fs::directory_iterator(folder)){
        if(item.path().extension()!=L".png" || !item.path().stem().wstring().starts_with(id.substr(1)))continue;
        auto f=fixtureFrame(item.path());
        require(f->w==3840 && f->h==2160,"Expected a native V5 fixture");
        return f;
    }
    throw std::runtime_error(utf(L"Missing V5 frame "+id));
}
// Native recordings reduce exactly 8:1. Average every source pixel
// instead of sampling isolated white points on the keycap borders.
OwnedFrame average480(const Frame& f){
    require(f.w==3840 && f.h==2160,"Expected a native input for downsampling");
    OwnedFrame out(480,270);
    for(int y=0;y<out.h;++y)for(int x=0;x<out.w;++x){
        int r=0,g=0,b=0;
        for(int j=0;j<8;++j)for(int i=0;i<8;++i){
            auto p=f.pixels()[size_t(y*8+j)*f.w+x*8+i];
            r+=p>>16&255;g+=p>>8&255;b+=p&255;
        }
        out.data[size_t(y)*out.w+x]=0xff000000u|UINT32((r+32)/64<<16|(g+32)/64<<8|(b+32)/64);
    }
    return out;
}
void paint(OwnedFrame& f,Rect r,UINT32 color){
    for(int y=r.y;y<r.bottom();++y)std::fill_n(f.data.begin()+y*f.w+r.x,r.w,color);
}
bool contains(const Blocks& lines,std::wstring_view word){
    return std::ranges::any_of(lines,[&](const Block& b){return b.ja.contains(word);});
}
bool within(const Frame& layer,int first,int last){
    int count=0;
    for(int y=0;y<layer.h;++y)for(int x=0;x<layer.w;++x){
        if(!layer.pixels()[size_t(y)*layer.w+x])continue;
        if(x<first || x>=last)return false;
        ++count;
    }
    return count>0;
}
}
void TestSuite::video5(){
    using Pair=std::pair<Str,Str>;
    for(auto [bad,good]:std::initializer_list<Pair>{
        {L"パーテ",L"パーティ"},{L"パテ",L"パテ"},{L"ーティ",L"パーティ"},
        {L"タワ",L"タワー"},{L"キル切替",L"スキル切替"},{L"A推獎",L"推奨"},{L"推獎",L"推奨"},
        {L"単体攻擊",L"単体攻撃"},{L"全体攻擊",L"全体攻撃"},{L"通常攻擊",L"通常攻撃"},
        {L"火属性ダ\"メージ",L"火属性ダメージ"},{L"メインクェスト",L"メインクエスト"},
        {L"画面をタッ・プして次へ",L"画面をタップして次へ"},
        {L"タワシ",L"タワシ"},{L"パテを塗る",L"パテを塗る"}}){
        Block row{BlockKind::Ui,{40,70,420,60},bad,{}};
        test(cleanUiLine(row) && row.ja==good,L"V5 UI / "+bad);
    }
    for(auto [bad,good]:std::initializer_list<Pair>{
        {L"目jもう何も恐くないEpisod...",L"もう何も恐くないEpisod..."},
        {L"目もう何も恐くないEpisode7",L"もう何も恐くないEpisode7"},
        {L")記憶の光（物語）",L"記憶の光（物語）"}}){
        Block row{BlockKind::Ui,{40,70,600,48},bad,{}};
        test(cleanUiLine(row) && row.ja==good && row.box.x>40 && row.box.right()==640 &&
             row.lines.front()==row.box,L"V5 book skips one icon / "+bad);
    }
    for(Str variant:{L"QA-Q",L"+A-Q",L"A-Q+"}){
        repairSpeaker(variant);
        test(variant==L"A-Q",L"V5 A-Q speaker normalization");
    }
    Str line=L"マミマんの携帯、すやかには、ここですやかと一緒に、すやかちゃん、やすやかに";
    repairDialogue(line);
    test(line==L"マミさんの携帯、さやかには、ここでさやかと一緒に、さやかちゃん、やすやかに",
         L"V5 contextual dialogue corrections");
    Block noise{BlockKind::Ui,{50,50,120,50},L"房法少女アふマギカ",{}};
    test(!cleanUiLine(noise),L"V5 stylized Home logo");
    for(Str word:{L"防御カード",L"スタッフ。",L"全回復",L"パテ",L"集まってまたみたい映画",L"帰ってきます",L"帰ってきますよ"}){
        Str after=word;repair(after,true);
        test(after==word,L"V5 unchanged prose / "+word);
    }
    for(Str name:{L"女+A-Q+3",L"Q+A-Q+3",L"QA-Q+",L"+A-Q+"}){
        repairSpeaker(name);
        test(name==L"A-Q",L"V5 bilateral speaker ornament normalization");
    }
    {
        Rect tile{2850,1924,242,80};
        Blocks rows{{BlockKind::Ui,tile,L"パテ",{}, {tile}},{BlockKind::Ui,{2200,1500,348,78},L"無料ガ\"チャ 開催中！",{}}};
        for(auto& row:rows)cleanUiLine(row,1.f,{0,0,3840,2160});
        test(rows[0].ja==L"パーティ" && rows[1].ja==L"無料ガチャ 開催中！",L"V5 Home-only party and inline gacha quote");
    }
    if(fs::exists(glossary)){
        auto terms=readFile(glossary);
        bool valid=terms==readFile(LR"(F:\workspace\LLM\plamo3_engine\server\glossaries\madoka_exedra.txt)");
        for(auto word:{L"暗闇の魔女 => 암흑의 마녀",L"お菓子の魔女 => 과자의 마녀",L"ハコの魔女 => 상자의 마녀",
            L"薔薇園の魔女 => 장미 정원의 마녀",L"銀の魔女 => 은의 마녀",L"影の魔女 => 그림자의 마녀",
            L"人魚の魔女 => 인어의 마녀",L"芸術家の魔女 => 예술가의 마녀",L"委員長の魔女 => 반장의 마녀",
            L"犬の魔女 => 개의 마녀",L"落書きの魔女 => 낙서의 마녀",L"パトリシア => 패트리샤",
            L"くるみ割りの魔女 => 호두까기의 마녀",L"舞台装置の魔女 => 무대장치의 마녀",L"ワルプルギスの夜 => 발푸르기스의 밤",
            L"キオク => 기억",L"ピュエラピクトゥーラ => 푸엘라 픽투라",L"分岐路へ向かう => 분기점으로 이동",
            L"ゴールへ向かう => 골 지점으로 이동",L"現在のパーティ => 현재 파티",
            L"矢印をタップしてください => 화살표를 탭해 주세요",L"こころの器クエスト => 마음의 그릇 퀘스트",
            L"ワンモアガチャ => 원모어 가챠",L"限界突破 => 한계 돌파"})valid&=terms.contains(word);
        std::map<Str,int> seen;
        std::wistringstream input(terms);
        for(Str row;std::getline(input,row);)if(!row.starts_with(L"#") && row.contains(L"=>"))
            valid&=++seen[trim(row.substr(0,row.find(L"=>")))]==1;
        test(valid,L"V5 glossary sync, unique keys and confirmed witch names");
    }else recordSkip(L"installed glossary / runtime glossary absent");
    {
        OwnedFrame f(1280,720);
        Rect r{470,584,220,35};
        paint(f,f.rect(),0xfffbe4e9);
        for(int x=470;x<680;x+=16)paint(f,{x,r.y,3,r.h},0xffb1b1b1);
        StoryDisplay display;
        display.layer={{BlockKind::Dialogue,r,L"会話",L"대화"}};
        display.rememberInk(f,f.rect());
        auto before=f.hash(r,true);
        paint(f,r,0xfffbe4e9);
        test(Frame::changed(before,f.hash(r,true),true) && display.replaced(f),
             L"V5 outline lost even with every pixel above 175");
    }
    if(recordings().empty()){recordSkip(L"V5 recording fixtures unavailable");return;}
    {
        SceneRouter router;
        router.open(root/L"ocr_gpu");
        auto automatic=[&](const Frame& frame){
            router.reset();
            router.classify(frame,frame.rect());
            return routeFor(router.classify(frame,frame.rect()));
        };
        auto base=recordings();
        for(auto path:{base/L"v4_d/keyframes/2565_quest_party1.png",base/L"v4_d/keyframes/2567_quest_party2.png",
                       base/L"v4_d/keyframes/2574_quest_party3.png",base/L"v5_a/keyframes/07270_limit.png",
                       root/L"refs/jp/스크린샷 2026-12-26 220024.png",root/L"refs/jp/스크린샷 2026-12-26 220048.png"}){
            if(!fs::exists(path)){recordSkip(L"negative menu / "+path.wstring());continue;}
            auto f=OwnedFrame::load(path),scaled=average480(f);
            test(automatic(f)==ScanRoute::Full && automatic(scaled)==ScanRoute::Full &&
                 !actionStrip(guideLayout(f,f.rect())) && !actionStrip(guideLayout(scaled,scaled.rect())),
                 L"V5 automatic menu at 4K and 480 / "+path.stem().wstring());
        }
        for(Str id:{L"g6106",L"h7347",L"c2126"}){
            auto f=average480(*load5(id));
            Blocks rows;
            auto route=automatic(f);
            finishUi(f,f.rect(),rows,route==ScanRoute::Skills);
            test(route==ScanRoute::Skills && guideLayout(f,f.rect())==GuideLayout::Cinema &&
                 contains(rows,L"スキップ") && contains(rows,L"一時停止"),L"V5 area-averaged movie 480 / "+id);
        }
    }
    {
        auto stripes=[](int lum,int shift){
            OwnedFrame image(1920,1080);
            paint(image,image.rect(),0xffcfcfcf);
            for(int x=720+shift;x<1200;x+=16)
                paint(image,{x,868,6,54},0xff000000u|UINT32(lum)*0x010101u);
            return image;
        };
        auto old=stripes(255,0),bright=stripes(254,0),moved=stripes(254,8);
        Rect area{720,868,470,54};
        StoryInk ink{area,old.hash(area,true)};
        test(!ink.lost(bright) && !Frame::changed(ink.samples,bright.hash(area,true),true) &&
             ink.lost(moved) && Frame::changed(ink.samples,moved.hash(area,true),true),
             L"V5 one-level bright shimmer holds but shifted strokes retire");
    }
    auto kazuko=recordings()/L"v4_c/keyframes/1719_kazuko.png";
    if(fs::exists(kazuko)){
        auto f=OwnedFrame::load(kazuko);
        OwnedFrame layer(f.w,f.h);
        Rect r{1560,1594,720,108};
        test(draw(layer,f,{{BlockKind::Speaker,r,L"早乙女和子",L"사오토메 카즈코",{r}}},cfg) && within(layer,1682,2158),
             L"V5 long name clear on real Kazuko plate");
    }else recordSkip(L"real Kazuko fixture / 1719_kazuko");
    for(auto [id,name,half]:std::initializer_list<std::tuple<Str,Str,int>>{
        {L"c2354",L"鹿目まどか",238},{L"b1818",L"巴マミ",159},{L"g6710",L"美樹さやか",238},{L"f5094",L"A-Q",100}}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        Rect box{1560,name==L"A-Q"?1470:1594,720,108};
        OwnedFrame layer(f.w,f.h);
        auto ko=name==L"A-Q"?Str(L"A-Q"):glossaryLabel(name);
        test(!ko.empty() && draw(layer,f,{{BlockKind::Speaker,box,name,ko,{box}}},cfg) && within(layer,1920-half,1920+half),
             L"V5 no ink on stars / "+name);
    }
    {
        auto f=*load5(L"c2354");
        ScanState s;
        Cache cache(scratch/L"story5.json");
        auto now=Clock::now();
        auto refresh=[&]{return s.dialogue.refreshGuides(f,f.rect(),true,cache,now+=200ms);};
        bool ok=refresh() && s.dialogue.guides.size()==5;
        paint(f,{1472,2050,234,96},0xffcccccc);
        paint(f,{2780,2050,174,96},0xffcccccc);
        if(ok)s.dialogue.guides.pop_back();
        ok&=refresh() && s.dialogue.guides.size()==5;
        paint(f,{0,2050,3840,110},0xff141414);
        test(ok && refresh() && s.dialogue.guides.empty(),L"V5 merge partial guide reads and clear on key loss");
    }
    {
        auto film=recordings()/L"v4_c/keyframes/1562_center_madoka.png";
        if(fs::exists(film)){
            auto old=*load5(L"c2354"),movie=OwnedFrame::load(film);
            Cache cache(scratch/L"layout5.json");
            ScanState s;
            auto t=Clock::now();
            bool ok=s.dialogue.refreshGuides(old,old.rect(),true,cache,t) && s.dialogue.guides.size()==5;
            ok&=movie.film(movie.rect()) && storyKeys(movie,movie.rect()) &&
                s.dialogue.refreshGuides(movie,movie.rect(),true,cache,t+40ms) && s.dialogue.guides.empty();
            paint(old,{1472,2050,234,96},0xffcccccc);
            test(ok && s.dialogue.refreshGuides(old,old.rect(),true,cache,t+80ms) && s.dialogue.guides.size()==4,
                 L"V5 film suppresses guides and layout re-entry requires fresh ink");
        }else recordSkip(L"film keyboard fixture / 1562_center_madoka");
    }
    {
        auto fOwner=load5(L"c2125");
        const auto& f=*fOwner;
        for(int w:{320,480}){
            OwnedFrame scaled(w,w*9/16);
            for(int y=0;y<scaled.h;++y)for(int x=0;x<w;++x)
                scaled.data[y*w+x]=f.pixels()[size_t(y*f.h/scaled.h)*f.w+x*f.w/w];
            auto strip=guideLayout(scaled,scaled.rect());
            Blocks labelsFound;
            finishUi(scaled,scaled.rect(),labelsFound,false);
            test(strip==GuideLayout::Target && SceneRouter::anchors(scaled,scaled.rect())==SceneKind::BattleCommand &&
                 contains(labelsFound,L"キャンセル"),L"V5 scaled targeting routing and rendering / "+std::to_wstring(w));
        }
    }
    {
        auto fOwner=load5(L"c2125");
        const auto& f=*fOwner;
        for(Str word:{L"被ダメアップ",L"被ダメカット",L"攻撃力アップ",L"スピードアップ",L"HP回復",
                      L"MP回復",L"バリア",L"シールド",L"単体攻撃",L"全体攻撃",L"隣接攻撃",L"全回復"}){
            Rect r{3010,1370,482,86};
            Blocks rows{{BlockKind::Ui,r,word,{}, {r}}};
            finishUi(f,f.rect(),rows,false);
            test(!rows.empty() && rows[0].ja==word && rows[0].box.x>=(word.size()==7?3070:3094) &&
                 rows[0].lines.front()==rows[0].box,L"V5 element prefix / "+word);
        }
    }
    {
        auto fOwner=load5(L"c2125");
        const auto& f=*fOwner;
        for(Str word:{L"全回復",L"超単体攻撃",L"大攻撃力アップ",L"再全回復"}){
            Blocks rows{{BlockKind::Ui,{3010,1370,482,86},word,{}}};
            finishUi(f,f.rect(),rows,false);
            test(!rows.empty() && rows.front().ja==word,L"V5 preserve action prefix / "+word);
        }
    }
    for(Str id:{L"b1593",L"h7754",L"b1469",L"a0386",L"h7590",L"e4330"}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        ScanState s;
        bool skip=true;
        auto now=Clock::now();
        auto hash=f.hash(f.rect(),false);
        s.selectRoute(SceneRouter::anchors(f,f.rect()),false,false);
        for(int i=0;i<4;++i){
            auto change=s.anchors.observePanel(f,f.speechPanel(f.rect()));
            s.observeUi(f,f.rect(),hash,now+500ms*i,change,skip);
            s.initialized=true;s.anchors.screen=hash;
        }
        test(skip && !s.anchors.hudChanged,L"V5 Esc keeps unchanged HUD dismissed / "+id);
    }
    for(Str id:{L"c2125",L"e4069",L"e4144",L"f5502",L"g6320",L"g6334",L"g6976",L"h7345"}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        bool single=id==L"g6976" || id==L"e4069";
        Blocks rows;
        finishUi(f,f.rect(),rows,false);
        test(SceneRouter::anchors(f,f.rect())==SceneKind::BattleCommand && contains(rows,L"キャンセル") &&
             contains(rows,L"ターゲット変更")!=single && !contains(rows,L"スキル切替") && contains(rows,L"倍速"),
             L"V5 ultimate target / "+id);
    }
    {
        SkillWatch watch;
        Rect view{0,0,3840,2160};
        watch.remember({{BlockKind::Ui,{2800,1800,320,84},L"スキル",L"스킬"}},view);
        Blocks movie{{BlockKind::Ui,{3572,2050,236,96},L"一時停止",L"일시 정지"}};
        test(watch.retryMissingTitle(movie,view) && !watch.retryMissingTitle(movie,view),
             L"V5 a guide-only first miss retains the skill title");
    }
    for(Str id:{L"c2126",L"d3043",L"e4118",L"f5505",L"g6106",L"h7347"}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        Blocks rows;
        finishUi(f,f.rect(),rows,true);
        test(SceneRouter::anchors(f,f.rect())==SceneKind::BattleAction && rows.size()==2 &&
             contains(rows,L"スキップ") && contains(rows,L"一時停止") && !rows.front().ko.empty(),
             L"V5 cinematic guide without T / "+id);
    }
    for(Str id:{L"a0386",L"a0409",L"a0694",L"e4503",L"f5804"}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        auto v=f.rect();
        Blocks rows{{BlockKind::Ui,{1500,970,450,62},L"解放",{}},{BlockKind::Ui,{3020,1910,180,64},L"パーティ",{}}};
        filterForeground(f,v,rows);
        finishUi(f,v,rows,false);
        test(foreground(f,v).toast && rows.size()==1 && rows.front().ja==L"解放",L"V5 isolate unlock / "+id);
    }
    for(Str id:{L"b1605",L"c2310",L"d3531",L"e4330",L"g6624",L"h7590"}){
        auto fOwner=load5(id),baseOwner=load5(L"d3529");
        const auto& f=*fOwner,&base=*baseOwner;
        UiObserver ui;
        ui.begin(base,base.hash(base.rect(),false),{});
        auto reward=foreground(f,f.rect()).reward;
        bool detected=ui.snapshot().newModal(f) && reward==((id==L"e4330" || id==L"g6624")?RewardPanel::Player:RewardPanel::Limit);
        ui.begin(f,f.hash(f.rect(),false),{});
        test(detected && ui.snapshot().newModal(base) && !ui.snapshot().newModal(f),L"V5 no-X reward entry and exit / "+id);
    }
    for(auto [id,mask]:std::initializer_list<std::pair<Str,unsigned>>{
        {L"b1593",7},{L"c2022",3},{L"h7447",3},{L"h8062",7},{L"g6632",1}}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        auto map=mapHud(f,f.rect());
        test(SceneRouter::anchors(f,f.rect())==SceneKind::MapExplore && map.pickups==mask,
             L"V5 pickup rows / "+id+L" mask "+std::to_wstring(map.pickups));
    }
    {
        auto fOwner=load5(L"h7447"),gOwner=load5(L"h7754");
        const auto& f=*fOwner,&g=*gOwner;
        ScanState state;
        state.route=ScanRoute::Map;
        state.initialized=state.anchors.showingUi=true;
        state.anchors.ui.begin(f,f.hash(f.rect(),false),{});
        state.anchors.map=mapHud(f,f.rect());
        auto now=Clock::now();
        bool skip=false;
        auto hash=g.hash(g.rect(),false);
        test(state.observeUi(g,g.rect(),hash,now,false,skip) && state.uiDue(now) &&
             state.discontinuity(g,hash,false),L"V5 same-route branch replaces pickups immediately");
    }
    {
        auto aOwner=load5(L"b1593"),bOwner=load5(L"h8062");
        const auto& a=*aOwner,&b=*bOwner;
        auto v=a.rect();
        UiObserver snap;
        snap.begin(a,a.hash(v,false),{});
        auto first=mapHud(a,v),second=mapHud(b,v);
        test(first.pickups==second.pickups && first.changed(second) && snap.snapshot().changedHud(b),
             L"V5 pickup replacement with the same stack height");
        auto branchOwner=load5(L"h7754");
        const auto& branch=*branchOwner;
        auto blank=branch;
        paint(blank,hudBox(v,1295,1400,2795,1526),0xffefe7de);
        snap.begin(blank,blank.hash(v,false),{});
        test(mapHud(blank,v).bubble && snap.snapshot().changedHud(branch),
             L"V5 text appears inside an already open empty branch balloon");
        auto oneOwner=load5(L"b1469");
        const auto& one=*oneOwner;
        snap.begin(one,one.hash(v,false),{});
        auto closed=one;
        paint(closed,hudBox(v,1200,850,1910,980),0xff303030);
        test(routeFor(SceneRouter::anchors(one,v))==ScanRoute::Map && snap.snapshot().changedHud(closed) &&
             mapHud(closed,v).path==PathChoice::None,L"V5 one-way D routes to Map and invalidates on departure");
    }
    for(Str id:{L"b1469",L"c2167",L"h7754"}){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        Blocks rows;
        finishUi(f,f.rect(),rows,false);
        bool pair=id!=L"b1469";
        test(contains(rows,L"分岐路へ向かう") && contains(rows,L"ゴールへ向かう")==pair &&
             (!pair || (contains(rows,L"現在のパーティ") && contains(rows,L"推奨") && contains(rows,L"矢印"))),
             L"V5 path choices / "+id);
    }
}

void TestSuite::video5Frames(TimedOcr& engine){
    if(recordings().empty()){recordSkip(L"V5 recording fixtures unavailable");return;}
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    auto scan=[&](const Str& id,std::initializer_list<std::wstring_view> expected,bool ui=true,bool skills=false){
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        auto v=f.rect();
        router.reset();
        auto route=routeFor(router.classify(f,v));
        bool routed=(route==ScanRoute::Skills)==skills && (route==ScanRoute::Dialogue)!=ui && route!=ScanRoute::Pause;
        auto rows=engine.scan(f,v,cfg.layout(f.cinema(v),f.film(v)),route!=ScanRoute::Dialogue,route==ScanRoute::Skills).value();
        bool ok=routed && std::ranges::all_of(expected,[&](auto word){return contains(rows,word);});
        Str diagnostic;
        for(auto& b:rows){
            auto r=b.box;
            diagnostic+=b.ja+L" ["+std::to_wstring(r.x)+L","+std::to_wstring(r.y)+L","+
                std::to_wstring(r.w)+L","+std::to_wstring(r.h)+L"]\n";
        }
        saveFile(scratch/(id+L".txt"),diagnostic);
        test(ok,L"V5 native OCR / "+id);
        return rows;
    };
    for(auto [id,next]:std::initializer_list<std::pair<Str,Str>>{
        {L"c2354",L"c2359"},{L"c2359",L"c2391"},{L"g6710",L"g6718"},{L"h7971",L"h7974"}}){
        auto fOwner=load5(id),gOwner=load5(next);
        const auto& f=*fOwner,&g=*gOwner;
        auto v=f.rect();
        StoryDisplay display;
        display.layer=engine.scan(f,v,cfg,false).value();
        auto nextLayer=engine.scan(g,v,cfg,false).value();
        display.rememberInk(f,v);
        test(!display.layer.empty() && display.heads[size_t(BlockKind::Dialogue)].region.w && !nextLayer.empty() &&
             display.layer.front().kind==BlockKind::Speaker && nextLayer.front().ja==display.layer.front().ja &&
             SceneRouter::anchors(f,v)==SceneKind::Story && !f.speechPanel(v).w &&
             different(storyHashes(f,v,cfg),storyHashes(g,v,cfg),true,false) &&
             !display.replaced(f) && display.replaced(g),
             L"V5 retire real OCR baselines / "+id+L" to "+next);
    }
    auto modal=recordings()/L"v4_c/keyframes/1539_stone_toast.png";
    if(fs::exists(modal)){
        auto f=OwnedFrame::load(modal);
        router.reset();
        auto route=routeFor(router.classify(f,f.rect()));
        auto front=foreground(f,f.rect());
        auto rows=engine.scan(f,f.rect(),cfg,route!=ScanRoute::Dialogue,route==ScanRoute::Skills).value();
        test(route==ScanRoute::Full && front.close && front.reward==RewardPanel::None &&
             contains(rows,L"プロフィール") && contains(rows,L"マギカストーン") && !contains(rows,L"タップして次へ"),
             L"V4 close modal is not a memory Result");
    }else recordSkip(L"stone modal / "+modal.wstring());
    scan(L"c2354",{L"鹿目まどか",L"わたし"},false);
    scan(L"c2359",{L"鹿目まどか",L"マミさん"},false);
    scan(L"c2391",{L"鹿目まどか",L"素敵な人になれたら"},false);
    scan(L"f5094",{L"A-Q"},false);
    scan(L"g6710",{L"美樹さやか",L"マミさん"},false);
    scan(L"g6106",{L"スキップ",L"一時停止",L"ソウル"},true,true);
    scan(L"g6976",{L"キャンセル",L"スキル詳細",L"敵情報",L"倍速",L"一時停止"});
    for(Str id:{L"a0015",L"f5051",L"f5816"})
        scan(id,{L"パーティ",L"あと17日",L"あと4日",L"プレイヤーLv.",L"UI非表示"});
    for(Str id:{L"a0386",L"a0409"}){
        auto notice=scan(id,{L"メインクエスト",L"お菓子の魔女",L"解放"});
        test(!contains(notice,L"あと") && !contains(notice,L"パーティ"),L"V5 no Home bleed / "+id);
    }
    scan(L"e4503",{L"記憶",L"解放"});
    scan(L"f5804",{L"影の魔女"});
    scan(L"d3531",{L"限界突破"});
    scan(L"e4330",{L"プレイヤー"});
    scan(L"h7447",{L"A-Qチップ×300",L"エンハンスグロウ×100"});
    scan(L"b1593",{L"A-Qチップ×200",L"エンハンスグロウ×80"});
    {
        auto fOwner=load5(L"b1469");
        const auto& f=*fOwner;
        auto rows=scan(L"b1469",{L"分岐路へ向かう",L"推奨属性"});
        std::erase_if(rows,[](const Block& b){return b.ja!=L"推奨" && b.ja!=L"推奨属性";});
        OwnedFrame layer(f.w,f.h);
        auto clear=[&](Rect region){
            for(int y=region.y;y<region.bottom();++y)for(int x=region.x;x<region.right();++x)
                if(layer.pixels()[size_t(y)*layer.w+x])return false;
            return true;
        };
        test(rows.size()==2 && draw(layer,f,rows,cfg) && clear({2007,906,71,70}) && clear({2500,900,218,90}) &&
             coveredGlyphs(f,layer,{2083,910,112,58}) && coveredGlyphs(f,layer,{2750,910,224,58}),
             L"R3 single branch sword and power clear with both captions covered");
    }
    {
        auto fOwner=load5(L"f5816");
        const auto& f=*fOwner;
        auto rows=scan(L"f5816",{L"こころの器"});
        auto it=std::ranges::find(rows,L"こころの器",&Block::ja);
        OwnedFrame layer(f.w,f.h);
        test(it!=rows.end() && it->ko==L"마음의 그릇" && !it->battleBanner &&
             draw(layer,f,{*it},cfg) && coveredGlyphs(f,layer,{3250,1457,223,44}) &&
             coveredGlyphs(f,layer,{3250,1457,35,44}),L"R3 complete Home flyout including leading ko");
    }
    scan(L"h7754",{L"この道を曲がった先に何か気配を感じる・・・",L"現在のパーティ",L"ゴールへ向かう",L"矢印",L"メニュー"});
    {
        auto fOwner=load5(L"h7933");
        const auto& f=*fOwner;
        for(Str prefix:{L"目",L"目j",L"密",L"宙",L"E",L"田",L"！"}){
            Rect book{957,747,1256,102},tile{957,1049,1210,109};
            Blocks rows{{BlockKind::Ui,book,prefix+L"もう何も恐くないEpisode9者ち",{},{book}},
                        {BlockKind::Ui,tile,prefix+L"戦う使命を課された者たち",{},{tile}}};
            finishUi(f,f.rect(),rows,false);
            test(rows.size()>=2 && rows[0].ja==L"もう何も恐くないEpisode9" && rows[0].box.x>=1062 &&
                 rows[1].ja==L"戦う使命を課された者たち" && rows[1].box.x>=1062,L"V5 reward icon variants / "+prefix);
        }
    }
    for(Str id:{L"g6632",L"g6636",L"h7933"}){
        auto rows=scan(id,{L"もう何も恐くない"});
        if(id==L"h7933"){
            auto reward=std::ranges::find(rows,L"戦う使命を課された者たち",&Block::ja);
            auto ep=std::ranges::find(rows,L"もう何も恐くないEpisode9",&Block::ja);
            test(ep!=rows.end() && reward!=rows.end() && reward->box.x>=1062 && ep->box.x>=1062 &&
                 reward->lines.front().x>=1062 && ep->lines.front().x>=1062,L"V5 both Episode 9 result icons clear");
        }
        test(std::ranges::any_of(rows,[&](const Block& b){
            return b.ja.starts_with(L"もう何も恐くない") && b.box.x>=(id==L"g6632"?165:1066);
        }),L"V5 book icon clear / "+id);
    }
    for(auto [id,left]:std::initializer_list<std::pair<Str,int>>{
        {L"c2125",3094},{L"c2053",3076},{L"g6498",3075},{L"f5441",3467},{L"f5433",3496},{L"g6320",3156},{L"g6334",3066}}){
        Str label=id==L"c2125"?L"被ダメアップ":id==L"f5433"?L"バリア":id==L"g6334"?L"スピードアップ":L"単体攻撃";
        auto rows=scan(id,{label});
        if(id==L"f5433"){
            auto tab=std::ranges::find(rows,L"スキル切替",&Block::ja);
            test(tab!=rows.end() && tab->box.x<=969 && tab->box.right()>=1231 && tab->box.x>940,
                 L"V5 Tab slot includes all five glyphs and excludes the key");
        }
        auto it=std::ranges::find(rows,label,&Block::ja);
        auto fOwner=load5(id);
        const auto& f=*fOwner;
        OwnedFrame layer(f.w,f.h);
        bool ok=it!=rows.end();
        if(ok){
            it->ko=label==L"被ダメアップ"?L"받는 피해 증가":label==L"バリア"?L"배리어":
                   label==L"スピードアップ"?L"속도 증가":L"단일 공격";
            auto r=it->box;
            Rect glyphs{r.x+6,r.y+7,r.w-12,r.h-14};
            ok=it->battleBanner && draw(layer,f,{*it},cfg) && within(layer,left,3840) &&
               coveredGlyphs(f,layer,glyphs);
        }
        test(ok,L"V5 no alpha over leading element / "+id);
    }
    replay5(engine);
}
}
