#include "battle_hud.h"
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
bool ordinaryButtons(const Frame& f,Rect view,CommandSelection& expanded){
    const auto v=BattleViews(view,f.w).right;
    auto density=[&](int x,int y,int w){
        return strokeDensity(f,hudBox(v,x-w,y-22,x+w,y+22),36,14);
    };
    int smallA=density(3164,1878,92),smallS=density(3554,1694,101);
    int bigA=density(3164,1934,118),bigS=density(3554,1740,140);
    if(std::max(smallA,bigA)<75 || std::max(smallS,bigS)<75)return false;
    auto next=commandSelection(f,view);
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
        out.push_back({BlockKind::Ui,r,L"必殺技",L"필살기",{r},true,false,true});
    }
}

Str combatLabel(const Str& text,const BattleHud::Lookup& lookup){
    auto hit=lookup?lookup(text):Str{};
    if(!hit.empty())return hit;
    static constexpr std::pair<std::wstring_view,std::wstring_view> fixed[]{
        {L"通常攻撃",L"일반 공격"},{L"戦闘スキル",L"전투 스킬"},{L"追撃",L"추격"},
        {L"単体攻撃",L"단일 공격"},{L"隣接攻撃",L"인접 공격"},{L"全体攻撃",L"전체 공격"},
        {L"弱点属性ダメージUP",L"약점 속성 피해 증가"},{L"与ダメージUP",L"주는 피해 증가"},
        {L"ブレイクゲージ削減量UP",L"브레이크 게이지 감소량 증가"},
        {L"攻撃力UP",L"공격력 증가"},{L"被ダメージUP",L"받는 피해 증가"},{L"スピードUP",L"속도 증가"},
        {L"クリティカル率UP",L"치명타 확률 증가"},{L"被ダメージDOWN",L"받는 피해 감소"},
        {L"攻撃力DOWN",L"공격력 감소"},{L"防御力DOWN",L"방어력 감소"},
        {L"聖夜の輝き",L"성야의 빛"},{L"バリア付与",L"배리어 부여"}
    };
    for(auto [ja,ko]:fixed)if(text==ja)return Str(ko);
    return {};
}

using Side=BattleHud::Side;
using Crop=BattleHud::Crop;
using Band=BattleHud::Band;

// A compact fingerprint of the bright strokes. Keep it separate from the
// full plate comparison, which tolerates animation behind a known label.
uint64_t signature(const Frame& f,Rect r){
    uint64_t key=14695981039346656037ull;
    for(auto sample:f.hash(r,true))key=(key^sample)*1099511628211ull;
    return key;
}

