#include "frame_observations.h"
#include "hud_sampler.h"

namespace md {
using hud_detail::Hud;
using hud_detail::SkillGuide;
namespace {
bool skillPopup(const Hud& h,bool close){
    // Blurred battle art can brighten the space between both arms of
    // the X. Check the card edges and several separate text baselines.
    const bool small=h.v.h<=432;
    const auto guide=h.skillCloseGuide();
    if(!close && guide==SkillGuide::Missing)return false;
    const int dx=small?(1920+h.v.w-1)/h.v.w:0;
    const int dy=small?(1080+h.v.h-1)/h.v.h:0;
    // A 2x2 downsample can miss the thin inner rule altogether. Include
    // the adjacent outer rim, using a radius in actual capture pixels.
    const int center=h.v.x+970*h.v.w/1920;
    const int left=small?center-2:h.v.x+966*h.v.w/1920;
    const int right=small?center+2:h.v.x+974*h.v.w/1920;
    int rail=0;
    for(int y=150;y<625;y+=10){
        auto row=h.pixels.data()+size_t(h.v.y+y*h.v.h/1080)*h.f.w;
        int peak=0;
        for(int x=left;x<=right;++x)peak=std::max(peak,luminance(row[x]));
        const int inner=h.lum(small?985:981,y);
        rail+=peak>inner+(small?12:19) && inner<92;
    }
    if(rail<38)return false;
    int border=0,dark=0,lines=0;
    for(int x=1020;x<1850;x+=30){
        auto edge=[&](int y){return std::max({h.lum(x,y-dy),h.lum(x,y),h.lum(x,y+dy)});};
        border+=edge(101)>h.lum(x,133)+22;
        border+=edge(675)>h.lum(x,636)+22;
        dark+=h.lum(x,270)<100 && h.lum(x,313)<100;
    }
    if(border<18 || dark<18)return false;
    bool last=false;
    for(int y=335;y<628;y+=4){
        int strokes=0;
        for(int x=1008;x<1830;x+=std::max(5,dx)){
            int l=h.lum(x,y),before=h.lum(x-std::max(dx,4),y);
            strokes+=small?(l>=115 && l-before>=32):(l>175 && before<120);
        }
        bool ink=strokes>=6;
        lines+=ink && !last;
        last=ink;
    }
    // The thin close caption can lose a few samples during resampling.
    // Require a nearly continuous rail, both borders and a dense text body
    // before accepting the weaker caption without an independent X.
    if(!close && guide==SkillGuide::Faint)return rail>=44 && border>=40 && dark>=21 && lines>=4;
    return lines>=3;
}

Foreground touchPanel(const Frame& f,Rect v,bool& close){
    BattleViews views(v,f.w);
    Hud right{f,{views.right.x+scaledInt(3,v.h,1080),v.y,views.right.w,v.h}};
    close=right.close();
    Hud c{f,views.center};
    auto edges=[&](int x,int start,int end){
        int count=0;
        for(int y=start;y<end;y+=18)for(int side:{-1,1}){
            int u=960+side*x;
            int inner=c.lum(u-12*side,y);
            count+=inner<85 && abs(inner-c.lum(u+12*side,y))>15;
        }
        return count;
    };
    if(close && edges(542,250,795)>=26 && c.bright(800,751,320,56,135)>30)
        return {hudBox(views.center,836,396,3004,1768),false,true};
    int dots=0;
    for(int x=800;x<1120;x+=4)dots+=c.lum(x,920)>125 && c.lum(x,900)<90;
    if(edges(702,172,913)>=40 && dots>=10 &&
       c.bright(395,720,1100,58,120)>1)
        return {hudBox(views.center,516,218,3324,1942),false,close};
    return {};
}
}
Foreground foreground(const Frame& f,Rect v,bool keyboard){
    keyboard=keyboard && inputProfile(f).keyboard;
    return FrameAnalysis::get(f,v,keyboard?&FrameAnalysis::front:&FrameAnalysis::frontNoKeys,[&]() -> Foreground {
        if(v.w<320 || v.h<180)return {};
        bool stone=rewardToast(f,v);
        Hud h{f,v};
        bool close=h.close();
        if(BattleViews(v,f.w).wide){
            auto panel=touchPanel(f,v,close);
            if(panel.bounds.w)return panel;
        }else if(skillPopup(h,close))return {hud::skillCard.pixels(v),false,true};
        // A closable menu can share the rules of an unlock notice. When
        // the X is visible, require both edges of a dark mask over the menu.
        if(!stone && h.notice()){
            close=close || h.smallClose();
            if(!close || h.noticeEdges())return {hud::notice.pixels(v),true,false};
        }
        // No close button on these rewards. The title rail and the lower rail
        // remain at distinct heights even over a blurred, still-visible Result.
        auto layout=keyboard?guideLayout(f,v):GuideLayout::None;
        Foreground toast{stoneBand.pixels(v),true,false};
        if(layout==GuideLayout::Corridor)return stone?toast:Foreground{};
        // Subpixel caps and rails blend with their surroundings on small
        // clients. Scale the contrast floor, retaining independent evidence
        // from the upper rail, lower rail, dark half and advance label.
        int scale=std::clamp(v.h,180,600);
        int capHits=keyboard?h.keyLight(hud::rewardKey,170+scale/12):0;
        int captionHits=h.bright(1844,1030,60,30,115+scale*3/40);
        bool advanceKey=capHits>=std::clamp(scale/14,18,30);
        bool next=advanceKey && captionHits>3;
        if(!close && h.rule(177,27) && h.rule(868,27))
            return {hud::limitPanel.pixels(v),stone,false,RewardPanel::Limit,0,next};
        int contrast=std::max(8,scale/30);
        int minTop=std::min(21,12+scale/55);
        auto upperRail=[&](int minimum){
            return h.playerRule(163,contrast,minimum) || h.playerRule(159,contrast,minimum);
        };
        bool playerTop=h.rule(161,32) || (stone && h.rule(157,25)) || (next && upperRail(minTop));
        bool playerBottom=h.rule(888,32) || (next && h.playerRule(888,contrast*4/5,14+scale/300,true));
        if(!close && playerTop && playerBottom)
            return {hud::playerPanel.pixels(v),stone,false,RewardPanel::Player,0,next};
        // A subpixel shift can dilute either the keycap or the upper rule.
        // Accept one weak anchor only with a distinct advance caption and a
        // strong lower rule corroborated independently across its right half.
        if(!close && captionHits>=6 && capHits>=24 && h.playerRule(888,contrast*4/5,16,true) &&
           upperRail(advanceKey?minTop-3:minTop))
            return {hud::playerPanel.pixels(v),stone,false,RewardPanel::Player,0,true};
        // Completed stat/level-up plaques have symmetric rails and live advance
        // keys. Keep their full table, footer, and any concurrent dark gem toast.
        if(!close && next){
            if(h.rule(110,18) && h.rule(934,18))
                return {hud::tallStats.pixels(v),stone,false,RewardPanel::Stats,0,true};
            if(h.rule(247,18) && (h.rule(796,18) || h.rule(800,18)))
                return {hud::shortStats.pixels(v),stone,false,RewardPanel::Stats,0,true};
        }
        if(stone)return toast;
        const auto content=resultView(f,v);
        const Hud result{f,content};
        if(!close && layout==GuideLayout::None && result.memoryResult())
            return {hud::resultPanel.pixels(content),false,false,RewardPanel::Result,0,next};
        if(auto y=close || next?0:h.openingTitle())
            return {hudBox(v,840,2*y-100,3000,2*y+100),false,false,RewardPanel::Opening,y};
        // Promotional footage can briefly draw two dark rails behind the
        // fixed gacha controls. A real dialog still has its own close button.
        if(!close && gachaMenu(f,v,keyboard))return {};
        int rails=0;
        for(int y=172;y<890;y+=30){
            int a=h.lum(262,y),b=h.lum(1656,y);
            rails+=a>=31 && a<=48 && abs(a-b)<=9 && b<=48;
        }
        if(rails>=22 && (close || h.bright(415,120,1070,780,90)>1))
            return {hud::modalPanel.pixels(v),false,close};
        // Closable full-screen menus can also have quiet gutters and
        // bright text above and below the list, outside a Result panel.
        int gutters=0;
        for(int y=200;y<875;y+=24)for(int x:{120,1790})gutters+=abs(result.lum(x,y)-64)<22;
        if(!close && gutters>=52 && result.bright(824,82,270,94)>4 && result.bright(810,941,300,78)>0){
            close=result.smallClose();
            if(!close)return {hud::translucentResult.pixels(content),false,false};
        }
        // The defeat dialog uses a large red FAILED heading on black.
        int red=0;
        for(int y=123;y<226;y+=5)for(int x=712;x<1208;x+=8){
            auto p=h.at(x,y);red+=(p>>16&255)>170 && (p&255)+34<(p>>16&255);
        }
        if(red>58 && h.bright(0,0,1920,850,100)<5 && h.bright(475,870,1000,100,144)>12)
            return {hud::defeat.pixels(v),false,close};
        return {{},false,close};
    });
}
}
