#include "tests.h"
#include "plate_projection.h"

namespace md {
namespace {
Frame load6(const Path& base,const Str& key){
    if(key.starts_with(L"@")){
        auto f=Frame::load(root/L"qa"/(key.substr(1)+L".png"));
        require(f.w==3840 && f.h==2160,"Expected native V6 boundary frame");
        return f;
    }
    auto folder=base/(L"v6_"+key.substr(0,1))/L"keyframes";
    for(auto& entry:fs::directory_iterator(folder)){
        auto path=entry.path();
        if(path.extension()!=L".png" || !path.stem().wstring().starts_with(key.substr(1)))continue;
        auto image=Frame::load(path);
        require(image.w==3840 && image.h==2160,"Expected native 4K V6 frame");
        return image;
    }
    throw std::runtime_error(utf(L"Missing V6 frame "+key));
}

}

// Exact area averaging avoids sampling a lucky pixel on thin HUD rules.
Frame scaled6(const Frame& f,int width,int height){
    Frame dst(width,height?height:width*9/16);
    for(int j=0;j<dst.h;++j)for(int i=0;i<dst.w;++i){
        int left=i*f.w,right=left+f.w,top=j*f.h,bottom=top+f.h;
        uint64_t sum[3]{};
        for(int y=top/dst.h;y*dst.h<bottom;++y){
            int dy=std::min(bottom,(y+1)*dst.h)-std::max(top,y*dst.h);
            for(int x=left/dst.w;x*dst.w<right;++x){
                int dx=std::min(right,(x+1)*dst.w)-std::max(left,x*dst.w);
                auto px=f.pixels()[size_t(y)*f.w+x];
                for(int c=0;c<3;++c)sum[c]+=uint64_t(dx*dy)*((px>>(8*c))&255);
            }
        }
        auto& px=dst.data[size_t(j)*dst.w+i];
        int weight=f.w*f.h;
        px=0xff000000u;
        for(int c=0;c<3;++c)px|=UINT32((sum[c]+weight/2)/weight)<<(8*c);
    }
    return dst;
}
namespace {
bool hasLimit(const Blocks& rows){
    return std::ranges::any_of(rows,[](const Block& b){return b.ja==L"限界突破" && b.ko==L"한계 돌파";});
}
void primeMenu(ScanState& state,const Frame& f,const Blocks& rows){
    state.reset();
    auto v=f.rect();
    bool skip=false;
    state.screen=f.hash(v,false);
    state.observeUi(f,v,state.screen,Clock::now(),false,skip);
    state.ui.begin(f,state.screen,rows);
    state.ui.published(rows);
    state.initialized=state.showingUi=true;
    state.automatic={};
}
bool menuTick(ScanState& state,const Frame& f){
    auto v=f.rect();
    bool skip=false;
    auto hash=f.hash(v,false);
    bool changed=state.observeUi(f,v,hash,Clock::now(),false,skip);
    bool hard=state.discontinuity(f,hash,false);
    state.screen=hash;
    if(changed || hard)state.scheduleRefresh(Clock::now(),hard,state.ui.newModal(f));
    return hard;
}

// Exercise non-integral scaling and the exact intermediate sizes where
// horizontal kana strokes can resemble the two stars.
constexpr int replayWidths[]{320,336,352,368,384,400,416,448,464,480,512,544,560,576,640,
                             720,800,864,960,1152,1280,1600,1920,2560,3840};

void auditProjectionBounds(TestSuite& suite){
    for(int width:{320,352,400}){
        Frame f(width,width*9/16);
        auto v=f.rect(),band=suite.cfg.regions[0].pixels(v);
        int cy=band.y+band.h/2,mid=width/2;
        auto dx=[&](int n){return MulDiv(n,width,3840);};
        int d=dx(880),outer=d+dx(115),radius=std::max(dx(1000),outer+1)+2;
        auto row=f.data.data()+size_t(cy)*width+mid;
        // A pair at the search limit forces both beyond-loop probes,
        // including the formerly negative index on the left.
        for(int side:{-1,1}){
            auto mark=[&](int x,UINT32 value){row[side>0?x:-1-x]=0xff000000u|value*0x010101u;};
            mark(d,180);
            mark(d-dx(80),120);
            mark(d+dx(50),115);
            mark(outer,side>0?30:20);
            mark(radius-1,side>0?70:60);
        }
        PlateProjection profile(f,v,cy);
        auto plate=f.plateInterior(v,band);
        suite.test(profile.peak(-1,outer)==20 && profile.peak(1,outer)==30 &&
                   profile.peak(-1,INT_MAX)==60 && profile.peak(1,INT_MAX)==70 &&
                   profile.peak(-1,INT_MIN)==70 && profile.peak(1,INT_MIN)==60 &&
                   plate.w==2*(d-dx(32)),L"V6 checked projection boundaries "+std::to_wstring(width));
    }
}

void auditLatinPlate(TestSuite& suite,const Frame& f,const Config& layout,const Str& key){
    bool aq=key!=L"@1316";
    auto v=f.rect(),band=layout.regions[0].pixels(v);
    Str name=aq?L"A-Q":L"milt";
    auto detected=aq?hudBox(v,1840,1484,2000,1560):hudBox(v,1859,1489,1981,1556);
    auto crop=speakerCrop(f,v,band),caption=speakerCaption(f,v,detected,name);
    // Native glyph and star bounds are independent of the peak detector.
    // The inner tips start at offsets 102 (A-Q) and 96 (milt).
    int mid=v.w/2,tip=(aq?102:96)*v.w/3840;
    int glyph=MulDiv(aq?61:56,v.w,3840);
    Frame layer(f.w,f.h);
    bool ok=draw(layer,f,{{0,detected,name,name,{detected}}},layout,v);
    int painted=0;
    for(int y=band.y;y<band.bottom();++y)for(int x=0;x<v.w;++x){
        if(!layer.data[size_t(y)*v.w+x])continue;
        ++painted;
        ok&=x>=mid-tip && x<mid+tip && x>=caption.x && x<caption.right();
    }
    int expected=MulDiv(aq?91:85,v.w,3840);
    int tolerance=std::max(1,MulDiv(6,v.w,3840));
    suite.test(ok && painted>0 && caption.w>=2*glyph && caption.w<=2*tip &&
               abs(caption.w/2-expected)<=tolerance && abs(crop.w/2-expected)<=tolerance &&
               crop.w<=2*tip,L"V6 Latin glyphs inside untouched stars "+key+L" / "+
               std::to_wstring(v.w)+L" / "+std::to_wstring(caption.w)+L" crop "+std::to_wstring(crop.w));
}
void auditPlates(TestSuite& suite,const Path& base){
    for(auto [key,name,half]:std::initializer_list<std::tuple<Str,Str,int>>{
        {L"c2746",L"アキナ・アビオラ・アジューニカ",626},{L"c2729",L"エリュー・アリアドネ・ミクニ",586},
        {L"d37370",L"エリュー・アリアドネ・ミクニ",586},{L"a01230",L"鹿目まどか",230}}){
        auto original=load6(base,key);
        for(int width:replayWidths){
            auto f=scaled6(original,width);
            auto v=f.rect(),band=suite.cfg.regions[0].pixels(v);
            auto plate=f.plateInterior(v,band),crop=speakerCrop(f,v,band);
            auto rendered=speakerCaption(f,v,band,name);
            int expected=MulDiv(half,width,3840);
            int tolerance=std::max(2,MulDiv(16,width,3840));
            suite.test(plate.w>0 && abs(plate.w/2-expected)<=tolerance &&
                       crop==plate && rendered==plate && abs(plate.x+plate.right()-width)<=1,
                       L"V6 outer stars bracket glyphs "+key+L" / "+std::to_wstring(width)+L" / "+std::to_wstring(plate.w));
        }
    }
    for(Str key:{L"b13220",L"c2190",L"@1316",L"f5263"}){
        if(key==L"@1316" && !suite.hasFixture(suite.dir/L"1316.png"))continue;
        auto original=load6(base,key);
        bool shifted=key!=L"f5263";
        auto expected=shifted?GuideLayout::ShortStory:GuideLayout::Story;
        for(int width:replayWidths){
            auto f=scaled6(original,width);
            auto v=f.rect();
            auto layout=storyLayout(suite.cfg,f,v);
            auto target=suite.cfg.layout(shifted);
            if(shifted)auditLatinPlate(suite,f,layout,key);
            suite.test(f.cinema(v)==shifted && guideLayout(f,v)==expected && !layout.subtitles &&
                       layout.regions[0].pixels(v)==target.regions[0].pixels(v) &&
                       layout.regions[1].pixels(v)==target.regions[1].pixels(v),
                       L"V6 keyboard and plate position "+key+L" / "+std::to_wstring(width));
        }
    }
    auto f=scaled6(load6(base,L"a01230"),320);
    Config bilingual;
    bilingual.original=true;
    for(int h:{3,4}){
        Rect r{141,137-h/2,38,h};
        Block name{0,r,L"鹿目まどか",L"카나메 마도카",{r}};
        Frame layer(f.w,f.h),single(f.w,f.h);
        suite.test(draw(layer,f,{name},bilingual) && draw(single,f,{name},Config{}) &&
                   layer.data==single.data && std::ranges::any_of(layer.data,[](UINT32 px){return px!=0;}),
                   L"V6 tiny speaker falls back to Korean only "+std::to_wstring(h));
    }
}
void auditNoticeEdges(TestSuite& suite,const Path& base){
    for(Str key:{L"d34520",L"c2392",L"e119100"}){
        auto original=load6(base,key);
        bool notice=key!=L"d34520";
        for(int width:replayWidths){
            auto f=scaled6(original,width);
            auto front=foreground(f,f.rect());
            suite.test(front.toast==notice,L"V6 coherent notice edges "+key+L" / "+std::to_wstring(width));
        }
    }
}
void auditRuby(TestSuite& suite,const Frame& f,Blocks rows,const Str& key){
    bool event=key.starts_with(L"d32660");
    auto body=std::ranges::find(rows,1,&Block::kind);
    Frame layer(f.w,f.h);
    int total=0,covered=0;
    bool ok=body!=rows.end() && !body->ruby.empty();
    if(ok){
        body->ko=event?L"이름하여…\n의상 전이! 짜잔!":L"2225년\n8월 31일\n10:32\n옛 수도";
        ok=draw(layer,f,{*body},storyLayout(suite.cfg,f,f.rect()));
        // Independent bounds measured in the native frame, outside
        // the ordinary text boxes. Require opacity over actual strokes.
        Rect ruby=event?Rect{1280,1864,660,42}:Rect{1718,1234,408,42};
        for(int y=ruby.y;y<ruby.bottom();++y)for(int x=ruby.x;x<ruby.right();++x){
            size_t i=size_t(y)*f.w+x;
            if(luminance(f.pixels()[i])<200)continue;
            ++total;
            covered+=(layer.data[i]>>24)>=220;
        }
    }
    suite.test(ok && total>1000 && (event?covered==total:covered*100>=total*98),
               L"V6 ruby mask "+key+L" / "+std::to_wstring(covered)+L" of "+std::to_wstring(total));
}
void auditSmallViews(TestSuite& suite,const Path& base){
    auto jump=load6(base,L"e128160"),land=load6(base,L"e128190"),rank=load6(base,L"e131160");
    auto plate=load6(base,L"c2746"),story=load6(base,L"a01570");
    for(int w:{320,352,400,416,640,960}){
        auto a=scaled6(jump,w),b=scaled6(land,w),r=scaled6(rank,w),p=scaled6(plate,w);
        Rect v=a.rect();
        auto width=std::to_wstring(w);
        auto label=hudBox(v,1701,552,2235,663);
        ScanState state;
        primeMenu(state,a,{{3,label,L"オープンヴェイス",L"오픈 베이스"}});
        suite.test(foreground(a,v).reward==RewardPanel::None && foreground(b,v).reward==RewardPanel::None &&
                   !menuTick(state,b) && !menuTick(state,a) && !state.ui.replaced,
                   L"V6 reduced shop grid stays stable "+width);
        Blocks empty;
        finishUi(r,v,empty,false);
        bool stats=std::ranges::any_of(empty,[](const Block& row){
            return row.ja==L"攻撃力" || row.ja==L"防御力";
        });
        suite.test(!hasLimit(empty) && !stats,
                   L"V6 rank without positive OCR "+width);
        auto interior=p.plateInterior(v,suite.cfg.regions[0].pixels(v));
        suite.test(interior.w>w*29/100 && interior.w<w*35/100,L"V6 scaled long plate "+width+L" / "+std::to_wstring(interior.w));
        auto reduced=scaled6(story,w);
        Config bilingual;
        bilingual.original=true;
        bilingual.regions[1].x=.31;
        bilingual.regions[1].w=.38;
        auto body=hudBox(v,1300,1750,2540,1990),line=hudBox(v,1300,1750,2540,1840);
        auto name=hudBox(v,1770,1600,2070,1700);
        Frame layer(v.w,v.h);
        suite.test(draw(layer,reduced,{{0,name,L"巴マミ",L"토모에 마미"},
                   {1,body,L"無理してカッコつけてるだけで\n怖くても、つらくても",L"그냥 무리해서 폼 잡는 것뿐이야\n무섭고 힘들어도",{line}}},bilingual,v) &&
                   std::ranges::any_of(layer.data,[](UINT32 pixel){return luminance(pixel)>215;}),
                   L"V6 narrow wrapped bilingual typography "+width);
    }
    for(auto [enter,hold,fade,clear]:std::initializer_list<std::tuple<Str,Str,Str,Str>>{
        {L"c2391.600",L"c2392",L"c2393.600",L"c2395"},
        {L"e119095",L"e119100",L"e119153",L"e119172"}}){
        auto a=load6(base,enter),b=load6(base,hold),c=load6(base,fade),d=load6(base,clear);
        for(int w:{320,400,640}){
            auto first=scaled6(a,w),held=scaled6(b,w),fading=scaled6(c,w),gone=scaled6(d,w);
            auto v=first.rect();
            ScanState state;
            primeMenu(state,gone,{});
            bool entered=menuTick(state,first);
            entered=menuTick(state,held) || entered;
            primeMenu(state,held,{});
            bool retired=menuTick(state,fading);
            retired=menuTick(state,gone) || retired;
            suite.test(entered && foreground(held,v).toast && retired && !foreground(gone,v).toast,
                       L"V6 toast entry, hold, fade, exit "+hold+L" / "+std::to_wstring(w));
        }
    }
}
void auditText(TestSuite& suite){
    for(auto [input,expected]:std::initializer_list<std::pair<Str,Str>>{
        {L"ィベントの切替",L"イベントの切替"},{L"ィべントの切替",L"イベントの切替"},
        {L"クェストRankは",L"クエストRankは"},{L"クェエストRankは",L"クエストRankは"},
        {L"Lv. 1|消費SP1",L"Lv.1 | 消費SP 1"},{L"Lv.１|消費SP1",L"Lv.1 | 消費SP 1"},
        {L"Episode1l",L"Episode11"},{L"Episode1I",L"Episode11"},{L"EpisodeI",L"Episode1"},
        {L"Episodel",L"Episode1"},{L"EpisodeIntro",L"EpisodeIntro"}}){
        auto actual=input;
        repairLabel(actual);
        suite.test(actual==expected,L"V6 Terra-Gold label "+input);
    }
    for(Str s:{L"警告：屈星之了なの記憶",L"第1章 屈星之ちな",L"鳳星そちな map"}){
        repairLabel(s);
        suite.test(s.contains(L"凪星そらな"),L"V6 warning, chapter and map label "+s);
    }
    Str prose=L"面の皮の厚すぎる人、厚すぎる本、面の皮の厚すを確かめる";
    repairDialogue(prose);
    suite.test(prose==L"面の皮の厚すぎる人、厚すぎる本、面の皮の厚さを確かめる",L"V6 preserve valid Japanese adjectives");
    Cache cache(suite.scratch/L"v6-context.json");
    cache.set(L"story|A：A: B",L"A: B");
    cache.set(L"story|A：こんにちは",L"오전 10:30");
    History history;
    Server server(suite.cfg.host);
    Blocks rows{{0,{},L"A",{}},{1,{},L"A: B",{}},{1,{},L"こんにちは",{}}};
    auto ok=translate(rows,server,cache,history,4,[]{return false;});
    suite.test(ok && rows[1].ko==L"A: B" && rows[2].ko==L"오전 10:30" &&
               stripSpeaker(L"A: B",L"A：",L"A: B")==L"A: B" &&
               stripSpeaker(L"A: B",L"",L"こんにちは")==L"A: B",L"V6 never strip cached or original colons");
    Rect v{0,0,3840,2160},a{1690,880,460,85},b{1690,1030,460,85};
    for(Str time:{L":",L"::",L"24:00",L"10:60",L"10:32"}){
        auto text=narration({{1,a,L"旧首都",{}},{1,b,time,{}}},v);
        suite.test(text.size()==1 && text[0].ja.contains(time)==(time==L"10:32") &&
                   narration({{1,a,time,{}},{1,b,time,{}}},v).empty(),L"V6 validated time "+time);
    }
}

bool contains6(const Blocks& rows,std::wstring_view text){
    return std::ranges::any_of(rows,[&](const Block& row){return row.ja.contains(text);});
}
// The six card anchors are measured from the native slot dividers, not
// from the OCR rectangles. Duplicate products must stay in their own cell.
struct ShopCell {
    int x,y;
    const wchar_t* name;
    const wchar_t* count;
    const wchar_t* korean;
};
constexpr ShopCell shopCells[]{
    {1968,596,L"オープンヴェイス",L"残り12回",L"남은 횟수 12회"},
    {2706,596,L"エンハンスグロウ",L"残り200回",L"남은 횟수 200회"},
    {3446,596,L"エンハンスグロウ",L"残り100回",L"남은 횟수 100회"},
    {1968,1500,L"エンハンスグロウ",L"残り100回",L"남은 횟수 100회"},
    {2706,1500,L"プリズムストーン",L"残り1000回",L"남은 횟수 1000회"},
    {3446,1500,L"プリズムストーン",L"残り400回",L"남은 횟수 400회"}
};

Rect glyphBounds(const Frame& layer,Rect box,bool count){
    int left=box.right(),top=box.bottom(),right=box.x,bottom=box.y;
    for(int y=box.y;y<box.bottom();++y)for(int x=box.x;x<box.right();++x){
        auto px=layer.pixels()[size_t(y)*layer.w+x];
        // The six count labels use champagne ink on the dark inventory grid.
        if(count ? px!=0xfff2e0a8 : (px!=0xfff6f7fb && px!=0xff1c1e26))continue;
        left=std::min(x,left);right=std::max(x+1,right);
        top=std::min(y,top);bottom=std::max(y+1,bottom);
    }
    return {left,top,right-left,bottom-top};
}

struct ShopReplay {
    std::array<Rect,12> initial{},ink{};
    int badFrames=0,publications=0;
    void check(const Frame& f,const Blocks& visible,const Config& cfg,int index,bool changed,Str& log){
        // A published layer stays on screen until the next replacement.
        // Render each replacement, and check every visible slot every tick.
        Frame layer;
        if(changed || !publications){
            layer=Frame(f.w,f.h);
            Blocks grid;
            for(auto& b:visible)if(inside(b.box,{1610,505,2230,1160}) && !b.ko.empty())grid.push_back(b);
            if(!draw(layer,f,grid,cfg)){++badFrames;return;}
            ++publications;
        }
        bool valid=true;
        size_t slot=0;
        for(auto& cell:shopCells)for(bool count:{false,true}){
            int x=cell.x,y=cell.y+(count?124:0);
            auto within=[&](const Block& b){return inside(b.box,{x-325,y-60,650,120});};
            auto it=std::ranges::find_if(visible,within);
            if(it==visible.end() || std::ranges::count_if(visible,within)!=1){
                valid=false;
                ++slot;
                continue;
            }
            const auto& b=*it;
            auto r=b.box;
            if(layer.w)ink[slot]=glyphBounds(layer,r,count);
            auto g=ink[slot];
            if(!initial[slot].w)initial[slot]=g;
            bool ok=b.ja==(count?cell.count:cell.name) && !b.ko.empty() &&
                    (!count || b.ko==cell.korean) && b.lines.size()==1 && b.lines[0]==r &&
                    b.singleLine && r.x+r.w/2==x && r.y+r.h/2==y && r.h==(count?62:84) &&
                    r.w==(count?360:552) && g.w>90 && g.h>18 && g.h<=r.h &&
                    abs(g.y+g.h/2-y)<9 && g==initial[slot];
            if(!ok && !badFrames)log+=L"\nslot "+std::to_wstring(slot)+L" "+b.ja+L" "+b.ko+
                L" glyphs "+std::to_wstring(g.x)+L","+std::to_wstring(g.y)+L" "+
                std::to_wstring(g.w)+L"x"+std::to_wstring(g.h);
            valid&=ok;
            ++slot;
        }
        if(!valid){++badFrames;log+=L" grid@"+std::to_wstring(index);}
    }
};

// Replay real captures on the source clock. OCR is synchronous here so
// publication and retirement can be checked on every frame, including
// the first full-menu scan after the toast rails disappear.
void replayMenu(TestSuite& suite,Ocr& engine,const Str& tier,bool shop){
    const Str cut=shop?L"C07":L"C04c";
    const int count=shop?180:120;
    const auto id=cut+L" "+tier;
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    ScanState state;
    Blocks visible;
    int missing=0,held=0,stale=0,filtered=0,headingErrors=0;
    ShopReplay grid;
    Str log;
    bool allFull=true;
    auto unlock=[](const Block& b){return b.ja.contains(L"解放") || b.ja.contains(L"されました");};
    for(int i=shop?-1:0;i<count;++i){
        auto frame=load6({},i<0?Str(L"@4269"):L"@v6-"+cut+L"/"+std::to_wstring(i));
        auto v=frame.rect();
        auto now=Clock::time_point{}+10s+std::chrono::milliseconds(i<0?-1000:i*1000/30);
        auto hash=frame.hash(v,false);
        auto scene=router.classify(frame,v);
        bool switched=state.selectRoute(scene,router.provisional(),false);
        allFull&=state.route==ScanRoute::Full;
        bool skip=false;
        bool panel=state.observePanel(frame,frame.speechPanel(v));
        bool visual=state.observeUi(frame,v,hash,now,panel,skip);
        bool changed=false;
        bool hard=switched || (state.showingUi && state.discontinuity(frame,hash,false));
        bool modal=state.showingUi && state.ui.newModal(frame);
        if(!hard && state.showingUi){
            if(auto kept=state.ui.retireChanged()){
                visible=*kept;
                changed=true;
                state.showingUi=!visible.empty();
            }
        }
        bool first=!state.initialized;
        if((first || hard || visual || modal) && state.scheduleRefresh(now,hard,modal || state.front.toast)){
            visible.clear();
            changed=true;
            state.showingUi=false;
            state.ui={};
        }
        state.screen=hash;
        state.initialized=true;
        // Include the production demo refreshes as well as timer-driven scans.
        bool recorded=shop?(i==46 || i==73 || i==100 || i==127):i==82;
        if(first || state.uiDue(now) || recorded){
            changed=true;
            state.automatic.pending=false;
            state.automatic.lastStarted=now;
            auto rows=engine.scan(frame,v,suite.cfg,true).value();
            bool fragment=std::ranges::any_of(rows,unlock);
            state.filterFadingNotice(rows,v,now);
            if(state.showingUi)state.ui.stabilizeExchangeHeading(frame,v,rows);
            filtered+=fragment && !std::ranges::any_of(rows,unlock);
            log+=L"\nscan "+std::to_wstring(i);
            for(auto& b:rows){
                log+=L" | "+b.ja;
                b.ko=glossaryLabel(b.ja);
                if(shop)for(auto& cell:shopCells)if(b.ja==cell.count)b.ko=cell.korean;
                if(unlock(b))b.ko=L"배틀과 스토리가 해금되었습니다.";
            }
            if(rows.empty()){
                if(state.clearAfterScan(true,now))visible.clear();
            }else{
                UiAttempt attempt;
                attempt.candidate.begin(frame,hash,rows);
                attempt.commit(state);
                state.ui.published(rows);
                visible=rows;
            }
        }
        if(i<0)continue;
        if(shop){
            grid.check(frame,visible,suite.cfg,i,changed,log);
            headingErrors+=std::ranges::count(visible,L"ボクとあの子の火星ぶらり旅イベント交換所",&Block::ja)!=1;
            bool present=std::ranges::any_of(visible,[&](const Block& b){
                return b.ko==L"인핸스 글로우" && inside(b.box,hudBox(v,1620,1400,2330,1572));
            });
            if(!present){++missing;log+=L" missing@"+std::to_wstring(i);}
        }else{
            bool shown=std::ranges::any_of(visible,unlock);
            held+=shown && state.front.toast;
            stale+=shown && i>=96;
        }
    }
    saveFile(suite.scratch/(L"replay-"+id+L".txt"),log);
    suite.test(allFull,L"V6 continuous automatic menu route "+id);
    if(shop){
        suite.test(!missing,L"V6 lower-left product "+id+L" dropouts "+std::to_wstring(missing)+L"/180");
        suite.test(!headingErrors,L"V6 stable Exchange heading "+id+L" invalid "+std::to_wstring(headingErrors)+L"/180");
        suite.test(grid.publications>=5 && !grid.badFrames,L"V6 all 12 shop labels and rendered bounds "+id+
                   L" invalid "+std::to_wstring(grid.badFrames)+L"/180");
    }
    else suite.test(held>30 && filtered && !stale && contains6(visible,L"イベント"),
                    L"V6 unlock "+id+L" stale "+std::to_wstring(stale)+L"/24, filtered "+std::to_wstring(filtered));
}

bool eventCounters(const Frame& frame,const Blocks& rows,const Config& cfg){
    Blocks captions;
    for(auto b:rows)if(b.ja==L"ボーナス" || b.ja==L"ボーナス 160%"){
        b.ko=b.ja.ends_with(L'%')?L"보너스 160%":L"보너스";
        captions.push_back(b);
    }
    if(captions.size()!=3 || std::ranges::count(captions,L"ボーナス 160%",&Block::ja)!=1)return false;
    Frame layer(frame.w,frame.h);
    if(!draw(layer,frame,captions,cfg))return false;
    for(int x:{538,1474,3346})for(int y=1940;y<2020;++y)for(int i=x;i<x+62;++i)
        if(layer.data[size_t(y)*layer.w+i]>>24)return false;
    return true;
}
bool creamFill(const Frame& f,const Block& b,const Config& cfg){
    Frame layer(f.w,f.h);
    if(!draw(layer,f,{b},cfg))return false;
    int cream=0,total=0;
    for(auto r:b.lines)for(int y=r.y;y<r.bottom();y+=2)for(int x=r.x;x<r.right();x+=2){
        auto p=layer.data[size_t(y)*f.w+x];
        ++total;
        cream+=(p>>24)>220 && luminance(p)>185 && (p>>16&255)>(p&255);
    }
    return total>500 && cream*100>total*60;
}
bool alignedLines(const Frame& f,Block row,const Config& cfg,bool centered){
    row.ko=L"그냥 무리해서 폼 잡는 것뿐이야\n무섭고 힘들어도";
    Frame layer(f.w,f.h);
    if(!draw(layer,f,{row},cfg))return false;
    int left[]{f.w,f.w},right[]{0,0};
    auto region=cfg.regions[1].pixels(f.rect());
    for(int y=region.y;y<region.bottom();++y)for(int x=region.x;x<region.right();++x){
        auto px=layer.data[size_t(y)*f.w+x];
        if(luminance(px)<230 || (px>>24)<240)continue;
        int line=y>=row.box.y+row.box.h/2;
        left[line]=std::min(left[line],x);
        right[line]=std::max(right[line],x);
    }
    return right[1]>left[1] && abs(left[0]+right[0]-f.w)<40 &&
        (centered?abs(left[1]+right[1]-f.w)<40:abs(left[0]-left[1])<18);
}
void auditMenuTransitions(TestSuite& suite,const auto& load,const auto& scan){
    using enum ScanRoute;
    const auto& dir=suite.dir;
    if(suite.hasFixture(dir/L"3631.8.png")){
        for(auto sequence:{std::vector<Str>{L"@3232.7",L"@3232.8",L"@3232.9",L"@3233"},
                           std::vector<Str>{L"@3631.4",L"@3631.5",L"@3631.6",L"@3631.7",L"@3631.8"}}){
            auto f=load(sequence.front());
            auto rows=scan(f,sequence.front(),Dialogue);
            ScanState state;
            state.display.layer=rows;
            state.display.displayed=StoryDisplay::identity(rows);
            state.display.rememberInk(f,f.rect());
            bool present=std::ranges::find(rows,4,&Block::kind)!=rows.end();
            bool retired=false;
            auto t=Clock::now();
            for(auto& key:sequence){
                auto next=load(key);
                auto v=next.rect();
                state.observeStory(storyHashes(next,v,storyLayout(suite.cfg,next,v)),t,false);
                state.display.rememberInk(next,v);
                retired|=state.display.retireTitle(next);
                if(key==sequence.front())present&=!retired;
                t+=100ms;
            }
            auto g=load(sequence.back());
            auto after=scan(g,sequence.back(),Dialogue);
            suite.test(present && retired && std::ranges::find(after,4,&Block::kind)==after.end() &&
                 std::ranges::find(state.display.layer,1,&Block::kind)!=state.display.layer.end(),
                 L"V6 bright title retires independently "+sequence.front());
        }
        for(Str key:{L"@4368",L"@4368.3"}){
            auto f=load(key);
            auto rows=scan(f,key,Full);
            Blocks empty;
            finishUi(f,f.rect(),empty,false);
            suite.test(!hasLimit(rows) && !hasLimit(empty) && !contains6(rows,L"防御力"),
                 L"V6 Rank UP before close icon "+key);
        }
        auto grid=load(L"e128190"),scroll=load(L"@4283.4"),settled=load(L"@4285"),exit=load(L"@4298");
        auto rows=scan(grid,L"e128190",Full);
        for(auto& row:rows){
            row.ko=glossaryLabel(row.ja);
            if(row.ja==L"ヘルプ")row.ko=L"도움말";
            if(row.ja==L"戻る")row.ko=L"돌아가기";
        }
        UiAttempt manual;
        ScanState request;
        auto view=grid.rect();
        request.screen=grid.hash(view,false);
        manual.candidate.begin(grid,request.screen,rows);
        auto phase=UiPhase::manualRequest;
        auto stable=manual.candidate.stale(grid,request.screen,phase);
        auto movedHash=scroll.hash(view,false);
        bool stale=manual.candidate.stale(scroll,movedHash,phase);
        bool interrupted=request.discontinuity(scroll,movedHash,false,phase,&manual.candidate);
        if(!stale && !interrupted)manual.commit(request);
        suite.test(!stable && stale && !manual.published && !request.showingUi,
             L"V6 manual exchange translation cannot publish a scrolled grid");
        // One product moves while the header, footer and other controls
        // stay put. Use pixels from the real scroll at that cell only.
        Blocks subset;
        for(auto& row:rows)if(row.ja==L"交換所" || row.ja==L"まとめて交換" || row.ja==L"ヘルプ" ||
                              row.ja==L"戻る" || row.ja==L"プリズムストーン")subset.push_back(row);
        auto item=std::ranges::find(subset,L"プリズムストーン",&Block::ja);
        bool pruned=false;
        if(item!=subset.end()){
            auto moved=grid;
            auto area=item->box;
            for(int y=area.y;y<area.bottom();++y){
                auto offset=size_t(y)*grid.w+area.x;
                std::copy_n(scroll.data.begin()+offset,area.w,moved.data.begin()+offset);
            }
            ScanState partial;
            primeMenu(partial,grid,subset);
            bool hard=menuTick(partial,moved);
            auto stableRows=partial.ui.retireChanged();
            pruned=!hard && stableRows && contains6(*stableRows,L"交換所") &&
                   contains6(*stableRows,L"まとめて交換") && stableRows->size()+1==subset.size() &&
                   std::ranges::count(*stableRows,L"プリズムストーン",&Block::ja)==1 &&
                   std::ranges::none_of(*stableRows,[&](const Block& b){return inside(b.box,area);});
        }
        suite.test(pruned,L"V6 one changed product is retired before replacement");
        ScanState state;
        primeMenu(state,grid,rows);
        bool refresh=menuTick(state,scroll);
        auto kept=state.ui.retireChanged();
        suite.test(state.automatic.pending && (refresh || (kept && !contains6(*kept,L"オープンヴェイス"))),
             L"V6 exchange scroll retires obsolete items");
        auto fresh=scan(settled,L"@4285",Full);
        primeMenu(state,settled,fresh);
        menuTick(state,exit);
        suite.test(state.automatic.pending && !state.holdingMenu,L"V6 exchange exit refreshes grid");
    }
    if(suite.hasFixture(dir/L"shop-1072.4.png")){
        auto grid=load(L"@shop-1071"),modal=load(L"@shop-1072.4"),exit=load(L"@shop-1077");
        ScanState state;
        primeMenu(state,grid,scan(grid,L"@shop-1071",Full));
        bool entered=menuTick(state,modal);
        primeMenu(state,modal,scan(modal,L"@shop-1072.4",Full));
        suite.test(entered && foreground(modal,modal.rect()).close && menuTick(state,exit),
             L"V6 exchange confirmation immediately clears old layer on entry and exit");
    }
}
void auditModels(TestSuite& suite,Ocr& engine,const auto& load,const auto& scan){
    using enum ScanRoute;
    const auto& dir=suite.dir;
    auto backend=engine.requested,model=engine.requestedModel;
    for(Str tier:{L"5s",L"v6m"}){
        engine.prepare(backend,root/L"ocr_gpu",tier);
        suite.soak(engine,tier);
        auto f=load(L"f5663");
        auto rows=scan(f,L"f5663-"+tier,Dialogue);
        suite.test(engine.tier==(tier==L"5s"?L"5S":L"v6M") && !rows.empty() && rows.front().kind==0 &&
             rows.front().ja==L"凪星そらな",L"V6 real Sorana model comparison "+tier);
        for(Str key:{L"c2379",L"e130350"}){
            auto event=load(key);
            auto cards=scan(event,key+L"-"+tier,Full);
            suite.test(eventCounters(event,cards,suite.cfg),L"V6 exact counters and untouched icons "+key+L" "+tier);
            suite.test(std::ranges::find(cards,L"イベントの切替",&Block::ja)!=cards.end(),L"V6 complete event footer "+key+L" "+tier);
        }
        auto rank=scan(load(L"e131160"),L"e131160-"+tier,Full);
        suite.test(contains6(rank,L"クエストRankは") && !contains6(rank,L"クェ"),L"V6 rank description "+tier);
        auto ruby=load(L"d32660");
        auto body=scan(ruby,L"d32660-"+tier,Dialogue);
        suite.test(body.size()==2 && body.back().lines.size()==2 &&
             body.back().ja==L"名づけて…\n擬像遷移！どど～ん！",L"V6 exact dialogue without reading "+tier);
        auditRuby(suite,ruby,body,L"d32660-"+tier);
        if(!fs::exists(dir/L"5396.png")){suite.recordSkip(L"V6 demo boundary frames");continue;}
        auto movie=scan(load(L"@5396"),L"@5396-"+tier,Dialogue);
        suite.test(movie.size()==1 && movie.front().ja==L"これまで人類が経験したことがないほどの絶望が生まれるだろうね",
             L"V6 complete long movie subtitle "+tier);
        for(auto [start,gap,next,end,number]:std::initializer_list<std::tuple<Str,Str,Str,Str,Str>>{
            {L"a05195",L"@520.6",L"@521.5",L"a05222",L"11"},
            {L"d32300",L"@3230.7",L"@3232",L"@3233",L"2"},
            {L"c2701",L"@2702",L"@2702",L"c2704",L"1"}}){
            auto first=load(start),middle=load(gap),last=load(next);
            auto shown=scan(first,start+L"-"+tier,Dialogue);
            auto title=std::ranges::find(shown,4,&Block::kind);
            auto expected=(number==L"11"?L"이제 아무것도 두렵지 않아 Episode":L"나와 그 아이의 화성 산책 여행 Episode")+number;
            bool valid=title!=shown.end() && title->ja.ends_with(L"Episode"+number) && contains6(shown,L"Episode") &&
                       std::ranges::find(shown,1,&Block::kind)!=shown.end();
            if(title!=shown.end())title->ko=expected;
            auto now=Clock::now();
            ScanState state;
            auto& display=state.display;
            display.commit(StoryDisplay::identity(shown),now);
            display.setLayer(shown,first.film(first.rect()),first.cinema(first.rect()));
            display.rememberInk(first,first.rect());
            bool changed=state.retireLine(middle,now+40ms);
            Blocks replacement;
            display.preserveTitle(last,replacement);
            suite.test(valid && changed && display.layer.size()==1 && display.layer.front().ko==expected &&
                 replacement.size()==1 && replacement.front().ko==expected && display.retireTitle(load(end)) &&
                 display.layer.empty(),L"V6 independent title through handoff and fade "+start+L" "+tier);
        }
        suite.replayStory6(engine,tier);
        if(fs::exists(dir/L"v6-C07/179.png") && fs::exists(dir/L"v6-C04c/119.png")){
            replayMenu(suite,engine,tier,false);
            replayMenu(suite,engine,tier,true);
        }else suite.recordSkip(L"V6 sequential frames / tools/extract_v6_fixtures.ps1");
    }
    engine.prepare(backend,root/L"ocr_gpu",model);
}
}
void TestSuite::video6(Ocr& engine){
    auto base=root.parent_path().parent_path()/L"madodra-scene-cls/scratch";
    if(!fs::exists(base/L"v6_a/keyframes"))base=root.parent_path()/L"madodra-scene-cls/scratch";
    if(!fs::exists(base/L"v6_a/keyframes")){recordSkip(L"V6 native keyframes unavailable");return;}
    SceneRouter router;
    router.open(root/L"ocr_gpu");
    bool extra=fs::exists(dir/L"125.4.png") && fs::exists(dir/L"1229.5.png") &&
               fs::exists(dir/L"1498.png") && fs::exists(dir/L"1507.png") && fs::exists(dir/L"4392.png");
    if(!extra)recordSkip(L"V6 additional boundary frames / tools/extract_v6_fixtures.ps1");
    auto load=[&](Str key){return load6(base,key);};
    auto scan=[&](const Frame& f,Str key,ScanRoute expected){
        auto v=f.rect();
        router.reset();
        auto route=routeFor(router.classify(f,v));
        test(route==expected,L"V6 automatic route "+key);
        if(route==ScanRoute::Pause)return Blocks{};
        auto rows=engine.scan(f,v,storyLayout(cfg,f,v),route!=ScanRoute::Dialogue,route==ScanRoute::Skills).value();
        Str log=key+L" route="+std::to_wstring(int(route));
        for(auto& b:rows)log+=L" | "+std::to_wstring(b.kind)+L" "+b.ja+L" "+std::to_wstring(b.box.x)+L" "+std::to_wstring(b.box.w);
        for(auto& b:rows)for(auto r:b.lines)
            log+=L" ["+std::to_wstring(r.x)+L","+std::to_wstring(r.y)+L","+std::to_wstring(r.w)+L","+std::to_wstring(r.h)+L"]";
        for(auto& b:rows)for(auto r:b.ruby)
            log+=L" ruby["+std::to_wstring(r.x)+L","+std::to_wstring(r.y)+L","+std::to_wstring(r.w)+L","+std::to_wstring(r.h)+L"]";
        saveFile(scratch/(L"v6-"+key+L".txt"),log);
        return rows;
    };
    using enum ScanRoute;
    for(auto [key,translation]:std::initializer_list<std::pair<Str,Str>>{
        {L"a00480",L"A-Q와 얘기하면\n불안하지 않아도 돼"},
        {L"a04650",L"빨리 기억의 빛을 얻고 싶어\n갑자기 할 수 있을 것 같아!"},
        {L"b12986",L"응, 알았어"},{L"c2080",L"응, 알았어"},
        {L"e142320",L"마법소녀의 소원은\n자신을 위한 게 아니어도 돼?"}}){
        auto f=load(key);
        auto rows=scan(f,key,Map);
        auto panel=f.speechPanel(f.rect());
        auto it=std::ranges::find_if(rows,[&](auto& b){return inside(b.box,panel);});
        if(it!=rows.end())it->ko=translation;
        test(panel.x<1300 && it!=rows.end() && creamFill(f,*it,cfg),L"V6 cream bubble pixels "+key);
    }
    for(Str key:{L"a01570",L"a00180"}){
        auto f=load(key);
        auto rows=scan(f,key,Dialogue);
        auto body=std::ranges::find(rows,1,&Block::kind);
        auto layout=storyLayout(cfg,f,f.rect());
        bool centered=key==L"a00180";
        test(body!=rows.end() && body->lines.size()==2 &&
             captionStyle(*body,f,f.rect(),layout)==(centered?TextStyle::Centered:TextStyle::Dialogue) &&
             alignedLines(f,*body,layout,centered),L"V6 regular Korean dialogue margins "+key);
        if(!centered){
            auto guides=storyGuides(f,f.rect(),nullptr);
            test(!guides.empty() && captionStyle(guides.front(),f,f.rect(),layout)==TextStyle::Ui &&
                 rows.front().kind==0 && captionStyle(rows.front(),f,f.rect(),layout)==TextStyle::Speaker,
                 L"V6 regular speaker and semibold key guides");
        }
    }
    for(auto [before,after]:std::initializer_list<std::pair<Str,Str>>{
        {L"a01230",extra?L"@125.4":L"a01570"},{L"a05195",L"a05222"},{L"b13980",L"b14018"}}){
        auto f=load(before),g=load(after);
        auto first=scan(f,before,Dialogue),last=scan(g,after,Dialogue);
        auto a=storyHashes(f,f.rect(),cfg),b=storyHashes(g,g.rect(),cfg);
        auto same=a;
        same[3]=b[3];
        StoryDisplay visible;
        visible.layer=first;
        visible.displayed=StoryDisplay::identity(first);
        visible.rememberInk(f,f.rect());
        test(!visible.retireTitle(f) && visible.retireTitle(g) && different(a,same,true,false) && !different(a,same,false,false) &&
             contains6(first,L"もう何も") && std::ranges::find(last,4,&Block::kind)==last.end(),
             L"V6 title retirement "+before);
    }
    for(Str key:{L"c2379",L"c2395",L"d30340",L"e130350",L"e119172"}){
        auto f=load(key);
        auto rows=scan(f,key,Full);
        auto logo=Roi{.02,.35,.21,.15}.pixels(f.rect());
        bool storyEvent=key!=L"c2379" && key!=L"e130350";
        auto exact=[&](const Str& caption){return std::ranges::find(rows,caption,&Block::ja)!=rows.end();};
        test(exact(L"3章スタート") && exact(L"ストーリーイベント") &&
             (!storyEvent || (exact(L"ボーナス一覧") && exact(L"ボーナス"))),L"V6 exact event controls "+key);
        test(contains6(rows,L"イベント") && std::ranges::none_of(rows,[&](const Block& b){
            return inside(b.box,logo) || b.kind==1;
        }),L"V6 event artwork left clear "+key);
    }
    for(auto [key,clear]:std::initializer_list<std::pair<Str,Str>>{
        {L"d31971",L"d31994"},{L"e119100",L"e119172"}}){
        auto f=load(key),g=load(clear);
        auto rows=scan(f,key,Full);
        auto fading=load(key==L"d31971"?L"d31987":L"e119153");
        UiSnapshot snapshot;
        snapshot.begin(f,f.hash(f.rect(),false),rows);
        bool fadingStale=snapshot.stale(fading,fading.hash(fading.rect(),false),UiPhase::displayed);
        test((fadingStale || foreground(fading,fading.rect()).toast) &&
             foreground(f,f.rect()).toast && contains6(rows,L"解放") && !foreground(g,g.rect()).toast &&
             snapshot.stale(g,g.hash(g.rect(),false),UiPhase::displayed),L"V6 sun unlock retirement "+key);
    }
    for(auto [key,name,half]:std::initializer_list<std::tuple<Str,Str,int>>{
        {L"a01570",L"巴マミ",150},{L"a01230",L"鹿目まどか",230},{L"b13220",L"A-Q",92},
        {L"c2746",L"アキナ・アビオラ・アジューニカ",626},{L"d29460",L"アキナ・アビオラ・アジューニカ",626},
        {L"e119520",L"アキナ・アビオラ・アジューニカ",626},{L"c2729",L"エリュー・アリアドネ・ミクニ",586},
        {L"d37370",L"エリュー・アリアドネ・ミクニ",586},{L"e119640",L"エリュー・アリアドネ・ミクニ",586},
        {L"f5663",L"凪星そらな",230}}){
        auto f=load(key);
        auto rows=scan(f,key,Dialogue);
        auto it=std::ranges::find(rows,0,&Block::kind);
        Frame layer(f.w,f.h);
        bool ok=it!=rows.end() && it->ja==name && abs(it->box.w/2-half)<12;
        if(ok){
            it->ko=name==L"A-Q"?name:glossaryLabel(name);
            ok=!it->ko.empty() && draw(layer,f,{*it},cfg) &&
               coveredGlyphs(f,layer,{1920-half+30,it->box.y,2*half-60,it->box.h});
            for(int y=it->box.y;y<it->box.bottom();++y)
                for(int sign:{-1,1})ok&=!layer.data[size_t(y)*f.w+1920+sign*(half+30)];
        }
        test(ok,L"V6 speaker bounds and coverage "+key);
    }
    test(stripSpeaker(L"에류 아리아드네 미쿠니：뻔뻔함을 확인하는 건",L"エリュー・アリアドネ・ミクニ：",L"面の皮の厚さを確かめるのは")==L"뻔뻔함을 확인하는 건" &&
         stripSpeaker(L"굴성지나: 언제까지 계속할 수 있을지…",L"凪星そらな：",L"いつまで続くかもわからないし…")==L"언제까지 계속할 수 있을지…" &&
         stripSpeaker(L"오후 15:30",L"ナビAI：",L"午後15:30")==L"오후 15:30",
         L"V6 context speaker echoes and literal colons");
    for(auto [key,count]:std::initializer_list<std::pair<Str,size_t>>{
        {L"c2704",1},{L"c2713",4},{L"c2717",5},{L"f5450",4},{L"f5479",5}}){
        auto f=load(key);
        auto rows=scan(f,key,Dialogue);
        auto it=std::ranges::find(rows,1,&Block::kind);
        if(key==L"f5450")test(it!=rows.end() && it->ja==L"わたしは漂う\n新しくできた、遠浅の海のなかで\n水没した廃墟が魚礁となり\n色とりどりの魚たちが飛ぶように泳ぐ",L"V6 exact four-line poem");
        if(key==L"f5450" && it!=rows.end() && it->lines.size()==4){
            // Supply the actual four OCR baselines with the second one
            // missing from the high-contrast pass.
            auto merged=readNarration(f,f.rect(),[&](const Frame& image,Rect){
                Blocks lines;
                auto band=narrationBand.pixels(f.rect());
                std::wistringstream body(it->ja);
                for(size_t i=0;i<it->lines.size();++i){
                    Str text;
                    std::getline(body,text);
                    auto r=it->lines[i];
                    if(&image!=&f){
                        if(i==1)continue;
                        r.x-=band.x;
                        r.y-=band.y;
                    }
                    lines.push_back({1,r,text,{}});
                }
                return lines;
            });
            test(merged.size()==1 && merged.front().ja==it->ja,L"V6 reconcile incomplete masked OCR");
        }
        if(key==L"c2704" && it!=rows.end()){
            Frame layer(f.w,f.h);
            it->ko=L"소녀의 이름은 아키나 아비오라 아주니카…";
            bool rendered=draw(layer,f,{*it},cfg);
            int red=0,covered=0;
            for(int y=1030;y<1130;++y)for(int x=1510;x<2700;++x){
                size_t p=size_t(y)*f.w+x;
                if(!coloredInk(f.data[p]))continue;
                ++red;
                covered+=(layer.data[p]>>24)>220;
            }
            test(rendered && red>1000 && covered*100>red*97,L"V6 red glyph erasure on Soul Gem");
        }
        test(storyKeys(f,f.rect()) && !transition(f,f.rect()) && it!=rows.end() && it->lines.size()==count &&
             captionStyle(*it,f,f.rect(),cfg)==TextStyle::Centered &&
             (count!=1 || contains6(rows,L"アキナ・アビオラ・アジューニカ")),L"V6 complete narration "+key);
    }
    {
        auto f=load(L"e128160"),g=load(L"e128190");
        auto rows=scan(f,L"e128160",Full);
        ScanState state;
        for(auto& b:rows)b.ko=glossaryLabel(b.ja);
        primeMenu(state,f,rows);
        bool hard=menuTick(state,g);
        auto pruned=state.ui.retireChanged();
        test(routeFor(router.classify(g,g.rect()))==Full && contains6(rows,L"交換") &&
             foreground(f,f.rect()).reward==RewardPanel::None && foreground(g,g.rect()).reward==RewardPanel::None &&
             contains6(rows,L"プリズムストーン") && !contains6(rows,L"タップして次へ") &&
             !hard && !pruned && state.showingUi && state.ui.tracksLabels() &&
             state.holdingMenu && !state.automatic.pending,
             L"V6 shop grid survives jumping mascot");
    }
    for(auto [key,title]:std::initializer_list<std::pair<Str,Str>>{
        {L"b10480",L"限界突破"},{L"b13370",L"ピュエラ"},{L"d31820",L"プレイヤー"},{L"e131160",L"最大クエスト"}}){
        auto f=load(key);
        auto rows=scan(f,key,Full);
        auto front=foreground(f,f.rect());
        bool limit=key==L"b10480";
        if(key==L"e131160"){
            for(int width:{320,400}){
                auto thumb=scaled6(f,width);
                auto smallRows=scan(thumb,key+std::to_wstring(width),Full);
                test(!hasLimit(smallRows) && !contains6(smallRows,L"攻撃力") && !contains6(smallRows,L"防御力"),
                     L"V6 reduced Rank UP does not inject stats "+std::to_wstring(width));
            }
        }
        test(contains6(rows,title) && hasLimit(rows)==limit && (limit || (!contains6(rows,L"限界突破") &&
             std::ranges::find(rows,L"한계 돌파",&Block::ko)==rows.end())) &&
             (key==L"d31820" || front.close!=limit),L"V6 correct reward ribbon "+key);
    }
    for(auto [key,cue]:std::initializer_list<std::pair<Str,Str>>{
        {L"b14950",L""},{L"f5365",L""},{L"f5391",L"太陽系大戦"},{L"f5393",L"もし本当にそれが起きるのなら"}}){
        auto f=load(key);
        auto rows=scan(f,key,Dialogue);
        auto guides=storyGuides(f,f.rect(),nullptr);
        if(key==L"f5391"){
            Block noise{1,hudBox(f.rect(),550,1720,610,1800),L"次",{}};
            noise.confidence=.99f;
            bool rejected=!subtitleCandidate(f,f.rect(),noise);
            noise.box=hudBox(f.rect(),1880,1750,1960,1830);
            noise.confidence=.55f;
            test(rejected && !subtitleCandidate(f,f.rect(),noise),L"V6 short subtitle rejects edge and low-confidence noise");
        }
        Cache cache(scratch/L"v6-movie.json");
        ScanState state;
        if(!cue.empty()){
            auto layout=storyLayout(cfg,f,f.rect());
            auto stamp=Clock::time_point{}+10s;
            auto sig=storyHashes(f,f.rect(),layout);
            state.observeStory(sig,stamp,true);
            state.observeStory(sig,stamp+33ms,false);
            test(layout.subtitles && state.nextStoryWake(stamp+50ms,layout)==stamp+60ms &&
                 !state.storyPass(stamp+59ms,layout.debounce,false,layout.subtitles) &&
                 state.storyPass(stamp+60ms,layout.debounce,false,layout.subtitles)==NarrationScan::Skip &&
                 !state.storyPass(stamp+60ms,layout.debounce,false),
                 L"V6 automatic subtitle timing "+key);
        }
        test(state.refreshGuides(f,f.rect(),true,cache,Clock::now()) && state.guides.size()==2 &&
             storyLayout(cfg,f,f.rect()).subtitles && f.movie(f.rect()) && guides.size()==2 &&
             guides[0].ko==L"일시 정지/재생" && guides[1].ko==L"건너뛰기" &&
             (cue.empty()?rows.empty():contains6(rows,cue)),L"V6 movie controls and subtitle "+key);
    }
    if(extra){
        auto rank=load(L"@4392");
        auto banner=scan(rank,L"@4392",Full);
        test(std::ranges::find(banner,L"최대 퀘스트 Rank UP",&Block::ko)!=banner.end(),L"V6 rank glossary mapping");
        for(Str key:{L"@1498",L"@1507"}){
            auto f=load(key);
            auto rows=scan(f,key,Dialogue);
            test(f.movie(f.rect()) && rows.empty(),L"V6 dark movie hold "+key);
            if(key==L"@1507"){
                Block noise{1,hudBox(f.rect(),1875,1750,1965,1845),L"あ",{}};
                noise.confidence=.99f;
                test(!subtitleCandidate(f,f.rect(),noise),L"V6 centered kana rejected on black movie hold");
            }
        }
        auto f=load(L"@1229.5");
        test(hasLimit(scan(f,L"@1229.5",Full)),L"V6 second genuine limit break");
    }
    for(auto [before,wipe]:std::initializer_list<std::pair<Str,Str>>{
        {L"@419",L"a04460"},{L"@4816",L"f4819"}}){
        if(!hasFixture(dir/(before.substr(1)+L".png")))continue;
        auto f=load(before),g=load(wipe);
        auto rows=scan(f,before,Dialogue);
        auto now=Clock::now();
        ScanState state;
        state.route=Dialogue;
        state.display.commit(StoryDisplay::identity(rows),now);
        state.display.setLayer(rows,f.film(f.rect()),f.cinema(f.rect()));
        state.display.rememberInk(f,f.rect());
        bool hadBody=std::ranges::find(rows,1,&Block::kind)!=rows.end();
        auto scene=router.classify(g,g.rect());
        state.selectRoute(scene,router.provisional(),false);
        bool paused=state.flash.suppress(state.route==Pause,[&]{state.reset();});
        bool retired=paused || state.retireLine(g,now+40ms);
        test(hadBody && retired && state.display.layer.empty() && !state.display.inStory(),
             L"V6 blank frame retires a displayed line "+wipe);
    }
    auto skip=load(L"f5401");
    test(!skip.movie(skip.rect()) && routeFor(router.classify(skip,skip.rect()))==Full,L"V6 real movie skip dialog");
    auto ai=load(L"f5473");
    auto speech=scan(ai,L"f5473",Dialogue);
    test(contains6(speech,L"凪星さん") && contains6(speech,L"凪星そらな"),L"V6 Sorana in dialogue");
    for(Str v:{L"屈星之了な",L"屈星之ちな",L"屈星之5な",L"屈星そちな",L"鳳星そちな",L"風星そちな",L"凪星そちな"}){
        repairSpeaker(v);
        test(v==L"凪星そらな" && glossaryLabel(v)==L"나기보시 소라나",L"V6 Sorana OCR and glossary");
    }
    for(Str edge:{L"あ・",L"＆",L"☆",L"の",L"タ",L"ベト",L"「",L"》",L"<+",L"*"}){
        auto name=edge+L"エリュー・アリアドネ・ミクニ多";
        repairSpeaker(name);
        test(name==L"エリュー・アリアドネ・ミクニ",L"V6 plate ornament "+edge);
    }
    Str text=L"凪星寸ん、凪星丈ん、風星そらの、星空、そらない";
    repairDialogue(text);
    test(text==L"凪星さん、凪星さん、風星そらの、星空、そらない",L"V6 honorific and negative cases");
    Str story=L"ジストーリーイベント",bonus=L"ボーナスー覧";
    repairLabel(story);repairLabel(bonus);
    test(story==L"ストーリーイベント" && bonus==L"ボーナス一覧",L"V6 event controls");
    if(hasFixture(dir/L"v6-C03a/153.png")){
        auto bright=scaled6(load(L"@v6-C03a/66"),320);
        auto faded=scaled6(load(L"@v6-C03a/153"),320);
        Block row{4,hudBox(bright.rect(),81,89,1102,153),L"ボクとあの子の火星ぶらり旅 Episode2",{}};
        TitleInk active,tail;
        active.remember(bright,row);
        tail.remember(faded,row);
        test(active.fresh() && !tail.fresh() && active.lost(faded),L"V6 reduced 320px title accepts ink and rejects ceiling");
    }
    auditText(*this);
    auditSmallViews(*this,base);
    auditProjectionBounds(*this);
    auditPlates(*this,base);
    auditNoticeEdges(*this,base);
    for(auto [key,expected]:std::initializer_list<std::pair<Str,Str>>{
        {L"f5263",L"ごめんね"},{L"d32660",L"擬像遷移"},{L"f5436",L"旧首都"},
        {L"a01890",L""},{L"f5528",L""},{L"f5596",L""},{L"@5538",L"わたしの未来"},{L"@1316",L"milt"}}){
        if(key.front()==L'@' && !hasFixture(dir/(key.substr(1)+L".png")))continue;
        auto f=load(key);
        auto rows=scan(f,key,Dialogue);
        bool valid=expected.empty()?rows.empty():contains6(rows,expected);
        if(key==L"f5263")valid&=!f.cinema(f.rect()) && rows.size()==2 && rows.front().kind==0 &&
            rows.front().ja==L"鹿目まどか" && rows.back().ja==expected;
        if(key==L"@1316")valid&=!rows.empty() && rows.front().kind==0 && rows.front().ja==expected;
        if(key==L"d32660")valid&=!contains6(rows,L"フェイズシフト") && rows.size()==2 && rows.back().lines.size()==2;
        if(key==L"f5436" || key==L"d32660")auditRuby(*this,f,rows,key);
        if(key==L"f5436")valid&=contains6(rows,L"10:32") && rows.size()==1 && rows.front().lines.size()==4;
        test(valid,L"V6 automatic black, ruby and chapter scenes "+key);
    }
    auditMenuTransitions(*this,load,scan);
    {
        auto f=load(L"a08659");
        auto rows=scan(f,L"a08659",Map);
        auto it=std::ranges::find_if(rows,[](const auto& row){return row.ja.contains(L"エンハンス");});
        bool dark=false;
        if(it!=rows.end()){
            it->ko=L"인핸스 글로우 × 200";
            Frame layer(f.w,f.h);
            auto r=it->box;
            int shaded=0;
            if(draw(layer,f,{*it},cfg)){
                for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
                    auto pixel=layer.data[size_t(y)*f.w+x];
                    shaded+=(pixel>>24)>160 && luminance(pixel)<145;
                }
                dark=shaded>r.w*r.h/12;
            }
        }
        test(dark,L"V6 dark pickup retains a dark backing");
    }
    auditModels(*this,engine,load,scan);
}
}