std::vector<Crop> statusCrops(const Frame& f,Rect v){
    BattleViews views(v,f.w);
    struct Candidate{Rect region;int score;int badge{};};
    std::array<Candidate,5> slots{};
    std::vector<Candidate> enemies;
    hud_detail::Hud h{f,views.left};
    const int shift=views.wide?36:0;
    // Text-only effects float above each portrait on a short dark strip.
    // Require thin, separated white strokes across most of the slot.
    for(int i=0;i<5;++i)for(int y:{699+shift,759+shift}){
        int x=286+hud::portraitPitch*i;
        int cells=0,edges=0;
        for(int k=-4;k<=4;++k){
            int hits=0;
            for(int dy=-10;dy<=10;dy+=2)for(int dx=-9;dx<=9;dx+=2){
                int u=x+20*k+dx;
                int l=h.lum(u,y+dy);
                hits+=l>170 && l-h.lum(u-3,y+dy)>62;
            }
            cells+=hits>=5;edges+=hits;
        }
        if(cells>=7 && edges>=62 && edges>slots[i].score){
            auto r=hudBox(views.left,2*(x-125),2*(y-20),2*(x+125),2*(y+20));
            slots[i]={r,edges};
        }
    }
    auto badge=[](uint32_t p){
        int r=p>>16&255,g=p>>8&255,b=p&255;
        if(b>=156 && b<=230 && b-r>=68 && b-g>=22 && g>86)return 1;
        if(r>=162 && r<=232 && r-b>=67 && r-g>=73 && g>49 && g<135)return -1;
        return 0;
    };
    for(int y=218;y<785+shift;y+=6)for(int x=82;x<1700;x+=6){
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
            int slot=std::clamp((x-122+108)/hud::portraitPitch,0,4);
            bool ally=abs(x-122-slot*hud::portraitPitch)<=72 &&
                std::min(abs(y-699-shift),abs(y-759-shift))<34;
            if(!ally && y>695+shift)continue;
            auto r=hudBox(views.left,(x+17)*2,(y-28)*2,std::min(3838,(x+390)*2),(y+28)*2);
            auto first=r;first.w=std::min(r.w,scaledInt(180,views.left.w,3840));
            int density=strokeDensity(f,first,155,28);
            if(density<22)continue;
            auto text=hudBox(views.left,(x+25)*2,(y-14)*2,std::min(3838,(x+210)*2),(y+14)*2);
            int strokes=strokeDensity(f,text,171,28);
            int score=hits+light+(color<0?12:0)+std::min(90,strokes);
            if(ally && abs(x-122-slot*hud::portraitPitch)<=12)score+=120;
            if(ally){
                if(score>slots[slot].score)slots[slot]={r,score,color};
                continue;
            }
            auto nearby=std::ranges::find_if(enemies,[&](const Candidate& a){
                return abs(a.region.y-r.y)<r.h/2 && abs(a.region.x-r.x)<r.w/5;
            });
            if(nearby!=enemies.end()){
                if(score>nearby->score)*nearby={r,score,color};
            }else enemies.push_back({r,score,color});
    }
    std::ranges::stable_sort(enemies,std::greater{},&Candidate::score);
    std::vector<Crop> crops;
    for(int i=0;i<5;++i)if(auto r=slots[i].region;r.w){
        for(int j=i+1;j<5;++j)if(auto other=slots[j].region;other.w && abs(other.y-r.y)<r.h/2 && other.x>r.x){
            r.w=std::min(r.w,other.x-r.x);
            break;
        }
        crops.push_back({Band::Effect,r,Side::Ally,i,signature(f,r),slots[i].badge});
    }
    for(size_t i=0;i<std::min<size_t>(3,enemies.size());++i){
        auto r=enemies[i].region;
        int id=(r.x-v.x)*16/v.w+16*((r.y-v.y)*10/v.h);
        crops.push_back({Band::Effect,r,Side::Enemy,id,signature(f,r),enemies[i].badge});
    }
    return crops;
}

// Require a unique spatial match in both directions before transferring
// an in-flight recognition. Competing nearby badges make motion ambiguous.
const Crop* uniqueEnemy(const Crop& origin,const std::vector<Crop>& choices){
    const Crop* hit=nullptr;
    for(const auto& c:choices){
        if(c.side!=Side::Enemy || c.band!=Band::Effect)continue;
        auto a=origin.region,b=c.region;
        int radius=std::min(a.h,b.h)/2;
        if(abs(a.x-b.x)>radius || abs(a.y-b.y)>radius)continue;
        if(hit)return nullptr;
        hit=&c;
    }
    return hit;
}

bool sameEnemyInk(const Crop& a,const Crop& b){
    return a.region.w==b.region.w && a.region.h==b.region.h &&
           a.badge==b.badge && a.signature==b.signature;
}
}

bool BattleHud::different(const Blocks& rows)const{
    return !std::ranges::equal(shown,rows,[](const Block& a,const Block& b){
        return a.box==b.box && a.ko==b.ko && a.ja==b.ja;
    });
}

BattleHud::Plate* BattleHud::plate(Band band){
    switch(band){
        case Band::Title:return &title;
        case Band::Follow:return &follow;
        case Band::Action:return &action;
        case Band::Ultimate:return &ultimate;
        default:return nullptr;
    }
}

