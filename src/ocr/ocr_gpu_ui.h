#pragma once
namespace md {
static Blocks scanGpuUi(OcrGpu& gpu,Ocr& ocr,const Frame& f,Rect view,bool skills){
    Blocks lines;
    if(skills){
        for(auto roi:skillAreas){
            auto rows=gpu.read(f,roi.pixels(view),false,ocr,true);
            for(auto& b:rows){b.kind=BlockKind::Ui;lines.push_back(std::move(b));}
        }
    }else{
        auto modal=foreground(f,view);
        if(modal.bounds==hud::skillCard.pixels(view)){
            lines=gpu.read(f,modal.bounds,true,ocr,true);
            for(auto& b:lines)normalizeLabel(b,view);
            arrangeUi(f,view,lines);
            return lines;
        }
        if(!modal.toast && guideLayout(f,view)==GuideLayout::Corridor && !f.speechPanel(view).w){
            std::optional<MapHud> scratch;
            const auto& hud=FrameAnalysis::mapFor(f,view,scratch);
            // Exclude the moving portal, the counter and all icons from
            // detection. Keep the native strip even on an empty read.
            for(int i=0;i<3;++i)if(hud.pickups&(1u<<i)){
                int y=hud::pickupY(i);
                auto r=hudBox(view,170,y-61,1060,y+61);
                auto rows=gpu.read(f,r,false,ocr,true);
                for(auto& b:rows)if(uiLabel(b.ja))lines.push_back(std::move(b));
            }
            if(hud.bubble){
                // Preserve small diacritics across a long single-line bubble.
                auto crop=pathBubble.pixels(view);
                auto rows=gpu.read(f,crop,ocr.tier==L"v6M" && crop.w>8*crop.h,ocr,true);
                if(ocr.tier==L"v5" && rows.size()==1)gpu.checkTinyKana(f,crop,rows.front(),ocr);
                for(auto& b:rows)if(uiLabel(b.ja))lines.push_back(std::move(b));
            }
            return lines;
        }
        auto active=modal.close || modal.bounds.w || gachaMenu(f,view)?Rect{}:f.dualBubble(view);
        if(active.w){
            lines=gpu.read(f,active,false,ocr,true);
            lines.append_range(gpu.read(f,bubbleGuide(view),false,ocr,true));
        }else if(modal.toast && modal.reward!=RewardPanel::None){
            lines=gpu.read(f,modal.bounds,true,ocr,true);
            auto stones=stoneBand.pixels(view);
            std::erase_if(lines,[&](const Block& b){return inside(b.box,stones);});
            lines.append_range(gpu.read(f,stones,false,ocr,true));
        }else if(modal.toast && !rewardToast(f,view)){
            lines=gpu.readNotice(f,modal.bounds,ocr);
        }else{
            auto hud=SceneRouter::anchors(f,view);
            bool battle=!modal.bounds.w && !modal.close &&
                (hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction);
            lines=gpu.read(f,modal.toast?modal.bounds:f.rect(),!modal.toast,ocr,true,battle);
        }
        // A bright hub background often hides the small shop caption
        // in the downscaled detection pass. Recover it from native pixels.
        auto has=[&](std::wstring_view name){
            return std::ranges::any_of(lines,[&](auto& line){return line.ja==name;});
        };
        auto header=[&](std::wstring_view suffix){
            return std::ranges::any_of(lines,[&](const Block& b){
                return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(suffix);
            });
        };
        recoverTower(f,view,lines,[&](const Frame& frame,Rect r){return gpu.read(frame,r,false,ocr,true);});
        if(header(L"メインクエスト")){
            // Keep Latin text for identification only. The carousel filter
            // removes the probe rows before any translation is requested.
            auto logo=hud::logoCrop.pixels(view);
            auto identified=[&](const Block& b){
                return inside(b.box,logo) && (b.ja.contains(L"MADOKA") || b.ja.contains(L"SORANA"));
            };
            if(std::ranges::none_of(lines,identified)){
                // The medium detector can group the Latin lines with the
                // much taller stylized glyphs, even in the full logo crop.
                auto latin=hud::latinCrop.pixels(view);
                auto probe=gpu.read(f,latin,false,ocr);
                if(std::ranges::none_of(probe,identified))probe=gpu.read(f,logo,false,ocr);
                lines.append_range(std::move(probe));
            }
        }
        if(has(L"交換所") && has(L"まとめて交換") && !modal.bounds.w && !modal.close)
            gpu.recoverExchangeCells(f,view,lines,ocr);
        if(has(L"光の間") && has(L"ユニオン") && !has(L"ショップ")){
            auto shop=hud::shopCrop.pixels(view);
            for(auto& b:gpu.read(f,shop,false,ocr,true)){
                if(b.ja!=L"ショップ")continue;
                std::erase_if(lines,[&](auto& old){return inside(old.box,shop);});
                lines.push_back(std::move(b));
                break;
            }
        }
        // Re-read small text at native resolution without including
        // the chest/book/portrait, or an adjacent countdown tile.
        auto recover=[&](Rect area,auto accepts){
            auto matches=[&](const Block& b){return inside(b.box,area) && accepts(b.ja);};
            if(std::ranges::any_of(lines,matches))return;
            auto rows=gpu.read(f,area,false,ocr,true);
            if(!std::ranges::any_of(rows,matches))return;
            std::erase_if(lines,[&](const Block& b){return inside(b.box,area);});
            for(auto& b:rows)if(matches(b))lines.push_back(std::move(b));
        };
        if(!modal.bounds.w && !modal.close){
            if(header(L"ミッション"))
                recover(hud::dailyCrop.pixels(view),[](const Str& s){return s==L"デイリー";});
            if(has(L"編成") && has(L"挑戦"))
                recover(hud::partyCrop.pixels(view),[](const Str& s){return s==L"パーティ";});
            if(guideLayout(f,view)==GuideLayout::Home){
                for(int x:{476,838})recover(hudBox(view,x,852,x+250,940),[](const Str& s){
                    return s.starts_with(L"あと") && s.ends_with(L"日");
                });
                recover(hud::partyTile.pixels(view),[](const Str& s){return s==L"パーティ";});
            }
        }
        auto panel=modal.close?Rect{}:f.speechPanel(view);
        if(!active.w && !modal.bounds.w && panel.w && panel.x<view.x+view.w/2 &&
           storyKeyboard(f,view)==GuideLayout::ShortStory){
            auto crop=f.speechInkBounds(panel);
            auto rows=gpu.read(f,crop,false,ocr,true);
            if(std::ranges::any_of(rows,[](const Block& row){return uiLabel(row.ja);})){
                std::erase_if(lines,[&](const Block& b){return inside(b.box,crop);});
                lines.append_range(std::move(rows));
            }
        }
        if(!active.w && !modal.bounds.w && !gachaMenu(f,view) && panel.w && panel.x>view.x+view.w*7/10){
            auto crop=hud::topRightCrop.pixels(view);
            auto rows=gpu.read(f,crop,false,ocr,true);
            if(std::ranges::any_of(rows,[](auto& row){return uiLabel(row.ja);})){
                std::erase_if(lines,[&](auto& row){return inside(row.box,crop);});
                for(auto& row:rows){row.kind=BlockKind::Ui;lines.push_back(std::move(row));}
            }
        }
    }
    if(!skills)recoverUiRegions(f,view,lines,[&](const Frame& frame,Rect r){
        return gpu.read(frame,r,false,ocr);
    },true);
    for(auto& b:lines)if(!guideRow(b.box,view))normalizeLabel(b,view);
    arrangeUi(f,view,lines);return lines;
}
}
