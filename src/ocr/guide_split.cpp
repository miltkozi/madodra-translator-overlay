#include "ui_ocr.h"
#include "scene_router.h"
#include "japanese_char.h"

namespace md {
namespace {
struct GuideGroup {
    Rect ink;
    int captionLeft;
};
// A mouse can be its own group, the tail after a keycap gap or the
// first part of a caption group. Find compact bright components on the
// strip independently of OCR endpoints and group boundaries. One missing
// column is common inside the wheel on area-averaged clients.
std::vector<int> guideIconEnds(const Frame& f,Rect view,int pitch){
    std::vector<int> ends;
    if(view.h>360)return ends;
    int top=view.y+view.h*guideInkTop/1000,bottom=view.y+view.h*guideInkEnd/1000;
    int start=-1,right=0,cores=0,solid=0;
    auto pixels=f.pixels();
    for(int x=view.x;x<view.right()+2;++x){
        int lit=0;
        if(x<view.right())for(int y=top;y<bottom;++y){
            int lum=luminance(pixels[size_t(y)*f.w+x]);
            lit+=lum>=155;
            cores+=lum>=199;
        }
        if(lit){
            if(start<0)start=x;
            right=x+1;
            solid+=lit*2>=bottom-top;
        }else if(start>=0 && x>right){
            int span=right-start;
            if(span>=pitch-1 && span<=2*pitch && solid*4>=span && cores*7>=span*(bottom-top))
                ends.push_back(right);
            start=-1;
            solid=cores=0;
        }
    }
    return ends;
}

// Wide gutters separate commands. Shorter gaps after tall, dense runs
// separate keycaps (sometimes two in a row) from the caption itself.
std::vector<GuideGroup> guideGroups(const Frame& f,Rect view){
    int top=view.y+view.h*guideInkTop/1000,end=view.y+view.h*guideInkEnd/1000;
    std::vector<GuideGroup> groups;
    auto pixels=f.pixels();
    int dense=0;
    for(int x=view.x;x<view.right();++x){
        int n=0;
        for(int y=top;y<end;++y){
            auto p=pixels[size_t(y)*f.w+x];
            n+=(p&255)>155 && (p>>8&255)>155 && (p>>16&255)>155;
        }
        if(n<=view.h/1000)continue;
        if(groups.empty() || x-groups.back().ink.right()>view.h/48){
            groups.push_back({{x,top,1,end-top},x});
            dense=0;
        }else{
            auto& group=groups.back();
            int gap=x-group.ink.right();
            if(gap>=std::max(2,view.h/180)){
                if(dense>=std::max(3,view.h/140))group.captionLeft=x;
                dense=0;
            }
            group.ink.w=x-group.ink.x+1;
        }
        dense+=n*20>=(end-top)*11;
    }
    return groups;
}
}
// The two-command guide has an Enter cap followed by Y and a mouse.
// Check both cap rims, the intervening gaps and ink in both captions
// before using their fixed slots. Other story strips reuse these keys.
static bool advanceKeys(const Frame& f,Rect v,const Blocks& blocks){
    if(!supportedView(v.w,v.h))return false;
    // At tiny sizes the entire caption may be absent from the OCR pass.
    if(v.h>360 && !std::ranges::any_of(blocks,[&](const Block& b){
        return guideRow(b.box,v) && (b.ja.contains(L"次") || b.ja.contains(L"スキ"));
    }))return false;
    auto hits=[&](const int (&range)[2],int y){
        const auto [first,last]=range;
        auto row=f.pixels().data()+size_t(y)*f.w;
        int count=0;
        for(int i=0;i<12;++i)
            count+=luminance(row[v.x+scaledInt(first+(last-first)*i/12,v.w,3840)])>210;
        return count;
    };
    // A scaled rim can fall on either side of a row boundary. Require
    // both bright keys and the dark gap on the same physical row.
    auto nearRow=[&](int reference,auto matches){
        int y=v.y+scaledInt(reference,v.h,2160);
        for(int j=std::max(v.y,y-1);j<=std::min(v.bottom()-1,y+1);++j)
            if(matches(j))return true;
        return false;
    };
    auto rim=[&](int y){
        return hits(hud::nextRim,y)>=9 && hits(hud::skipRim,y)>=8 && hits(hud::guideGap,y)<=2;
    };
    return nearRow(hud::rimTop,rim) && nearRow(hud::rimBottom,rim) &&
           nearRow(hud::mouseY,[&](int y){return hits(hud::mouseRim,y)>=7;}) && f.strokeCount(hud::nextGuide.pixels(v))>=12 &&
           f.strokeCount(hud::skipGuide.pixels(v))>=12;
}

void splitGuides(const Frame& f,Rect view,Blocks& blocks){
    Blocks output;
    bool advance=advanceKeys(f,view,blocks);
    std::optional<std::vector<GuideGroup>> groups;
    std::vector<int> iconEnds;
    int pitch=std::max(2,int(std::round(view.h*.0255)));
    for(auto& b:blocks){
        if(!guideRow(b.box,view)){output.push_back(std::move(b));continue;}
        if(advance && b.box.right()>view.x+scaledInt(3016,view.w,3840))continue;
        if(!groups){
            groups=guideGroups(f,view);
            iconEnds=guideIconEnds(f,view,pitch);
        }
        const auto& s=b.ja;
        std::vector<std::pair<Str,size_t>> captions;
        for(size_t i=0;i<s.size();){
            if(!jp(scalarAt(s,i))){++i;continue;}
            auto first=i++;
            while(i<s.size() && (jp(scalarAt(s,i)) || s[i]==L'ー' || s[i]==L'・' || s[i]==L'ﾞ' || s[i]==L'ﾟ'))++i;
            auto word=s.substr(first,i-first);
            repairLabel(word);
            // Mobile OCR can omit the Y/mouse separator, or read it as リ.
            // Keep the two commands on their own sides of that keycap.
            if(word==L"早送りスキップ" || word==L"早送りリスキップ" || word==L"早送りスキッ"){
                captions.emplace_back(L"早送り",first+3);
                word=L"スキップ";
            }
            if(word==L"日ガチャの切替" || word==L"旧ガチャの切替")word.erase(0,1);
            if(word==L"早送リ")word=L"早送り";
            if(word==L"スキッブ" || (word==L"スキ" && b.box.right()>view.x+view.w*83/100 &&
               b.box.x<view.x+view.w*91/100))word=L"スキップ";
            if(word==L"クイックメニュ" || word==L"クイックメニ" || word==L"クイックメ")word=L"クイックメニュー";
            if(word==L"メニュ")word=L"メニュー";
            if(word==L"非表示")word=L"UI非表示";
            if(word==L"次" && (s.contains(L"Enter") || s.contains(L"^") || b.box.right()>view.x+view.w*97/100))word=L"次へ";
            if(uiLabel(word))captions.emplace_back(std::move(word),i);
        }
        // The proportional Latin run is much narrower than four kana.
        // Keep native Rank and both keycaps outside the two masks.
        bool rank=s.contains(L"Rank") && s.contains(L"クエスト") && s.contains(L"の変更") &&
                  b.box.x<view.x+view.w/2 && b.box.right()>view.x+view.w*56/100;
        for(auto& [word,pos]:captions){
            if(rank && (word==L"クエスト" || word==L"の変更")){
                auto r=word==L"クエスト"?hudBox(view,1738,2061,1954,2136):hudBox(view,2090,2061,2256,2136);
                output.push_back({BlockKind::Ui,r,word,word==L"クエスト"?L"퀘스트":L"의 변경",{r},true,false,true});
                continue;
            }
            int edge=b.box.x+int(scalarCount(std::wstring_view(s).substr(0,pos))*b.box.w/scalarCount(s));
            if(captions.size()==1)edge=b.box.right();
            // Match the end of the text run, excluding leading key and mouse icons.
            int best=std::max((word==L"クイックメニュー"?4:2)*pitch,b.box.w/5);const GuideGroup* match=nullptr;
            for(auto& group:*groups){
                auto& g=group.ink;
                // A wide gap after the mouse can isolate a key+mouse group.
                // Never anchor a multi-glyph caption to that single icon.
                if((g.right()-group.captionLeft)*2<int(scalarCount(word))*pitch)continue;
                int delta=std::abs(g.right()-edge);
                if(delta<best && g.w>=pitch && g.right()>b.box.x && g.x<b.box.right()){
                    best=delta;match=&group;
                }
            }
            int width=int(scalarCount(word))*pitch;
            if(word.starts_with(L"UI"))width-=pitch;
            int right=std::min(view.right(),match?match->ink.right()+std::max(1,pitch/12):edge);
            int left=std::max({view.x,b.box.x,right-width-std::max(1,pitch/10)});
            if(match)left=std::max(left,match->captionLeft);
            // A narrow caption can fail the edge match without invalidating
            // the keycap gap. Protect every internal boundary the patch crosses.
            for(const auto& group:*groups){
                if(group.ink.x>=right)break;
                if(group.captionLeft>group.ink.x)left=std::max(left,group.captionLeft);
            }
            for(int end:iconEnds){
                if(end>right-2*pitch)break;
                left=std::max(left,end);
            }
            if(right-left<std::max(2,scaledInt(16,view.w,3840)))continue;
            Rect r{left,b.box.y,right-left,b.box.h};
            if(std::ranges::any_of(output,[&](auto& prev){
                return guideRow(prev.box,view) && std::abs(prev.box.right()-right)<pitch/2;
            }))continue;
            output.push_back({BlockKind::Ui,r,word,{},{r}});
        }
    }
    if(advance){
        auto next=hud::nextGuide.pixels(view),skip=hud::skipGuide.pixels(view);
        output.push_back({BlockKind::Ui,next,L"次へ",L"다음",{next},true});
        output.push_back({BlockKind::Ui,skip,L"スキップ",L"건너뛰기",{skip},true});
    }
    blocks=std::move(output);
}
}