void BattleHud::observeFrame(const Frame& f,Rect v,Clock::time_point time){
    view=v;now=time;
    priorCandidates.swap(candidates);
    candidates.clear();
    fixed.clear();
    auto& rows=fixed;
    BattleViews views(v,f.w);
    leftView=views.left;
    auto strip=views.wide?GuideLayout::None:guideLayout(f,v);
    const auto surface=battleSurface(f,v);
    const bool target=surface==BattleSurface::Target;
    const bool movie=surface==BattleSurface::Cinema || strip==GuideLayout::Cinema || strip==GuideLayout::PauseOnly;
    const auto modal=foreground(f,v);
    if(modal.close || modal.bounds.w || surface==BattleSurface::None){
        ordinary=false;title={};follow={};action={};ultimate={};ticker.clear();readings.clear();
        return;
    }
    if(battleStrip(strip))applyHudCaptions(f,v,rows,actionStrip(strip));
    std::erase_if(rows,[](const Block& b){return b.ja==L"通常攻撃" || b.ja==L"戦闘スキル" || b.ja==L"戦闘ス";});
    ordinary=surface==BattleSurface::Ordinary && ordinaryButtons(f,v,expanded);
    if(ordinary){
        for(const auto& slot:hud::captions::compactButtons){
            auto r=hudBox(views.right,slot.left,slot.top,slot.right,slot.bottom);
            if(expanded==CommandSelection::Attack && slot.ja==std::wstring_view(L"通常攻撃"))
                r=hudBox(views.right,3032,1894,3296,1972);
            if(expanded==CommandSelection::Skill && slot.ja==std::wstring_view(L"戦闘スキル"))
                r=hudBox(views.right,3390,1700,3718,1778);
            rows.push_back({BlockKind::Ui,r,slot.ja,slot.ko,{r},true,false,true});
        }
        if(!views.wide)readyPrompts(f,v,rows);
    }
    auto probe=[&](Band band,Rect region,Rect core,bool allow){
        auto& p=*plate(band);
        if(!allow || (strokeDensity(f,core)<24 && !(band==Band::Title && strokeDensity(f,core,175,23)>=15))){p={};return;}
        if(p.region!=region){p={};p.region=region;}
        if(p.label.box.w && !sameLetters(p.ink,f.hash(p.label.box,true),band==Band::Action)){
            p.label={BlockKind::Ui,{},{},{}};
            p.next=p.providerAt={};p.confirmed=false;p.legacyFailures=0;p.misses=0;
        }
        // A returning plate must match the entire crop including prefix,
        // not just the dense core used to detect its presence.
        auto& crop=candidates.emplace_back(Crop{band,region,{},0,signature(f,region)});
        if(p.signature!=crop.signature){
            p.signature=crop.signature;
            // Background motion can release an OCR miss, never a provider
            // deadline on a label whose measured lettering still matches.
            if(p.misses){p.misses=0;p.next={};}
        }
        if(p.label.ja.empty()){
            auto cached=std::ranges::find(recent,crop,&CachedPlate::crop);
            if(cached!=recent.end()){
                p.label=cached->label;
                p.ink=f.hash(p.label.box,true);
                p.confirmed=true;
            }
        }
    };
    const bool play=!movie && surface!=BattleSurface::Target;
    const auto c=views.center;
    bool framed=play && strokeDensity(f,hudBox(c,1180,348,1356,425),165,24)>=12 &&
                strokeDensity(f,hudBox(c,2484,348,2660,425),165,24)>=12;
    probe(Band::Title,skillAreas[0].pixels(c),hudBox(c,1650,345,2190,430),framed);
    bool ribbon=play && strokeDensity(f,hudBox(c,1775,1010,1873,1118))>=55 &&
                strokeDensity(f,hudBox(c,1960,1010,2058,1118))>=55;
    probe(Band::Follow,hudBox(c,1630,946,2210,1180),hudBox(c,1770,1010,2070,1120),ribbon);
    probe(Band::Ultimate,skillAreas[1].pixels(c),hudBox(c,2700,1810,3500,1905),movie);
    auto selected=underlinedCommand(f,v);
    auto desc=target?hudBox(views.right,2940,1335,3550,1460):selected==CommandSelection::Attack?
              hudBox(views.right,2910,1402,3450,1520):hudBox(views.right,3310,1202,3810,1349);
    probe(Band::Action,desc,desc,!movie && (target || (ordinary && selected!=CommandSelection::None)));
    if(!play){ticker.clear();readings.clear();return;}
    auto effects=statusCrops(f,v);
    // A grid cell is only an initial ID. Match moving badges one-to-one
    // against live crop origins, independent of OCR text width.
    for(auto& crop:effects){
        if(crop.side==Side::Enemy){
            auto assigned=[&](int id){
                return std::ranges::any_of(candidates,[&](const Crop& c){return c.side==Side::Enemy && c.targetId==id;});
            };
            auto r=crop.region;
            auto prior=uniqueEnemy(crop,priorCandidates);
            auto retained=[&](const Crop& old){
                if(sameEnemyInk(old,crop))return true;
                if(old.badge!=crop.badge || old.region.w!=r.w || old.region.h!=r.h)return false;
                // Before recognition the full signature is the only evidence.
                // After recognition ignore scenery outside the measured text.
                auto it=std::ranges::find(readings,old,&Reading::crop);
                if(it==readings.end() || it->ja.empty())return false;
                auto box=it->anchor;
                box.x+=r.x-old.region.x;
                box.y+=r.y-old.region.y;
                if(box.x<0 || box.y<0 || box.right()>f.w || box.bottom()>f.h)return false;
                auto current=f.hash(box,true);
                int delta=0,ink=0;
                for(size_t i=0;i<current.size();++i){
                    ink+=it->ink[i];
                    delta+=abs(int(current[i])-it->ink[i]);
                }
                return ink>=480 && delta*100<=ink*12;
            };
            if(prior && uniqueEnemy(*prior,effects)==&crop && !assigned(prior->targetId) && retained(*prior)){
                crop.targetId=prior->targetId;
                for(auto& e:ticker)if(e.side==Side::Enemy && e.targetId==crop.targetId){
                    e.anchorBox.x+=r.x-e.source.x;
                    e.anchorBox.y+=r.y-e.source.y;
                    e.source=r;
                }
                for(auto& reading:readings)if(reading.crop==*prior){
                    reading.anchor.x+=r.x-prior->region.x;
                    reading.anchor.y+=r.y-prior->region.y;
                    reading.crop=crop;
                }
            }else{
                // Reserve every old ID until all assignments are complete.
                // A newly arrived badge must not steal a later unique match.
                while(assigned(crop.targetId) || std::ranges::any_of(priorCandidates,[&](const Crop& old){
                    return old.side==Side::Enemy && old.targetId==crop.targetId;
                }) || std::ranges::any_of(ticker,[&](const Effect& e){
                    return e.side==Side::Enemy && e.targetId==crop.targetId;
                }))crop.targetId+=160;
            }
        }
        candidates.push_back(crop);
    }
    // Retire ambiguous badges immediately instead of drawing an old tag
    // above a different enemy for the rest of its TTL.
    std::erase_if(ticker,[&](const Effect& e){
        return e.side==Side::Enemy && std::ranges::none_of(effects,[&](const Crop& c){
            return c.side==Side::Enemy && c.targetId==e.targetId;
        });
    });
    std::erase_if(readings,[&](const Reading& r){return !valid(r.crop);});
    for(auto& effect:ticker)for(auto& r:readings){
        if(r.crop.side==effect.side && r.crop.targetId==effect.targetId && r.ja==effect.ja){
            effect.lastSeen=now;effect.expiresAt=now+520ms;
        }
    }
    std::erase_if(ticker,[&](const Effect& e){return now>=e.expiresAt;});
}

