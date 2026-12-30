#include "translation.h"
#include "plate_projection.h"
#include "video6.h"

namespace md {
// Exercise non-integral scaling and the exact intermediate sizes where
// horizontal kana strokes can resemble the two stars.
constexpr int replayWidths[]{320,336,352,368,384,400,416,448,464,480,512,544,560,576,640,
                             720,800,864,960,1152,1280,1600,1920,2560,3840};

// Rendering and assertion publication stay on the caller thread.
static auto scaleWidths(const Frame& original){
    AreaScaler scaler(original);
    std::array<OwnedFrame,std::size(replayWidths)> frames;
    parallelFor(0,int(frames.size()),[&](int i){frames[i]=scaler.scale(replayWidths[i]);});
    return frames;
}

void auditProjectionBounds(TestSuite& suite){
    for(int width:{320,352,400}){
        OwnedFrame f(width,width*9/16);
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
    OwnedFrame layer(f.w,f.h);
    bool ok=draw(layer,f,{{BlockKind::Speaker,detected,name,name,{detected}}},layout,v);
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
        auto originalOwner=load6(base,key);
        const auto& original=*originalOwner;
        auto scaled=scaleWidths(original);
        for(size_t index=0;index<scaled.size();++index){
            const int width=replayWidths[index];
            const auto& f=scaled[index];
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
        auto originalOwner=load6(base,key);
        const auto& original=*originalOwner;
        bool shifted=key!=L"f5263";
        auto expected=shifted?GuideLayout::ShortStory:GuideLayout::Story;
        auto scaled=scaleWidths(original);
        for(size_t index=0;index<scaled.size();++index){
            const int width=replayWidths[index];
            const auto& f=scaled[index];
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
    auto f=scaled6(*load6(base,L"a01230"),320);
    Config bilingual;
    bilingual.original=true;
    for(int h:{3,4}){
        Rect r{141,137-h/2,38,h};
        Block name{BlockKind::Speaker,r,L"鹿目まどか",L"카나메 마도카",{r}};
        OwnedFrame layer(f.w,f.h),single(f.w,f.h);
        suite.test(draw(layer,f,{name},bilingual) && draw(single,f,{name},Config{}) &&
                   layer.data==single.data && std::ranges::any_of(layer.data,[](UINT32 px){return px!=0;}),
                   L"V6 tiny speaker falls back to Korean only "+std::to_wstring(h));
    }
}
void auditNoticeEdges(TestSuite& suite,const Path& base){
    for(Str key:{L"d34520",L"c2392",L"e119100"}){
        auto originalOwner=load6(base,key);
        const auto& original=*originalOwner;
        bool notice=key!=L"d34520";
        auto scaled=scaleWidths(original);
        for(size_t index=0;index<scaled.size();++index){
            const int width=replayWidths[index];
            const auto& f=scaled[index];
            auto front=foreground(f,f.rect());
            suite.test(front.toast==notice,L"V6 coherent notice edges "+key+L" / "+std::to_wstring(width));
        }
    }
}
void auditRuby(TestSuite& suite,const Frame& f,Blocks rows,const Str& key){
    bool event=key.starts_with(L"d32660");
    auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
    OwnedFrame layer(f.w,f.h);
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
    auto jumpOwner=load6(base,L"e128160"),landOwner=load6(base,L"e128190"),rankOwner=load6(base,L"e131160");
    const auto& jump=*jumpOwner,&land=*landOwner,&rank=*rankOwner;
    auto plateOwner=load6(base,L"c2746"),storyOwner=load6(base,L"a01570");
    const auto& plate=*plateOwner,&story=*storyOwner;
    for(int w:{320,352,400,416,640,960}){
        auto a=scaled6(jump,w),b=scaled6(land,w),r=scaled6(rank,w),p=scaled6(plate,w);
        Rect v=a.rect();
        auto width=std::to_wstring(w);
        auto label=hudBox(v,1701,552,2235,663);
        ScanState state;
        primeMenu(state,a,{{BlockKind::Ui,label,L"オープンヴェイス",L"오픈 베이스"}});
        suite.test(foreground(a,v).reward==RewardPanel::None && foreground(b,v).reward==RewardPanel::None &&
                   !menuTick(state,b) && !menuTick(state,a) && !state.anchors.changes.replaced,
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
        OwnedFrame layer(v.w,v.h);
        suite.test(draw(layer,reduced,{{BlockKind::Speaker,name,L"巴マミ",L"토모에 마미"},
                   {BlockKind::Dialogue,body,L"無理してカッコつけてるだけで\n怖くても、つらくても",L"그냥 무리해서 폼 잡는 것뿐이야\n무섭고 힘들어도",{line}}},bilingual,v) &&
                   std::ranges::any_of(layer.data,[](UINT32 pixel){return luminance(pixel)>215;}),
                   L"V6 narrow wrapped bilingual typography "+width);
    }
    for(auto [enter,hold,fade,clear]:std::initializer_list<std::tuple<Str,Str,Str,Str>>{
        {L"c2391.600",L"c2392",L"c2393.600",L"c2395"},
        {L"e119095",L"e119100",L"e119153",L"e119172"}}){
        auto aOwner=load6(base,enter),bOwner=load6(base,hold),cOwner=load6(base,fade),dOwner=load6(base,clear);
        const auto& a=*aOwner,&b=*bOwner,&c=*cOwner,&d=*dOwner;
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
    Blocks rows{{BlockKind::Speaker,{},L"A",{}},{BlockKind::Dialogue,{},L"A: B",{}},{BlockKind::Dialogue,{},L"こんにちは",{}}};
    auto ok=translate(rows,server,cache,history,4,[]{return false;});
    suite.test(ok && rows[1].ko==L"A: B" && rows[2].ko==L"오전 10:30" &&
               stripSpeaker(L"A: B",L"A：",L"A: B")==L"A: B" &&
               stripSpeaker(L"A: B",L"",L"こんにちは")==L"A: B",L"V6 never strip cached or original colons");
    Rect v{0,0,3840,2160},a{1690,880,460,85},b{1690,1030,460,85};
    for(Str time:{L":",L"::",L"24:00",L"10:60",L"10:32"}){
        auto text=narration({{BlockKind::Dialogue,a,L"旧首都",{}},{BlockKind::Dialogue,b,time,{}}},v);
        suite.test(text.size()==1 && text[0].ja.contains(time)==(time==L"10:32") &&
                   narration({{BlockKind::Dialogue,a,time,{}},{BlockKind::Dialogue,b,time,{}}},v).empty(),L"V6 validated time "+time);
    }
}
}
