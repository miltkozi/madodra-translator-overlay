#include "frame_observations.h"
#include "scene_router.h"
#include "ui_ocr.h"

namespace md {
namespace {
// Caption bounds exclude keycaps, mouse glyphs and AUTO. Fixed commands
// need no OCR batch or network request, even during an ultimate movie.
struct Slot {
    int left,right;
    const wchar_t* ja;
    const wchar_t* ko;
    int top=2050,bottom=2146;
};
constexpr Slot movieControls[]{
    {2952,3318,L"一時停止/再生",L"일시 정지/재생"},{3575,3810,L"スキップ",L"건너뛰기"}
};
constexpr Slot story[]{
    {1472,1706,L"UI非表示",L"UI 숨기기"},{1974,2216,L"会話ログ",L"대화 기록"},
    {2780,2954,L"早送り",L"빨리 감기"},{3212,3456,L"スキップ",L"건너뛰기"},
    {3680,3808,L"次へ",L"다음"}
};
constexpr Slot home[]{
    {880,1238,L"プレイヤーLv.",L"플레이어 Lv."},{1390,1615,L"チャット",L"채팅"},
    {1771,2056,L"ミッション",L"미션"},{2203,2704,L"プレゼントボックス",L"선물함"},
    {2859,3306,L"クイックメニュー",L"퀵 메뉴"},{3576,3808,L"UI非表示",L"UI 숨기기"}
};
constexpr Slot cinema[]{
    {2766,3009,L"スキップ",L"건너뛰기"},{3572,3808,L"一時停止",L"일시 정지"}
};
constexpr Slot target[]{
    {1461,1860,L"ターゲット変更",L"타깃 변경"},{2120,2408,L"スキル詳細",L"스킬 상세"},
    {2554,2732,L"敵情報",L"적 정보"},{3301,3427,L"倍速",L"배속"},
    {3572,3808,L"一時停止",L"일시 정지"},{3545,3776,L"キャンセル",L"취소",1898,1954}
};
constexpr Slot corridor[]{
    {2036,2166,L"移動",L"이동"},{2310,2652,L"見つけたもの",L"발견한 것"},
    {3301,3427,L"倍速",L"배속"},{3572,3808,L"メニュー",L"메뉴"}
};
constexpr Slot battle[]{
    {3301,3427,L"倍速",L"배속"},{3572,3808,L"一時停止",L"일시 정지"}
};
constexpr Slot compactButtons[]{
    {3071,3256,L"通常攻撃",L"일반 공격",1841,1901},
    {3451,3653,L"戦闘スキル",L"전투 스킬",1661,1719}
};
constexpr Slot ultimate[]{{3120,3369,L"必殺技",L"필살기",1818,1914}};
constexpr Slot tabs[]{
    {957,1244,L"スキル切替",L"스킬 전환"},{1572,1859,L"スキル切替",L"스킬 전환"}
};
constexpr Slot homeTiles[]{
    {240,443,L"光の間",L"빛의 방",1915,1996},
    {638,1098,L"プレイヤーマッチ",L"플레이어 매치",1927,2009},
    {1270,1515,L"ユニオン",L"유니온",1927,2009},
    {1796,2042,L"ショップ",L"숍",1927,2009},
    {2346,2544,L"ガチャ",L"가챠",1927,2009},
    {2840,3088,L"パーティ",L"파티",1927,2009},
    {3370,3620,L"クエスト",L"퀘스트",1915,1996}
};
constexpr Slot paths[]{
    {1444,1882,L"分岐路へ向かう",L"분기점으로 이동",887,962},
    {3238,3640,L"分岐路へ向かう",L"분기점으로 이동",732,803},
    {3238,3640,L"ゴールへ向かう",L"골 지점으로 이동",882,953},
    {1500,1630,L"推奨",L"추천",1672,1743},
    {1500,1910,L"現在のパーティ",L"현재 파티",1775,1846},
    {1476,2360,L"矢印をタップしてください",L"화살표를 탭해 주세요",1960,2045}
};

void addSlots(Blocks& out,const Frame& f,Rect v,std::span<const Slot> slots,Cache* cache=nullptr,bool check=false,const TranslationKeys& keys={}){
    for(auto& slot:slots){
        auto r=hudBox(v,slot.left,slot.top,slot.right,slot.bottom);
        if(check && f.strokeCount(r)<10)continue;
        Str ko=slot.ko;
        if(cache){
            Str key=keys.ui+slot.ja;
            auto old=cache->get(key);
            if(old.empty())cache->set(key,ko);
            else ko=std::move(old);
        }
        out.push_back({3,r,slot.ja,std::move(ko),{r},true});
    }
}
}

Blocks storyGuides(const Frame& f,Rect v,Cache* cache,const TranslationKeys& keys){
    auto layout=guideLayout(f,v);
    Blocks out;
    if(layout==GuideLayout::Movie){addSlots(out,f,v,movieControls,cache,false,keys);return out;}
    if(layout!=GuideLayout::Story && layout!=GuideLayout::ShortStory)return {};
    addSlots(out,f,v,std::span(story).subspan(layout==GuideLayout::Story?0:2),cache,true,keys);
    return out;
}

namespace {
std::span<const Slot> battleSlots(GuideLayout layout){
    using enum GuideLayout;
    switch(layout){
    case Cinema:return cinema;
    case PauseOnly:return std::span(cinema).last(1);
    case Battle:return battle;
    case Tab:return std::span(target).first(5);
    case SingleTab:return std::span(target).subspan(1,4);
    case Target:return target;
    case SingleTarget:return std::span(target).subspan(1);
    default:return {};
    }
}

void commandButtons(Blocks& rows,Rect v){
    // A glowing expanded ring can light both compact probes. Preserve
    // the measured large baseline and fill only the missing small slot.
    for(auto& slot:compactButtons){
        bool attack=slot.ja==std::wstring_view(L"通常攻撃");
        auto zone=attack?hudBox(v,3010,1810,3310,1990):hudBox(v,3380,1610,3760,1800);
        auto expanded=std::ranges::find_if(rows,[&](const Block& b){
            return b.ja==slot.ja && inside(b.box,zone) &&
                   b.box.w>scaledInt(attack?215:246,v.w,3840) &&
                   b.box.y+b.box.h/2>=v.y+scaledInt(attack?1905:1715,v.h,2160);
        });
        Rect r=expanded==rows.end()?hudBox(v,slot.left,slot.top,slot.right,slot.bottom):expanded->box;
        std::erase_if(rows,[&](const Block& b){return inside(b.box,zone);});
        rows.push_back({3,r,slot.ja,slot.ko,{r},true});
    }
}
// Keep erasure and text inside the value slots. The 5S detector can
// include both stages and their arrow in a single horizontal box.
void liberationCaptions(Blocks& rows,Rect v){
    if(std::ranges::none_of(rows,[](const Block& b){return b.ja==L"魔力解放";}))return;
    const auto left=hudBox(v,1550,878,1856,1004),right=hudBox(v,1984,878,2290,1004);
    auto place=[](Block& b,Rect r){
        b.box=r;
        b.lines={r};
        b.clipped=b.singleLine=true;
    };
    const auto initial=rows.size();
    for(size_t i=0;i<initial;++i){
        auto& b=rows[i];
        if(b.ja==L"攻撃力")place(b,hudBox(v,2130,1080,2376,1170));
        else if(b.ja==L"防御力")place(b,hudBox(v,730,1246,974,1336));
        else if(inside(b.box,united(left,right)) && b.ja.contains(L"段階")){
            auto end=b.ja.find(L"段階")+2;
            if(b.ja.find(L"段階",end)==Str::npos){
                place(b,b.box.x+b.box.w/2<v.x+v.w/2?left:right);
                continue;
            }
            auto start=b.ja.find_first_of(L"0123456789０１２３４５６７８９",end);
            if(start==Str::npos)continue;
            Block after{3,right,b.ja.substr(start),{}};
            place(after,right);
            b.ja.resize(end);
            b.ko.clear();
            place(b,left);
            rows.push_back(std::move(after));
        }
    }
}
void rewardCaptions(Blocks& rows,const Frame& f,Rect v,const Foreground& front){
    if(front.reward==RewardPanel::Stats)liberationCaptions(rows,v);
    // The intro contains a single moving plaque. Never combine its title
    // with the blurred result or the outgoing stat table.
    bool opening=front.reward==RewardPanel::Opening;
    if(opening || front.reward==RewardPanel::Limit){
        auto title=opening?front.bounds:hudBox(v,1100,360,2740,652);
        bool confirmed=false;
        for(const auto& row:rows){
            if(!inside(row.box,title))continue;
            if(row.ja!=L"限界突破")return;
            confirmed=true;
        }
        if(!confirmed || front.close)return;
        if(opening){
            auto r=hudBox(v,1560,2*front.titleY-100,2280,2*front.titleY+100);
            rows={{3,r,L"限界突破",L"한계 돌파",{r},true}};
            return;
        }
    }
    bool result=front.reward==RewardPanel::Result;
    bool limit=front.reward==RewardPanel::Limit;
    std::erase_if(rows,[&](const Block& b){
        auto r=b.box;
        if(guideRow(r,v) || r.y>=v.y+v.h*85/100 || b.ja.contains(L"タップして次へ"))return true;
        if(result)return b.ja.contains(L"限界突破") || b.ja.contains(L"攻撃力") ||
                         b.ja.contains(L"防御") || inside(r,hudBox(v,830,1200,1720,1640));
        return limit && (inside(r,hudBox(v,1520,360,2310,652)) ||
                         inside(r,hudBox(v,860,1290,1560,1610)));
    });
    if(limit){
        static constexpr Slot panel[]{
            {1646,2194,L"限界突破",L"한계 돌파",441,598},
            {1030,1280,L"攻撃力",L"공격력",1365,1460},
            {1030,1280,L"防御力",L"방어력",1504,1595}
        };
        auto first=rows.size();
        addSlots(rows,f,v,panel,nullptr,true);
        for(;first<rows.size();++first)rows[first].clipped=true;
    }
    static constexpr Slot advance[]{
        {1752,2088,L"タップで次へ",L"탭하여 다음으로",1996,2090},
        {1570,2270,L"画面をタップして次へ",L"화면을 탭하여 다음으로",1880,1975},
        {1570,2270,L"画面をタップして次へ",L"화면을 탭하여 다음으로",1950,2040},
        {3684,3810,L"次へ",L"다음",2051,2142}
    };
    addSlots(rows,f,v,std::span(advance).subspan(limit || front.toast || front.reward==RewardPanel::Stats?0:result?1:2,1),nullptr,true);
    if(front.advance)addSlots(rows,f,v,std::span(advance).last(1));
}

void pathCaptions(Blocks& rows,const Frame& f,Rect v,const MapHud& hud){
    if(hud.path==PathChoice::Single){
        // The sword and the power value share the two labels' baseline.
        // Give each caption its own bounds, even when OCR joins the number.
        static constexpr Slot power[]{
            {2079,2205,L"推奨",L"추천",898,982},
            {2743,2988,L"推奨属性",L"추천 속성",898,982}
        };
        std::erase_if(rows,[&](const Block& b){
            return inside(b.box,hudBox(v,1190,860,1900,980)) ||
                   inside(b.box,hudBox(v,1990,877,3020,995));
        });
        addSlots(rows,f,v,power,nullptr,true);
        addSlots(rows,f,v,std::span(paths).first(1),nullptr,true);
        return;
    }
    // Never let full-screen OCR recapture the swords during the interval
    // between Q/E fading and the lower balloon closing.
    std::erase_if(rows,[&](const Block& b){
        return inside(b.box,hudBox(v,3070,690,3800,1000)) ||
               inside(b.box,hudBox(v,1350,1650,2510,2050)) ||
               (!hud.bubble && inside(b.box,pathBubble.pixels(v)));
    });
    if(hud.bubble)addSlots(rows,f,v,std::span(paths).subspan(hud.path==PathChoice::Pair?1:3),nullptr,true);
}
}
void autoFormationElements(Blocks& rows,const Frame& f,Rect v){
    auto attr=std::ranges::find_if(rows,[&](const Block& b){
        return b.ja==L"属性" && inside(b.box,hudBox(v,440,560,720,1260));
    });
    if(attr==rows.end() || std::ranges::none_of(rows,[](const Block& b){return b.ja==L"自動編成の対象" || b.ja==L"<自動編成>";}))return;
    static constexpr struct { int x, dy; const wchar_t* ja; const wchar_t* ko; } elements[]{
        {795,235,L"火",L"화염"},{1725,235,L"水",L"물"},{2660,235,L"木",L"나무"},
        {795,515,L"光",L"빛"},{1725,515,L"闇",L"어둠"},{2660,515,L"無",L"무"}
    };
    auto hasGlyphInk=[&](Rect box){
        if(box.w<3 || box.h<3 || box.x<0 || box.y<0 || box.right()>f.w || box.bottom()>f.h)return false;
        int stepY=std::max(1,box.h/16),stepX=std::max(1,box.w/16);
        int lit=0,total=0,litRows=0,litCols=0;
        std::vector<uint8_t> cols(size_t(box.w),0);
        for(int y=box.y;y<box.bottom();y+=stepY){
            bool rowLit=false;
            auto row=f.pixels().data()+size_t(y)*f.w;
            for(int x=box.x;x<box.right();x+=stepX){
                bool bright=luminance(row[x])>165;
                lit+=bright;++total;
                if(bright){rowLit=true;cols[size_t(x-box.x)]=1;}
            }
            litRows+=rowLit;
        }
        for(auto c:cols)litCols+=c;
        int minRows=std::clamp(box.h/8,2,4),minCols=std::clamp(box.w/10,2,4);
        return total>0 && lit*100>=total*2 && lit*100<=total*55 && litRows>=minRows && litCols>=minCols;
    };
    const int baseY=scaledInt(attr->box.y-v.y,2160,v.h);
    for(const auto& e:elements){
        int top=baseY+e.dy,bottom=top+90;
        if(top<380 || bottom>1620)continue;
        auto glyphProbe=hudBox(v,e.x+8,top+10,e.x+92,bottom-10);
        if(!hasGlyphInk(glyphProbe))continue;
        auto r=hudBox(v,e.x,top,e.x+160,bottom);
        std::erase_if(rows,[&](const Block& b){
            return b.ja.size()<=2 && inside(b.box,hudBox(v,e.x-15,top-8,e.x+175,bottom+8));
        });
        rows.push_back({3,r,e.ja,e.ko,{r},true});
    }
}
void applyHudCaptions(const Frame& f,Rect v,Blocks& rows,bool skills){
    auto layout=guideLayout(f,v);
    auto fixed=battleSlots(layout);
    if(layout==GuideLayout::Battle && compactCommands(f,v))commandButtons(rows,v);
    if(skills){
        if(actionStrip(layout))addSlots(rows,f,v,fixed);
        return;
    }
    auto front=foreground(f,v);
    if(front.toast && layout==GuideLayout::Corridor)return;
    if(front.reward!=RewardPanel::None && layout!=GuideLayout::Corridor){
        rewardCaptions(rows,f,v,front);
        return;
    }
    if((front.bounds.w || front.close) && layout!=GuideLayout::Corridor){
        autoFormationElements(rows,f,v);
        splitGuides(f,v,rows);
        return;
    }
    if(layout==GuideLayout::None)autoFormationElements(rows,f,v);
    bool shopEvidence=layout==GuideLayout::Home && std::ranges::any_of(rows,[&](const Block& b){
        return (inside(b.box,hudBox(v,80,1860,3780,2040)) &&
                (b.ja.contains(L"利用規約") || b.ja.contains(L"特商法") || b.ja.contains(L"資金決済法"))) ||
               (inside(b.box,hudBox(v,900,540,3140,1200)) &&
                (b.ja.contains(L"時間限定") || b.ja.contains(L"販売期間")));
    });
    if(layout==GuideLayout::Home && !shopEvidence)fixed=home;
    if(layout==GuideLayout::Corridor)fixed=corridor;
    // Bubble dialogue reuses the observatory shortcuts without the bars.
    // Anchor to their native slots when OCR merges fast-forward and skip.
    if(fixed.empty() && storyKeyboard(f,v)==GuideLayout::ShortStory && f.speechPanel(v).w)
        fixed=std::span(story).subspan(2);
    bool targeting=layout==GuideLayout::Target || layout==GuideLayout::SingleTarget;
    if(!fixed.empty()){
        std::erase_if(rows,[&](const Block& b){
            return guideRow(b.box,v) || (targeting && inside(b.box,hudBox(v,3080,1800,3830,1980))) ||
                   (layout==GuideLayout::Home && inside(b.box,hudBox(v,0,1900,3840,2017)));
        });
        addSlots(rows,f,v,fixed);
        if(targeting)addSlots(rows,f,v,ultimate);
        if(layout==GuideLayout::Tab || layout==GuideLayout::SingleTab)
            addSlots(rows,f,v,std::span(tabs).subspan(layout==GuideLayout::SingleTab?1:0,1));
        if(layout==GuideLayout::Home && !shopEvidence)addSlots(rows,f,v,homeTiles);
    }else splitGuides(f,v,rows);
    if(gachaMenu(f,v)){
        // The mouse wheel can swallow the adjacent Q/E caption entirely.
        // Restore only occupied slots, after OCR keycap segmentation.
        for(const Slot& s:std::array<Slot,2>{{
            {2458,2788,L"ガチャの切替",L"뽑기 전환",2052,2140},
            {2956,3386,L"クイックメニュー",L"퀵 메뉴",2052,2140}}}){
            auto area=hudBox(v,s.left,s.top,s.right,s.bottom);
            if(f.strokeCount(area)<22)continue;
            std::erase_if(rows,[&](const Block& b){return guideRow(b.box,v) && inside(b.box,area);});
            rows.push_back({3,area,s.ja,s.ko,{area},true});
        }
    }
    std::optional<MapHud> scratch;
    const auto& hud=FrameAnalysis::mapFor(f,v,scratch);
    if(layout==GuideLayout::Corridor || hud.path==PathChoice::Single)pathCaptions(rows,f,v,hud);
}
}