bool BattleHud::valid(const Crop& crop)const{
    return std::ranges::find(candidates,crop)!=candidates.end();
}

bool BattleHud::followCrop(Crop& crop)const{
    if(crop.band!=Band::Effect || crop.side!=Side::Enemy)return valid(crop);
    auto next=uniqueEnemy(crop,candidates);
    if(!next || next->targetId!=crop.targetId || !sameEnemyInk(crop,*next))return false;
    auto prior=uniqueEnemy(*next,priorCandidates);
    if(!prior || *prior!=crop)return false;
    crop=*next;
    return true;
}

std::vector<BattleHud::Crop> BattleHud::planCrops(size_t budget,bool retryTranslation,
                                                   const std::function<bool(Rect)>& eligible){
    std::vector<Crop> pending;
    budget=std::min(budget,frameBudget);
    // A cooling slot still occupies its position in the rotation.
    for(size_t i=0;i<candidates.size() && pending.size()<budget;++i){
        const auto& crop=candidates[cursor%candidates.size()];
        cursor=(cursor+1)%candidates.size();
        if(eligible && !eligible(crop.region))continue;
        if(auto p=plate(crop.band)){
            if(p->misses<5 && now>=p->next && now>=p->providerAt &&
               (!p->confirmed || (retryTranslation && p->legacyFailures<3 && p->needsTranslation())))
                pending.push_back(crop);
        }else{
            auto r=std::ranges::find(readings,crop,&Reading::crop);
            if(r==readings.end() || (r->ja.empty() && r->misses<5 && now>=r->next))pending.push_back(crop);
        }
    }
    return pending;
}

