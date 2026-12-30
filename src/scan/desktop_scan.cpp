#include "scan_state.h"
#include "frame_observations.h"
#include "core/log.h"
#include "refresh_layer.h"
#include "worker.h"
#include "hud_sampler.h"

namespace md {
namespace {
// Compare the labelled strokes on the plate, not the stage visible
// through it. The hash records 4 subsamples per cell.
bool sameLetters(const Frame::Hash& a,const Frame::Hash& b,bool descriptor){
    int original=0,held=0,prefix=0,retained=0;
    for(size_t i=0;i<a.size();++i)if(a[i]){
        original+=a[i];
        held+=std::min(a[i],b[i]);
        if(i%96<48){prefix+=a[i];retained+=std::min(a[i],b[i]);}
    }
    // 単体/隣接/全体 share the same suffix. Do not let it hide a changed prefix.
    return original>=480 && held*5>=original*3 && (!descriptor || retained*4>=prefix*3);
}

int strokeDensity(const Frame& f,Rect r,int threshold=165,int contrast=50){
    int count=0,total=0;
    int step=std::max(1,f.view().h/360);
    for(int y=r.y;y<r.bottom();y+=std::max(1,r.h/22)){
        auto row=f.pixels().data()+size_t(y)*f.w;
        for(int x=r.x+step;x<r.right();x+=std::max(1,r.w/160)){
            int l=luminance(row[x]);
            count+=l>=threshold && l-luminance(row[x-step])>=contrast;
            ++total;
        }
    }
    return count*1000/std::max(1,total);
}

// Only synthesize labels that have both a ring and lettering. In the
// first frame after a whiteout the rims and text are still very faint.
bool ordinaryButtons(const Frame& f,Rect v,CommandSelection& expanded){
    auto density=[&](int x,int y,int w){
        return strokeDensity(f,hudBox(v,x-w,y-22,x+w,y+22),36,14);
    };
    int smallA=density(3164,1878,92),smallS=density(3554,1694,101);
    int bigA=density(3164,1934,118),bigS=density(3554,1740,140);
    if(std::max(smallA,bigA)<75 || std::max(smallS,bigS)<75)return false;
    auto next=commandSelection(f,v);
    if(bigA>=100 && (next==CommandSelection::Attack || bigA>smallA+30))expanded=CommandSelection::Attack;
    else if(bigS>=100 && (next==CommandSelection::Skill || bigS>smallS+30))expanded=CommandSelection::Skill;
    else expanded=CommandSelection::None;
    return true;
}

void readyPrompts(const Frame& f,Rect v,Blocks& out){
    // Each portrait can rise one slot. Confirm the pale number key, its
    // dark surround and the three separate white glyphs to its right.
    for(int x=433;x<2300;x+=432)for(int y:{1352,1472}){
        auto key=hudBox(v,x-36,y-36,x+36,y+36);
        int white=0,dark=0;
        for(int j=0;j<12;++j)for(int i=0;i<12;++i){
            int l=luminance(f.pixels()[size_t(key.y+(2*j+1)*key.h/24)*f.w+key.x+(2*i+1)*key.w/24]);
            white+=l>222;dark+=l<122;
        }
        if(white<86 || dark<6)continue;
        auto r=hudBox(v,x+50,y-37,x+230,y+37);
        if(strokeDensity(f,r,200,85)<65)continue;
        bool letters=true;
        for(int dx:{50,110,170})
            letters&=strokeDensity(f,hudBox(v,x+dx,y-27,x+dx+57,y+27),200,90)>=55;
        if(!letters)continue;
        out.push_back({3,r,L"必殺技",L"필살기",{r},true,false,true});
    }
}

Str combatLabel(const Str& text,const BattleHud::Lookup& lookup){
    auto hit=lookup(text);
    if(!hit.empty())return hit;
    static constexpr std::pair<std::wstring_view,std::wstring_view> fixed[]{
        {L"通常攻撃",L"일반 공격"},{L"戦闘スキル",L"전투 스킬"},{L"追撃",L"추격"},
        {L"単体攻撃",L"단일 공격"},{L"隣接攻撃",L"인접 공격"},{L"全体攻撃",L"전체 공격"},
        {L"弱点属性ダメージUP",L"약점 속성 피해 증가"},{L"与ダメージUP",L"주는 피해 증가"},
        {L"ブレイクゲージ削減量UP",L"브레이크 게이지 감소량 증가"},
        {L"攻撃力UP",L"공격력 증가"},{L"被ダメージUP",L"받는 피해 증가"},{L"スピードUP",L"속도 증가"},
        {L"聖夜の輝き",L"성야의 빛"},{L"バリア付与",L"배리어 부여"}
    };
    for(auto [ja,ko]:fixed)if(text==ja)return Str(ko);
    return {};
}

// Search for a compact blue or red status badge with white strokes to
// its right. Probe portraits first, then the stage. Never erase either.
std::array<std::vector<Rect>,2> statusCrops(const Frame& f,Rect v){
    struct Candidate{Rect region;int score,color;};
    std::vector<Candidate> candidates;
    hud_detail::Hud h{f,v};
    auto badge=[](uint32_t p){
        int r=p>>16&255,g=p>>8&255,b=p&255;
        if(b>=156 && b<=230 && b-r>=68 && b-g>=22 && g>86)return 1;
        if(r>=162 && r<=232 && r-b>=67 && r-g>=73 && g>49 && g<135)return -1;
        return 0;
    };
    for(auto [top,bottom]:{std::pair{663,785},std::pair{232,663}}){
        for(int y=top;y<bottom;y+=6)for(int x=100;x<1620;x+=6){
            int color=badge(h.at(x,y));
            if(!color)color=badge(h.at(x-7,y+4));
            if(!color)color=badge(h.at(x+7,y+4));
            if(!color)continue;
            int hits=0,light=0;
            for(int dy=-9;dy<=9;dy+=3)for(int dx=-9;dx<=9;dx+=3){
                auto p=h.at(x+dx,y+dy);
                hits+=badge(p)==color;
                light+=luminance(p)>195;
            }
            if(hits<(color<0?12:16) || light<3 || badge(h.at(x-22,y))==color || badge(h.at(x+22,y))==color)continue;
            auto r=hudBox(v,(x+17)*2,(y-28)*2,std::min(3838,(x+390)*2),(y+28)*2);
            auto first=r;first.w=std::min(r.w,scaledInt(180,v.w,3840));
            int density=strokeDensity(f,first,155,42);
            if(density<32)continue;
            auto nearby=std::ranges::find_if(candidates,[&](const Candidate& a){
                return abs(a.region.y-r.y)<r.h/2 && abs(a.region.x-r.x)<r.w/5;
            });
            int score=hits+light+(color<0?12:0)+std::min(8,density/10);
            if(nearby!=candidates.end()){
                if(score>nearby->score)*nearby={r,score,color};
            }else if(candidates.size()<24)candidates.push_back({r,score,color});
        }
    }
    std::ranges::stable_sort(candidates,std::greater{},&Candidate::score);
    std::array<std::vector<Rect>,2> crops;
    for(auto& item:candidates){
        auto& color=crops[item.color>0];
        if(color.size()<5)color.push_back(item.region);
    }
    return crops;
}
}

bool BattleHud::different(const Blocks& rows)const{
    return !std::ranges::equal(shown,rows,[](const Block& a,const Block& b){
        return a.box==b.box && a.ko==b.ko && a.ja==b.ja;
    });
}

Blocks BattleHud::observe(const Frame& f,Rect v,Clock::time_point now,const ReadRegion& read,const Lookup& lookup){
    Blocks rows;
    auto strip=guideLayout(f,v);
    const bool target=strip==GuideLayout::Target || strip==GuideLayout::SingleTarget;
    const bool movie=strip==GuideLayout::Cinema || strip==GuideLayout::PauseOnly;
    const bool play=strip==GuideLayout::Battle || strip==GuideLayout::Tab || strip==GuideLayout::SingleTab;
    if(!movie && !target && !play){
        ordinary=false;title={};follow={};action={};ultimate={};ticker.clear();
        nextEffect={};effectCursor={};nextColor=0;
        return rows;
    }
    applyHudCaptions(f,v,rows,actionStrip(strip));
    std::erase_if(rows,[](const Block& b){return b.ja==L"通常攻撃" || b.ja==L"戦闘スキル";});
    const auto surface=battleSurface(f,v);
    ordinary=surface==BattleSurface::Ordinary && ordinaryButtons(f,v,expanded);
    if(ordinary){
        for(const auto& slot:hud::captions::compactButtons){
            auto r=hudBox(v,slot.left,slot.top,slot.right,slot.bottom);
            if(expanded==CommandSelection::Attack && slot.ja==std::wstring_view(L"通常攻撃"))
                r=hudBox(v,3032,1894,3296,1972);
            if(expanded==CommandSelection::Skill && slot.ja==std::wstring_view(L"戦闘スキル"))
                r=hudBox(v,3390,1700,3718,1778);
            rows.push_back({3,r,slot.ja,slot.ko,{r},true,false,true});
        }
        readyPrompts(f,v,rows);
    }
    bool scanned=false;
    auto probe=[&](Plate& plate,Rect region,Rect core,bool allow){
        if(!allow || strokeDensity(f,core)<24){plate={};return;}
        if(plate.region!=region){plate={};plate.region=region;}
        if(plate.label.box.w && !sameLetters(plate.ink,f.hash(plate.label.box,true),&plate==&action)){
            plate.label={3,{},{},{}};
            plate.next={};
            plate.confirmed=false;
        }
        if(read && now>=plate.next && (plate.label.ja.empty() || !plate.confirmed)){
            scanned=true;
            plate.next=now+95ms;
            auto hits=read(f,region);
            Block best{3,{},{},{}};
            for(auto& b:hits){
                if(!japanese(b.ja) || !inside(b.box,region) || b.box.h<v.h/68 || b.box.h>v.h/12)continue;
                // The cinematic crop overlaps both regular command slots.
                // Reject button text before it can be cached as an ultimate.
                if((movie || surface==BattleSurface::Target) &&
                   (b.ja==L"通常攻撃" || b.ja==L"戦闘スキル" || b.ja==L"戦闘ス"))continue;
                if(&plate==&follow){
                    std::erase(b.ja,L' ');std::erase(b.ja,L'　');
                    if(b.ja!=L"追撃")continue;
                }
                if(&plate==&title && abs(2*(b.box.x-v.x)+b.box.w-v.w)>v.w/11)continue;
                if(&plate==&action)fitBattleAction(b,v);
                b.ko=combatLabel(b.ja,lookup);
                const bool prefer=b.ko.empty()==best.ko.empty()?b.box.w>best.box.w:!b.ko.empty();
                if(prefer)best=std::move(b);
            }
            if(!best.box.w && &plate==&follow)plate.next=now+165ms;
            if(best.box.w){
                best.singleLine=best.clipped=true;
                plate.confirmed=!best.ko.empty() || plate.label.ja==best.ja;
                plate.label=std::move(best);
                plate.ink=f.hash(plate.label.box,true);
            }
        }
        if(!plate.label.ko.empty())rows.push_back(plate.label);
    };
    bool framed=play && surface!=BattleSurface::Target && strokeDensity(f,hudBox(v,1180,348,1356,425))>=15 &&
                strokeDensity(f,hudBox(v,2484,348,2660,425))>=15;
    probe(title,skillAreas[0].pixels(v),hudBox(v,1650,345,2190,430),framed);
    bool ribbon=ordinary && strokeDensity(f,hudBox(v,1775,1010,1873,1118))>=55 &&
                strokeDensity(f,hudBox(v,1960,1010,2058,1118))>=55;
    probe(follow,hudBox(v,1630,946,2210,1180),hudBox(v,1770,1010,2070,1120),ribbon);
    probe(ultimate,skillAreas[1].pixels(v),hudBox(v,2700,1810,3500,1905),movie);
    auto selected=underlinedCommand(f,v);
    auto desc=target?hudBox(v,2940,1335,3550,1460):selected==CommandSelection::Attack?
              hudBox(v,2910,1402,3450,1520):hudBox(v,3310,1202,3810,1349);
    probe(action,desc,desc,target || (ordinary && selected!=CommandSelection::None));
    if(!ordinary){
        ticker.clear();
        nextEffect={};effectCursor={};nextColor=0;
    }else std::erase_if(ticker,[&](const Effect& e){return now>=e.expires;});
    if(ordinary && read && now>=nextEffect && ticker.size()<2){
        nextEffect=now+60ms;
        auto candidates=statusCrops(f,v);
        // A short-lived effect can coincide with a banner or follow-up.
        // Still give it one read on that frame, two on a quiet frame.
        // Rotate within each color independently. Alternate colors even
        // across one-read frames so repeated enemy badges cannot starve buffs.
        for(size_t i=0;i<candidates.size();++i)if(candidates[i].empty())effectCursor[i]=0;
        const size_t budget=std::min<size_t>(scanned?1:2,candidates[0].size()+candidates[1].size());
        for(size_t i=0;i<budget;++i){
            size_t color=candidates[nextColor].empty()?1-nextColor:nextColor;
            nextColor=1-color;
            auto& pool=candidates[color];
            auto crop=pool[effectCursor[color]++%pool.size()];
            for(auto& b:read(f,crop)){
                std::erase(b.ja,L' ');std::erase(b.ja,L'　');
                if(!b.ja.ends_with(L"UP") && !b.ja.ends_with(L"DOWN") && !b.ja.ends_with(L"付与") &&
                   b.ja!=L"聖夜の輝き")continue;
                auto ko=combatLabel(b.ja,lookup);
                if(ko.empty() || std::ranges::any_of(ticker,[&](const Effect& e){return e.tag.ko==ko;}))continue;
                Block tag{3,{},b.ja,std::move(ko),{},true,false,true};
                tag.noErase=true;
                ticker.push_back({std::move(tag),now+520ms});
                if(ticker.size()==2)break;
            }
            if(ticker.size()==2)break;
        }
    }
    for(auto& effect:ticker){
        int y=&effect==&ticker.front()?1150:1230;
        effect.tag.box=hudBox(v,530,y,1430,y+76);
        rows.push_back(effect.tag);
    }
    if(surface==BattleSurface::Target || movie)
        std::erase_if(rows,[](const Block& b){return b.ja==L"通常攻撃" || b.ja==L"戦闘スキル" || b.ja==L"戦闘ス";});
    return rows;
}

Result<Frame> FrameAnalysis::capture(Rect region){
    invalidate();
    auto frame=Frame::capture(region);
    if(frame)attach(*frame);
    return frame;
}

std::shared_ptr<const Frame> ScanState::refreshFrame(RefreshLayer& layer,const Frame& frame,bool storyMode,
                                              Clock::time_point now,Clock::time_point deadline)const{
    // A rejected frame still costs a capture. Throttle it before the next
    // cancellation callback, without claiming that pixels were published.
    if(!layer.beginAttempt(now) || !backgroundReady(storyMode))return {};
    if(deadline!=Clock::time_point::max() && Clock::now()+refreshBudget>=deadline)return {};
    auto view=viewport(frame.w,frame.h);
    if(transition(frame,view) && !flash.paused)return {};
    if(anchors.showingUi){
        auto plate=route==ScanRoute::Skills?anchors.skills.activePlate(frame,view,now):Rect{};
        if(!anchors.ui.canRepaint(frame,plate))return {};
    }else if(!dialogue.guidesPresent(frame,view) ||
             (storyMode && dialogue.display.inStory() && dialogue.display.replaced(frame)))return {};
    if(refreshBackground(layer,frame,now,deadline,PaintAdmission::Validated))return layer.snapshot();
    return {};
}

bool ScanState::acceptStory(const Result<void>& result) const {
    // A cancelled WinHTTP wait can finish as either an error or a late success.
    if (flash.paused || route != ScanRoute::Dialogue) return false;
    if (!result) {
        diag::warn(L"translation",L"Story translation failed, returning to scan retry");
        throw std::runtime_error(utf(result.error().message));
    }
    return true;
}
}
