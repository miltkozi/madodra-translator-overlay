#include "frame_observations.h"
#include "hud_sampler.h"

namespace md {
using hud_detail::Hud;
Foreground foreground(const Frame& f,Rect v,bool keyboard){
    return FrameAnalysis::get(f,v,keyboard?&FrameAnalysis::front:&FrameAnalysis::frontNoKeys,[&]() -> Foreground {
        if(v.w<320 || v.h<180)return {};
        bool stone=rewardToast(f,v);
        Hud h{f,v};
        bool close=h.close();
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
        if(!close && layout==GuideLayout::None && h.memoryResult())
            return {hud::resultPanel.pixels(v),false,false,RewardPanel::Result,0,next};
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
        for(int y=200;y<875;y+=24)for(int x:{120,1790})gutters+=abs(h.lum(x,y)-64)<22;
        if(!close && gutters>=52 && h.bright(824,82,270,94)>4 && h.bright(810,941,300,78)>0){
            close=h.smallClose();
            if(!close)return {hud::translucentResult.pixels(v),false,false};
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
