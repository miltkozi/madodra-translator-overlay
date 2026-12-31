#include "scene_router.h"
#include "ui_text_detail.h"
#include "madodra_text_rules.h"

namespace md {
using namespace ui_detail;
namespace {
int mean(const Frame& f,Rect r){
    int sum=0;
    for(int y=1;y<24;y+=2)for(int x=1;x<48;x+=2)
        sum+=luminance(f.pixels()[size_t(r.y+y*r.h/24)*f.w+r.x+x*r.w/48]);
    return sum/288;
}
}
namespace {
void stripIcon(Block& b){
    auto& s=b.ja;
    using V=std::wstring_view;
    if(s.size()<2)return;
    constexpr V label=L"限界突破Lv";
    if(s.starts_with(label)){
        size_t end=label.size()+(s.starts_with(L"限界突破Lv.")?1:0);
        auto suffix=V(s).substr(end);
        auto icons=std::ranges::count_if(suffix,[](wchar_t c){return V(L"Xx×").contains(c);});
        // Some recognizers omit the icons but still return their full box.
        // A GPU row can pass this filter again during UI grouping.
        if((!b.clipped && suffix.empty() && b.box.w>6*b.box.h) || (icons>=2 && suffix.find_first_not_of(L"Xx× 　")==V::npos)){
            // Latin Lv. takes about one and a half cells. Each butterfly
            // occupies more than a full em, including its spacing.
            s.resize(end);
            b.box.w=std::max(1,b.box.w*11/(11+3*(icons?int(icons):5)));
            b.lines={b.box};
            b.clipped=true;
        }
        return;
    }
    auto rest=V(s).substr(1);
    size_t count=0;
    if(V(L"Xx滋孤A").contains(s.front()) && rest==L"推奨")count=1;
    if(V(L"スAč路ハ").contains(s.front()) && (rest==L"パーティ" || rest==L"パーテイ")){
        s.back()=L'ィ';count=1;
    }
    if(s==L"+バトル情報" || s==L"☆シールド")count=1;
    // A book or memory icon contributes one cell even when decoded as two letters.
    for(V prefix:{L"目j",L"目",L"日",L"田",L"(",L"（",L")",L"）",L"図 ",L"() ",L"()",L"(）"}){
        if(!s.starts_with(prefix))continue;
        auto title=V(s).substr(prefix.size());
        while(title.starts_with(L' ') || title.starts_with(L'　'))title.remove_prefix(1);
        if(title.starts_with(textRules::bookTitle) || title.starts_with(textRules::memoryTitle))count=s.size()-title.size();
    }
    if(!count)return;
    s.erase(0,count);
    if(s.starts_with(L"記憶の光")){
        std::erase(s,L' ');
        std::replace(s.begin(),s.end(),L'(',L'（');
        std::replace(s.begin(),s.end(),L')',L'）');
    }
    inset(b,b.box.x+b.box.w/int(scalarCount(s)+1));
}
}
bool rankHeading(const Block& b,Rect v){
    return b.ja.contains(L"Rank") && b.ja.contains(L"UP") && inside(b.box,hud::rankHeading.pixels(v));
}
bool rankDescription(const Block& b,Rect v){
    return inside(b.box,hud::rankBody.pixels(v)) &&
           (b.ja.contains(L"Rankは") || b.ja.contains(L"Rankの報酬") || b.ja.starts_with(L"トRa"));
}
bool cleanUiLine(Block& b,float confidence,Rect view,bool battle){
    auto& s=b.ja;
    if(s.empty() || (s.size()>=3 && s.find_first_not_of(L"Xx")==s.npos))return false;
    if(s==L"房法少女アふマギカ")return false;
    repairLabel(s);
    stripIcon(b);
    if(s==L"パテ" && supportedView(view.w,view.h) && inside(b.box,hud::partyTile.pixels(view)))s=L"パーティ";
    if(s==L"体攻撃" || malformedRank(s) ||
       (s.starts_with(L"イヤー") && s.contains(L"Lv.") && s.ends_with(L"UP")))return false;
    if(s==L"1将写" || s==L"リア付与" || s==L"ア付与")return false;
    if((s==L"パリア" || s==L"宮バリア") && supportedView(view.w,view.h) &&
       inside(b.box,hud::barrierLabel.pixels(view)))s=L"バリア";
    if(protectedCommand(s))return true;
    if(s.size()>=4 && s.front()>=0x3400 && s.front()<=0x9fff){
        auto end=s.find_first_not_of(s.front());
        if(end==s.npos || (end>=4 && s.find_first_not_of(L"…・.。 ",end)==s.npos))return false;
    }
    auto latin=[](wchar_t c){return (c>=L'A' && c<=L'Z') || (c>=L'a' && c<=L'z');};
    auto phonetic=[](wchar_t c){return kana(c) || c==L'ー';};
    if(s.size()==3 && latin(s[0]) && phonetic(s[1]) && latin(s[2]))return false;
    if(s.size()<=5)for(size_t i=1;i+1<s.size();++i)
        if(latin(s[i]) && phonetic(s[i-1]) && phonetic(s[i+1]))return false;
    if(battle && view.w && b.box.h*1000>view.h*65 && inside(b.box,hud::battleStage.pixels(view)))return false;
    if(scalarCount(s)<=2 && confidence<.92f){
        auto r=b.box;
        bool square=r.h>0 && 100*r.w>=65*r.h && 100*r.w<=155*r.h;
        bool ideographs=std::ranges::all_of(s,[](auto c){return c>=0x3400 && c<=0x9fff;});
        if(square && ideographs)return false;
        if(battle && view.w && confidence<.88f && inside(r,hud::battleNoise.pixels(view)))return false;
    }
    if(s.starts_with(L"路") && s.find_first_not_of(L"0123456789,",1)==s.npos)return false;
    if(s.contains(L'灶') || (confidence<.65f && s.size()<=6 && std::ranges::all_of(s,[](auto c){return c>=0x4e00 && c<=0x9fff;})))return false;
    return true;
}
// A translucent confirmation has no close button and the battle can be
// brighter than its panel. Find the paired, inward-facing edges underneath
// a centered gold heading and a separate centered prompt.
static int confirmationInset(const Frame& f,Rect v,const Blocks& rows){
    bool heading=false,prompt=false;
    for(auto& row:rows){
        auto r=row.box;
        if(!uiLabel(row.ja))continue;
        int cy=r.y+r.h/2-v.y;
        if(abs(2*(r.x-v.x)+r.w-v.w)>r.h)continue;
        if(cy>v.h/3 && cy<v.h*2/3)prompt=true;
        if(cy<v.h/4 && r.w<v.w/3){
            TitleInk ink;
            ink.remember(f,row);
            heading|=ink.fresh();
        }
    }
    if(!heading || !prompt)return 0;
    // Button fill extends past the glyphs on both sides and contrasts
    // with the panel above and below. A peripheral menu caption or a
    // bright line of bare text cannot establish a confirmation dialog.
    auto button=[&](const Block& row,int inset){
        auto r=row.box;
        int cy=r.y+r.h/2,dy=r.h*3/2;
        if(r.h<4 || cy-v.y<=v.h*7/10 || cy-v.y>=v.h*9/10 ||
           r.x-r.h<v.x+inset || r.right()+r.h>v.right()-inset ||
           cy-dy<v.y || cy+dy>=v.bottom() || !uiLabel(row.ja))return false;
        auto lum=[&](int x,int y){return luminance(f.pixels()[size_t(y)*f.w+x]);};
        for(int side:{-1,1}){
            int raised=0;
            for(int i=1;i<=6;++i){
                int x=(side<0?r.x:r.right()-1)+side*(i*r.h/6);
                int fill=lum(x,cy);
                raised+=fill>110 && fill>std::max(lum(x,cy-dy),lum(x,cy+dy))+24;
            }
            if(raised<4)return false;
        }
        return true;
    };
    int step=std::max(1,v.w/480);
    for(int inset=v.w/16;inset<v.w/4;inset+=step){
        int paired=0;
        for(int i=0;i<20;++i){
            int y=v.y+v.h*(10+3*i)/80;
            auto p=f.pixels().data()+size_t(y)*f.w;
            int l=v.x+inset,r=v.right()-1-inset;
            auto edge=[&](int x,int dx){
                int inner=luminance(p[x+dx]);
                return inner<110 && luminance(p[x-dx])-inner>=18;
            };
            paired+=edge(l,step) && edge(r,-step);
        }
        if(paired>=15 && std::ranges::any_of(rows,[&](const Block& b){return button(b,inset);}))return inset;
    }
    return 0;
}
// Inspect English anchors before UI grouping discards non-Japanese lines.
// On loading frames the start prompt and English wordmark can both disappear.
// A partial credit needs corroboration from another title-screen landmark.
static void filterTitleLogo(const Frame& f,Rect view,Blocks& lines){
    const auto logo=Roi{.20,.18,.60,.52}.pixels(view);
    const auto start=Roi{.34,.75,.32,.18}.pixels(view);
    const auto footer=Roi{.25,.92,.50,.08}.pixels(view);
    const auto heading=Roi{.35,.06,.30,.12}.pixels(view);
    const auto version=Roi{0,0,.25,.10}.pixels(view);
    auto compact=[](std::wstring_view text){
        Str out;
        for(auto c:text){
            if(c==L' ' || c==L'　' || c==L'\t')continue;
            out+=c>=L'a' && c<=L'z'?wchar_t(c-32):c;
        }
        return out;
    };
    bool tap=false,wordmark=false,credit=false,fullCredit=false,ver=false;
    for(const auto& b:lines){
        auto r=b.box;
        // A dialog can have no close icon and still leave title anchors visible.
        if(inside(r,heading))return;
        if(b.ja.size()>128)continue;
        auto s=compact(b.ja);
        if(s==L"OK" || s==L"キャンセル" || s==L"閉じる" || s==L"はい" || s==L"いいえ" ||
           s.contains(L"アップデート") || s.contains(L"エラー") || s.contains(L"確認"))return;
        if(inside(r,start) && s==L"TAPTOSTART")tap=true;
        if(inside(r,logo) && (s==L"MAGIAEXEDRA" || s==L"PUELLAMAGIMADOKAMAGICA"))wordmark=true;
        if(inside(r,footer)){
            const bool quartet=s.contains(L"2024MAGICAQUARTET"),aniplex=s.contains(L"ANIPLEX");
            credit|=quartet || aniplex;
            fullCredit|=quartet && aniplex;
        }
        if(inside(r,version) && s.starts_with(L"VER."))ver=true;
    }
    const bool title=tap || fullCredit || (wordmark && (credit || ver)) || (ver && credit);
    if(!title || pairedModal(f,view))return;
    std::erase_if(lines,[&](const Block& b){
        auto r=b.box;
        if(b.ja.size()>32 || b.noErase)return false;
        auto s=compact(b.ja);
        // Hybrid 5S and v5 sometimes box the entire artwork including its
        // margins. Scale by height so the same box fits a centered 16:9 crop.
        // The stylized star changes recognition between frames, but both
        // detectors retain the opening kana and the final 力 or マギカ.
        if(s.size()<=8 && s.starts_with(L"まど") && (s.ends_with(L"力") || s.ends_with(L"マギカ"))){
            const int top=r.y-view.y,bottom=r.bottom()-view.y;
            if(abs(2*(r.x-view.x)+r.w-view.w)<=view.h/6 &&
               r.w>=view.h*115/100 && r.w<=view.h*145/100 &&
               top>=view.h*21/100 && top<=view.h*30/100 &&
               bottom>=view.h*65/100 && bottom<=view.h*77/100)return true;
        }
        // Small fragments must remain entirely inside the logo.
        if(r.x<logo.x || r.y<logo.y || r.right()>logo.right() || r.bottom()>logo.bottom())return false;
        return s==L"廃法" || s==L"廃法少女" || s==L"魔法少女" || s==L"魔法" || s==L"少女" ||
               s==L"魔" || s==L"法" || s==L"少" || s==L"女" || s==L"まどか" || s==L"マギカ" ||
               s==L"まどか☆マギカ" || s==L"まどかマギカ";
    });
}
void filterForeground(const Frame& f,Rect view,Blocks& lines){
    // The history viewport clips rows independently of the outer modal.
    // Identify it from the close control, narrow right scroll rail and
    // repeated left-aligned dialogue rows. Filter before paragraph joining.
    const auto modal=foreground(f,view);
    if(modal.close && supportedView(view.w,view.h)){
        auto column=hud::iconColumn.pixels(view);
        auto historyRow=[&](const Block& b){
            return b.box.x>=column.x && b.box.x<column.right() && b.box.h<=view.h/6;
        };
        if(std::ranges::count_if(lines,historyRow)>=3){
            // The rail can be narrower than a pixel. Sample its center
            // directly instead of constructing a zero-width crop.
            int railX=view.x+std::min(view.w-1,scaledInt(3795,view.w,3840));
            int dark=0;
            for(int j=0;j<20;++j){
                int y=view.y+scaledInt(225+j*1790/20,view.h,2160);
                dark+=luminance(f.pixels()[size_t(y)*f.w+railX])<44;
            }
            if(dark>=12)std::erase_if(lines,[&](const Block& b){
                return historyRow(b) && (b.box.y<column.y || b.box.bottom()>column.bottom());
            });
        }
    }
    // The event logo is embedded in the illustration. Keep ordinary
    // mentions of the series and the chapter link below it translatable,
    // and never erase the Mission screen's left sidebar tabs.
    auto logo=hud::sideLogo.pixels(view);
    bool missionHeader=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(L"ミッション");
    });
    bool event=!missionHeader && std::ranges::any_of(lines,[](const Block& b){
        return b.ja.size()<=14 &&
               (b.ja.contains(L"イベントクエスト") || b.ja.contains(L"ストーリーイベント") ||
                b.ja.contains(L"イベント報酬"));
    });
    std::erase_if(lines,[&](const Block& b){
        return inside(b.box,logo) && (event || b.ja.contains(L"そらな") || b.ja.contains(L"少女マギ"));
    });
    // On the Main Quest carousel, keep all stylized series logos (left,
    // center, right) uncovered and emit a small non-erasing subtitle below
    // the selected center series when identifiable from subtext/OCR.
    bool mainQuest=std::ranges::any_of(lines,[&](const Block& b){
        return b.box.y<view.y+view.h*9/100 && b.box.x<view.x+view.w/4 && b.ja.ends_with(L"メインクエスト");
    });
    // During a carousel fade the header can disappear before the logo.
    // A giant title fragment inside the artwork has no text-sized baseline.
    if(!mainQuest)std::erase_if(lines,[&](const Block& b){
        return inside(b.box,hud::centerLogo.pixels(view)) && b.box.h>view.h/10 &&
               b.ja.size()<=12 && (b.ja.contains(L"マ力") || b.ja.contains(L"マギ") || b.ja.contains(L"まどか"));
    });
    if(mainQuest){
        auto centerLogo=hud::centerLogo.pixels(view);
        Str probe;
        for(const auto& b:lines){
            if(!inside(b.box,centerLogo))continue;
            for(wchar_t c:b.ja)probe+=towlower(c);
            probe+=L' ';
        }
        auto seriesTitle=[&](std::wstring_view p)->const wchar_t*{
            auto token=[&](std::wstring_view word){
                auto alnum=[](wchar_t c){return (c>=L'a' && c<=L'z') || (c>=L'0' && c<=L'9');};
                for(auto i=p.find(word);i!=p.npos;i=p.find(word,i+1)){
                    auto end=i+word.size();
                    if((!i || !alnum(p[i-1])) && (end==p.size() || !alnum(p[end])))return true;
                }
                return false;
            };
            if(token(L"sorana") || token(L"our fates") || p.contains(L"そらな"))
                return L"마법소녀 소라나☆마기카";
            if(token(L"oriko") || p.contains(L"おりこ"))
                return L"마법소녀 오리코☆마기카";
            if(token(L"magia record") || (token(L"side story") && token(L"madoka")) || p.contains(L"マギアレコード"))
                return L"마기아 레코드";
            if(token(L"scene 0") || token(L"scene0") || p.contains(L"シーン0"))
                return L"마법소녀 마도카☆마기카 Scene 0";
            if(token(L"wraith") || p.contains(L"魔獣"))
                return L"마법소녀 마도카☆마기카 [마수편]";
            if(token(L"rebellion") || p.contains(L"叛逆"))
                return L"마법소녀 마도카☆마기카 [신편] 반역의 이야기";
            if(token(L"kazumi") || p.contains(L"かずみ"))
                return L"마법소녀 카즈미☆마기카";
            if(((token(L"tart") || token(L"darc")) && (token(L"magica") || token(L"puella"))) || p.contains(L"たると"))
                return L"마법소녀 타르트☆마기카";
            if(token(L"suzune") || p.contains(L"すずね"))
                return L"마법소녀 스즈네☆마기카";
            if(token(L"madoka") || p.contains(L"まどか"))
                return L"마법소녀 마도카☆마기카";
            return nullptr;
        };
        const wchar_t* koTitle=seriesTitle(probe);
        auto ornament=hud::ornament.pixels(view);
        auto carousel=hud::carousel.pixels(view);
        std::erase_if(lines,[&](const auto& b){
            return !b.noErase && (inside(b.box,carousel) ||
                   (!protectedCommand(b.ja) && inside(b.box,ornament) && b.ja.size()<=2));
        });
        if(koTitle && std::ranges::none_of(lines,&Block::noErase)){
            auto sub=hud::titleBadge.pixels(view);
            Block badge{BlockKind::Ui,sub,koTitle,koTitle,{sub},true,false,true};
            badge.noErase=true;
            lines.push_back(std::move(badge));
        }
    }
    // A party card remains visible under the translucent formation menu.
    // Reject a detector box crossing its left divider, never either side alone.
    bool dropdown=std::ranges::any_of(lines,[](const Block& b){return b.ja.contains(L"編成プリセット");}) &&
                  std::ranges::any_of(lines,[](const Block& b){return b.ja.contains(L"自動編成");});
    if(dropdown){
        int divider=view.x+scaledInt(2890,view.w,3840);
        std::erase_if(lines,[&](const Block& b){
            return b.box.x<divider-view.w/32 && b.box.right()>divider+view.w/32 &&
                   inside(b.box,hud::formationMenu.pixels(view));
        });
    }
    if(!modal.toast && guideLayout(f,view)==GuideLayout::Corridor)return;
    if(modal.bounds.w){
        std::erase_if(lines,[&](const Block& b){
            // The top of the notice crop grazes the dim Home countdown.
            if(modal.toast && b.ja.starts_with(L"あと") && b.ja.ends_with(L"日"))return true;
            if(modal.toast && modal.reward!=RewardPanel::None && inside(b.box,stoneBand.pixels(view)))return false;
            return !inside(b.box,modal.bounds) && (modal.toast || !guideRow(b.box,view));
        });
        return;
    }
    if(view.w<320 || view.h<180)return;
    if(gachaMenu(f,view))return;
    if(int inset=confirmationInset(f,view,lines)){
        std::erase_if(lines,[&](const Block& b){
            return b.box.x<view.x+inset || b.box.right()>view.right()-inset;
        });
        return;
    }
    if(auto active=f.dualBubble(view);active.w){
        std::erase_if(lines,[&](auto& b){return !guideRow(b.box,view) && !inside(b.box,active);});
        return;
    }
    if(!modal.close && !modal.toast)filterTitleLogo(f,view,lines);
    // Compare matching dialogue surfaces, never two arbitrary labels on a menu.
    auto left=hud::tabLeft.pixels(view),right=hud::tabRight.pixels(view);
    int a=mean(f,left),b=mean(f,right);
    if(std::max(a,b)<195 || std::min(a,b)*100>=std::max(a,b)*72 || !f.speechPanel(view).w)return;
    // An unreadable active side must not resurrect the inactive speaker.
    auto dim=Roi{a<b?.03:.64,.108,.33,.19}.pixels(view);
    std::erase_if(lines,[&](auto& line){return inside(line.box,dim);});
}
}
