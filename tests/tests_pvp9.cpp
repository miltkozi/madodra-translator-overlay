#include "video8.h"

namespace md {
namespace {
void negativeCases(TestSuite& suite){
    OwnedFrame menu(1280,720);
    auto v=menu.rect();
    fill8(menu,v,0xff468acd);
    auto row=[](Rect r,Str ja){return Block{BlockKind::Ui,r,std::move(ja),{},{r}};};
    Blocks tags{row({250,300,460,52},L"ドキドキ効果UP")};
    arrangeUi(menu,v,tags);
    suite.test(tags.size()==1 && tags.front().ja==L"ドキドキ効果UP",
               L"V9 uniform saturation is not an embedded status icon");

    fill8(menu,v,0xff151625);
    fill8(menu,{398,305,33,39},0xff468acd);
    for(Str fused:{L"スピーピードUP",L"スピーセピードUP",L"スピーしPピードUP"}){
        Blocks collision{row({250,300,460,52},fused)};
        arrangeUi(menu,v,collision);
        suite.test(collision.empty(),L"V9 localized badge within "+fused);
    }
    // A mixed stem with a single badge is still a valid caption.
    OwnedFrame tinyFrame(640,360);
    auto survives=[&](Str text,float confidence,bool leading,bool interior,bool uniform=false){
        fill8(tinyFrame,tinyFrame.rect(),uniform?0xff468acd:0xff151625);
        if(leading)fill8(tinyFrame,{158,205,10,10},0xff468acd);
        if(interior)fill8(tinyFrame,{198,205,10,10},0xff468acd);
        Blocks effect{row({171,203,94,14},text)};
        effect.front().confidence=confidence;
        arrangeUi(tinyFrame,tinyFrame.rect(),effect);
        return std::ranges::count(effect,text,&Block::ja)==1;
    };
    suite.test(!survives(L"スビ-FUP",.70f,true,true) && survives(L"スビ-FUP",.70f,true,false) &&
               survives(L"スビ-FUP",.70f,false,true) && survives(L"スビ-FUP",.70f,false,false,true) &&
               survives(L"スビ-FUP",.96f,true,true) && survives(L"スピードUP",.70f,true,true),
               L"V9 640 mixed-script rejection requires low confidence and two distinct badges");

    auto aliasVisible=[&](Str prefix,Str last){
        fill8(tinyFrame,tinyFrame.rect(),0xff151625);
        Blocks cards{row({111,50,88,15},prefix+L"+135ボイント"),row({121,101,40,10},L"Lv.135"),
                     row({111,123,89,16},prefix+L"+135ポイント"),row({120,173,42,12},L"Lv.106"),
                     row({113,197,81,14},last+L"+90ボイント"),row({171,212,41,16},L"ナマエ")};
        arrangeUi(tinyFrame,tinyFrame.rect(),cards);
        return std::ranges::count(cards,L"ナマエ",&Block::ja)==1;
    };
    suite.test(!aliasVisible(L"瞑利時",L"勝利時") && aliasVisible(L"瞑利時",L"勝負時") &&
               aliasVisible(L"勝利",L"勝負") && aliasVisible(L"勝利時",L"勝利"),
               L"V9 640 tolerate one differing glyph only on equal long reward prefixes");
    for(Str unit:{L"%",L"pt"}){
        auto stat=L"攻撃力+5"+unit,large=L"攻撃力+100"+unit;
        Blocks rows{row({120,110,135,23},stat),row({121,260,188,34},large)};
        arrangeUi(menu,v,rows);
        suite.test(rows.size()==2 && rows[0].ja==stat && rows[1].ja==large,
                   L"V9 retain small and large stat units "+unit);
    }

    for(int shift:{0,70}){
        Blocks cards;
        for(int i=0;i<3;++i){
            int y=60+i*190+(i==2?shift:0);
            cards.push_back(row({180,y,220,30},L"獲得+25ポイント"));
            if(i<2)cards.push_back(row({200,y+125,90,30},i?L"lv.12":L"LV.35"));
            else cards.push_back(row({315,y+42,110,36},L"テスト"));
        }
        arrangeUi(menu,v,cards);
        suite.test(std::ranges::count(cards,L"テスト",&Block::ja)==(shift?1:0),
                   shift?L"V9 retain unrelated off-pitch caption":L"V9 infer missing level from aligned cards");
    }

    // A symmetric dark panel with a gold heading and centered text can
    // still be an ordinary menu. Neither footer nor bare text is a button.
    fill8(menu,v,0xff777777);
    fill8(menu,{180,40,920,640},0xff191920);
    auto heading=row({560,66,160,30},L"設定");
    for(int x=566;x<715;x+=9)fill8(menu,{x,70,4,21},0xffffd586);
    TitleInk title;
    title.remember(menu,heading);
    Blocks items{heading,row({540,330,200,36},L"表示設定"),row({1110,554,124,36},L"メニュー")};
    for(bool inner:{false,true}){
        auto rows=items;
        if(inner)rows.push_back(row({430,552,150,32},L"キャンセル"));
        filterForeground(menu,v,rows);
        suite.test(title.fresh() && std::ranges::count(rows,L"メニュー",&Block::ja)==1,
                   inner?L"V9 plain label lacks button fill":L"V9 peripheral menu label outside symmetric panel");
    }
}

void backendControls(TestSuite& suite,TimedOcr& engine,const Path& folder){
    auto tier=engine.tier;
    auto glow=root/L"build/qa/v8-soak/43384.png";
    if(suite.hasFixture(glow)){
        auto f=fixtureFrame(glow);
        auto rows=engine.scan(*f,f->rect(),Config{},true).value();
        auto hit=std::ranges::find(rows,L"画面をタップして次へ",&Block::ja);
        OwnedFrame layer(f->w,f->h);
        if(hit!=rows.end())hit->ko=L"다음";
        suite.test(hit!=rows.end() && hit->box.x<=1640 && !hit->clipped &&
                   draw(layer,*f,{*hit},suite.cfg) && !clear8(layer,{1644,1975,38,52}),
                   L"V9 "+tier+L" F43384 warm glow preserves the full first glyph");
    }
    wchar_t base[MAX_PATH]{};
    auto n=GetEnvironmentVariableW(L"MADODRA_VIDEO_V5",base,MAX_PATH);
    auto v5=n && n<MAX_PATH?Path(base):root.parent_path()/L"madodra-scene-cls/scratch";
    auto path=v5/L"v5_h/keyframes/77546_branch.png";
    if(suite.hasFixture(path)){
        auto source=fixtureFrame(path);
        for(int width:{3840,2560,640}){
            auto f=scaled8(source,width);
            auto rows=engine.scan(*f,f->rect(),Config{},true).value();
            suite.test(std::ranges::count(rows,L"この道を曲がった先に何か気配を感じる・・・",&Block::ja)==1,
                       L"V9 "+tier+L" h7754 full corridor bubble "+std::to_wstring(width));
        }
    }
    auto lower=folder/L"0130_lower.png";
    if(suite.hasFixture(lower)){
        auto f=fixtureFrame(lower);
        auto rows=engine.scan(*f,f->rect(),Config{},true).value();
        suite.test(std::ranges::count(rows,L"勝利時",&Block::ja)==2 &&
                   std::ranges::none_of(rows,[](const Block& b){
                       return b.ja.contains(L'+') || inside(b.box,{635,275,565,75}) ||
                              (b.box.x>=1010 && b.box.x<1100 && b.box.y>=340 && b.box.y<1370);
                   }),L"V9 "+tier+L" exclude clipped ribbon and scrolled names, keep intact ribbons");
    }
}

void playFrames(TestSuite& suite,TimedOcr& engine,const Path& folder,bool winrt){
    auto tier=winrt?Str(L"WinRT"):engine.tier;
    for(Str id:{L"1123_result",L"0120_opponents",L"0150_formation",L"1050_skip",L"0240_hud",L"2917_title"}){
        if(winrt && id!=L"2917_title")continue;
        auto file=folder/(id+L".png");
        if(!suite.hasFixture(file))continue;
        auto source=fixtureFrame(file);
        for(int width:{3840,2560,1920,640}){
            if(width==640 && id!=L"0120_opponents" && id!=L"0240_hud" && id!=L"2917_title")continue;
            if(width!=3840 && (winrt || (engine.tier==L"v5" && id==L"1123_result")))continue;
            auto owner=scaled8(source,width);
            auto& f=*owner;
            auto v=f.rect();
            auto area=[&](int x,int y,int right,int bottom){return hudBox(v,x,y,right,bottom);};
            auto check=[&](bool ok,Str label){suite.test(ok,L"V9 "+tier+L" "+id+L" "+std::to_wstring(width)+L" / "+label);};
            bool ui=id!=L"2917_title";
            auto layout=ui?Config{}:storyLayout(Config{},f,v);
            auto rows=engine.scan(f,v,layout,ui).value();
            if(ui)splitResultLabels(f,v,rows);
            for(auto& row:rows)if(row.ko.empty())row.ko=L"미리보기";
            auto count=[&](std::wstring_view s){return std::ranges::count(rows,s,&Block::ja);};
            OwnedFrame layer(f.w,f.h);
            check(draw(layer,f,rows,layout),L"captions fit");
            auto clear=[&](Rect r){return clear8(layer,r);};
            if(width==640 && id==L"0120_opponents"){
                check(count(L"ナマエ")==0 && clear(area(1032,1282,1260,1362)) &&
                      !clear(area(680,1190,1165,1260)),L"missing level leaves player alias native");
                continue;
            }
            if(width==640 && id==L"0240_hud"){
                check(count(L"通常攻撃")==2 && clear(area(930,1210,1610,1380)),
                      L"no overlay on colliding status badges");
                continue;
            }
            if(id==L"1123_result"){
                for(auto [key,cy]:std::initializer_list<std::pair<Str,int>>{
                    {L"挑戦ポイント",382},{L"勝利ラウンド",488},{L"ラウンド",582},{L"残りHP",675},
                    {L"合計",887},{L"連勝ボーナス",987},{L"最終ポイント",1164},
                    {L"累計獲得ポイント",1583},{L"次のポイント報酬まであと",1690}}){
                    auto it=std::ranges::find(rows,key,&Block::ja);
                    check(it!=rows.end() && it->lines.size()==1 && inside(it->box,area(2100,cy-32,3000,cy+32)) &&
                          !clear(it->box),L"independent row "+key);
                }
                check(clear(area(3250,310,3550,1760)) && clear(area(2500,1300,3200,1520)) &&
                      clear(area(2216,555,2250,610)) && clear(area(2200,728,2370,804)),
                      L"native scores, rank, round number and HP percentage");
            }else if(id==L"0120_opponents"){
                std::vector<Rect> badges;
                for(auto& row:rows)if(row.ja==L"勝利時" && row.clipped)badges.push_back(row.box);
                check(badges.size()==3 && std::ranges::all_of(badges,[&](Rect r){
                    return abs(r.h-badges[0].h)<=1 && abs(r.w-badges[0].w)<=1 && abs(r.x-badges[0].x)<=1;
                }) && count(L"挑戦")==3,
                      L"matching bonus ribbon heights and challenge controls");
                for(int dy:{0,440,880}){
                    check(clear(area(846,320+dy,dy==880?938:957,376+dy)) &&
                          clear(area(680,290+dy,1165,310+dy)) && clear(area(680,382+dy,1165,397+dy)) &&
                          !clear(area(968,320+dy,1120,374+dy)),L"native bonus and ribbon edges "+std::to_wstring(dy));
                    check(clear(area(1110,574+dy,1182,640+dy)),L"opponent swords "+std::to_wstring(dy));
                }
                check(count(L"パーティ")==4 && clear(area(946,1797,1014,1863)),L"four party labels and pinned swords");
                check(clear(area(1032,1282,1260,1362)),L"Japanese player alias remains native");
            }else if(id==L"0150_formation"){
                check(count(L"パーティ")==2 && clear(area(1165,1230,1240,1300)) &&
                      clear(area(2040,1230,2112,1300)),L"both sword icons");
                check(clear(area(1590,1220,1810,1320)) && clear(area(2460,1220,2680,1320)),L"team totals");
                check(count(L"無料で挑戦可能")==1 && clear(area(2040,1800,2120,1850)) &&
                      count(L"勝利時")==1 && clear(area(2174,1080,2285,1132)),L"whole native fraction and bonus");
            }else if(id==L"1050_skip"){
                // 5S separates the two prompt baselines. Check both contents
                // and the exact number of other controls in either layout.
                auto prompt=std::ranges::count_if(rows,[](const Block& b){
                    return b.ja.contains(L"戦闘をスキップ") || b.ja.contains(L"よろしい");
                });
                auto has=[&](std::wstring_view word){
                    return std::ranges::any_of(rows,[&](const Block& b){return b.ja.contains(word);});
                };
                check(rows.size()==size_t(prompt)+2 && (prompt==1 || (prompt==2 && engine.tier!=L"v6M")) &&
                      has(L"戦闘スキップ") && count(L"キャンセル")==1 && has(L"戦闘をスキップ") &&
                      has(L"よろしい"),L"foreground title, prompt and cancel");
                check(clear(area(3300,1000,3840,1900)),L"no dimmed HUD or border edits");
            }else if(id==L"0240_hud"){
                check(count(L"通常攻撃")==2 && count(L"戦闘スキル")==1 && count(L"倍速")==1 &&
                      count(L"スキップ")==1 && count(L"一時停止")==1,L"static action and guide keys");
                check(clear(area(930,1210,1610,1380)),L"overlapping speed tags, wings and gold emblem untouched");
            }else{
                auto title=std::ranges::find(rows,BlockKind::EpisodeTitle,&Block::kind);
                auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
                // At 360p a line has fewer than the 60 bright samples
                // required by coveredGlyphs. Check each baseline directly.
                if(width==640){
                    check(title!=rows.end() && title->lines.size()==2 &&
                          title->ja.starts_with(L"クリスマスマーケットは\n") && title->ja.ends_with(L"Episode1") &&
                          inside(title->lines[0],area(55,40,750,112)) &&
                          inside(title->lines[1],area(55,116,1090,192)) &&
                          !clear(area(90,53,706,100)) && !clear(area(90,130,1070,178)),
                          L"two gold baselines and recovered Episode1");
                }else{
                    check(title!=rows.end() && title->lines.size()==2 &&
                          title->ja.starts_with(L"クリスマスマーケットは\n") && numberedEpisode(title->ja) &&
                          title->ja.ends_with(L"Episode1") && title->lines[0].bottom()<=title->lines[1].y &&
                          coveredGlyphs(f,layer,area(90,53,706,110)) && coveredGlyphs(f,layer,area(90,125,1070,180)),
                          L"one numbered heading erases both gold baselines");
                }
                check(body!=rows.end() && body->narration && inside(body->box,narrationBand.pixels(v)) &&
                      !body->ja.contains(L"Episode") && std::ranges::count(rows,BlockKind::EpisodeTitle,&Block::kind)==1,
                      L"separate centered narration");
            }
        }
    }
}
}

void TestSuite::pvp9(){
    negativeCases(*this);
    auto folder=dir/L"v9-pvp";
    if(!fs::is_directory(folder))folder=root/L"build/qa/v9-pvp";
    if(!fs::is_directory(folder)){recordSkip(L"V9 PvP reference folder missing");return;}
    playFrames(*this,preparedOcr(L"winrt"),folder,true);
    const auto ocrDir=root/L"ocr_gpu";
    if(!fs::is_regular_file(ocrDir/L"madodra_ocr_gpu.dll")){
        recordSkip(L"V9 OCR runtime missing");return;
    }
    const auto gpu=replayGpu();
    const bool gpuSelected=ocrChoice(gpu).index>=0;
    for(Str model:{L"v6m",L"5s",L"v5"}){
        bool cpu=model==L"v5";
        Str expected=cpu?L"v5":model==L"5s"?L"5S":L"v6M";
        if(!cpu && !gpuSelected){recordSkip(L"V9 no GPU selected for "+gpu+L" / "+expected);continue;}
        auto& engine=preparedOcr(cpu?L"cpu":gpu,model);
        if(!engine.accelerated() || (engine.adapter==L"ONNX (CPU)")!=cpu || engine.tier!=expected){
            recordSkip(L"V9 failed to load "+expected);continue;
        }
        logLine(L"V9 "+engine.adapter+L" / "+engine.tier);
        backendControls(*this,engine,folder);
        playFrames(*this,engine,folder,false);
    }
}
}
