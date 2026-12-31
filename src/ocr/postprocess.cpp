#include "ui_text_detail.h"
#include "japanese_char.h"
#include "config.h"
#include "madodra_text_rules.h"

namespace md {
void appendDetection(const Frame& frame,Blocks& lines,Rect r,Str s,float confidence,bool ui,bool battle){
    if(confidence<.52f)return;
    // The hybrid recognizer occasionally returns a huge Latin
    // background box below the skill description. It cannot be a
    // ruby base for the smaller, valid Japanese lines above it.
    if(ui && r.h>frame.h/5 && !japanese(s))return;
    Block line{ui?BlockKind::Ui:BlockKind::Dialogue,r,std::move(s),{},{r}};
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
static std::vector<Rect> mergedRuby(std::initializer_list<const Block*> rows){
    std::vector<Rect> result;
    for(auto row:rows)for(auto r:row->ruby)
        if(std::ranges::find(result,r)==result.end())result.push_back(r);
    return result;
}

bool recoverSplitDialogue(Block& left,const Block& right,Blocks& wider){
    auto line=united(left.box,right.box);
    // A wider detection may miss a reading while recovering the full
    // baseline. Do not count parenthetical kana as extra base characters.
    auto first=rubyBaseline(left.ja),second=rubyBaseline(right.ja);
    auto cells=scalarCount(first)+scalarCount(second);
    for(auto& row:wider){
        if(!inside(row.box,line) || row.box.w<line.w*9/10)continue;
        auto retry=rubyBaseline(row.ja);
        if(scalarCount(retry)<cells)continue;
        // Without any retry reading, require the same complete baseline.
        if(row.ruby.empty() && retry!=(left.box.x<=right.box.x?first+second:second+first))continue;
        row.ja=restoreRuby(row.ja,{left.ja,right.ja});
        row.ruby=mergedRuby({&left,&right,&row});
        left=std::move(row);
        return true;
    }
    return false;
}

bool completeDialogueTail(Block& body,const Block& row){
    auto last=body.ja.rfind(L'\n');
    if(last==Str::npos || body.lines.empty() || !inside(row.box,body.lines.back()))return false;
    auto original=std::wstring_view(body.ja).substr(last+1);
    auto tail=rubyBaseline(original);
    auto retry=rubyBaseline(row.ja);
    if(scalarCount(retry)<=scalarCount(tail) || !retry.starts_with(scalarPrefix(tail,5)))return false;
    auto complete=body.ja.substr(0,last+1)+restoreRuby(row.ja,{original});
    if(unclosedDialogue(complete))return false;
    body.ja=std::move(complete);
    body.lines.back()=united(body.lines.back(),row.box);
    body.box=united(body.box,row.box);
    body.ruby=mergedRuby({&body,&row});
    return true;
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
    for(auto key:textRules::accelerators){
        if(!s.starts_with(key))continue;
        if(key==L"9" && s!=textRules::skipAccelerator)continue;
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
    for(auto [from,to]:textRules::prompts)replaceOnce(s,from,to);
    if(s.ends_with(L"RankUP") || s.ends_with(L"Rank UP")){
        s=trim(s.substr(0,s.rfind(L"Rank")))+L" Rank UP";
    }

}

// Require a sustained horizontal spread on both baselines. Isolated bright
// pixels in the gap must not enlarge the bounds or merge the two rows.
Rect storyBaselineInk(const Frame& f,Rect band){
    if(band.w<4 || band.h<5 || band.x<0 || band.y<0 || band.right()>f.w || band.bottom()>f.h)return {};
    int left=band.right(),right=band.x,top=band.bottom(),bottom=band.y;
    int bright=0,dark=0,rows=0;
    for(int y=band.y;y<band.bottom();++y){
        auto row=f.pixels().data()+size_t(y)*f.w;
        int first=band.right(),last=band.x,lit=0;
        for(int x=band.x;x<band.right();++x){
            int l=luminance(row[x]);
            dark+=l<100;
            if(l<=172)continue;
            // An isolated highlight in an otherwise occupied scanline
            // must not stretch the crop to a distant column.
            if((x==band.x || luminance(row[x-1])<=172) &&
               (x+1==band.right() || luminance(row[x+1])<=172) &&
               (y==band.y || luminance(row[x-f.w])<=172) &&
               (y+1==band.bottom() || luminance(row[x+f.w])<=172))continue;
            ++lit;
            first=std::min(first,x);
            last=x+1;
        }
        if(lit<3 || last-first<band.h/2)continue;
        ++rows;
        bright+=lit;
        left=std::min(left,first);right=std::max(right,last);
        top=std::min(top,y);bottom=y+1;
    }
    const Rect ink{left,top,right-left,bottom-top};
    if(rows<band.h/5 || ink.h<band.h*2/7 || ink.h>band.h*4/5 || ink.w<ink.h*2 ||
       dark*4<3*band.w*band.h || bright<ink.w ||
       bright>ink.w*ink.h/2 || f.strokeCount(ink)<16)return {};
    return ink;
}

// A costume ornament can look like a kanji between two real baselines.
// Collect evidence once per box. The outermost supported centers let each
// suspect test both neighbors in constant time, even with 4096 detections.
struct StoryRowEvidence {
    bool valid=false,suspect=false;
};
static std::vector<StoryRowEvidence> storyEvidence(const Frame& f,Rect view,Rect band,const Blocks& rows,bool subtitles){
    const int mid=band.y+band.h/2;
    int upper=band.bottom(),lower=band.y;
    std::vector<StoryRowEvidence> evidence(rows.size());
    for(size_t i=0;i<rows.size();++i){
        const auto& b=rows[i];
        auto r=b.box;
        auto& info=evidence[i];
        info.valid=validStoryHeight(r,view);
        if(!info.valid || subtitles || rows.size()<3 || b.narration ||
           !inside(r,band) || !japanese(b.ja) || band.x<0 || band.y<0 ||
           band.right()>f.w || band.bottom()>f.h)continue;
        int cy=r.y+r.h/2;
        bool top=abs(cy-(mid-band.h/4))<=band.h/10;
        bool bottom=abs(cy-(mid+band.h/4))<=band.h/10;
        auto ch=scalarAt(b.ja,0);
        bool kanji=(ch>=0x3400 && ch<=0x9fff) || supplementaryKanji(ch);
        bool candidate=kanji && scalarCount(b.ja)==1 && abs(cy-mid)<=band.h/5;
        if(!top && !bottom && !candidate)continue;
        int x0=std::max(r.x,band.x),x1=std::min(r.right(),band.right());
        int y0=std::max(r.y,band.y),y1=std::min(r.bottom(),band.bottom());
        int lit=0,lines=0;
        for(int y=y0;y<y1;++y){
            auto pixels=f.pixels().data()+size_t(y)*f.w;
            int count=0;
            for(int x=x0;x<x1;++x)count+=luminance(pixels[x])>145;
            lit+=count;
            lines+=count>=2;
            if(lit>=r.h && lines>=std::max(3,r.h/6))break;
        }
        info.suspect=candidate && !lit;
        if(lit<r.h || lines<std::max(3,r.h/6))continue;
        if(top)upper=std::min(upper,cy);
        if(bottom)lower=std::max(lower,cy);
    }
    for(size_t i=0;i<rows.size();++i){
        auto r=rows[i].box;
        int cy=r.y+r.h/2;
        if(cy<=upper || cy>=lower)evidence[i].suspect=false;
    }
    return evidence;
}

bool selectStory(const Frame& f,Rect view,const LayoutConfig& cfg,Rect speaker,Blocks& rows,
                 std::optional<Block>& name,std::optional<Block>& body){
    const auto dialogue=cfg.regions[1].pixels(view);
    const auto evidence=storyEvidence(f,view,dialogue,rows,cfg.subtitles);
    std::vector<const Block*> fragments;
    for(size_t i=0;i<rows.size();++i){
        auto& row=rows[i];
        auto r=row.box;
        if(!evidence[i].valid)continue;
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
            row.kind=BlockKind::Speaker;name=row;continue;
        }
        if(!inside(r,dialogue) || !japanese(s))continue;
        if(evidence[i].suspect)continue;
        // Stabilize cache keys when the recognizer alternates punctuation
        // width on a short first line (two narrow marks share one cell).
        if(!cfg.subtitles && r.y<dialogue.y+dialogue.h/2 && r.w<view.h/4 &&
           s.size()>=2 && s.find_last_not_of(L"！!")!=s.npos){
            auto marks=s.size()-1-s.find_last_not_of(L"！!");
            if(marks==2)s.replace(s.size()-2,2,L"!!");
            else if(marks==1 && s.size()<=3 && jp(scalarAt(s,0)))s.back()=L'！';
        }
        if(cfg.subtitles && !subtitleCandidate(f,view,row))continue;
        if(floorLabel(s,r,view) || textRules::matches(s,textRules::nonDialogue))return false;
        if(!cfg.subtitles && r.y>dialogue.bottom()-r.h-1 && r.h<view.h/40)continue;
        std::replace(s.begin(),s.end(),L'~',L'〜');
        fragments.push_back(&row);
    }
    // Anchor each baseline before sorting it horizontally. A tolerance
    // inside a sort comparator would not define a strict weak ordering.
    std::ranges::sort(fragments,{},[](const Block* b){
        return std::tuple{2*b->box.y+b->box.h,b->box.x,b->box.h};
    });
    for(auto first=fragments.begin();first!=fragments.end();){
        auto end=first+1;
        const auto anchor=(*first)->box;
        while(end!=fragments.end()){
            const auto r=(*end)->box;
            if(2*(r.y-anchor.y)+r.h-anchor.h>=std::max(anchor.h,r.h)/2)break;
            ++end;
        }
        std::stable_sort(first,end,[](const Block* a,const Block* b){return a->box.x<b->box.x;});
        for(;first!=end;++first){
            if(body)joinStory(*body,**first);
            else body=**first;
        }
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

void finishOcr(const Frame& f,Rect view,const LayoutConfig& cfg,bool ui,bool skills,bool winOcr,Blocks& rows){
    if(ui){
        if(skills)std::erase_if(rows,[&](const Block& b){
            return scalarCount(b.ja)<2 || b.box.h<view.h/65 || b.box.h>view.h/12;
        });
        else filterForeground(f,view,rows);
        finishUi(f,view,rows,skills);
    }
    if(!ui && !cfg.subtitles && std::ranges::any_of(rows,[](const Block& b){return b.kind==BlockKind::Dialogue;}) &&
       aqPlate(f,view)){
        auto r=hud::aqSpeaker.pixels(view);
        std::erase_if(rows,[](const Block& b){return b.kind==BlockKind::Speaker;});
        rows.insert(rows.begin(),Block{BlockKind::Speaker,r,L"A-Q",{}, {r}});
    }
    if(!ui && !cfg.subtitles && storyKeys(f,view))
        recoverUnknownSpeaker(f,view,cfg.regions[0].pixels(view),rows);
    bool reward = ui && rewardToast(f,view);
    for (auto& b : rows) {
        if(b.kind==BlockKind::Dialogue){
            // WinRT confuses the isolated initial お with あ on this
            // short plate. Restrict the repair to the entire utterance.
            if(winOcr && b.ja==L"あまえは" && storyKeys(f,view))b.ja=L"おまえは";
            repairDialogue(b.ja);
        }
        if(b.kind==BlockKind::Speaker){
            repairSpeaker(b.ja);
            if(unknownSpeaker(b.ja))b.ko=b.ja;
            b.box=speakerCaption(f,view,b.box,b.ja);
            b.lines={b.box};
        }
        b.box = safeCaption(b.box,b.kind,view,reward);
        if (reward && b.ja.starts_with(textRules::stoneCount)) {
            auto quantity = b.ja.substr(b.ja.find(L'×')+1);
            auto label = glossaryLabel(textRules::stone);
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
