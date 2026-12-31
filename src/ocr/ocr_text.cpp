#include "ui_ocr.h"
#include "scene_router.h"
#include "japanese_char.h"
#include "madodra_text_rules.h"
#include <map>
#include <ranges>

namespace md {
bool japanese(std::wstring_view s){
    // A single kana in a mostly Latin label is commonly a misread 'n' or 'm'.
    int kana=0,latin=0;
    auto rest=s;
    while(!rest.empty()){
        auto ch=takeScalar(rest);
        if(jp(ch))++kana;
        if((ch>=L'a'&&ch<=L'z') || (ch>=L'A'&&ch<=L'Z'))++latin;
    }
    return kana>0 && (kana>1 || latin<4);
}
Str clean(Str s){
    Str z;bool gap=false;
    for(wchar_t c:s){
        if(c==L' '||c==L'　'||c==L'\t'){gap=true;continue;}
        if(gap && !z.empty() && !jp(c) && !jp(z.back()) && c<128 && z.back()<128)z+=L' ';
        gap=false;z+=c;
    }
    return trim(z);
}
bool uiLabel(std::wstring_view s){
    if(!japanese(s))return false;
    size_t significant=0,kana=0;uint32_t glyph{};
    auto rest=s;
    while(!rest.empty()){
        auto ch=takeScalar(rest);
        if(jp(ch)){++kana;++significant;glyph=ch;}
        else if((ch>=L'0'&&ch<=L'9') || (ch>=L'a'&&ch<=L'z') || (ch>=L'A'&&ch<=L'Z'))++significant;
    }
    if(kana!=1)return true;
    if(s==L"ん?" || s==L"ん？")return true;
    if(significant==1)return glyph==L'戻' || glyph==L'次' || glyph==L'前';
    return significant<=3;
}
namespace {
bool katakanaReading(std::wstring_view text,size_t minimum){
    size_t letters=0;
    for(size_t i=0;i<text.size();++i){
        auto c=text[i];
        if(c>=L'ァ' && c<=L'ヺ')++letters;
        else if(!i || text[i-1]==L'・' || (c!=L'ー' && c!=L'・'))return false;
    }
    return !text.empty() && letters>=minimum && text.back()!=L'・';
}
// Compare recognizer passes on the base glyphs. Keep literal parentheticals
// unless they have the same katakana syntax as an inserted reading.
using Readings=std::map<size_t,std::wstring_view>;
Str parseRuby(std::wstring_view text,Readings* readings){
    Str result;
    while(!text.empty()){
        auto open=text.find(L'(');
        if(open==text.npos)break;
        auto close=text.find(L')',open+1);
        if(close==text.npos)break;
        if(katakanaReading(text.substr(open+1,close-open-1),2)){
            result+=text.substr(0,open);
            if(readings)readings->emplace(result.size(),text.substr(open,close-open+1));
            text.remove_prefix(close+1);
        }else{
            result+=text.substr(0,open+1);
            text.remove_prefix(open+1);
        }
    }
    result+=text;
    return result;
}
}

Str rubyBaseline(std::wstring_view text){return parseRuby(text,nullptr);}

Str restoreRuby(std::wstring_view retry,std::initializer_list<std::wstring_view> originals){
    Readings readings;
    auto baseline=parseRuby(retry,&readings);
    for(auto original:originals){
        Readings prior;
        auto base=parseRuby(original,&prior);
        if(prior.empty() || base.empty())continue;
        // Anchor the original fragment on the unannotated retry. A repeated
        // fragment is ambiguous. Never move its reading to a different word.
        auto start=baseline.find(base);
        if(start!=Str::npos && baseline.find(base,start+1)!=Str::npos)continue;
        for(auto [offset,reading]:prior){
            // Like removeRuby, suppress kana already present anywhere in the
            // wider text. parseRuby retains the surrounding parentheses.
            if(retry.contains(reading.substr(1,reading.size()-2)))continue;
            if(start!=Str::npos)readings.try_emplace(start+offset,reading);
            // A tail retry can correct later characters. Its start is
            // anchored by completeDialogueTail's verified prefix.
            else if(originals.size()==1 && baseline.starts_with(std::wstring_view(base).substr(0,offset)))
                readings.try_emplace(offset,reading);
        }
    }
    // All offsets refer to the same native string, including surrogate pairs.
    for(auto [offset,reading]:std::views::reverse(readings))baseline.insert(offset,reading);
    return baseline;
}

void recoverRubyKana(const Frame& f,Rect band,Blocks& rows,const ReadRegion& read){
    // Wide tracking after punctuation can swallow repeated kana in a
    // single box. Retry just that baseline, keeping its original ruby.
    for(auto& row:rows){
        if(row.ruby.empty())continue;
        auto at=row.ja.find_first_of(L"！？!?");
        if(at==Str::npos || at+1>=row.ja.size() || !std::wstring_view(L"～〜~").contains(row.ja[at+1]))continue;
        auto r=row.box;
        int pad=std::min({r.h*3/2,r.x-band.x,band.right()-r.right()});
        auto retry=read(f,{r.x-pad,r.y,r.w+2*pad,r.h});
        if(retry.size()!=1)continue;
        auto& text=retry.front().ja;
        std::erase(text,L'　');
        std::erase(text,L' ');
        // The baseline-only crop cannot see the parenthetical reading. Match
        // the unannotated prefix, then insert only the recovered kana.
        auto prefix=row.ja.substr(0,at+1);
        if(!text.starts_with(prefix))prefix=rubyBaseline(prefix);
        auto suffix=std::wstring_view(row.ja).substr(at+1);
        auto size=prefix.size()+suffix.size();
        if(text.size()<=size || text.size()>size+4 || !text.starts_with(prefix) || !text.ends_with(suffix))continue;
        auto added=std::wstring_view(text).substr(prefix.size(),text.size()-size);
        if(std::ranges::all_of(added,[](wchar_t c){return c>=L'ぁ' && c<=L'ヺ';}))
            row.ja.insert(at+1,added);
    }
}

namespace {
// Work in scalar cells for geometry, retaining native string offsets for insertion.
// Use the most overlapped word and break ties at the projected right edge.
size_t rubyEnd(std::wstring_view text,Rect base,Rect ruby){
    auto rest=text;
    const auto cells=int64_t(scalarCount(text));
    const auto left=int64_t(ruby.x-base.x)*cells,right=int64_t(ruby.right()-base.x)*cells;
    auto script=[](uint32_t c){
        if((c>=0x3400 && c<=0x9fff) || c==0x3005 || supplementaryKanji(c))return 1;
        if((c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9'))return 2;
        return 0;
    };
    size_t end=Str::npos;
    int64_t x=0,best=0,distance=0;
    while(!rest.empty()){
        auto start=x;
        int kind=script(takeScalar(rest));
        x+=base.w;
        if(!kind)continue;
        size_t insertion=text.size()-rest.size();
        while(!rest.empty() && script(scalarAt(rest,0))==kind){
            takeScalar(rest);
            x+=base.w;
            // Adjacent kanji words share a run. Stop at the last glyph
            // whose center is under the reading. Latin tokens stay whole.
            if(kind!=1 || right>=x-base.w/2)insertion=text.size()-rest.size();
        }
        auto overlap=std::min(right,x)-std::max(left,start);
        if(overlap>best || (overlap==best && std::abs(right-x)<distance)){
            end=insertion;
            best=overlap;
            distance=std::abs(right-x);
        }
    }
    return end;
}

bool katakanaRuby(const Block& reading,const Block& base,RubyMode mode,bool plate,int gap,int overlap){
    auto r=reading.box,b=base.box;
    if(r.h<=0 || r.w<=r.h || b.w<=b.h || 4*overlap<3*r.w ||
       gap< -b.h/8 || gap>b.h/3 || r.h*5<b.h)return false;
    // A tightly aligned two-kana surname reading is erase-only even on
    // providers without confidence. Padded readings still need kanji below.
    if(plate)return katakanaReading(reading.ja,2);
    if(mode==RubyMode::EraseOnly || base.kind!=BlockKind::Dialogue)return false;
    // Windows.Media.Ocr supplies no score. Require a longer, closely fitted
    // reading on that path only. Never treat a missing GPU/ML Kit score as high.
    if(mode==RubyMode::WinrtStory)return gap<=b.h/5 && overlap==r.w && katakanaReading(reading.ja,3);
    return reading.confidence>=.80f && katakanaReading(reading.ja,2);
}
}

// Detector padding can include the tips of glyphs from the adjacent line.
// Split only across a dark gap at the edge, never between central strokes.
Rect rubyInkRows(const Frame& frame,Rect box,bool blackNarration){
    if(box.w<2 || box.h<3 || box.x<0 || box.y<0 || box.x>frame.w-box.w || box.y>frame.h-box.h)return {};
    const auto pixels=frame.pixels();
    const int gap=std::max(2,box.h/16),minimum=std::max(2,box.w/64);
    int top=box.bottom(),bottom=box.y,rows=0;
    for(int y=box.y;y<box.bottom();++y){
        const auto* row=pixels.data()+size_t(y)*frame.w+box.x;
        int bright=0;
        for(int x=0;x<box.w && bright<minimum;++x)
            bright+=(blackNarration?narrationInkLevel(row[x],true):luminance(row[x]))>172;
        if(bright<minimum)continue;
        if(rows && y-bottom>=gap){
            if(bottom<=box.y+box.h/4)rows=0;
            else if(y>=box.bottom()-box.h/4)break;
        }
        if(!rows)top=y;
        bottom=y+1;
        ++rows;
    }
    if(rows<std::max(3,box.h/5))return {};
    return {box.x,top,box.w,bottom-top};
}

bool rubyInkFits(Rect upper,Rect lower){
    return upper.h && lower.h && 100*upper.h<55*lower.h && upper.bottom()<=lower.y+lower.h/6;
}

void removeRuby(Blocks& lines,RubyMode mode,Rect speaker,const Frame* frame){
    auto isHiraganaOnly=[](std::wstring_view text){
        return !text.empty() && std::ranges::all_of(text,[](wchar_t ch){
            return (ch>=0x3041 && ch<=0x3096) || ch==0x309d || ch==0x309e || ch==0x30fc;
        });
    };
    auto kanaReading=[](std::wstring_view text){
        return text.size()>=3 && std::ranges::all_of(text,[](wchar_t ch){
            return (ch>=0x3041 && ch<=0x3096) || ch==0x309d || ch==0x309e || (ch>=0x30a0 && ch<=0x30ff);
        });
    };
    struct Annotation{Block* base;size_t offset;const Str* reading;};
    std::vector<Annotation> annotations;
    std::vector<bool> skip(lines.size());
    // Measure at most once per detection, only for plausible padded pairs.
    std::vector<std::optional<Rect>> ink;
    auto inkRows=[&](const Block& line){
        if(ink.empty())ink.resize(lines.size());
        auto& cached=ink[size_t(&line-lines.data())];
        if(!cached)cached=rubyInkRows(*frame,line.box);
        return *cached;
    };
    for(size_t i=0;i<lines.size();++i){
        auto ruby=lines[i].box;
        const bool hiragana=isHiraganaOnly(lines[i].ja);
        const bool shortReading=hiragana && lines[i].ja.size()==2;
        const bool onPlate=inside(ruby,speaker);
        for(auto& base:lines){
            auto b=base.box;
            int dy=b.y-ruby.bottom();
            const bool padded=100*ruby.h>=55*b.h;
            if(dy< -(shortReading && padded?b.h/4:b.h/6) || dy>b.h/2)continue;
            int overlap=std::min(b.right(),ruby.right())-std::max(b.x,ruby.x);
            if(overlap*2<ruby.w)continue;
            // Mixed story crops contain both dialogue and speaker names.
            // Keep the plate's exact glossary key and its erase geometry.
            const bool baseOnPlate=inside(b,speaker);
            if(onPlate && !baseOnPlate)continue;
            bool plate=mode==RubyMode::Speaker || baseOnPlate;
            bool recognized=katakanaRuby(lines[i],base,mode,plate,dy,overlap);
            if(padded && shortReading){
                if(!frame || plate || mode==RubyMode::EraseOnly || base.kind!=BlockKind::Dialogue ||
                   lines[i].kind!=BlockKind::Dialogue || 3*ruby.h>2*b.h || dy>b.h/5 ||
                   4*ruby.w>b.w || overlap<ruby.w || !hasRubyBase(base.ja,b,ruby,true))continue;
                if(!rubyInkFits(inkRows(lines[i]),inkRows(base)))continue;
            }else if(padded){
                if(3*ruby.h>2*b.h || dy>b.h/5 || (!recognized && !kanaReading(lines[i].ja)) ||
                   !hasRubyBase(base.ja,b,ruby))continue;
            }else if(!recognized && ((!hiragana && !std::ranges::all_of(lines[i].ja,[](wchar_t ch){
                return (ch>=0x3041 && ch<=0x3096) || (ch>=0x30a1 && ch<=0x30ff);
            })) || !hasRubyBase(base.ja,b,ruby))){
                continue;
            }
            base.ruby.push_back(ruby);
            skip[i]=true;
            if(recognized && !plate){
                auto offset=rubyEnd(base.ja,b,ruby);
                if(offset!=Str::npos)annotations.push_back({&base,offset,&lines[i].ja});
            }
            break;
        }
    }
    // Compute every position on the original line before inserting right to left.
    std::ranges::stable_sort(annotations,std::greater{},&Annotation::offset);
    for(auto [base,offset,reading]:annotations)
        if(!base->ja.contains(*reading))base->ja.insert(offset,L"("+*reading+L")");
    size_t n=0;
    std::erase_if(lines,[&](const Block&){return bool(skip[n++]);});
}
namespace {
using View=std::wstring_view;
using textRules::Correction;
void substitute(Str& text,std::span<const Correction> rules){
    for(auto [from,to]:rules)
        for(size_t i=0;(i=text.find(from,i))!=Str::npos;i+=to.size())
            text.replace(i,from.size(),to);
}
}
static void normalizeSorana(Str& s){
    substitute(s,textRules::honorifics);
    // A full phonetic reading with one confused kana is still unambiguous.
    constexpr View reading=L"ナギボシソラナ";
    for(size_t i=0;i+reading.size()<=s.size();++i){
        int errors=0;
        for(size_t j=0;j<reading.size() && errors<2;++j){
            wchar_t c=s[i+j];
            if(!((c>=L'ァ' && c<=L'ヺ') || (c>=L'ぁ' && c<=L'ゖ'))){errors=2;break;}
            errors+=c!=reading[j];
        }
        if(errors<=1)s.replace(i,reading.size(),L"凪星そらな");
    }
    constexpr View glyphs[]{L"凪屈鳳風",L"星",L"そ之て",L"らち了5",L"な"};
    for(size_t i=0;i+std::size(glyphs)<=s.size();++i){
        size_t j=0;
        while(j<std::size(glyphs) && glyphs[j].contains(s[i+j]))++j;
        if(j==std::size(glyphs))s.replace(i,j,L"凪星そらな");
    }
}
bool unknownSpeaker(std::wstring_view s){
    return s.size()>=2 && s.size()<=4 && s.find_first_not_of(L"?？")==s.npos;
}
// Spaced question marks can be decoded together with both plate ornaments
// as kanji or ellipses. Verify repeated hooks and detached dots on the plate.
void recoverUnknownSpeaker(const Frame& f,Rect v,Rect band,Blocks& rows){
    auto body=std::ranges::find(rows,BlockKind::Dialogue,&Block::kind);
    if(v.h<540 || body==rows.end() || body->narration)return;
    auto name=std::ranges::find(rows,BlockKind::Speaker,&Block::kind);
    if(name!=rows.end() && (knownUiTerm(name->ja) || latinSpeaker(name->ja)))return;
    int mid=v.x+v.w/2,cy=band.y+band.h/2;
    int pitch=scaledInt(79,v.w,3840),half=scaledInt(43,v.h,2160);
    if(mid-2*pitch<band.x || mid+2*pitch>band.right() || cy-half<band.y || cy+half>=band.bottom())return;
    auto ink=[&](int x,int y){return luminance(f.pixels()[size_t(y)*f.w+x])>164;};
    for(int n:{4,3,2}){
        bool valid=true;
        for(int i=0;i<n && valid;++i){
            int center=mid+(2*i+1-n)*pitch/2;
            int top=0,gap=0,dot=0,sides=0;
            for(int y=cy-half;y<=cy+half;++y){
                int count=0;
                for(int x=-pitch/3;x<=pitch/3;++x)count+=ink(center+x,y);
                sides+=ink(center-pitch*2/5,y)+ink(center+pitch*2/5,y);
                if(y<cy)top+=count;
                else if(y<cy+half/2 && !count)++gap;
                else if(gap && count)dot+=count;
            }
            valid=top>half && gap>0 && dot>=half/3 && dot<half*3 && sides<=2;
        }
        if(!valid)continue;
        Rect box{mid-n*pitch/2,cy-half,n*pitch,2*half};
        Block plate{BlockKind::Speaker,box,Str(size_t(n),L'？'),{},{box}};
        if(name==rows.end())rows.insert(rows.begin(),std::move(plate));
        else *name=std::move(plate);
        return;
    }
}
bool latinSpeaker(std::wstring_view s){
    constexpr View letters=L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    return s.size()>=2 && s.size()<=18 && letters.contains(s.front()) &&
           s.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==s.npos;
}

bool subtitleCandidate(const Frame& f,Rect view,const Block& line){
    auto r=line.box;
    if(!japanese(line.ja))return false;
    int offset=abs(2*(r.x-view.x)+r.w-view.w);
    // The opening reveals a centered sentence from its left edge. Accept
    // a displaced fragment only on the movie gutter with real ink below.
    const bool gutter=inside(r,letterboxBand.pixels(view)) && letterboxMovie(f,view);
    if(offset>(gutter?view.w*2/5:view.w/5))return false;
    if(scalarCount(line.ja)>3 && offset<=view.w/5)return true;
    if((!gutter && offset>view.w/14) || (line.confidence>0 && line.confidence<.78f))return false;
    // Short reactions must have a dark backplate rather than a bright
    // glint or the cropped end of a sign at the edge of the picture.
    if(r.w<2 || r.h<2)return false;
    auto plate=mobileSubtitlePill(f,view);
    const bool pill=plate.w && r.x>=plate.x && r.y>=plate.y &&
                    r.right()<=plate.right() && r.bottom()<=plate.bottom();
    // Only a measured plate justifies the lower stroke threshold. Inspect the
    // whole short line to avoid aliasing thin kana on the regular sample grid.
    if(pill){
        int ink=0;
        for(int y=r.y;y<r.bottom();++y){
            auto row=f.pixels().data()+size_t(y)*f.w;
            for(int x=r.x;x<r.right();++x){
                int l=luminance(row[x]);
                if(l<=115)continue;
                int step=std::max(1,r.h/8);
                int low=std::min(luminance(row[std::max(plate.x,x-step)]),
                                 luminance(row[std::min(plate.right()-1,x+step)]));
                if(low<72 && l-low>=45 && ++ink>=5)return true;
            }
        }
        return false;
    }
    int dark=0,ink=0;
    for(int y=0;y<12;++y)for(int x=0;x<24;++x){
        auto row=f.pixels().data()+size_t(r.y+y*r.h/12)*f.w+r.x;
        int i=x*r.w/24,step=std::max(1,r.h/9);
        int l=luminance(row[i]);
        dark+=l<115;
        int low=std::min(luminance(row[std::max(0,i-step)]),luminance(row[std::min(r.w-1,i+step)]));
        ink+=l>(gutter?100:160) && l-low>55;
    }
    return dark>=158 && ink>=5;
}
void repairSpeaker(Str& s){
    if(s==L"凪星之ら" || s==L"凪星そら")s=L"凪星そらな";
    normalizeSorana(s);
    // Never strip a real final kana from an unfamiliar name.
    for(View name:{L"アキナ・アビオラ・アジューニカ",L"エリュー・アリアドネ・ミクニ",L"凪星そらな"}){
        auto start=s.find(name);
        if(start==s.npos || start>3 || s.size()-start-name.size()>2)continue;
        constexpr View debris=L" ✦◇◆あ・＆☆のタ多ベト「》<+*";
        if(View(s).substr(0,start).find_first_not_of(debris)==View::npos &&
           View(s).substr(start+name.size()).find_first_not_of(debris)==View::npos){s=name;return;}
    }
    // Only the centered speaker pass accepts bilateral ornament debris.
    auto pos=s.find(L"A-Q");
    if(pos==Str::npos)pos=s.find(L"AーQ");
    if(pos==Str::npos)return;
    View v(s);
    if(v.substr(0,pos).find_first_not_of(L"女Q +◇◆✦")==View::npos &&
       v.substr(pos+3).find_first_not_of(L" +3◇◆✦")==View::npos)s=L"A-Q";
}
bool unclosedDialogue(View s){
    auto first=s.substr(0,s.find(L'\n'));
    for(auto pair:{View(L"（）"),View(L"「」")}){
        auto start=first.find(pair[0]);
        if(start!=first.npos && s.find(pair[1],start+1)==s.npos)return true;
    }
    return false;
}
void repairDialogue(Str& s){
    normalizeSorana(s);
    auto katakana=[](wchar_t c){return c>=L'ァ' && c<=L'ヿ' && c!=L'・';};
    for(size_t pos=0;(pos=s.find(L"ー生",pos))!=s.npos;pos+=2){
        if(pos && katakana(s[pos-1]))continue;
        auto before=View(s).substr(0,pos),after=View(s).substr(pos+2);
        if(after.starts_with(L"成"))continue;
        if(before.ends_with(L"たぶん") || before.ends_with(L"もう") ||
           after.starts_with(L"ない") || after.starts_with(L"なかった") ||
           after.starts_with(L"かけ") || after.starts_with(L"かか") ||
           (!after.empty() && View(L"忘分懸終").contains(after.front())))s[pos]=L'一';
    }
    constexpr View diving=L"ダイビシグ";
    for(size_t pos=0;(pos=s.find(diving,pos))!=s.npos;pos+=diving.size()){
        auto end=pos+diving.size();
        if((!pos || !katakana(s[pos-1])) && (end==s.size() || !katakana(s[end])))s[pos+3]=L'ン';
    }
    substitute(s,textRules::common);
    // The advance marker can be recognized as an unmatched right bracket.
    if(s.ends_with(L"おきなさい）") && s.find_first_of(L"（(")==Str::npos)s.pop_back();
    if(s==L"記憶の光が\nだいぶ集まってまたみたいだね" || s==L"だいぶ集まってまたみたいだね")
        s.replace(s.find(L"またみたい"),2,L"きた");
    // Do not change the interior of ordinary words such as やすやか.
    for(size_t i=0;(i=s.find(L"すやか",i))!=Str::npos;i+=3){
        bool start=!i || View(L"「『、。！？\n ").contains(s[i-1]);
        if(start && (i+3==s.size() || View(L"にはとをがも、。！？…」\n").contains(s[i+3])))s[i]=L'さ';
    }
}
static size_t episodeNumber(View text){
    constexpr View marker=L"Episode";
    auto start=text.find(marker);
    return start==text.npos?text.npos:text.find_first_not_of(L" \t　",start+marker.size());
}
bool numberedEpisode(View text){
    auto start=episodeNumber(text);
    if(start==text.npos)return false;
    auto end=text.find_first_not_of(textRules::digits,start);
    return end==text.npos || (end>start && View(L" \t　.…。").contains(text[end]));
}
void repairEpisode(Str& s){
    // The narrow heading pass sometimes drops the i before a number.
    if(auto typo=s.find(L"Epsode");typo!=Str::npos && typo+6<s.size() &&
       View(textRules::digits).contains(s[typo+6]))s.insert(typo+2,L"i");
    auto pos=episodeNumber(s);
    if(pos==s.npos)return;
    auto end=s.find_first_not_of(L"0123456789lI",pos);
    if(end==s.npos)end=s.size();
    if(end<s.size() && !View(L" 　.…。").contains(s[end]))return;
    // The detector may confuse either digit of 11. Leave words such as
    // EpisodeIntro alone by checking the complete token first.
    for(;pos<end;++pos)if(s[pos]==L'l' || s[pos]==L'I')s[pos]=L'1';
    // Keep the title identity stable when fading strokes introduce a gap.
    // A genuine ellipsis retains one separator before the episode marker.
    if(!numberedEpisode(s))return;
    auto marker=s.find(L"Episode");
    auto prev=s.find_last_not_of(L" 　\t",marker?marker-1:0);
    if(!marker || prev==Str::npos)return;
    if(jp(scalarAt(s,prev)))s.erase(prev+1,marker-prev-1);
    else if(s[prev]==L'…'){
        while(prev && s[prev-1]==L'…')--prev;
        s.replace(prev,marker-prev,L"… ");
    }
}
void repairSkillCost(Str& s){
    if(!s.starts_with(L"Lv."))return;
    constexpr View digits=textRules::digits;
    auto first=s.find_first_not_of(L" 　",3);
    if(first==s.npos || !digits.contains(s[first]))return;
    auto end=s.find_first_not_of(digits,first);
    if(end==s.npos)return;
    auto cost=s.find_first_not_of(L" 　|｜",end);
    if(cost==s.npos || s.compare(cost,4,L"消費SP")!=0)return;
    auto amount=s.find_first_not_of(L" 　",cost+4);
    if(amount==s.npos || !digits.contains(s[amount]))return;
    auto number=[](Str value){
        for(auto& c:value)if(c>=L'０' && c<=L'９')c=wchar_t(c-L'０'+L'0');
        return value;
    };
    auto tail=s.find_first_not_of(digits,amount);
    s=L"Lv."+number(s.substr(first,end-first))+L" | 消費SP "+number(s.substr(amount,tail-amount))+
      (tail==s.npos?Str{}:s.substr(tail));
}
void repairLabel(Str& s){
    normalizeSorana(s);
    repairSkillCost(s);
    repairEpisode(s);
    if(s.ends_with(L"記憶<月"))s+=L'>';
    if((s.ends_with(L"回引<") || s.ends_with(L"回引＜")) && s.size()>3 &&
       s.find_first_not_of(textRules::digits)==s.size()-3)s.back()=L'く';
    // A rarity marker often disappears beside a price or at a badge edge.
    // Never insert a star inside a multi-digit price, rate or existing ★5.
    for(size_t i=0;i<s.size();++i){
        if(s[i]!=L'4' && s[i]!=L'5')continue;
        auto prefix=View(s).substr(0,i);
        while(prefix.ends_with(L' ') || prefix.ends_with(L'　'))prefix.remove_suffix(1);
        if(!prefix.empty() && !prefix.ends_with(L'個'))continue;
        auto suffix=View(s).substr(i+1);
        if(suffix.starts_with(L"確率") || suffix.starts_with(L"提供割合") ||
           suffix.starts_with(L"以上1体確定") || suffix.starts_with(L"以上キオク")){
            s.insert(i,1,L'★');
            ++i;
        }
    }
    if(s.starts_with(L"条件")){
        // The crossed swords between the two labels can decode as č.
        auto party=s.find_first_not_of(L" 　č",2);
        if(party!=Str::npos && party>2 && View(s).substr(party).starts_with(L"パーティ"))
            s.erase(2,party-2);
    }
    if(s.starts_with(L"SPが") && (s.ends_with(L"ません") || s.ends_with(L"きせん")) && s.size()>=7 && s.size()<=10){
        auto mid=View(s).substr(3,s.size()-6);
        if((mid.front()==L'足' || mid.front()==L'常') && mid.find_first_not_of(L"足常女りか")==View::npos)
            s=L"SPが足りません";
    }
    substitute(s,textRules::words);
    for(auto [from,to]:textRules::exactLabels)if(s==from){s=to;break;}
}
void repair(Str& s,bool ui){
    substitute(s,textRules::shared);
    repairDialogue(s);
    if(!ui)return;
    substitute(s,textRules::menu);
    repairLabel(s);
    if(s.ends_with(L"ション・"))s.pop_back();
    if(s.ends_with(L"メニ"))s+=L"ュー";
    // A percentage can start the next WinRT fragment of a skill sentence.
    bool percent=s.starts_with(L'%') && s.size()>1 && (s[1]==L'(' || s[1]==L'（' || jp(s[1]));
    if(!percent && !s.empty() && View(L"*②%①⑨").contains(s.front()))s.erase(0,1);
    if(s.ends_with(L"》") && s.find_first_of(L"く<")==0)s=s.substr(1,s.size()-2);
}
bool floorLabel(const Str& text,Rect r,Rect v){
    if(r.y+r.h/2<v.y+v.h*85/100 || std::abs(2*(r.x-v.x)+r.w-v.w)>v.w/5)return false;
    return textRules::floorText(text);
}
}