static auto missDelay(unsigned& misses){
    misses=std::min(5u,misses+1);
    return 180ms*(1<<(misses-1));
}

BattleHud::Plate BattleHud::readPlate(const Frame& f,const Crop& crop,Blocks hits,const Lookup& lookup){
    auto p=*plate(crop.band);
    const BattleViews views(view,f.w);
    const auto center=views.center;
    p.next=now+95ms;
    Block best{BlockKind::Ui,{},{},{}};
    for(auto& b:hits){
        if(!japanese(b.ja) || !inside(b.box,crop.region) || b.box.h<view.h/68 || b.box.h>view.h/12 ||
           b.box.x<0 || b.box.y<0 || b.box.right()>f.w || b.box.bottom()>f.h)continue;
        if((crop.band==Band::Ultimate || crop.band==Band::Action) &&
           (b.ja==L"通常攻撃" || b.ja==L"戦闘スキル" || b.ja==L"戦闘ス"))continue;
        if(crop.band==Band::Follow){
            std::erase(b.ja,L' ');std::erase(b.ja,L'　');
            if(b.ja!=L"追撃")continue;
        }
        if(crop.band==Band::Title && abs(2*(b.box.x-center.x)+b.box.w-center.w)>center.w/11)continue;
        if(crop.band==Band::Action && !views.wide)fitBattleAction(b,view);
        b.ko=combatLabel(b.ja,lookup);
        const bool prefer=b.ko.empty()==best.ko.empty()?b.box.w>best.box.w:!b.ko.empty();
        if(prefer)best=std::move(b);
    }
    if(!best.box.w){
        p.next=now+missDelay(p.misses);
        return p;
    }
    best.singleLine=best.clipped=true;
    p.misses=0;
    if(p.label.ja!=best.ja || !best.ko.empty()){
        p.legacyFailures=0;
        p.providerAt={};
    }
    p.confirmed=!best.ko.empty() || p.label.ja==best.ja;
    p.label=std::move(best);
    p.ink=f.hash(p.label.box,true);
    return p;
}

void BattleHud::commitPlate(const Crop& crop,Plate result){
    if(!valid(crop))return;
    if(!result.label.ko.empty() && sameLetters(result.ink,result.ink,false)){
        if(recent.size()>=12)recent.erase(recent.begin());
        recent.push_back({crop,result.label});
    }
    *plate(crop.band)=std::move(result);
}

void BattleHud::retry(const Crop& crop,bool attempted,std::optional<Clock::time_point> deadline){
    auto* p=plate(crop.band);
    if(!p || !valid(crop) || p->signature!=crop.signature || !p->label.ko.empty())return;
    if(deadline){
        p->providerAt=*deadline;
        p->next={};
        p->legacyFailures=0;
    }else{
        if(attempted && p->needsTranslation())++p->legacyFailures;
        p->next=now+320ms;
    }
}

