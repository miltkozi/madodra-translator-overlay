#include "test_frames.h"
#include "worker.h"
#include "translation.h"
#include "tests.h"
#include "scan_state.h"
#include "ui_ocr.h"
#include <set>

namespace md {
namespace {
// Same 2x2 footprint as Java2D bilinear scaling, including the 1:1 endpoint.
OwnedFrame bilinearBattle(const OwnedFrame& source,int width){
    if(width==source.w)return source.clone();
    OwnedFrame reduced(width,width*9/16);
    for(int y=0;y<reduced.h;++y)for(int x=0;x<width;++x){
        // Clamp both sides of the footprint when enlarging a capture.
        const double sx=std::max(0.,(x+.5)*source.w/width-.5),sy=std::max(0.,(y+.5)*source.h/reduced.h-.5);
        auto src=source.data.data()+size_t(sy)*source.w+int(sx);
        int dx=int(sx)+1<source.w?1:0,dy=int(sy)+1<source.h?source.w:0;
        uint32_t rgb=0xff000000u;
        for(int shift:{0,8,16}){
            auto channel=[&](int offset){return double((src[offset]>>shift)&255);};
            auto line=[&](int j){return std::lerp(channel(j),channel(j+dx),sx-int(sx));};
            rgb|=uint32_t(std::lerp(line(0),line(dy),sy-int(sy))+.5)<<shift;
        }
        reduced.data[size_t(y)*width+x]=rgb;
    }
    return reduced;
}
}
void TestSuite::windowsReplay(){
    if(!replayInputs({dir/L"vid_204116",dir/L"vid_021037",dir/L"v5-replay"}))return;
    auto& engine=preparedOcr(replayGpu(),L"v6m");
    test(engine.accelerated() && engine.tier==L"v6M",L"Windows gameplay GPU "+engine.adapter);
    auto movieFrame=[&](int n){return OwnedFrame::load(dir/L"vid_204116"/(std::to_wstring(n)+L".png"));};
    auto shot=[&](const Str& name){return OwnedFrame::load(dir/(name+L"_2026-12-30.jpg"));};
    auto readUi=[&](const Frame& f){
        auto rows=engine.scan(f,f.view(),cfg,true).value();
        splitResultLabels(f,f.view(),rows);
        return rows;
    };
    auto has=[](const Blocks& rows,std::wstring_view label){
        return std::ranges::find(rows,label,&Block::ja)!=rows.end();
    };
    auto transparent=[](const Frame& layer,Rect r){
        for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
            if(layer.pixels()[size_t(y)*layer.w+x]>>24)return false;
        return true;
    };
    auto latest=[&](int n){return OwnedFrame::load(dir/L"vid_021037"/(std::to_wstring(n)+L".png"));};
    auto raw=[&](const Str& name){return OwnedFrame::load(dir/(name+L"_raw_2026-12-31.jpg"));};
    {
        auto f=raw(L"levelup_missing_num");
        for(Str token:{L"+5",L"-10",L"182%",L"5",L"×2"}){
            Rect left{684,700,367,43},number{1053,702,45,38},right{1099,699,192,43};
            Str tail=token.ends_with(L'%')?L"（累積3回）。":L"%（累積3回）。";
            Blocks rows{{BlockKind::Ui,right,tail,{}, {right}},{BlockKind::Ui,left,L"さらに味方全体の攻撃力",{}, {left}},
                        {BlockKind::Ui,number,token,{}, {number}}};
            for(auto& row:rows)repair(row.ja,true);
            arrangeUi(f,f.view(),rows);
            test(rows.size()==1 && rows[0].ja==L"さらに味方全体の攻撃力"+token+tail &&
                 rows[0].lines.size()==1 && rows[0].box==united(left,right),L"Level-up inline bridge "+token);
            number.y+=60;
            rows={{BlockKind::Ui,left,L"攻撃力",{}},{BlockKind::Ui,number,token,{}},{BlockKind::Ui,right,tail,{}}};
            arrangeUi(f,f.view(),rows);
            test(has(rows,L"攻撃力") && has(rows,tail),L"Keep off-row number native "+token);
        }
        Blocks stats{{BlockKind::Ui,{684,700,120,43},L"攻撃力",{}},{BlockKind::Ui,{806,702,65,38},L"123",{}},
                     {BlockKind::Ui,{875,699,120,43},L"防御力",{}}};
        arrangeUi(f,f.view(),stats);
        test(stats.size()==2 && has(stats,L"攻撃力") && has(stats,L"防御力"),L"Bare stat value cannot bridge columns");
        for(Str tail:{L"%(2ターン)",L"%の水属性ダメージ"}){
            Str repaired=tail;
            repair(repaired,true);
            test(repaired==tail,L"WinRT retains percent before continuation "+tail);
        }
    }
    {
        auto f=raw(L"link_raid_modal");
        Rect power{807,514,276,52};
        for(Rect label:{Rect{940,404,140,40},Rect{920,404,160,40}}){
            Blocks rows{{BlockKind::Ui,label,L"現在のパーティ",{}, {label}},{BlockKind::Ui,power,L"9,376 パーティ2",{}, {power}}};
            arrangeUi(f,f.view(),rows);
            auto it=std::ranges::find(rows,L"現在のパーティ",&Block::ja);
            test(it!=rows.end() && it->box==label && !it->clipped && !it->inkHeight && has(rows,L"パーティ2"),
                 L"Rankless quest only splits the row with its own divider x="+std::to_wstring(label.x));
        }
    }
    {
        BattleHud state;
        for(int n:{7180,7200,7220,7240,7260,3363,4004,4024,4028,4052,4076,4100,4124,8640,8661,8682,8703,8724}){
            auto f=latest(n);
            auto v=f.view();
            auto rows=state.observe(f,v,Clock::now(),{},glossaryLabel);
            Blocks manual{{BlockKind::Ui,hud::attackLabel.pixels(v),L"通常攻撃",{}},{BlockKind::Ui,hud::skillLabel.pixels(v),L"戦闘スキル",{}}};
            applyHudCaptions(f,v,manual,false);
            test(battleSurface(f,v)==BattleSurface::Inactive && !has(rows,L"通常攻撃") && !has(rows,L"戦闘スキル") &&
                 !has(manual,L"通常攻撃") && !has(manual,L"戦闘スキル"),L"No intro or enemy commands F"+std::to_wstring(n));
        }
        for(int n:{3260,3261,3262,3263,7290,7291,7292,7293}){
            auto f=latest(n);
            auto rows=state.observe(f,f.view(),Clock::now(),{},glossaryLabel);
            test(has(rows,L"通常攻撃") && has(rows,L"戦闘スキル"),L"Ally command fade and expansion F"+std::to_wstring(n));
        }
        auto ally=latest(8760);
        for(int width:{1920,2560,3840}){
            auto f=scaled6(ally,width);
            auto rows=state.observe(f,f.view(),Clock::now(),{},glossaryLabel);
            test(battleSurface(f,f.view())==BattleSurface::Ordinary && has(rows,L"通常攻撃") && has(rows,L"戦闘スキル"),
                 L"F8760 arrow survives area scaling "+std::to_wstring(width));
        }
    }
    for(auto model:{L"5s",L"v6m"}){
        auto& ocr=preparedOcr(replayGpu(),model);
        const auto prefix=L"Dec31 "+ocr.tier+L" ";
        auto ui=[&](const Frame& f){
            auto rows=ocr.scan(f,f.view(),cfg,true).value();
            splitResultLabels(f,f.view(),rows);
            for(auto& b:rows)if(b.ko.empty())b.ko=L"번역";
            return rows;
        };
        {
            auto f=raw(L"levelup_missing_num");
            auto rows=ui(f);
            auto it=std::ranges::find(rows,L"さらに味方全体の攻撃力+5%（累積3回）。",&Block::ja);
            if(it!=rows.end())it->ko=L"게다가 아군 전체의 공격력+5%(누적 3회).";
            OwnedFrame layer(f.w,f.h);
            test(it!=rows.end() && it->lines.size()==1 && draw(layer,f,rows,cfg) &&
                 coveredGlyphs(f,layer,{1024,706,75,32}),prefix+L"Level up retains +5% and covers 力");
        }
        {
            auto f=raw(L"link_raid_modal");
            auto rows=ui(f);
            auto compact=[&](const Str& label,int limit){
                auto it=std::ranges::find(rows,label,&Block::ja);
                return it!=rows.end() && it->singleLine && it->inkHeight>0 && it->inkHeight<=limit;
            };
            OwnedFrame layer(f.w,f.h);
            test(compact(L"パーティ2",26) && compact(L"ドロップ報酬",28) && compact(L"編成",32) &&
                 draw(layer,f,rows,cfg) && transparent(layer,{810,515,121,43}) &&
                 coveredGlyphs(f,layer,{945,523,125,32}),prefix+L"Rankless quest preserves 9,376 and vertical rule");
        }
        for(int n:{28800,30500}){
            auto f=latest(n);
            auto rows=ui(f);
            int stats=0,comments=0;
            for(auto& b:rows){
                if(b.ja==L"マスター最高戦力" && b.singleLine && b.box.x>=1600 && b.inkHeight<=54){
                    ++stats;
                    b.ko=L"마스터 최고 전력";
                }
                if(b.box.x>=1200 && b.box.x<1300 && b.singleLine && b.leading && b.inkHeight<=54)++comments;
            }
            OwnedFrame layer(f.w,f.h);
            test(stats>=2 && comments>=2 && draw(layer,f,rows,cfg) &&
                 transparent(layer,{1210,n==28800?700:769,385,57}),prefix+L"Union portrait, swords and comment F"+std::to_wstring(n));
        }
        {
            auto f=latest(34650);
            auto rows=ui(f);
            for(auto& b:rows){
                if(b.ja==L"達成率")b.ko=L"달성률";
                if(b.ja==L"討伐祭")b.ko=L"토벌제";
                if(b.ja==L"挑戦可能")b.ko=L"도전 가능";
            }
            OwnedFrame layer(f.w,f.h);
            test(has(rows,L"達成率") && has(rows,L"討伐祭") && has(rows,L"挑戦可能") && draw(layer,f,rows,cfg) &&
                 transparent(layer,{676,1506,277,132}) && transparent(layer,{1862,1882,144,65}) &&
                 coveredGlyphs(f,layer,{1790,1888,50,53}),prefix+L"Raid badge keeps 999% and 10/10 native and covers 能");
        }
        for(bool native:{false,true}){
            auto f=native?latest(46500):raw(L"enemy_skill_narrow_col");
            auto rows=ui(f);
            for(auto& b:rows)if(b.lines.size()==2)
                b.ko=L"적 전체에게 중위력의 빛 속성 피해를 입힌다\n1턴 동안 자신의 받는 피해를 경감한다";
            RefreshLayer layer;
            int wide=0;
            if(drawCached(layer,f,rows,cfg))for(size_t i=0;i<rows.size();++i){
                auto& b=rows[i];
                if(b.lines.size()==2 && b.box.x>f.w/2 && b.box.w>f.w/4 &&
                   layer.regions()[i].layout.w>=b.box.w)++wide;
            }
            test(wide==2,prefix+L"Two full-width enemy skill descriptions "+std::to_wstring(f.w));
        }
        auto read=[&](const Frame& f,Rect r){return ocr.battleCrop(f,r);};
        {
            BattleHud live;
            auto t=Clock::now();
            Blocks rows;
            for(int n:{9160,9165,9170}){
                auto f=latest(n);
                rows=live.observe(f,f.view(),t,read,glossaryLabel);
                t+=167ms;
            }
            test(has(rows,L"被ダメージUP") && has(rows,L"スピードUP") && std::ranges::count_if(rows,&Block::noErase)>=2,
                 prefix+L"Persistent ticker gives both colors a read F9160-9170");
        }
        for(int n:{3788,8600,8940,9170,5980}){
            auto f=n==5980?movieFrame(n):latest(n);
            BattleHud hud;
            auto t=Clock::now();
            auto rows=hud.observe(f,f.view(),t,read,glossaryLabel);
            if(n==5980)rows=hud.observe(f,f.view(),t+65ms,read,glossaryLabel);
            auto tag=[&](const Str& ja){
                auto it=std::ranges::find(rows,ja,&Block::ja);
                return it!=rows.end() && it->noErase && !it->ko.empty() && it->lines.empty();
            };
            bool visible=n==5980?tag(L"ブレイクゲージ削減量UP"):n==8600?tag(L"聖夜の輝き"):
                n==8940?tag(L"スピードUP") && has(rows,L"追撃"):tag(L"被ダメージUP") && tag(L"スピードUP");
            test(visible && has(rows,L"通常攻撃") && has(rows,L"戦闘スキル") && hud.ticker.size()<=8,
                 prefix+L"Immediate ally commands and non-erasing ticker F"+std::to_wstring(n));
        }
        test(ocr.accelerated(),prefix+L"Remained on GPU");
    }
    {
        auto f=shot(L"home_character_speech_bubble");
        auto other=shot(L"home_character_speech_bubble_overlay");
        auto v=f.view();
        auto rows=readUi(f);
        auto it=std::ranges::find(rows,L"知らない魔法少女と出会ったときに気をつけることってある？",&Block::ja);
        test(homeSpeechVisible(f,v) && it!=rows.end() && it->leading && it->clipped &&
             it->lines.size()==4 && !has(rows,L"3章スタート"),L"Home native four-line speech replaces chapter");
        auto next=readUi(other);
        test(has(next,L"みんなに迷惑をかけて生きていくのかなって不安だった") &&
             !has(next,L"3章スタート"),L"Home overlay reference recovers second speech");
        auto idle=f;
        auto region=hud::homeSpeech.pixels(v);
        for(int y=region.y;y<region.bottom();++y)
            std::fill_n(idle.data.data()+size_t(y)*idle.w+region.x,region.w,0xff8c8c8cu);
        auto stripe=idle;
        for(int y=region.y;y<region.bottom();++y){
            auto row=stripe.data.data()+size_t(y)*stripe.w+region.x;
            std::fill_n(row,region.w,0xff282828u);
            row[region.w*9/160]=0xffffffffu;
        }
        test(!homeSpeechVisible(stripe,v),L"Home rejects a single bright vertical edge");
        auto modal=f;
        for(int j=-24;j<=24;++j){
            int y=(51+j)*v.h/1080;
            auto row=modal.data.data()+size_t(y)*modal.w;
            std::fill_n(row+1802*v.w/1920,68*v.w/1920,0xff202020u);
            if(abs(j)>4)for(int sign:{-1,1})row[(1835+sign*j)*v.w/1920]=0xfff7f4d5u;
        }
        test(guideLayout(modal,v)==GuideLayout::Home && foreground(modal,v).close &&
             !homeSpeechVisible(modal,v),L"Home keyboard does not bypass foreground close");
        auto link=hud::chapterLinkText.pixels(v);
        Blocks menu{{BlockKind::Ui,link,L"3章スター",L"3장 시작",{link}}};
        finishUi(idle,v,menu,false);
        auto state=std::make_unique<ScanState>();
        auto& snap=state->anchors.ui;
        state->anchors.showingUi=true;
        snap.begin(idle,idle.hash(v,false),menu);
        snap.published(menu);
        auto start=Clock::now();
        auto hash=f.hash(v,false);
        bool changed=(state->anchors.changes=snap.observe(f,hash,UiPhase::displayed,false,start)).stale;
        auto kept=snap.retireChanged(state->anchors.changes);
        Blocks missing;
        snap.snapshot().reconcile(f,missing);
        test(changed && kept && !kept->empty() && !has(*kept,L"3章スタート") && !has(missing,L"3章スタート") &&
             snap.waitingForSpeech() && !snap.snapshot().canRepaint(f),L"Home occlusion retires old link only");
        state->scheduler.automatic.start(start,AutoScan::Start::PreservePending);
        state->anchors.changes=snap.observe(f,hash,UiPhase::displayed,false,start+70ms);
        bool early=state->uiDue(start+70ms);
        state->anchors.changes=snap.observe(f,hash,UiPhase::displayed,false,start+90ms);
        state->scheduleRefresh(start+90ms,false);
        test(!early && state->uiDue(start+90ms),L"Home 85 ms settle bypasses ordinary cooldown");
        if(it!=rows.end())it->ko=L"모르는 마법소녀를 만났을 때 조심해야 할 게 있어?";
        snap.begin(f,hash,rows);snap.published(rows);
        test((state->anchors.changes=snap.observe(other,other.hash(v,false),UiPhase::autoRequest)).stale,L"Home replacement cancels old translation");
        bool ended=(state->anchors.changes=snap.observe(idle,idle.hash(v,false),UiPhase::displayed,false,start+200ms)).stale;
        OwnedFrame layer(f.w,f.h);
        test(ended && state->anchors.changes.speechReady && has(menu,L"3章スタート") && draw(layer,idle,menu,cfg) &&
             transparent(layer,{1762,383,16,26}),L"Home dismissal restores link and preserves chevron");
    }
    for(int n:{400,544,547,560,632,640}){
        auto f=movieFrame(n);
        auto layout=storyLayout(cfg,f,f.view());
        auto rows=engine.scan(f,f.view(),layout,false).value();
        Str expected=n==400?L"あんたは自業自得なだけでしょ":n==640?
            L"自分のためにだけ生きてれば\nなにもかも自分のせいだ":L"そうだよ\n自業自得にしちゃえばいいのさ";
        test(layout.subtitles && rows.size()==1 && rows.front().ja==expected &&
             rows.front().lines.size()==(n==400?1u:2u),L"Deep film complete cue F"+std::to_wstring(n));
    }
    {
        auto f=movieFrame(560);
        auto v=f.view();
        auto layout=storyLayout(cfg,f,v);
        Rect shortTop{1785,1871,272,30},bottom{1424,1954,989,66};
        Blocks rows{{BlockKind::Dialogue,shortTop,L"そうだよ",{},{shortTop}},{BlockKind::Dialogue,bottom,L"自業自得にしちゃえばいいのさ",{},{bottom}}};
        int calls=0;
        recoverFilmLine(f,layout.regions[1].pixels(v),rows,[&](const Frame& mask){
            ++calls;
            auto r=mask.rect();
            return Blocks{{BlockKind::Dialogue,r,L"そうだよ",{},{r}},{BlockKind::Dialogue,r,L"そうだよ",{},{r}}};
        });
        test(calls==1,L"Height-rejected film detection does not block a native retry");
        std::optional<Block> name,body;
        test(selectStory(f,v,layout,{},rows,name,body) && body && body->lines.size()==2 &&
             body->ja==L"そうだよ\n自業自得にしちゃえばいいのさ",L"Duplicate film retry cannot append the same baseline twice");
    }
    {
        auto f=shot(L"quest_modal_raw");
        auto rows=readUi(f);
        for(auto& b:rows)if(b.ko.empty())b.ko=L"번역";
        OwnedFrame layer(f.w,f.h);
        test(has(rows,L"推奨属性") && has(rows,L"パーティ2") && draw(layer,f,rows,cfg) &&
             transparent(layer,{794,450,139,161}),L"Centered quest native power and both divider rules");
        test(transparent(layer,{1020,1077,68,32}) && transparent(layer,{774,1072,120,40}) &&
             coveredGlyphs(f,layer,{1002,1080,12,27}),L"Quest guide covers ト but leaves Rank and keycap native");
        bool fitted=true;
        for(auto label:{L"推奨属性",L"パーティ2"}){
            auto it=std::ranges::find(rows,label,&Block::ja);
            fitted&=it!=rows.end() && it->inkHeight>0 && it->inkHeight<=26 && it->singleLine;
        }
        test(fitted,L"Only compact centered quest statistics get the numeric font cap");
        Rect heading{713,74,542,43},first{710,305,280,33},second{710,343,260,33};
        Blocks extra{{BlockKind::Ui,{843,167,226,42},L"クエストRank",{}},{BlockKind::Ui,heading,L"特別なお知らせ",{}, {heading}},
                     {BlockKind::Ui,united(first,second),L"説明の一行目\n説明の二行目",{}, {first,second}},
                     {BlockKind::Ui,{799,459,265,44},L"4,850 推奨属性",{}}};
        arrangeUi(f,f.view(),extra);
        auto head=std::ranges::find(extra,L"特別なお知らせ",&Block::ja);
        auto desc=std::ranges::find(extra,L"説明の一行目\n説明の二行目",&Block::ja);
        test(has(extra,L"推奨属性") && head!=extra.end() && !head->singleLine && !head->inkHeight &&
             desc!=extra.end() && desc->lines.size()==2 && !desc->singleLine && !desc->inkHeight,
             L"Rank dialog preserves unrelated headings and wrapped descriptions");
    }
    {
        auto f=shot(L"result_oriko_raw");
        auto rows=readUi(f);
        for(auto& b:rows)b.ko=b.ja==L"美国織莉子"?L"미쿠니 오리코":L"번역";
        RefreshLayer layer;
        bool ok=drawCached(layer,f,rows,cfg);
        for(int y:{279,421,562,704,846})
            ok=ok && transparent(*layer.image(),{1216,y,385,6});
        test(ok && has(rows,L"美国織莉子") && std::ranges::count_if(rows,[](const Block& b){return b.eraseBottom>0;})==5 &&
            coveredGlyphs(f,*layer.image(),{1218,815,121,22}),L"Result protects five EXP bars while erasing Oriko");
        for(int fill:{0,48}){
            auto partial=f;
            for(int y:{279,421,562,704,846})for(int j=y;j<y+6;++j){
                auto line=partial.data.data()+size_t(j)*partial.w+1216;
                std::fill(line+fill,line+385,0xff261d20u);
            }
            auto partialRows=rows;
            for(auto& b:partialRows)b.eraseBottom=0;
            splitResultLabels(partial,partial.view(),partialRows);
            auto large=cfg;
            large.scale=1.75;
            large.opacity=.3;
            RefreshLayer rendered;
            bool safe=drawCached(rendered,partial,partialRows,large);
            int protectedRows=0;
            if(safe)for(size_t i=0;i<partialRows.size();++i){
                auto ceiling=partialRows[i].eraseBottom;
                if(!ceiling)continue;
                ++protectedRows;
                const auto& patch=rendered.regions()[i];
                safe&=patch.bounds.bottom()<=ceiling && patch.layout.bottom()<=ceiling;
            }
            auto contrast=partial;
            for(int y:{279,421,562,704,846}){
                for(int j=y-23;j<y;++j)std::fill_n(contrast.data.data()+size_t(j)*contrast.w+1216,260,0xfff2f2f2u);
                safe=safe && transparent(*rendered.image(),{1216,y,385,6});
            }
            if(safe){
                rendered.setBudget(2s);
                safe=refreshBackground(rendered,contrast,rendered.refreshedAt()+1s);
                for(int y:{279,421,562,704,846})safe&=transparent(*rendered.image(),{1216,y,385,6});
            }
            test(safe && protectedRows==5,fill?L"Partial EXP tracks survive erase, enlarged text and contrast refresh":
                                               L"Empty EXP tracks survive erase, enlarged text and contrast refresh");
        }
    }
    BattleHud combat;
    auto time=Clock::now();
    Cache memory;
    memory.set(L"ui|隣接無ダメージ[中]・行動順ダウン[少]",L"인접 무속성 피해[중] · 행동 순서 감소[소]");
    memory.set(L"ui|隣接光ダメージ[中]",L"인접 빛 피해[중]");
    memory.set(L"ui|リフラクション・フェード",L"리프랙션 페이드");
    auto lookup=[&](const Str& text){
        auto value=memory.get(L"ui|"+text);
        return value.empty()?glossaryLabel(text):value;
    };
    auto crop=[&](const Frame& source,Rect r){return engine.battleCrop(source,r);};
    auto replay=[&](const Frame& f){
        time+=600ms;
        auto rows=combat.observe(f,f.view(),time,crop,lookup);
        for(int i=1;i<=5;++i)rows=combat.observe(f,f.view(),time+i*65ms,crop,lookup);
        return rows;
    };
    auto buttons=[&](const Blocks& b){return has(b,L"通常攻撃") && has(b,L"戦闘スキル");};
    auto tags=replay(shot(L"battle_buff_float"));
    bool allSlots=true;
    for(int i=0;i<5;++i)allSlots&=std::ranges::any_of(combat.ticker,[&](const auto& effect){
        return effect.side==BattleHud::Side::Ally && effect.targetId==i &&
               effect.ja==(i==2?L"与ダメージUP":L"弱点属性ダメージUP");
    });
    test(buttons(tags) && has(tags,L"単体攻撃") && allSlots &&
         std::ranges::count_if(tags,&Block::noErase)>=5,L"Five non-erasing effects over moving portraits");
    {
        auto popup=OwnedFrame::load(dir/L"battle_skill_longpress_2026-12-31.jpg");
        auto v=popup.view();
        for(int width:{320,480}){
            // Antialiased bilinear downsampling of the actual press-and-hold card.
            OwnedFrame reduced(width,width*9/16);
            const double scale=double(popup.w)/width;
            for(int y=0;y<reduced.h;++y)for(int x=0;x<width;++x){
                const double cx=(x+.5)*scale-.5,cy=(y+.5)*scale-.5;
                double sum=0,weight=0;
                for(int j=std::max(0,int(cy-scale)+1);j<popup.h && j<cy+scale;++j)
                    for(int i=std::max(0,int(cx-scale)+1);i<popup.w && i<cx+scale;++i){
                        double k=(scale-std::abs(i-cx))*(scale-std::abs(j-cy));
                        weight+=k;
                        sum+=k*luminance(popup.data[size_t(j)*popup.w+i]);
                    }
                reduced.data[size_t(y)*width+x]=0xff000000u|uint32_t(sum/weight+.5)*0x10101u;
            }
            auto bounds=reduced.rect();
            test(foreground(reduced,bounds).bounds==hud::skillCard.pixels(bounds) &&
                 SceneRouter::anchors(reduced,bounds)==SceneKind::MenuPopup,
                 L"Bilinear long-press card at "+std::to_wstring(width));
        }
        for(int width=320;width<=2000;width+=16){
            auto reduced=bilinearBattle(popup,width);
            auto bounds=reduced.rect();
            test(foreground(reduced,bounds).bounds==hud::skillCard.pixels(bounds) &&
                 SceneRouter::anchors(reduced,bounds)==SceneKind::MenuPopup,
                 L"2x2 bilinear long-press card at "+std::to_wstring(width));
            Blocks captions;
            finishUi(reduced,bounds,captions,false);
            test(captions.size()==1 && captions[0].ja==L"閉じる" && captions[0].ko==L"닫기" &&
                 captions[0].box==hudBox(bounds,3640,2055,3798,2138),
                 L"Long-press close caption at "+std::to_wstring(width));
            if(width==496 || width==848){
                // A bright BS/Esc key without caption ink must stay native.
                auto bareKey=reduced.clone();
                auto key=hudBox(bounds,3540,2050,3630,2130);
                auto label=hudBox(bounds,3630,2050,3800,2130);
                for(int y=key.y;y<key.bottom();++y){
                    auto row=bareKey.data.data()+size_t(y)*width;
                    std::fill_n(row+key.x,key.w,0xffffffffu);
                    std::fill_n(row+label.x,label.w,0xff181818u);
                }
                captions.clear();
                finishUi(bareKey,bounds,captions,false);
                test(foreground(bareKey,bounds).bounds==hud::skillCard.pixels(bounds) && captions.empty(),
                     L"Long-press bare close key at "+std::to_wstring(width));
            }
            if(width==848){
                for(int y=65;y<280;++y)std::fill_n(reduced.data.data()+size_t(y)*width+420,22,0xff202020u);
                test(foreground(reduced,bounds).bounds!=hud::skillCard.pixels(bounds),
                     L"A weak guide without the vertical rail cannot create a card");
            }
        }
        auto rows=readUi(popup);
        auto card=std::make_unique<UiObserver>();
        card->begin(popup,popup.hash(v,false),rows);
        auto scrolled=popup.clone();
        auto body=hud::skillBody.pixels(v);
        for(int y=body.y;y<body.bottom()-body.h/6;++y)
            std::copy_n(popup.data.data()+size_t(y+body.h/6)*popup.w+body.x,body.w,
                        scrolled.data.data()+size_t(y)*popup.w+body.x);
        test(!card->snapshot().changedHud(popup) && card->snapshot().changedHud(scrolled) &&
             card->snapshot().changedHud(shot(L"battle_buff_float")),
             L"Long-press scroll and close invalidate the card before publication");
        test(SceneRouter::anchors(popup,v)==SceneKind::MenuPopup &&
             foreground(popup,v).bounds==hud::skillCard.pixels(v) && rows.size()>=3 &&
             std::ranges::all_of(rows,[&](auto& b){
                 return inside(b.box,hud::skillCard.pixels(v)) || (b.ja==L"閉じる" && guideRow(b.box,v));
             }) &&
             replay(popup).empty() && buttons(replay(shot(L"battle_buff_float"))),
             L"Long-press card owns OCR and releases commands immediately");
    }
    auto banner=replay(shot(L"battle_skill_banner"));
    test(buttons(banner) && has(banner,L"隣接攻撃") && !has(banner,L"単体攻撃") &&
         has(banner,L"ペネトランスサジッタ"),L"Expanded ring recovers full skill and replaces descriptor");
    for(int n:{5921,5980,6009,6070,6099,23080,23160,23207,23208,23224,24072,24073,24110,24222,24234,24235,24298,58590,58910}){
        auto f=movieFrame(n);
        auto v=f.view();
        auto rows=replay(f);
        bool ok=true;
        if(n==5921)ok=buttons(rows) && has(rows,L"ペネトランスサジッタ") && has(rows,L"隣接攻撃");
        if(n==5980)ok=buttons(rows) && has(rows,L"ブレイクゲージ削減量UP") && !has(rows,L"ペネトランスサジッタ");
        if(n==6009 || n==6099)ok=has(rows,L"隣接無ダメージ[中]・行動順ダウン[少]");
        if(n==6070)ok=!has(rows,L"隣接無ダメージ[中]・行動順ダウン[少]");
        if(n==23080)ok=buttons(rows) && has(rows,L"必殺技");
        if(n==23160)ok=buttons(rows) && has(rows,L"追撃") && !has(rows,L"必殺技");
        if(n==23207 || n==24235 || n==24298)ok=buttons(rows);
        if(n>=23208 && n<=24234){
            ok=!has(rows,L"通常攻撃") && !has(rows,L"戦闘スキル");
            if(n==23224 || n==24072)ok&=has(rows,L"必殺技") && has(rows,L"キャンセル");
            if(n==24110)ok&=has(rows,L"ソウル・サルベーション");
            if(n==24222){
                ok&=has(rows,L"攻撃力UP") && has(rows,L"被ダメージUP");
                test(ok,L"Impact badges F24222 survive without command rings");
            }
            if(n==23208 || n==24073 || n==24222 || n==24234){
                OwnedFrame layer(f.w,f.h);
                ok&=draw(layer,f,rows,cfg) && transparent(layer,hud::attackLabel.pixels(v)) &&
                    transparent(layer,hud::skillLabel.pixels(v));
            }
        }
        if(n==58590)ok=buttons(rows) && has(rows,L"リフラクション・フェード");
        if(n==58910)ok=has(rows,L"隣接光ダメージ[中]");
        Str detail;
        if(!ok)for(auto& row:rows)detail+=L" "+row.ja;
        test(ok,L"Battle steady state F"+std::to_wstring(n)+detail);
    }
    auto f=movieFrame(5921);
    combat={};
    auto partial=combat.observe(f,f.view(),time+1s,crop,[](const Str&){return Str{};});
    test(buttons(partial) && has(partial,L"隣接攻撃") && !combat.title.label.ja.empty() &&
         combat.title.label.ko.empty(),L"Uncached sibling cannot delay command publication");
    combat={};
    auto attack=movieFrame(6009);
    auto immediate=combat.observe(attack,attack.view(),time,crop,lookup);
    auto cached=combat.observe(attack,attack.view(),time+25ms,{},lookup);
    test(has(immediate,L"隣接無ダメージ[中]・行動順ダウン[少]") &&
         std::ranges::find(cached,L"인접 무속성 피해[중] · 행동 순서 감소[소]",&Block::ko)!=cached.end(),
         L"Enemy cache hit on first crop survives fresh-frame validation");
    auto step=[&](int n,int offset){
        auto frame=movieFrame(n);
        return combat.observe(frame,frame.view(),time+offset*1ms,{},lookup);
    };
    bool live=buttons(step(23207,100));
    for(auto [n,offset]:{std::pair{23208,133},std::pair{23224,167},std::pair{24072,200},
                         std::pair{24073,233},std::pair{24110,267},std::pair{24234,300}}){
        auto rows=step(n,offset);
        live&=!has(rows,L"通常攻撃") && !has(rows,L"戦闘スキル");
    }
    test(live && buttons(step(24235,333)),L"Ultimate suppression wins before OCR and requires both rings on return");
    {
        auto base=movieFrame(23207);
        auto v=base.view();
        auto paint=[](OwnedFrame& frame,Rect r,uint32_t color){
            for(int y=r.y;y<r.bottom();++y)std::fill_n(frame.data.data()+size_t(y)*frame.w+r.x,r.w,color);
        };
        auto noButtons=[&](const Frame& altered){
            combat={};
            auto before=combat.observe(base,v,time,{},lookup);
            auto after=combat.observe(altered,v,time+25ms,{},lookup);
            OwnedFrame layer(v.w,v.h);
            return buttons(before) && !has(after,L"通常攻撃") && !has(after,L"戦闘スキル") &&
                   draw(layer,altered,after,cfg) && transparent(layer,hud::attackLabel.pixels(v)) &&
                   transparent(layer,hud::skillLabel.pixels(v));
        };
        auto altered=base;
        paint(altered,{3560,1720,180,68},0xfffafafau);
        test(noButtons(altered),L"Raised cancel alone suppresses commands and masks");
        altered=base;
        paint(altered,{3080,1440,330,34},0xff181818u);
        paint(altered,{3080,1459,330,5},0xfffafafau);
        test(noButtons(altered),L"Ultimate underline alone suppresses commands and masks");
        altered=base;
        paint(altered,{2930,1545,466,300},0xff181818u);
        test(noButtons(altered),L"One surviving ring grants no grace period");
        auto movie=movieFrame(24110);
        combat={};
        int calls=0;
        auto wrong=[&](const Frame&,Rect){
            ++calls;
            return Blocks{{BlockKind::Ui,{3071,1841,185,60},L"通常攻撃",{}},{BlockKind::Ui,{3440,1661,225,67},L"戦闘スキル",{}}};
        };
        auto filtered=combat.observe(movie,v,time,wrong,lookup);
        test(calls && combat.ultimate.label.ja.empty() && !has(filtered,L"通常攻撃") && !has(filtered,L"戦闘スキル"),
             L"Cinematic OCR cannot reintroduce button labels");
        auto tab=movieFrame(24298),target=movieFrame(23224);
        auto candidate=std::make_unique<UiObserver>();
        candidate->begin(tab,tab.hash(v,false),{{BlockKind::Ui,hud::attackLabel.pixels(v),L"通常攻撃",L"일반 공격"}});
        auto invalid=[&](const Frame& frame){
            return candidate->snapshot().changedHud(frame,UiPhase::manualRequest) &&
                   candidate->observe(frame,frame.hash(v,false),UiPhase::manualRequest).stale;
        };
        test(invalid(target) && invalid(movie) && invalid(altered) &&
             !candidate->observe(base,base.hash(v,false),UiPhase::manualRequest).stale,
             L"Manual Tab revalidation rejects target, movie and ring loss but permits compact commands");
        candidate->begin(target,target.hash(v,false),{});
        test(invalid(tab) && invalid(movie),L"Manual target request cannot cross into commands or cinema");
        combat={};
        auto siblings=[](const Frame&,Rect){
            return Blocks{{BlockKind::Ui,{1330,354,1180,77},L"未知の長い攻撃の名前",{}},
                          {BlockKind::Ui,{1432,365,976,62},L"隣接無ダメージ[中]・行動順ダウン[少]",{}}};
        };
        auto known=combat.observe(attack,v,time,siblings,lookup);
        test(has(known,L"隣接無ダメージ[中]・行動順ダウン[少]") && combat.title.confirmed,
             L"Cached banner wins over wider unknown candidate");
        auto tagsAt=[&](int offset,const Str& text){
            combat.ticker.push_back({BattleHud::Side::Ally,0,{},text,text,time+offset*1ms,time});
        };
        tagsAt(100,L"攻撃力UP");tagsAt(360,L"被ダメージUP");
        auto later=combat.observe(base,v,time+150ms,{},lookup);
        test(!has(later,L"攻撃力UP") && has(later,L"被ダメージUP") && combat.ticker.size()==1,
             L"Older ticker expires independently");
        auto removed=combat.observe(altered,v,time+175ms,{},lookup);
        test(!buttons(removed) && has(removed,L"被ダメージUP"),L"Ring loss only retires commands");
        combat.active=true;
        combat.shown=later;
        tagsAt(440,L"攻撃力UP");
        bool cleared=false;
        test(!combat.validateScene(SceneKind::MenuPopup,[&]{cleared=true;}) && cleared && !combat.active &&
             combat.shown.empty() && combat.ticker.empty(),L"Provider cancellation on scene exit clears the presentation");
    }
    auto resizing=OwnedFrame::load(dir/L"v5-replay/c03_074.png");
    test(battleSurface(resizing,resizing.view())==BattleSurface::Ordinary,
         L"Tab animation admits a measured second ring at the overshoot radius");
    auto buff=shot(L"battle_buff_float");
    replay(buff);
    auto expired=combat.observe(attack,attack.view(),time+1s,{},lookup);
    test(std::ranges::none_of(expired,&Block::noErase),L"Ticker expires after the effect disappears");
    {
        OwnedFrame blank(32,32);
        {
            ocr_detail::CancelScope stop([]{return true;});
            test(!attempt([&]{return engine.battleCrop(blank,blank.rect());}) &&
                 engine.retryAt()==Clock::time_point{},L"Cancelled battle OCR never penalizes the GPU");
        }
        auto empty=attempt([&]{return engine.battleCrop(blank,{0,0,4,4});});
        auto error=attempt([&]{return engine.battleCrop(blank,{-1,0,16,16});});
        auto retry=engine.retryAt();
        auto waiting=attempt([&]{return engine.battleCrop(blank,{0,0,4,4});});
        test(empty && empty->empty() && !error && !waiting && retry!=Clock::time_point{} &&
             engine.retryAt()==retry,L"Battle OCR distinguishes empty, rejected and cooling crops");
        engine.resetState();
    }
    test(engine.accelerated(),L"Gameplay replay completed without GPU fallback");
}
namespace {
OwnedFrame battleHud(bool keyboard, bool single, CommandSelection active) {
    OwnedFrame f(1920, 1080);
    std::fill(f.data.begin(), f.data.end(), 0xff271d27);
    auto paint = [&](Rect r, uint32_t color) {
        for (int y = r.y; y < r.bottom(); ++y)
            std::fill_n(f.data.begin() + y * f.w + r.x, r.w, color);
    };
    for (int x = 195; x < 1080; x += 216) paint({x, 963, 82, 10}, 0xff8dda51);
    for (int y = 150; y < 720; y += 72) paint({40, y, 52, 20}, 0xffedebeb);
    if (keyboard) {
        auto cap = [&](int x, int w) { paint({x, 1030, w, 34}, 0xfffff3da); };
        for (int x : {1396, 1606, 1741}) cap(x, 35);
        if (active != CommandSelection::None) {
            cap(single ? 716 : 410, 58);
            if (!single) cap(650, 70);
            cap(956, 94);
            cap(1232, 36);
        }
    }
    if (active != CommandSelection::None) {
        int cx = active == CommandSelection::Attack ? 1582 : 1778;
        int cy = active == CommandSelection::Attack ? 886 : 798;
        for (int y = -104; y <= 104; ++y)
            for (int x = -104; x <= 104; ++x) {
                int r = x * x + y * y;
                if (r >= 96 * 96 && r <= 104 * 104) f.data[(cy + y) * f.w + cx + x] = 0xfffffada;
            }
    }
    return f;
}
}

void TestSuite::battleRefresh() {
    using enum SceneKind;
    using enum CommandSelection;
    auto now = Clock::time_point{} + 20s;
    for (bool keyboard : {true, false}) {
        for (auto selection : {Attack, Skill, None}) {
            bool matches = true;
            for (bool single : {true, false}) {
                auto f = battleHud(keyboard, single, selection);
                matches &= SceneRouter::anchors(f, f.rect()) == (selection == None ? BattleAction : BattleCommand);
            }
            test(matches, Str(keyboard ? L"Keyboard (both enemy counts) " : L"Controller (no keycaps) ") +
                              (selection == Attack ? L"attack" : selection == Skill ? L"skill" : L"action"));
        }
    }
    {
        auto grid=battleHud(false,false,None);
        auto cross=grid;
        for(int dx:{-21,3})for(int dy:{-21,3})for(int j=0;j<18;++j)
            std::fill_n(grid.data.data()+size_t(51+dy+j)*grid.w+1835+dx,18,0xffffffffu);
        for(int d=-21;d<=21;++d)for(int sign:{-1,1})
            std::fill_n(cross.data.data()+size_t(51+d)*cross.w+1835+d*sign-1,3,0xffffffffu);
        test(SceneRouter::anchors(grid,grid.rect())==BattleAction && !foreground(grid,grid.rect()).close &&
             SceneRouter::anchors(cross,cross.rect())==MenuPopup && foreground(cross,cross.rect()).close,
             L"16:9 four-square menu is distinct from a diagonal close button");
        for(int gap:{5,6,7,8,9}){
            auto tiles=battleHud(false,false,None);
            for(int dx:{-18-gap,gap})for(int dy:{-18-gap,gap})for(int j=0;j<18;++j)
                std::fill_n(tiles.data.data()+size_t(51+dy+j)*tiles.w+1835+dx,18,0xffffffffu);
            test(!foreground(tiles,tiles.rect()).close && SceneRouter::anchors(tiles,tiles.rect())==BattleAction,
                 L"18px menu tiles with inner offset "+std::to_wstring(gap));
            if(gap==9){
                auto button=battleHud(false,false,None);
                // Center the synthetic formation bars on y=965. At 320..368
                // that sample maps back to y=962.x after bilinear scaling.
                for(auto frame:{&tiles,&button})for(int x=195;x<1080;x+=216)for(int y=960;y<963;++y)
                    std::fill_n(frame->data.data()+size_t(y)*frame->w+x,82,0xff8dda51u);
                for(int d=-21;d<=21;++d)for(int sign:{-1,1})
                    std::fill_n(button.data.data()+size_t(51+d)*button.w+1835+d*sign-4,9,0xffffefccu);
                for(int width=320;width<=1920;width+=16){
                    auto reduced=bilinearBattle(tiles,width);
                    auto closeButton=bilinearBattle(button,width);
                    auto bounds=reduced.rect();
                    test(!foreground(reduced,bounds).close && SceneRouter::anchors(reduced,bounds)==BattleAction,
                         L"2x2 bilinear grid at "+std::to_wstring(width));
                    test(foreground(closeButton,bounds).close && SceneRouter::anchors(closeButton,bounds)==MenuPopup,
                         L"2x2 bilinear X at "+std::to_wstring(width));
                }
            }
        }
        for(int radius:{2,3,4,5}){
            auto xButton=battleHud(false,false,None);
            for(int d=-21;d<=21;++d)for(int sign:{-1,1})
                std::fill_n(xButton.data.data()+size_t(51+d)*xButton.w+1835+d*sign-radius,2*radius+1,0xffffefccu);
            test(foreground(xButton,xButton.rect()).close && SceneRouter::anchors(xButton,xButton.rect())==MenuPopup,
                 L"Preserve X with diagonal radius "+std::to_wstring(radius));
        }

        BattleHud top;
        top.observeFrame(grid,grid.rect(),now);
        for(int i=0;i<8;++i)top.ticker.push_back({BattleHud::Side::Enemy,0,{700,180,120,36},
            std::to_wstring(i),L"공격력 증가",now+500ms,now+i*1ms});
        auto rows=top.buildBlocks();
        bool fit=rows.size()==8;
        for(auto& row:rows){
            auto r=row.box;
            fit&=r.y>=0 && r.bottom()<=grid.h && r.x>=0 && r.right()<=grid.w;
            for(auto& other:rows)if(&row!=&other){
                auto q=other.box;
                fit&=q.right()<=r.x || r.right()<=q.x || q.bottom()<=r.y || r.bottom()<=q.y;
            }
        }
        test(fit,L"Eight top-edge enemy tags wrap below the badge without collisions");
    }
    auto a = battleHud(true, true, Attack);
    auto b = battleHud(true, true, Skill);
    auto keysOnly = a;
    std::fill(keysOnly.data.begin() + 610 * keysOnly.w, keysOnly.data.begin() + 940 * keysOnly.w, 0xff271d27);
    test(commandSelection(keysOnly, keysOnly.rect()) == None &&
             SceneRouter::anchors(keysOnly, keysOnly.rect()) == BattleCommand,
         L"Single-target keyboard strip keeps Commands during Tab animation between rings");
    Block shield{BlockKind::Ui, {1700, 635, 150, 38}, L"☆シールド", {}};
    Block normal{BlockKind::Ui, {1540, 924, 84, 30}, L"通常攻擊", {}};
    test(cleanUiLine(shield) && shield.ja == L"シールド" && shield.box.x > 1700 &&
             cleanUiLine(normal) && normal.ja == L"通常攻撃", L"Shield ornament and attack OCR use clean labels");
    auto tab = [&](const Frame& before, const Frame& after) {
        ScanState state;
        state.route = ScanRoute::Commands;
        state.initialized = state.anchors.showingUi = true;
        state.anchors.screen = before.hash(before.rect(), false);
        // The only translated box is a fixed guide. The ring alone must invalidate it.
        auto guide=Roi{.411,.955,.073,.023}.pixels(before.rect());
        state.anchors.ui.begin(before, state.anchors.screen, {{BlockKind::Ui, guide, L"スキル切替", L"스킬 전환"}});
        state.scheduler.automatic.start(now - 100ms,AutoScan::Start::PreservePending);
        auto hash = after.hash(after.rect(), false);
        bool skip = false;
        return !(state.anchors.changes=state.anchors.ui.observe(before, state.anchors.screen, UiPhase::displayed, true)).stale &&
               state.observeUi(after, after.rect(), hash, now, false, skip) && state.anchors.changes.selectionChanged &&
               !state.scheduleRefresh(now, state.discontinuity(after, hash, false)) && state.scheduler.automatic.due(now);
    };
    test(tab(a, b) && tab(b, a), L"Tab changes selection immediately despite 900 ms auto cooldown");
    {
        ScanState state;
        state.route = ScanRoute::Commands;
        bool skip = false;
        auto observe = [&](const Frame& frame) {
            return state.observeUi(frame, frame.rect(), frame.hash(frame.rect(), false), now, false, skip);
        };
        observe(a);
        state.initialized = true;
        for (int i = 0; i < 2; ++i) {
            state.scheduler.automatic.start(now);
            state.clearAfterScan(true, now);
        }
        bool asleep = !state.scheduler.automatic.isPending() && !state.anchors.showingUi && !observe(a) && !observe(keysOnly);
        test(asleep && observe(b) && !state.scheduleRefresh(now, false) && state.uiDue(now),
             L"Tab rearms Commands after two empty scans and a ring animation gap");
    }
    for (auto route : {ScanRoute::Full, ScanRoute::Commands, ScanRoute::Skills}) {
        ScanState state;
        state.route = route;
        state.initialized = state.anchors.showingUi = true;
        state.anchors.screen = a.hash(a.rect(), false);
        // A compact local label on the old rim disappears on the next frame.
        // One changing control out of three is a local refresh (<50%).
        state.anchors.ui.begin(a, state.anchors.screen, {{BlockKind::Ui, {1678, 879, 8, 14}, L"通常攻撃", L"일반 공격"},
                                        {BlockKind::Ui, {810,1031,100,28}, L"スキル切替", L"스킬 전환"},
                                        {BlockKind::Ui, {1396,1030,35,34}, L"倍速", L"배속"}});
        auto hash = b.hash(b.rect(), false);
        bool skip = false;
        bool changed = state.observeUi(b, b.rect(), hash, now, false, skip);
        bool kept = !state.scheduleRefresh(now, state.discontinuity(b, hash, false)) &&
                    !state.scheduleRefresh(now + 300ms, false) && state.scheduler.automatic.due(now + 400ms);
        bool retry = !state.scheduleRefresh(now + 410ms, false, true) && state.scheduler.automatic.due(now + 410ms);
        auto cut = state.anchors.screen;
        cut.fill(240);
        bool hard = (state.scheduleRefresh(now, state.discontinuity(b, cut, false)) == (route != ScanRoute::Skills)) &&
                    state.scheduleRefresh(now, state.discontinuity(b, hash, true));
        bool empty = state.clearAfterScan(true, now);
        if (route == ScanRoute::Skills) empty = !empty && state.anchors.showingUi && state.clearAfterScan(true, now + 180ms);
        test(changed && kept && retry && hard && empty && !state.anchors.showingUi,
             L"Local refresh retains layer, hard change and confirmed empty clear / " + std::to_wstring(int(route)));
    }
    for (bool panel : {false,true}) {
        ScanState state;
        state.route=ScanRoute::Commands;
        state.initialized=state.anchors.showingUi=true;
        state.anchors.screen=a.hash(a.rect(),false);
        state.anchors.ui.begin(a,state.anchors.screen,{{BlockKind::Ui,{1678,879,8,14},L"通常攻撃",{}},{BlockKind::Ui,{810,1031,100,28},L"スキル切替",{}}});
        auto hash=b.hash(b.rect(),false);
        bool skip=false;
        test(state.observeUi(b,b.rect(),hash,now,panel,skip) && state.anchors.changes.selectionChanged &&
             state.anchors.changes.replaced && state.discontinuity(b,hash,false),
             panel ? L"Panel change preserves half-layer invalidation" : L"Ring change preserves half-layer invalidation");
    }
    Cache cache(scratch / L"swap-cache.json");
    Blocks mixed{{BlockKind::Ui, {}, L"戦闘スキル", L"전투 스킬"}, {BlockKind::Ui, {}, L"シールド", {}}};
    std::vector<size_t> paints;
    auto swap = translateUi(mixed, cache, [](auto&, auto&) { return Str(L"실드"); }, [] { return false; },
                            [&](const Blocks& visible) { paints.push_back(visible.size()); }, 2, true);
    test(swap && paints == std::vector<size_t>{2}, L"Replacement publishes once after cached and new labels are ready");
    {
        ScanState state;
        state.anchors.showingUi = true;
        state.anchors.ui.begin(a, {}, {{BlockKind::Ui, {810, 1031, 100, 28}, L"スキル切替", L"스킬 전환"}});
        UiAttempt request;
        Blocks missing{{BlockKind::Ui, {320, 450, 100, 40}, L"未翻訳", {}}};
        request.candidate.begin(b, {}, missing);
        auto failed = translateUi(missing, cache, [](auto&, auto&) -> Str { throw std::runtime_error("offline"); },
                                  [] { return false; }, [&](const Blocks&) { request.commit(state); }, 1, true);
        bool clear = !request.finish(state, missing, now);
        test(!failed && clear && !request.published && state.scheduler.automatic.due(now + 900ms) &&
                 (state.anchors.changes=state.anchors.ui.observe(b, {}, UiPhase::displayed, true)).stale && state.anchors.changes.selectionChanged,
             L"All failed replacement requests signal clear and retry without committing candidate");
    }

    if(!replayInputs({dir/L"v5-replay",dir/L"vid_204116",root/L"refs/video"}))return;
    {
        auto attack=OwnedFrame::load(dir/L"v5-replay/c03_008.png");
        auto skill=OwnedFrame::load(dir/L"v5-replay/c03_020.png");
        require(attack.w==3840 && attack.h==2160 && skill.rect()==attack.rect(),"Expected 4K Tab pair");
        for(bool masked:{false,true}){
            if(masked)for(auto* frame:{&attack,&skill})
                std::fill(frame->data.begin()+2030*frame->w,frame->data.end(),0xff202020u);
            test(SceneRouter::anchors(attack,attack.rect())==BattleCommand && commandSelection(attack,attack.rect())==Attack &&
                 SceneRouter::anchors(skill,skill.rect())==BattleCommand && commandSelection(skill,skill.rect())==Skill &&
                 tab(attack,skill) && tab(skill,attack),masked?L"4K Tab and reverse with lower strip hidden":L"4K Tab and reverse");
        }
    }
    // Independently observed V5 key strips. Endpoints below are exclusive,
    // counted from each new seek at 30 Hz. No legacy 60 Hz labels are reused.
    int commands=0,actions=0,transitions=0;
    auto timeline=[&](const Str& clip,int start,int count,int first,
                      std::initializer_list<std::pair<int,SceneKind>> segments){
        auto paths=waveFrames(clip,start,count);
        ReplayFrames sequence(first,count,[&](int i){return paths.at(i);});
        int index=first;
        for(auto [end,expected]:segments){
            require(end>index && end<=count,"Invalid HUD interval");
            for(;index<end;++index){
                auto frame=sequence.next();
                auto kind=SceneRouter::anchors(*frame,frame->rect());
                test(frame->w==960 && frame->h==540 && kind==expected,
                     std::format(L"30 Hz {} F{} HUD {}",clip,index,int(expected)));
                commands+=kind==BattleCommand;
                actions+=kind==BattleAction;
                transitions+=kind==Unknown;
            }
        }
    };
    timeline(L"tab",6495,180,0,{{131,BattleCommand},{174,BattleAction}});
    timeline(L"action",7343,332,34,{{80,BattleCommand},{332,BattleAction}});
    timeline(L"battle",6877,700,0,{{43,BattleCommand},{169,BattleAction},{185,Unknown},
        {225,BattleCommand},{476,BattleAction},{559,BattleCommand},{576,BattleAction}});
    timeline(L"battle",6877,700,620,{{671,BattleCommand},{700,BattleAction}});
    test(commands==394 && actions==718 && transitions==16,
         std::format(L"Native 30 Hz timeline / {} Commands, {} Actions, {} interstitial",commands,actions,transitions));
    // The retired 60 Hz timeline cannot be inferred from a 30 Hz archive.
    // Use native gameplay frames with known command, targeting and movie HUDs.
    for(auto [id,expected]:{std::pair{24298,BattleCommand},{23224,BattleCommand},{24110,BattleAction}}){
        auto frame=OwnedFrame::load(dir/L"vid_204116"/(std::to_wstring(id)+L".png"));
        test(frame.w==3840 && frame.h==2160 && SceneRouter::anchors(frame,frame.rect())==expected,
             L"Native 4K gameplay HUD / "+std::to_wstring(id));
    }
}

void TestSuite::battleReferenceExclusivity(){
    constexpr int widths[]{320,352,368,384,432,448,854,856,960,1020,1032,1280,1368,1920,2000,2560,3840};
    std::set<int> sweep(std::begin(widths),std::end(widths));
    for(int width=320;width<=1920;width+=16)sweep.insert(width);
    auto soloScales=[&](const OwnedFrame& original,const Str& name){
        FrameAnalysis facts;
        for(int width:sweep){
            auto frame=bilinearBattle(original,width);
            auto view=frame.view();
            auto label=std::format(L"{} / {}x{}",name,width,frame.h);
            bool recognized=true,isolated=true;
            for(auto profile:{LayoutProfile::keyboardOnly(),LayoutProfile::mixed()}){
                auto f=facts.borrow(frame,profile);
                auto rows=storyGuides(f,view);
                recognized&=!f.movie(view) && guideLayout(f,view)==GuideLayout::SkipOnly &&
                    SceneRouter::anchors(f,view)==SceneKind::Story && rows.size()==1 &&
                    rows.front().ja==L"スキップ" && rows.front().ko==L"건너뛰기" &&
                    rows.front().box==hudBox(view,3575,2050,3810,2146);
            }
            for(auto profile:{LayoutProfile::touchOnly(),LayoutProfile::hybrid(),LayoutProfile::controllerOnly()}){
                auto f=facts.borrow(frame,profile);
                isolated&=guideLayout(f,view)==GuideLayout::None && storyGuides(f,view).empty();
            }
            test(recognized,L"Solo Y + mouse on PC / "+label);
            test(isolated,L"No solo guide without keyboard / "+label);
        }
    };
    const auto solo=dir/L"cutscene_solo_skip_2026-12-31.jpg";
    if(hasFixture(solo))soloScales(OwnedFrame::load(solo),L"full frame");
    const auto folder=root/L"refs/jp";
    if(!replayInputs({folder}))return;
    std::vector<Path> expected,actual;
    for(auto stamp:{
        L"215926",L"215948",L"220021",L"220024",L"220029",L"220048",L"220100",L"220208",L"220225",
        L"220315",L"220326",L"220329",L"220336",L"220357",L"220426",L"220439",L"220450",L"220454",
        L"220500",L"220812",L"220823",L"220831",L"220908",L"220923",L"220931",L"220934",L"220942",
        L"221045",L"221050",L"221052",L"221056",L"221101",L"221120",L"221123",L"221146",L"221149",
        L"221233",L"221316",L"221345",L"221348",L"221410",L"221630",L"221636",L"221639",L"221749"
    })expected.push_back(folder/(Str(L"스크린샷 2026-12-26 ")+stamp+L".png"));
    for(auto name:{L"live-bubble-aq",L"live-cutscene-aq",L"live-cutscene-aq2",L"live-cutscene-wakatta",
                   L"live-pictura-rankup",L"live-result-katakana"})
        expected.push_back(folder/(Str(name)+L".jpg"));
    if(fs::is_directory(folder))for(const auto& file:fs::directory_iterator(folder))
        if(file.is_regular_file() && (file.path().extension()==L".png" || file.path().extension()==L".jpg"))
            actual.push_back(file.path());
    std::ranges::sort(actual);
    std::ranges::sort(expected);
    if(actual.size()!=51 || actual!=expected){
        test(false,L"refs/jp requires exactly the reviewed 45 PNG and 6 JPG captures");
        return;
    }
    ReplayFrames shots(actual);
    int positives=0,negatives=0;
    for(const auto& path:actual){
        auto name=path.stem().wstring();
        bool command=name.ends_with(L"221050") || name.ends_with(L"221636");
        auto shot=shots.next();
        bool detected=SceneRouter::anchors(*shot,shot->view())==SceneKind::BattleCommand;
        if(command && detected)++positives;
        if(!command && !detected)++negatives;
        test(detected==command,L"Command exclusivity / "+name);
        // 220357 has the same lone Y + mouse below two film subtitles.
        const bool skip=guideLayout(*shot,shot->view())==GuideLayout::SkipOnly;
        if(name.ends_with(L"220357")){
            soloScales(*shot,L"letterbox");
            StoryTracker tracker;
            Cache cache;
            test(skip && storyLayout(cfg,*shot,shot->view()).subtitles &&
                 tracker.refreshGuides(*shot,shot->view(),true,cache,Clock::now()) &&
                 tracker.guides.size()==1 && tracker.guides.front().ko==L"건너뛰기",
                 L"Solo Skip with letterboxed subtitles / "+name);
        }else{
            test(!skip,L"No solo Skip / "+name);
            for(int width:widths){
                if(width==shot->w)continue;
                auto scaled=bilinearBattle(*shot,width);
                test(guideLayout(scaled,scaled.view())!=GuideLayout::SkipOnly,
                     std::format(L"No scaled solo Skip / {} / {}",name,width));
            }
        }
    }
    test(positives==2 && negatives==49,std::format(L"refs/jp {}/51 · positive {}/2 · negative {}/49",
                                                  positives+negatives,positives,negatives));
}
}
