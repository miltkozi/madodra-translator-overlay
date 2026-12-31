#include "ui_layout.h"
#include "video8.h"

namespace md {
void TestSuite::video8Frames(){
    auto check=[&](bool ok,Str label){test(ok,L"V8 "+label);};
    auto t=Clock::time_point{}+10s;
    auto folder=dir/L"v8_refs";
    if(!fs::is_directory(folder)){recordSkip(L"V8 reference folder missing");return;}
    TestSuite coverage;
    coverage.skipped=1;
    check(coverage.failed(true) && !coverage.failed(false),L"P2-11 strict verification rejects skipped coverage");
    constexpr const wchar_t* references[]{
        L"05_acquire_hover_tooltip.jpg",
        L"05_result_coin_hover_tooltip.jpg",
        L"06_nodemap_guide_kanji.jpg",
        L"07_result_left_align.jpg",
        L"08_mainquest_madoka_side_sorana.jpg",
        L"08_mainquest_sorana_side_madoka.jpg",
        L"09_quest_panel_swords_divider.jpg",
        L"10_boxwitch_dualbubble.jpg",
        L"11_enemy_info_boxwitch.jpg",
        L"13_mission_challenge_selected.jpg",
        L"14_player_lvup_4row_snow.jpg",
        L"15_narration_6line.jpg",
        L"16_narration_clock_933.jpg",
        L"17_gacha_banner_overflow.jpg",
        L"18_gacha_result_afterimage.jpg",
        L"19_gacha_scroll_crop.jpg",
        L"19_gacha_scroll_full.jpg",
        L"20_gacha_reveal_madoka.jpg",
        L"21_home_bright_cathedral.jpg",
        L"22_scratch_back_arrow.jpg",
        L"22_scratch_back_arrow_crop.png",
    };
    Sweeps8 sweeps;
    const bool full=selected(L"video8");
    if(!full){
        // The classifier and splitGuides are independent of OCR.
        for(auto name:references){
            auto file=folder/name;
            Str id=file.stem().wstring();
            bool mouse=selected(L"video8.mouse") && id.starts_with(L"08_");
            if(!selected(L"video8.player") && !mouse)continue;
            if(!fs::is_regular_file(file)){recordSkip(L"V8 missing "+file.filename().wstring());continue;}
            auto source=fixtureFrame(file);
            if(selected(L"video8.player"))sweeps.add(id,source).player=reserveChecks(1);
            if(mouse)sweeps.add(id,source).mouse=reserveChecks(1);
        }
        if(!selected(L"video8.bench") && !selected(L"video8.acquire"))return sweeps.run(*this);
    }
    const auto backend=replayGpu();
    if(!fs::exists(root/L"ocr_gpu/madodra_ocr_gpu.dll") || ocrChoice(backend).index<0){
        sweeps.run(*this);
        recordSkip(L"V8 no GPU selected for "+backend);
        return;
    }
    for(Str model:{L"5s",L"v6m"}){
        if(!fs::is_directory(root/L"ocr_gpu"/(model==L"5s"?L"models_5s":L"models_v6_medium"))){
            recordSkip(L"V8 missing model "+model);
            continue;
        }
        auto& engine=preparedOcr(backend,model);
        logLine(L"V8 "+engine.adapter+L" / "+engine.tier);
        if(!engine.accelerated() || engine.adapter==L"ONNX (CPU)" || engine.tier!=(model==L"5s"?L"5S":L"v6M")){
            recordSkip(L"V8 failed to load "+model);
            continue;
        }
        if(full || selected(L"video8.bench"))benchmarkRefresh(*this,engine,model);
        if(!full && !selected(L"video8.acquire"))continue;
        // Use a real replacement candidate, distinct from the old snapshot.
        // Only the button is removed. Reappearance can be offset by a few
        // pixels, as in the right-hand Home animation in V5 C02.
        auto collectionCycle=[&](const Frame& present,const Frame& restored,Rect box,bool previous){
            auto view=present.rect();
            auto blank=present.clone();
            fill8(blank,box,0xff303030);
            Blocks button{{BlockKind::Ui,box,L"受取",L"수령",{box}}};
            UiObserver old;
            UiChangeSet oldChange;
            old.begin(present,screen8(present),button);
            old.published(button);
            auto gone=screen8(blank);
            if(!(oldChange=old.observe(blank,gone,UiPhase::displayed)).stale || !oldChange.collectionMoved || !old.retireChanged(oldChange))return false;
            UiObserver next;
            UiChangeSet nextChange;
            next.begin(blank,gone,{},previous?&old:nullptr);
            if((nextChange=next.observe(blank,gone,UiPhase::displayed)).stale)return false;
            auto hash=screen8(restored);
            return guideLayout(restored,view)==GuideLayout::Home &&
                   !(nextChange=next.observe(restored,hash,UiPhase::displayed)).stale &&
                   (nextChange=next.observe(restored,hash,UiPhase::displayed)).stale && nextChange.popupAppeared && next.coversArrival(button);
        };
        auto rightHome=dir/L"v5-replay/c02_008.png",rightShift=dir/L"v5-replay/c02_012.png";
        if(full && hasFixture(rightHome) && hasFixture(rightShift)){
            auto homeOwner=fixtureFrame(rightHome),shiftOwner=fixtureFrame(rightShift);
            const auto& right=*homeOwner,&shifted=*shiftOwner;
            Rect box{3629,1129,108,51};
            check(collectionCycle(right,right,box,false) &&
                  collectionCycle(shifted,shifted,{3644,1134,108,51},false),model+L" P1-D right Home anchors");
            check(collectionCycle(right,shifted,box,true),model+L" P1-D right Home restored with 15px shift");
            // Move the control away from either fallback to prove that
            // the previous observed rectangle crosses the scan boundary.
            auto other=right;
            for(int y=box.y;y<box.bottom();++y)
                std::copy_n(right.data.data()+size_t(y)*right.w+box.x,box.w,
                            other.data.data()+size_t(y)*right.w+box.x-640);
            box.x-=640;
            check(collectionCycle(other,other,box,true) && !collectionCycle(other,other,box,false),
                  model+L" P1-D restore at previous nonstandard location");
        }
        for(auto name:references){
            if(!full && !std::wstring_view(name).starts_with(L"05_"))continue;
            auto file=folder/name;
            if(!fs::is_regular_file(file)){recordSkip(L"V8 missing "+file.filename().wstring());continue;}
            Str id=file.stem().wstring();
            auto source=fixtureFrame(file);
            const auto& f=*source;
            auto v=viewport(f.w,f.h);
            auto front=foreground(f,v);
            auto verify=[&](bool ok,Str label){check(ok,model+L" "+id+L" "+label);};
            verify((front.reward==RewardPanel::Player)==id.starts_with(L"14_"),L"14 player rails");
            // Pixel classification is independent of the OCR tier.
            if(full && model==L"5s")sweeps.add(id,source).player=reserveChecks(1);
            if(id.ends_with(L"_crop"))continue;
            if(!id.starts_with(L"14_")){
                constexpr int widths[]{320,336,352,368,384,432,656,720,864};
                std::array<bool,std::size(widths)> results{};
                parallelFor(0,int(std::size(widths)),[&](int i){
                    auto reduced=scaled6(f,widths[i]);
                    results[i]=foreground(reduced,reduced.rect()).reward!=RewardPanel::Player;
                });
                bool rejected=std::ranges::all_of(results,[](bool result){return result;});
                verify(rejected,L"P2-D reject non-Player at intermediate scales");
            }
            bool story=id.starts_with(L"15_") || id.starts_with(L"16_");
            auto rows=engine.scan(f,v,storyLayout(cfg,f,v),!story).value();
            verify(engine.accelerated() && engine.tier==(model==L"5s"?L"5S":L"v6M"),L"P2-11 active model");
            if(!story)splitResultLabels(f,v,rows);
            auto find=[&](const Str& s)->const Block*{
                auto it=std::ranges::find(rows,s,&Block::ja);
                return it==rows.end()?nullptr:&*it;
            };
            auto contains=[&](std::wstring_view s){
                return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(s);});
            };
            auto render=[&]{
                auto captions=rows;
                for(auto& row:captions)if(row.ko.empty())row.ko=L"번역";
                OwnedFrame layer(f.w,f.h);
                verify(draw(layer,f,captions,cfg,v),L"fit");
                return layer;
            };
            if(id.starts_with(L"05_") || id.starts_with(L"20_")){
                if(id.starts_with(L"05_"))sweeps.add(id,source);
                video8Popup(sweeps,engine,model,id,f,rows);
            }
            if(id.starts_with(L"06_")){
                auto smallFrame=scaled6(f,400);
                Blocks previous{{BlockKind::Ui,{138,213,54,10},L"前のポイント",{}}};
                splitGuides(smallFrame,smallFrame.rect(),previous);
                int lost=0;
                if(previous.size()==1){
                    auto box=previous.front().box;
                    for(int y=213;y<223;++y)for(int x=159;x<192;++x)
                        if(luminance(smallFrame.data[size_t(y)*400+x])>=155)
                            lost+=x<box.x || x>=box.right() || y<box.y || y>=box.bottom();
                }
                verify(previous.size()==1 && previous.front().box.x<=159 && previous.front().box.right()>=192 && !lost,
                       L"P2-2 node-map validated caption loses zero lit pixels");
                auto layer=render();
                for(auto [ja,x,w]:std::initializer_list<std::tuple<Str,int,int>>{
                    {L"前のポイント",793,167},{L"階層移動",1082,117},{L"記憶の光詳細",1278,173}}){
                    auto b=find(ja);
                    verify(b && b->box.x<=x+6 && b->box.right()>=x+w-6 &&
                           coveredGlyphs(f,layer,{x,1074,w,39}) && clear8(layer,{x-62,1070,57,44}),L"6 "+ja);
                }
            }
            if(id.starts_with(L"07_")){
                int count=0;
                for(const auto& b:rows)if(b.box.x>v.w/2 && b.box.y<v.h*8/10 &&
                    captionStyle(b,f,v,cfg)==TextStyle::Leading && b.lines.size()==1)++count;
                Blocks titles;
                for(size_t index=0;index+1<rows.size() && rows[index].leading;index+=2){
                    const auto& b=rows[index];
                    titles.push_back(b);
                    titles.back().leading=false;
                    titles.back().singleLine=true;
                }
                splitResultLabels(f,v,titles);
                verify(titles.size()==5 && std::ranges::all_of(titles,&Block::leading),L"P2-F standalone roster titles");
                auto standalone=rows;
                std::ranges::reverse(standalone);
                for(auto& b:standalone){b.leading=false;b.singleLine=true;}
                splitResultLabels(f,v,standalone);
                verify(std::ranges::count(standalone,true,&Block::leading)==10 &&
                       std::ranges::all_of(standalone,[](const Block& b){return b.leading==(b.ja!=L"次へ");}),
                       L"P2-F all ten standalone titles and names align independent of detection order");
                verify(count==10 && find(L"次へ") && !find(L"次へ")->leading,L"7 five leading title/name pairs only");
            }
            if(id.starts_with(L"08_") || id.starts_with(L"13_") || id.starts_with(L"22_")){
                auto layer=render();
                auto header=find(id.starts_with(L"08_")?L"メインクエスト":id.starts_with(L"13_")?L"ミッション":L"スクラッチ");
                verify(header && header->box.x>=128 && clear8(layer,{30,18,91,70}),L"22 arrow and divider untouched");
                if(id.starts_with(L"08_")){
                    Str title=id.starts_with(L"08_mainquest_madoka")?L"마법소녀 마도카☆마기카":L"마법소녀 소라나☆마기카";
                    auto sub=std::ranges::find(rows,title,&Block::ko);
                    verify(sub!=rows.end() && sub->noErase && !clear8(layer,sub->box) && clear8(layer,{0,204,2000,272}) &&
                           !contains(L"房法") && !contains(L"麦が"),L"8 single subtitle below uncovered carousel");
                    if(sub!=rows.end()){
                        int width=0;
                        int y=sub->box.y+sub->box.h/2;
                        for(int x=0;x<f.w;++x)width+=layer.data[size_t(y)*f.w+x]!=0;
                        verify(width>155 && width<360,L"Polish B measured subtitle padding");
                    }
                    if(model==L"5s")sweeps.add(id,source).mouse=reserveChecks(1);
                    auto tiny=scaled6(f,320);
                    Blocks merged{{BlockKind::Ui,{173,171,59,7},L"クエスト選択",{}}};
                    splitGuides(tiny,tiny.rect(),merged);
                    verify(merged.size()==1 && merged.front().box.x>=203 && merged.front().box.right()>=229,
                           L"P2-4 low-resolution independent mouse component");
                    Blocks equal{{BlockKind::Ui,{173,171,54,7},L"クエスト選択",{}}};
                    splitGuides(tiny,tiny.rect(),equal);
                    verify(equal.size()==1 && equal.front().box.x>=203 && equal.front().box.right()>=227,
                           L"P2-E equality at mouse left edge protects x196 through x202");
                    for(int width:{320,384}){
                        auto reduced=scaled6(f,width);
                        int x=width==320?173:208;
                        int y=reduced.h*guideInkTop/1000,endY=reduced.h*guideInkEnd/1000;
                        int mouse=width==320?196:234,afterMouse=width==320?203:243;
                        int first=width==320?222:278,last=width==320?234:278;
                        int clipped=0,observed=0;
                        bool caption=true;
                        for(int end=first;end<=last;++end){
                            Blocks group{{BlockKind::Ui,{x,y,end-x,endY-y},L"クエスト選択",{}}};
                            splitGuides(reduced,reduced.rect(),group);
                            if(group.size()!=1){caption=false;continue;}
                            auto box=group.front().box;
                            caption&=box.x>=afterMouse && box.x<=afterMouse+6 && box.right()>=end-2;
                            for(int j=y;j<endY;++j)for(int i=mouse;i<afterMouse;++i){
                                if(luminance(reduced.data[size_t(j)*width+i])<199)continue;
                                ++observed;
                                clipped+=i>=box.x && i<box.right();
                            }
                        }
                        verify(caption && observed>0 && clipped==0,L"P2-2 mouse pixels clipped "+
                               std::to_wstring(clipped)+L"/"+std::to_wstring(observed)+L" at "+std::to_wstring(width));
                    }
                    verify(find(L"クエスト選択") && clear8(layer,{1210,1070,61,45}),L"6 mouse glyph");
                }else if(id.starts_with(L"13_")){
                    auto tab=find(L"期間限定");
                    verify(tab && tab->box.x>=100 && clear8(layer,{35,590,60,79}) && find(L"チャレンジ") &&
                           find(L"デイリー") && !contains(L"ディリー"),L"13 sidebar and star");
                    verify(find(L"あと2日23時間") && find(L"挑戦") && !contains(L"挑戦\n"),L"13 independent countdown");
                }
            }
            if(id.starts_with(L"09_")){
                auto layer=render();
                auto attr=find(L"推奨属性");
                verify(find(L"パーティ") && find(L"推奨") && attr && attr->ko==L"추천 속성" && attr->box.x>=1428 &&
                       clear8(layer,{1030,457,54,166}) && clear8(layer,{1290,460,135,165}),L"9 swords, values and dividers");
            }
            if(id.starts_with(L"10_")){
                auto panel=f.dualBubble(v);
                auto ink=f.speechInkBounds(panel);
                auto moving=f;
                fill8(moving,{1240,148,152,143},0xff101020);
                auto state=std::make_unique<ScanState>();
                auto& s=*state;
                s.anchors.observePanel(f,panel);
                UiObserver snap;
                snap.begin(f,screen8(f),rows);
                verify(panel.w && ink.x>=panel.x && ink.right()<=panel.right() && !s.anchors.observePanel(moving,moving.speechPanel(v)) &&
                       !snap.observeGrowth(moving) && !snap.observeGrowth(moving) && contains(L"なんの話"),L"10 moving wall outside dual speech ink");
                auto jitter=f;
                fill8(jitter,{panel.x-10,164,11,120},0xfff8eee2);
                verify(jitter.dualBubble(v)!=panel && !snap.observeGrowth(jitter),L"10 one-step panel jitter");
                bool jitterFree=true;
                for(int i=0;i<20;++i){
                    auto& sample=i%2?f:jitter;
                    jitterFree&=!s.anchors.observePanel(sample,sample.speechPanel(v));
                }
                verify(jitterFree,L"P2-1 alternating panel keeps fixed hash grid");
                auto contracted=f;
                fill8(contracted,{panel.x,panel.y,30,panel.h},0xff302030);
                auto inner=contracted.dualBubble(v);
                verify(inner.x-panel.x==30 && !s.anchors.observePanel(contracted,inner) && !snap.observeGrowth(contracted) &&
                       !s.anchors.observePanel(f,panel),L"P2-C 30px contraction keeps common interior");
                fill8(jitter,panel,0xff141414);
                verify(snap.observeGrowth(jitter),L"10 actual panel loss");
            }
            if(id.starts_with(L"14_")){
                for(int width:{320,333,336,352,363,368,369,384,432,443,640,656,720,800,864,1024,1280,1920,3840}){
                    auto smallFrame=scaled6(f,width);
                    verify(foreground(smallFrame,smallFrame.rect()).reward==RewardPanel::Player,
                           L"P2-D scaled snowy rails "+std::to_wstring(width));
                }
            }
            if(id.starts_with(L"11_") || id.starts_with(L"17_")){
                auto centered=[&](Str text){
                    auto b=find(text);
                    if(!b || b->leading)return false;
                    auto word=*b;
                    word.ko=L"가";
                    RefreshLayer layer;
                    if(!drawCached(layer,f,{word},cfg))return false;
                    auto r=word.box;
                    int left=r.right(),right=r.x;
                    auto textPixels=layer.text().pixels();
                    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x)
                        if((textPixels[size_t(y)*f.w+x]>>24)>160){left=std::min(left,x);right=std::max(right,x);}
                    return left<right && abs(left+right-r.x-r.right())<r.w/4;
                };
                verify(id.starts_with(L"11_")?centered(L"詳細"):centered(L"1回引く") && centered(L"10回引く"),
                       L"P2-5 non-roster gold labels stay centered");
            }
            if(id.starts_with(L"11_") || id.starts_with(L"21_")){
                bool home=id.starts_with(L"21_");
                auto label=find(home?L"受取":L"弱点属性");
                verify(home?(guideLayout(f,v)==GuideLayout::Home && !contains(L"ほどかマキカ")):front.close,L"11/21 anchor");
                if(!label){verify(false,L"tracked ink missing");continue;}
                UiObserver snap;
                UiChangeSet snapChange;
                snap.begin(f,screen8(f),rows);
                bool stable=true;
                for(int i=0;i<6;++i){
                    auto moving=f;
                    auto r=label->box;
                    // Change the background under a fixed glyph without touching
                    // the bright cores, then sweep a high-contrast patch nearby.
                    for(int y=r.y;y<r.bottom();++y)for(int x=r.x;x<r.right();++x){
                        auto& p=moving.data[size_t(y)*f.w+x];
                        if(luminance(p)<125 && x%3==0)p+=0x444444;
                    }
                    for(int x=640;x<1020;x+=8+i*2)fill8(moving,{x,445,5,140},0xffeeeeee);
                    const auto movingHash=screen8(moving);
                    stable&=!(snapChange=snap.observe(moving,movingHash,UiPhase::autoRequest)).stale && !snapChange.popupAppeared;
                    stable&=!(snapChange=snap.observe(moving,movingHash,UiPhase::displayed)).stale && !snapChange.popupAppeared && !snapChange.collectionMoved;
                }
                verify(stable,L"11/21 stable ink through animated background");
                if(!home){
                    auto falsePanel=f;
                    fill8(falsePanel,{266,167,288,127},0xfff6eedd);
                    auto scanned=engine.scan(falsePanel,v,storyLayout(cfg,falsePanel,v),true).value();
                    UiObserver modal;
                    const auto panelHash=screen8(falsePanel);
                    modal.begin(falsePanel,panelHash,rows);
                    auto observer=std::make_unique<ScanState>();
                    verify(!observer->anchors.observePanel(falsePanel,{224,141,326,159}) && foreground(falsePanel,v).close && !falsePanel.dualBubble(v).w && !falsePanel.speechPanel(v).w &&
                           !snap.observeGrowth(falsePanel) && !modal.observeGrowth(f) &&
                           !(snapChange=snap.observe(falsePanel,panelHash,UiPhase::autoRequest)).stale &&
                           std::ranges::find(scanned,L"敵情報",&Block::ja)!=scanned.end() &&
                           std::ranges::find(scanned,L"弱点属性",&Block::ja)!=scanned.end(),
                           L"P1-C modal owns pale speech-like patch and full OCR");
                    bool held=true;
                    for(int phase=0;phase<8;++phase){
                        auto stripes=f;
                        for(int y=993;y<1042;++y)for(int x=270;x<319;++x)
                            stripes.data[size_t(y)*f.w+x]=((x+phase*4)%8)<4?0xfffafafa:0xff222222;
                        held&=!(snapChange=snap.observe(stripes,screen8(stripes),UiPhase::autoRequest)).stale;
                    }
                    verify(held,L"P1-5 periodic stripes beside enemy caption cannot cancel");
                }else{
                    for(int width:{320,368,432}){
                        auto reduced=scaled6(f,width);
                        auto slot=Roi{.123,.507,.033,.039}.pixels(reduced.rect());
                        verify(collectionCycle(reduced,reduced,slot,false) && collectionCycle(reduced,reduced,slot,true),
                               L"P1-D averaged left Home reacquires "+std::to_wstring(width));
                    }
                    auto chapter=find(L"3章スタート");
                    auto layer=render();
                    verify(chapter && chapter->box.right()>=1746 && coveredGlyphs(f,layer,{1694,383,52,26}) &&
                           clear8(layer,{1762,378,16,35}),L"Polish A full chapter tail with transparent chevron");
                    auto bright=f;
                    auto area=label->box;
                    for(int y=area.y;y<area.bottom();++y)for(int x=area.x;x<area.right();++x){
                        auto& p=bright.data[size_t(y)*f.w+x];
                        if(luminance(p)<125)p+=0x464646;
                    }
                    auto homeScan=std::make_unique<ScanState>();
                    auto& homeState=*homeScan;
                    homeState.route=ScanRoute::Full;
                    homeState.anchors.screen=screen8(f);
                    bool skip=false;
                    homeState.observeUi(f,v,homeState.anchors.screen,t,false,skip);
                    homeState.initialized=homeState.anchors.showingUi=true;
                    homeState.anchors.ui.begin(f,homeState.anchors.screen,rows);
                    auto shown=rows;
                    for(auto& b:shown)if(b.ko.empty())b.ko=L"번역";
                    homeState.anchors.ui.published(shown);
                    const auto brightHash=screen8(bright);
                    verify(!homeState.observeUi(bright,v,brightHash,t+25ms,false,skip) &&
                           !homeState.discontinuity(bright,brightHash,false),L"P1-6 Home background +70 preserves cores");
                    fill8(bright,area,0xff191919);
                    auto hash=screen8(bright);
                    bool change=homeState.observeUi(bright,v,hash,t+50ms,false,skip);
                    bool hard=homeState.discontinuity(bright,hash,false);
                    auto kept=homeState.anchors.ui.retireChanged(homeState.anchors.changes);
                    verify(change && !hard && kept && kept->size()+1==rows.size() &&
                           std::ranges::find(*kept,L"受取",&Block::ja)==kept->end(),L"P1-6 retire only collection label");
                    if(kept){
                        homeState.anchors.ui.begin(bright,hash,*kept);
                        homeState.anchors.screen=hash;
                        fill8(bright,area,0xff5f5f5f);
                        bool quiet=true;
                        const auto quietHash=screen8(bright);
                        for(int n=0;n<4;++n)quiet&=!homeState.observeUi(bright,v,quietHash,t+100ms,false,skip);
                        auto restored=screen8(f);
                        verify(quiet && !homeState.observeUi(f,v,restored,t+125ms,false,skip) &&
                               homeState.observeUi(f,v,restored,t+150ms,false,skip) && homeState.anchors.changes.popupAppeared &&
                               homeState.anchors.ui.coversArrival(rows) && !homeState.anchors.ui.coversArrival(*kept) &&
                               !homeState.discontinuity(f,restored,false) && !homeState.scheduleRefresh(t+150ms,false) &&
                               homeState.uiDue(t+300ms),L"P1-D Home reappears after replacement without background trigger");
                        UiObserver missed;
                        missed.begin(f,restored,*kept);
                        verify(!missed.observe(f,restored,UiPhase::displayed).stale && !missed.observe(f,restored,UiPhase::displayed).stale,
                               L"P1-D unchanged slot cannot schedule an endless OCR loop");
                        homeState.anchors.ui.begin(f,restored,rows);
                        verify(!(homeState.anchors.changes=homeState.anchors.ui.observe(f,restored,UiPhase::displayed)).stale,L"P1-D collection reacquired");
                    }
                }
                auto gone=f;
                fill8(gone,label->box,0xff151515);
                verify((snapChange=snap.observe(gone,screen8(gone),UiPhase::autoRequest)).stale && (!home || snapChange.collectionMoved),L"11/21 real loss");
            }
            if(story){
                bool six=id.starts_with(L"15_");
                auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
                verify(body!=rows.end() && body->lines.size()==(six?6u:4u) &&
                       (six?(contains(L"9月16日") && contains(L"シュガースター船内")):contains(L"\n9:33\n")),L"15/16 all source lines");
                if(body==rows.end())continue;
                body->ko=six?L"9월 16일\n10:45\n엔젤 래더\n고도 5만 킬로미터 지점\n고궤도 정거장 달행 출발 게이트\n슈가스타 선내":
                             L"9월 18일\n9:33\n달 궤도상\n고도 500킬로미터 지점";
                RefreshLayer layer;
                bool spaced=drawCached(layer,f,{*body},cfg);
                int previous=0;
                for(auto r:body->lines){
                    int y=r.y+r.h/2;
                    spaced&=y-previous>60 && !clear8(layer.text(),{700,y-15,600,30}) &&
                            clear8(layer.text(),{700,y-42,600,9});
                    previous=y;
                }
                // The screen capture includes a bright mouse pointer beside the
                // text. It must survive, unlike every high-luminance glyph core.
                auto cursor=six?Rect{1436,542,21,28}:Rect{1166,530,19,26};
                verify(clear8(*layer.image(),cursor),L"15/16 mouse pointer untouched");
                auto band=narrationBand.pixels(v);
                bool erased=true;
                for(int y=band.y;y<band.bottom();++y)for(int x=band.x;x<band.right();++x){
                    if(x>=cursor.x && x<cursor.right() && y>=cursor.y && y<cursor.bottom())continue;
                    auto i=size_t(y)*f.w+x;
                    if(luminance(f.data[i])>=199 && (layer.image()->data[i]>>24)<250)erased=false;
                }
                verify(spaced,L"15/16 original pitch");
                verify(erased,L"15/16 complete erasure");
            }
            if(id.starts_with(L"17_") || id.starts_with(L"19_")){
                auto desc=std::ranges::find_if(rows,[](const Block& b){return b.ja.contains(L"開催期間");});
                bool first=id.starts_with(L"17_");
                verify(desc!=rows.end() && desc->box.bottom()<=bannerBody.pixels(v).bottom() &&
                       !desc->ja.contains(L"60%") && find(L"10回引く") && find(L"ガチャの切替") &&
                       (first?(find(L"★4以上1体確定") && find(L"選択したキオク獲得まで") && contains(L"5確率60%")):
                              bool(find(L"ピックアップ獲得まで"))),L"17 separate badges, header, guide and buttons");
                if(first){
                    auto layer=render();
                    verify(contains(L"ボーナスガチャ") && !clear8(layer,{1146,363,39,25}),L"17 bright promo prefix");
                    continue;
                }
                auto badge=find(L"PU率60%");
                verify(badge && badge->ko==L"픽업 60%" && badge->clipped && badge->singleLine,
                       L"17 pickup rate occupies its own badge");
                auto page=BannerPage::read(f,v);
                auto on=std::ranges::count_if(page.scroll,[](int n){return n>=30;});
                auto flash=f;
                fill8(flash,{1090,306,697,121},0xfffafafa);
                fill8(flash,{1804,306,120,121},0xffd9bd70);
                auto next=BannerPage::read(flash,v);
                verify(on>=10 && on<=15 && !page.changed(next) && page.scroll==next.scroll,L"19 isolated gold thumb, promo flash");
                auto moved=f;
                for(int y=305;y<345;++y)for(int x=1796;x<1802;++x)
                    std::swap(moved.data[size_t(y)*f.w+x],moved.data[size_t(y+42)*f.w+x]);
                auto flare=f;
                fill8(flare,{1796,357,6,12},0xfff1b555);
                auto flooded=f;
                fill8(flooded,{1796,305,6,83},0xfff1b555);
                verify(!page.scrollChanged(BannerPage::read(flare,v)) &&
                       !page.scrollChanged(BannerPage::read(flooded,v)),L"P1-7 warm promo on rail is not displacement");
                auto nudged=f;
                for(int y=305;y<351;++y)for(int x=1796;x<1802;++x)
                    nudged.data[size_t(y)*f.w+x]=f.data[size_t(y<311?y+40:y-6)*f.w+x];
                for(int width:{320,329,338,352,640}){
                    auto a=scaled6(f,width),b=scaled6(moved,width);
                    auto before=BannerPage::read(a,a.rect()),after=BannerPage::read(b,b.rect());
                    auto warm=scaled6(flare,width);
                    verify(!before.scrollChanged(BannerPage::read(warm,warm.rect())),
                           L"P2-B scaled flash rejected "+std::to_wstring(width));
                    if(width==320 || width==338 || width==352){
                        auto smallMove=scaled6(nudged,width);
                        auto shifted=BannerPage::read(smallMove,a.rect());
                        const auto baseHash=screen8(a),shiftHash=screen8(smallMove),warmHash=screen8(warm);
                        UiObserver compact;
                        UiChangeSet compactChange;
                        compact.begin(a,baseHash,{});
                        verify(before.scrollShift(shifted)==2 && compact.snapshot().isBanner() &&
                               !(compactChange=compact.observe(smallMove,shiftHash,UiPhase::displayed)).stale &&
                               (compactChange=compact.observe(smallMove,shiftHash,UiPhase::displayed)).stale && !compactChange.replaced,
                               L"P2-B confirm subpixel thumb after two observations "+std::to_wstring(width));
                        compact.begin(a,baseHash,{});
                        verify(!(compactChange=compact.observe(smallMove,shiftHash,UiPhase::displayed)).stale &&
                               !(compactChange=compact.observe(a,baseHash,UiPhase::displayed)).stale &&
                               !(compactChange=compact.observe(warm,warmHash,UiPhase::displayed)).stale &&
                               !(compactChange=compact.observe(warm,warmHash,UiPhase::displayed)).stale,
                               L"P2-B transient shift and warm glint stay quiet "+std::to_wstring(width));
                    }
                    verify(before.bins>0 && before.bins<=28 && before.scrollChanged(after),
                           L"P1-7 scaled thumb displacement "+std::to_wstring(width));
                }
                UiObserver snap;
                UiChangeSet snapChange;
                snap.begin(f,screen8(f),rows);
                const auto movedHash=screen8(moved);
                verify(!(snapChange=snap.observe(flash,screen8(flash),UiPhase::autoRequest)).stale &&
                       (snapChange=snap.observe(moved,movedHash,UiPhase::autoRequest)).stale && !snapChange.replaced,
                       L"19 discard in-flight scroll only");
                verify(page.scrollChanged(BannerPage::read(moved,v)) && snap.snapshot().isBanner() &&
                       (snapChange=snap.observe(moved,movedHash,UiPhase::displayed)).stale && !snapChange.replaced,L"19 scroll refresh without blank");
            }
        }
    }
    if(afterBench)afterBench([&]{sweeps.run(*this);});
    else sweeps.run(*this);
}
}
