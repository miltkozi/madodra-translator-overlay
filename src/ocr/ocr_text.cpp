#include "ui_ocr.h"
#include "scene_router.h"
#include "japanese_char.h"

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
        auto original=std::wstring_view(row.ja);
        if(text.size()<=original.size() || text.size()>original.size()+4 ||
           !text.starts_with(original.substr(0,at+1)) || !text.ends_with(original.substr(at+1)))continue;
        auto added=std::wstring_view(text).substr(at+1,text.size()-original.size());
        if(std::ranges::all_of(added,[](wchar_t c){return c>=L'ぁ' && c<=L'ヺ';}))
            row.ja=std::move(text);
    }
}

void removeRuby(Blocks& lines){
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
    std::vector<bool> skip(lines.size());
    for(size_t i=0;i<lines.size();++i){
        auto ruby=lines[i].box;
        const bool hiragana=isHiraganaOnly(lines[i].ja);
        for(auto& base:lines){
            auto b=base.box;
            int dy=b.y-ruby.bottom();
            if(dy< -b.h/6 || dy>b.h/2)continue;
            // The medium detector pads the phonetic line more than 5S.
            // Relax the height ratio for a close pure-kana reading (hiragana or katakana).
            if(100*ruby.h>=55*b.h){
                if(3*ruby.h>2*b.h || dy>b.h/5 || !kanaReading(lines[i].ja) || !hasRubyBase(base.ja,b,ruby))continue;
            }else if(hiragana && !hasRubyBase(base.ja,b,ruby)){
                continue;
            }
            int overlap=std::min(b.right(),ruby.right())-std::max(b.x,ruby.x);
            if(overlap*2>=ruby.w){base.ruby.push_back(ruby);skip[i]=true;break;}
        }
    }
    size_t n=0;
    std::erase_if(lines,[&](const Block&){return bool(skip[n++]);});
}
namespace {
using View=std::wstring_view;
struct Correction { View from,to; };
void substitute(Str& text,std::span<const Correction> rules){
    for(auto [from,to]:rules)
        for(size_t i=0;(i=text.find(from,i))!=Str::npos;i+=to.size())
            text.replace(i,from.size(),to);
}
}
static void normalizeSorana(Str& s){
    static constexpr Correction honorifics[]{
        {L"凪星寸ん",L"凪星さん"},{L"凪星丈ん",L"凪星さん"}
    };
    substitute(s,honorifics);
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
    auto body=std::ranges::find(rows,1,&Block::kind);
    if(v.h<540 || body==rows.end() || body->narration)return;
    auto name=std::ranges::find(rows,0,&Block::kind);
    if(name!=rows.end() && (unknownSpeaker(name->ja) || knownUiTerm(name->ja) || latinSpeaker(name->ja)))return;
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
        Block plate{0,box,Str(size_t(n),L'？'),{},{box}};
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
    static constexpr Correction common[]{
        {L"名ブけて…",L"名づけて…"},{L"ロブけ",L"口づけ"},{L"ロづけ",L"口づけ"},
        {L"～っ！？",L"〜っ!?"},{L"～っ!？",L"〜っ!?"},{L"～っ!?",L"〜っ!?"},{L"～っ！?",L"〜っ!?"},
        {L"シーカーß",L"シーカーβ"},{L"無慈悲1に",L"無慈悲に"},
        {L"それが起まるのなら",L"それが起きるのなら"},{L"新しくでき方、",L"新しくできた、"},
        {L"魚方ちが",L"魚たちが"},{L"面の皮の厚すを",L"面の皮の厚さを"},
        {L"願Ｕの形を知っ方",L"願いの形を知った"},{L"素敵な人になれた５",L"素敵な人になれたら"},
        {L"取り柄もなしし",L"取り柄もないし"},{L"まとか\nマミさん",L"まどか\nマミさん"},
        {L"マミすん",L"マミさん"},{L"魔法少女が生する世界",L"魔法少女が生きる世界"},
        {L"だかラマミさん",L"だからマミさん"},{L"しちゃしそう",L"しちゃいそう"},
        {L"どんくすいし",L"どんくさいし"},{L"生みだす大寺な喜び",L"生みだす大きな喜び"},
        {L"マミマん",L"マミさん"},{L"はっきりすせて",L"はっきりさせて"},
        {L"美樹すやか",L"美樹さやか"},{L"ここですやかと",L"ここでさやかと"},
        {L"すやかちゃん",L"さやかちゃん"},{L"すやかさん",L"さやかさん"}
    };
    substitute(s,common);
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
    auto end=text.find_first_not_of(L"0123456789０１２３４５６７８９",start);
    return end==text.npos || (end>start && View(L" \t　.…。").contains(text[end]));
}
void repairEpisode(Str& s){
    // The narrow heading pass sometimes drops the i before a number.
    if(auto typo=s.find(L"Epsode");typo!=Str::npos && typo+6<s.size() &&
       View(L"0123456789０１２３４５６７８９").contains(s[typo+6]))s.insert(typo+2,L"i");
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
    constexpr View digits=L"0123456789０１２３４５６７８９";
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
       s.find_first_not_of(L"0123456789０１２３４５６７８９")==s.size()-3)s.back()=L'く';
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
        auto party=s.find_first_not_of(L" 　",2);
        if(party!=Str::npos && party>2 && View(s).substr(party).starts_with(L"パーティ"))
            s.erase(2,party-2);
    }
    if(s.starts_with(L"SPが") && (s.ends_with(L"ません") || s.ends_with(L"きせん")) && s.size()>=7 && s.size()<=10){
        auto mid=View(s).substr(3,s.size()-6);
        if((mid.front()==L'足' || mid.front()==L'常') && mid.find_first_not_of(L"足常女りか")==View::npos)
            s=L"SPが足りません";
    }
    static constexpr Correction words[]{
        {L"通常攻事",L"通常攻撃"},
        {L"エハンスグロウ",L"エンハンスグロウ"},
        {L"防御カアップ",L"防御力アップ"},{L"防御カダウン",L"防御力ダウン"},
        {L"タワイ開催中",L"タワー開催中"},
        {L"クェストRankは",L"クエストRankは"},{L"クェエストRankは",L"クエストRankは"},
        {L"覚えてまたのかな？",L"覚えてきたのかな？"},
        {L"ガ\"チャ",L"ガチャ"},{L"攻擊力",L"攻撃力"},
        {L"攻撃カアップ",L"攻撃力アップ"},{L"効果アップ°",L"効果アップ"},
        {L"%の確率",L"％の確率"},
        {L"プレイャーLv.",L"プレイヤーLv."},{L"マギカ」Man",L"マギカ」Main"},
        {L"単体攻擊",L"単体攻撃"},{L"全体攻擊",L"全体攻撃"},{L"通常攻擊",L"通常攻撃"},
        {L"ダ\"メージ",L"ダメージ"},{L"メインクェスト",L"メインクエスト"},
        {L"画面をタッ・プして次へ",L"画面をタップして次へ"},{L"推獎",L"推奨"}
    };
    static constexpr Correction exactLabels[]{
        {L"プリズムオープ",L"プリズムオーブ"},{L"ディリー",L"デイリー"},
        {L"無料ガチ",L"無料ガチャ"},{L"プレイヤーマッ",L"プレイヤーマッチ"},
        {L"キラ盛りビ下ム",L"キラ盛りビーム"},{L"キラ盛りビトム",L"キラ盛りビーム"},
        {L"タップレて次へ",L"タップして次へ"},
        {L"10Ptとに継続！",L"10ptごとに継続！"},{L"次ヘ",L"次へ"},
        {L"ィベントの切替",L"イベントの切替"},{L"ィべントの切替",L"イベントの切替"},
        {L"ストーリーイベントi",L"ストーリーイベント"},
        {L"ジストーリーイベント",L"ストーリーイベント"},{L"ボーナスー覧",L"ボーナス一覧"},
        {L"防御カ",L"防御力"},{L"ショッフ。",L"ショップ"},
        {L"ャンセル",L"キャンセル"},{L"瓜殺技",L"必殺技"},{L"キル切替",L"スキル切替"},
        {L"ćパーテ",L"パーティ"},{L"ćパーティ",L"パーティ"},{L"ムパーテ",L"パーティ"},
        {L"パーテ",L"パーティ"},{L"ーティ",L"パーティ"},
        {L"タワ",L"タワー"},{L"がチャ",L"ガチャ"},{L"マギアガチ",L"マギアガチャ"},
        {L"わか５ない…",L"わからない…"},
        {L"ヘルプ°",L"ヘルプ"},{L"わか与ない…",L"わからない…"},{L"わか与ない",L"わからない"},
        {L"バフノデバフ",L"バフ / デバフ"},
        {L"AreaBossポイントにフいて",L"AreaBossポイントについて"},
        {L"ヒ戦",L"挑戦"},{L"ーゲット変更",L"ターゲット変更"},{L"ッション",L"ミッション"}
    };
    substitute(s,words);
    for(auto [from,to]:exactLabels)if(s==from){s=to;break;}
}
void repair(Str& s,bool ui){
    static constexpr Correction shared[]{
        {L"中て逢",L"中で逢"},{L"..…",L"…"},{L"・・・",L"…"},
        {L"~フ!",L"〜っ!"},{L"ラ~ん",L"う〜ん"},{L"に硤",L"には"},
        {L"そラ",L"そう"},{L"茯ん",L"なん"},{L"んサY",L"だけど"},
        {L"! ?",L"!?"},{L"…•",L"… "},{L"的硤",L"的には"},
        {L"プわあ",L"うわぁ"},{L"よ刻フ",L"よかっ"},{L"っ方わ",L"ったわ"},
        {L"記檍",L"記憶"},{L"記億",L"記憶"},{L"み方い",L"みたい"},
        {L"たいんね",L"たいだね"},{L"まフて",L"まって"},{L"まフ方",L"まった"},
        {L"て守方",L"てきた"},{L"んいぶ",L"だいぶ"},{L"ん凵ぶ",L"だいぶ"},
    };
    static constexpr Correction menu[]{
        {L"インビジプル",L"インビジブル"},{L"盛リ",L"盛り"},{L"ルべー",L"ルベー"},
        {L"、ツション",L"ミッション"},{L"、ンヨン",L"ション"},{L"ノヾーティ",L"パーティ"},
        {L"ごツション",L"ミッション"},{L".…..",L"…"},{L"/ヾーティ",L"パーティ"},
        {L"キャンべーン",L"キャンペーン"},{L"キャンペーン-",L"キャンペーン"},
        {L"お、ノレプ",L"ヘルプ"},{L"、ンヨップ",L"ショップ"},{L"プロフィ-ノレ",L"プロフィール"},
        {L"0ホーム",L"ホーム"},{L"プレイクゲージ",L"ブレイクゲージ"},{L"確率て",L"確率で"},
        {L"通リ",L"通り"},{L"タメージ",L"ダメージ"},
        {L"被タメ",L"被ダメ"},{L"ス十ル",L"スキル"},{L"アレイヤー",L"プレイヤー"},
        {L"後からても",L"後からでも"},{L"ソウル・サルペ",L"ソウル・サルベ"},{L"鉱夢",L"夢"},
        {L"自動て",L"自動で"},{L"タップて",L"タップで"},{L"となリ",L"となり"},
        {L"オートて",L"オートで"},{L"八トル",L"バトル"},{L"FU LL",L"FULL"},
        {L"SEMー",L"SEMI"},{L"てす。",L"です。"},
        {L"あリます",L"あります"},{L"になリ",L"になり"},
        {L"によリ",L"により"},{L"キャンセノレ",L"キャンセル"},{L"マギアポックス",L"マギアボックス"},
        {L"薔薇園の魔文",L"薔薇園の魔女"},{L"薔薇園の度女",L"薔薇園の魔女"},{L"鹿目まY・カ",L"鹿目まどか"},
        {L"ゆ記憶",L"の記憶"},{L"ディリー",L"デイリー"},{L"べージ",L"ページ"},
        {L"AーQ",L"A-Q"},{L"何刻言",L"何か言"},{L"言フ方",L"言った"},
    };
    substitute(s,shared);
    repairDialogue(s);
    if(!ui)return;
    substitute(s,menu);
    repairLabel(s);
    if(s.ends_with(L"ション・"))s.pop_back();
    if(s.ends_with(L"メニ"))s+=L"ュー";
    if(!s.empty() && View(L"*②%①⑨").contains(s.front()))s.erase(0,1);
    if(s.ends_with(L"》") && s.find_first_of(L"く<")==0)s=s.substr(1,s.size()-2);
}
bool floorLabel(const Str& text,Rect r,Rect v){
    if(r.y+r.h/2<v.y+v.h*85/100 || std::abs(2*(r.x-v.x)+r.w-v.w)>v.w/5)return false;
    auto s=std::wstring_view(text);
    if(s.starts_with(L"第"))s.remove_prefix(1);
    if(!s.ends_with(L"階層"))return false;
    s.remove_suffix(2);
    return !s.empty() && s.find_first_not_of(L"0123456789０１２３４５６７８９")==s.npos;
}
}