void BattleHud::acceptOcr(const Frame& f,const Crop& crop,Blocks hits,const Lookup& lookup,Rect originalCrop){
    if(!valid(crop))return;
    if(plate(crop.band)){
        commitPlate(crop,readPlate(f,crop,std::move(hits),lookup));
        return;
    }
    auto previous=std::ranges::find(readings,crop,&Reading::crop);
    unsigned misses=previous==readings.end()?0:previous->misses;
    if(previous!=readings.end())readings.erase(previous);
    auto& reading=readings.emplace_back(Reading{crop,{},now+missDelay(misses)});
    reading.misses=misses;
    auto publish=[&](Reading& r,const Str& ja,const Str& ko){
        r.ja=ja;
        r.fragment.clear();
        auto existing=std::ranges::find_if(ticker,[&](const Effect& e){
            return e.side==r.crop.side && e.targetId==r.crop.targetId && e.ja==ja;
        });
        Effect effect{r.crop.side,r.crop.targetId,r.anchor,ja,ko,now+520ms,now,r.crop.region};
        if(existing!=ticker.end())*existing=effect;
        else{
            if(ticker.size()>=8)ticker.erase(std::ranges::min_element(ticker,{},&Effect::lastSeen));
            ticker.push_back(std::move(effect));
        }
    };
    for(auto& b:hits){
        if(!inside(b.box,crop.region))continue;
        std::erase(b.ja,L' ');std::erase(b.ja,L'　');
        if(b.ja.starts_with(L"溺点属性ダメ"))b.ja.front()=L'弱';
        if(!b.ja.ends_with(L"UP") && !b.ja.ends_with(L"DOWN") && !b.ja.ends_with(L"付与") &&
           b.ja!=L"聖夜の輝き"){
            if(crop.side==Side::Ally && crop.badge && b.ja.size()>=6 && japanese(b.ja)){
                reading.fragment=b.ja;
                reading.anchor=b.box;
            }
            continue;
        }
        auto known=std::ranges::find(ticker,b.ja,&Effect::ja);
        auto ko=known==ticker.end()?combatLabel(b.ja,lookup):known->ko;
        if(ko.empty())continue;
        reading.anchor=b.box;
        if(crop.side==Side::Enemy){
            auto original=b.box;
            if(originalCrop.w){
                original.x+=originalCrop.x-crop.region.x;
                original.y+=originalCrop.y-crop.region.y;
            }
            if(original.x>=0 && original.y>=0 && original.w>0 && original.h>0 &&
               original.right()<=f.w && original.bottom()<=f.h)reading.ink=f.hash(original,true);
        }
        publish(reading,b.ja,ko);
        break;
    }
    // The next hexagon can cover the suffix. Only use a unique full
    // reading still visible on the same baseline with the same badge.
    for(auto& r:readings)if(!r.fragment.empty()){
        const Str* full=nullptr;
        for(auto& other:readings){
            if(other.crop.side!=Side::Ally || other.crop.badge!=r.crop.badge ||
               abs(other.anchor.y-r.anchor.y)>view.h/40 || !other.ja.starts_with(r.fragment))continue;
            if(full && *full!=other.ja){full=nullptr;break;}
            full=&other.ja;
        }
        if(!full)continue;
        auto ko=combatLabel(*full,lookup);
        if(!ko.empty())publish(r,*full,ko);
    }
}

Blocks BattleHud::buildBlocks()const{
    Blocks rows=fixed;
    for(auto p:{&title,&follow,&ultimate,&action})if(!p->label.ko.empty())rows.push_back(p->label);
    const auto left=leftView;
    auto px=[&](int x){return scaledInt(x,view.h,1080);};
    std::vector<const Effect*> sorted;
    sorted.reserve(ticker.size());
    for(auto& effect:ticker)sorted.push_back(&effect);
    std::ranges::stable_sort(sorted,std::greater{},&Effect::lastSeen);
    for(auto effect:sorted){
        const auto& e=*effect;
        int center=e.side==Side::Ally?left.x+scaledInt(265+hud::portraitPitch*e.targetId,left.w,1920):
                                     e.anchorBox.x+e.anchorBox.w/2;
        int w=std::min(view.w,px(std::clamp(32+int(e.ko.size())*26,205,425)));
        int y=e.side==Side::Ally?view.y+px(625):e.anchorBox.y-px(44);
        Rect r{std::clamp(center-w/2,view.x,view.right()-w),y,w,px(38)};
        auto fits=[&](int top){
            r.y=top;
            return r.y>=view.y && r.bottom()<=view.bottom() && std::ranges::none_of(rows,[&](const Block& row){
                const auto a=row.box;
                return a.right()>r.x && a.x<r.right() && a.bottom()>r.y && a.y<r.bottom();
            });
        };
        const int step=r.h+std::max(1,px(3));
        bool placed=false;
        for(int i=0;i<8 && !placed;++i)placed=fits(y-i*step);
        const int below=e.side==Side::Enemy?e.anchorBox.bottom()+px(6):y+step;
        for(int i=0;i<8 && !placed;++i)placed=fits(below+i*step);
        if(!placed)continue;
        Block tag{BlockKind::Ui,r,e.ja,e.ko,{},true,false,true};
        tag.noErase=true;
        tag.inkHeight=std::min(r.h,e.anchorBox.h);
        rows.push_back(std::move(tag));
    }
    return rows;
}

Blocks BattleHud::observe(const Frame& f,Rect v,Clock::time_point time,const ReadRegion& read,const Lookup& lookup){
    observeFrame(f,v,time);
    if(read)for(auto& crop:planCrops())acceptOcr(f,crop,read(f,crop.region),lookup);
    return buildBlocks();
}
}
