#include "ui_text_detail.h"
#include "japanese_char.h"
#include "config.h"

namespace md {
void appendDetection(const Frame& frame,Blocks& lines,Rect r,Str s,float confidence,bool ui,bool battle){
    if(confidence<.52f)return;
    // The hybrid recognizer occasionally returns a huge Latin
    // background box below the skill description. It cannot be a
    // ruby base for the smaller, valid Japanese lines above it.
    if(ui && r.h>frame.h/5 && !japanese(s))return;
    Block line{ui?3:1,r,std::move(s),{},{r}};
    line.confidence=confidence;
    // Keep the complete icon cell available for pixel measurement
    // before the generic prefix cleanup estimates a glyph advance.
    if(ui)ui_detail::measurePartyPrefix(frame,line);
    if(!line.ja.empty() && (!ui || cleanUiLine(line,confidence,frame.view(),battle)))lines.push_back(std::move(line));
}

void joinStory(Block& a,const Block& b){
    auto& last=a.lines.back();
    auto r=b.box;
    int height=std::max(last.h,r.h);
    // Ruby can split the base line into two detections. Preserve their
    // reading order and a single baseline when the centers coincide.
    if(abs(2*(last.y-r.y)+last.h-r.h)<height/2 &&
       std::max(last.x-r.right(),r.x-last.right())<height*3){
        if(r.x<last.x){
            auto begin=a.ja.rfind(L'\n');
            a.ja.insert(begin==Str::npos?0:begin+1,b.ja+L"　");
        }else a.ja+=L"　"+b.ja;
        last=united(last,r);
    }else{
        a.ja+=L"\n"+b.ja;
        a.lines.push_back(r);
    }
    a.box=united(a.box,r);
    a.ruby.append_range(b.ruby);
}
static void replaceOnce(Str& s,std::wstring_view from,std::wstring_view to){
    auto i=s.find(from);
    if(i!=s.npos)s.replace(i,from.size(),to);
}
// Return at most the available box width. Only multiply a glyph count
// after bounding it by the number of pixels that can fit in the frame.
int fittedGlyphWidth(std::wstring_view text,int pitch,int percent,int available){
    if(pitch<=0 || percent<=0 || available<=0)return 0;
    const auto cells=scalarCount(text);
    const int64_t unit=int64_t(pitch)*percent;
    if(cells>uint64_t(int64_t(available)*100/unit))return available;
    return int(int64_t(cells)*unit/100);
}
void normalizeLabel(Block& line,Rect view){
    auto& s=line.ja;
    // Only remove leading accelerator glyphs when followed by a Japanese control.
    for(std::wstring_view key:{L"BSIESC M",L"BSIESC",L"BS ESC",L"Enter",L"Tab",L"QE",L"T",L"M",L"*",L"9"}){
        if(!s.starts_with(key))continue;
        if(key==L"9" && s!=L"9スキップ")continue;
        auto rest=trim(s.substr(key.size()));
        if(rest.empty() || !jp(scalarAt(rest,0)))continue;
        // The final small kana of the footer prompt can be lost at the frame edge.
        bool footer=line.box.y-view.y>view.h*94/100;
        if(key==L"Enter" && rest==L"次" && footer && line.box.w>line.box.h*3)rest+=L"へ";
        int pitch=footer?view.h*26/1000:line.box.h;
        int inset=line.box.w-fittedGlyphWidth(rest,std::max(1,pitch),100,line.box.w);
        line.box.x+=inset;line.box.w-=inset;line.lines={line.box};
        s=rest;break;
    }
    // Common CTC omissions in fixed system prompts and mixed-script labels.
    replaceOnce(s,L"タップて次へ",L"タップして次へ");
    replaceOnce(s,L"盛リ",L"盛り");
    if(s.ends_with(L"RankUP") || s.ends_with(L"Rank UP")){
        s=trim(s.substr(0,s.rfind(L"Rank")))+L" Rank UP";
    }

}

bool selectStory(const Frame& f,Rect view,const Config& cfg,Rect speaker,Blocks& rows,
                 std::optional<Block>& name,std::optional<Block>& body){
    const auto dialogue=cfg.regions[1].pixels(view);
    for(auto& row:rows){
        auto r=row.box;
        if(r.h<view.h/60 || r.h>view.h/12)continue;
        auto& s=row.ja;
        if(!cfg.subtitles && inside(r,speaker) && !name){
            auto first=s.find_first_not_of(L"◇◆+ ー・");
            if(first==s.npos)continue;
            s=s.substr(first,s.find_last_not_of(L"◇◆+ ・")-first+1);
            // Remove plate diamonds before validating the Latin alphabet.
            repairSpeaker(s);
            if(!japanese(s) && !latinSpeaker(s) && !unknownSpeaker(s))continue;
            int width=fittedGlyphWidth(s,r.h,japanese(s) || unknownSpeaker(s)?85:46,r.w);
            int mid=speaker.x+speaker.w/2;
            if(width>0 && width<r.w && mid-width/2>=r.x && mid+width/2<=r.right()){
                row.box={mid-width/2,r.y,width,r.h};row.lines={row.box};
            }
            row.kind=0;name=row;continue;
        }
        if(!inside(r,dialogue) || !japanese(s))continue;
        if(cfg.subtitles && !subtitleCandidate(f,view,row))continue;
        if(floorLabel(s,r,view) || s==L"次へ" || s==L"閉じる")return false;
        if(!cfg.subtitles && r.y>dialogue.bottom()-r.h-1 && r.h<view.h/40)continue;
        std::replace(s.begin(),s.end(),L'~',L'〜');
        if(body)joinStory(*body,row);
        else body=row;
    }
    return true;
}

// A centered Latin plate can disappear from the wide Japanese detector.
// Check the horizontal hyphen, letter strokes, flanking gaps and two stars
// independently, only in the short cinematic layout with a dialogue body.
static bool aqPlate(const Frame& f,Rect view){
    auto hits=[&](int x,int y,int right,int bottom){
        auto r=hudBox(view,x,y,right,bottom);
        int bright=0;
        for(int j=r.y;j<r.bottom();++j)for(int i=r.x;i<r.right();++i)
            bright+=luminance(f.pixels()[size_t(j)*f.w+i])>193;
        return 100*bright/(r.w*r.h);
    };
    if(view.h<540 || guideLayout(f,view)!=GuideLayout::ShortStory)return false;
    return hits(1912,1521,1930,1535)>=9 && hits(1908,1499,1936,1518)<6 &&
           hits(1908,1534,1936,1547)<6 && hits(1860,1496,1906,1546)>8 &&
           hits(1940,1496,1980,1546)>8 && hits(1824,1502,1856,1540)<4 &&
           hits(1984,1502,2016,1540)<4 && hits(1782,1511,1808,1533)>35 &&
           hits(2032,1511,2058,1533)>35;
}

void finishOcr(const Frame& f,Rect view,const Config& cfg,bool ui,bool skills,bool winOcr,Blocks& rows){
    if(ui){
        if(skills)std::erase_if(rows,[&](const Block& b){
            return scalarCount(b.ja)<2 || b.box.h<view.h/65 || b.box.h>view.h/12;
        });
        else filterForeground(f,view,rows);
        finishUi(f,view,rows,skills);
    }
    if(!ui && !cfg.subtitles && std::ranges::any_of(rows,[](const Block& b){return b.kind==1;}) &&
       aqPlate(f,view)){
        auto r=hudBox(view,1840,1484,2000,1560);
        std::erase_if(rows,[](const Block& b){return b.kind==0;});
        rows.insert(rows.begin(),Block{0,r,L"A-Q",{}, {r}});
    }
    if(!ui && !cfg.subtitles && storyKeys(f,view))
        recoverUnknownSpeaker(f,view,cfg.regions[0].pixels(view),rows);
    bool reward = ui && rewardToast(f,view);
    for (auto& b : rows) {
        if(b.kind==1){
            // WinRT confuses the isolated initial お with あ on this
            // short plate. Restrict the repair to the entire utterance.
            if(winOcr && b.ja==L"あまえは" && storyKeys(f,view))b.ja=L"おまえは";
            repairDialogue(b.ja);
        }
        if(b.kind==0){
            repairSpeaker(b.ja);
            if(unknownSpeaker(b.ja))b.ko=b.ja;
            b.box=speakerCaption(f,view,b.box,b.ja);
            b.lines={b.box};
        }
        b.box = safeCaption(b.box,b.kind,view,reward);
        if (reward && b.ja.starts_with(L"マギカストーン×")) {
            auto quantity = b.ja.substr(b.ja.find(L'×')+1);
            auto label = glossaryLabel(L"マギカストーン");
            if (!label.empty() && !quantity.empty() && quantity.find_first_not_of(L"0123456789")==Str::npos)
                b.ko = label+L" × "+quantity;
        }
        for (auto& line : b.lines) line = safeCaption(line,b.kind,view,reward);
        std::erase_if(b.lines, [](Rect line){return line.w==0;});
    }
    std::erase_if(rows, [](auto& b){return b.box.w==0;});
    normalizeGlossary(rows);
}
}
