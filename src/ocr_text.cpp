#include "ui_ocr.h"
#include "scene_router.h"
namespace md {
static bool jp(wchar_t c){
    return (c>=0x3041&&c<=0x3096)||(c>=0x30a1&&c<=0x30fa)||(c>=0x3400&&c<=0x9fff)||(c>=0xff66&&c<=0xff9d);
}
bool japanese(std::wstring_view s){
    // A single kana in a mostly Latin label is commonly a misread 'n' or 'm'.
    int kana=0,latin=0;
    for(auto ch:s){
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
    size_t significant=0,kana=0;wchar_t glyph{};
    for(auto ch:s){
        if(jp(ch)){++kana;++significant;glyph=ch;}
        else if((ch>=L'0'&&ch<=L'9') || (ch>=L'a'&&ch<=L'z') || (ch>=L'A'&&ch<=L'Z'))++significant;
    }
    if(kana!=1)return true;
    if(s==L"ん?" || s==L"ん？")return true;
    if(significant==1)return glyph==L'戻' || glyph==L'次' || glyph==L'前';
    return significant<=3;
}
void removeRuby(Blocks& lines){
    std::vector<bool> skip(lines.size());
    for(size_t i=0;i<lines.size();++i){
        auto ruby=lines[i].box;
        for(const auto& base:lines){
            auto b=base.box;
            int dy=b.y-ruby.bottom();
            if(100*ruby.h>=55*b.h || dy< -b.h/6 || dy>b.h/2)continue;
            int overlap=std::min(b.right(),ruby.right())-std::max(b.x,ruby.x);
            if(overlap*2>=ruby.w){skip[i]=true;break;}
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
void repairSpeaker(Str& s){
    // Only the centered speaker pass accepts bilateral ornament debris.
    auto pos=s.find(L"A-Q");
    if(pos==Str::npos)pos=s.find(L"AーQ");
    if(pos==Str::npos)return;
    View v(s);
    if(v.substr(0,pos).find_first_not_of(L"女Q +◇◆✦")==View::npos &&
       v.substr(pos+3).find_first_not_of(L" +3◇◆✦")==View::npos)s=L"A-Q";
}
void repairDialogue(Str& s){
    static constexpr Correction common[]{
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
    if(s==L"記憶の光が\nだいぶ集まってまたみたいだね" || s==L"だいぶ集まってまたみたいだね")
        s.replace(s.find(L"またみたい"),2,L"きた");
    // Do not change the interior of ordinary words such as やすやか.
    for(size_t i=0;(i=s.find(L"すやか",i))!=Str::npos;i+=3){
        bool start=!i || View(L"「『、。！？\n ").contains(s[i-1]);
        if(start && (i+3==s.size() || View(L"にはとをがも、。！？…」\n").contains(s[i+3])))s[i]=L'さ';
    }
}
void repairLabel(Str& s){
    static constexpr Correction words[]{
        {L"ガ\"チャ",L"ガチャ"},{L"攻擊力",L"攻撃力"},
        {L"攻撃カアップ",L"攻撃力アップ"},{L"効果アップ°",L"効果アップ"},
        {L"%の確率",L"％の確率"},
        {L"プレイャーLv.",L"プレイヤーLv."},{L"マギカ」Man",L"マギカ」Main"},
        {L"単体攻擊",L"単体攻撃"},{L"全体攻擊",L"全体攻撃"},{L"通常攻擊",L"通常攻撃"},
        {L"ダ\"メージ",L"ダメージ"},{L"メインクェスト",L"メインクエスト"},
        {L"画面をタッ・プして次へ",L"画面をタップして次へ"},{L"推獎",L"推奨"}
    };
    static constexpr Correction exactLabels[]{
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
namespace {
struct GuideGroup {
    Rect ink;
    int captionLeft;
};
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
            if(gap>=std::max(2,view.h/270)){
                if(dense>=std::max(3,view.h/140))group.captionLeft=x;
                dense=0;
            }
            group.ink.w=x-group.ink.x+1;
        }
        dense+=n*5>=(end-top)*2;
    }
    return groups;
}
}
void splitGuides(const Frame& f,Rect view,Blocks& blocks){
    Blocks output;
    std::optional<std::vector<GuideGroup>> groups;
    for(auto& b:blocks){
        if(!guideRow(b.box,view)){output.push_back(std::move(b));continue;}
        if(!groups)groups=guideGroups(f,view);
        const auto& s=b.ja;
        std::vector<std::pair<Str,size_t>> captions;
        for(size_t i=0;i<s.size();){
            if(!jp(s[i])){++i;continue;}
            auto first=i++;
            while(i<s.size() && (jp(s[i]) || s[i]==L'ー' || s[i]==L'・'))++i;
            auto word=s.substr(first,i-first);
            repairLabel(word);
            // Mobile OCR can omit the Y/mouse separator, or read it as リ.
            // Keep the two commands on their own sides of that keycap.
            if(word==L"早送りスキップ" || word==L"早送りリスキップ"){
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
        int pitch=std::max(2,int(std::round(view.h*.0255)));
        for(auto& [word,pos]:captions){
            int edge=b.box.x+int(pos*b.box.w/s.size());
            if(captions.size()==1)edge=b.box.right();
            // Match the end of the text run, excluding leading key and mouse icons.
            int best=std::max((word==L"クイックメニュー"?4:2)*pitch,b.box.w/5);const GuideGroup* match=nullptr;
            for(auto& group:*groups){
                auto& g=group.ink;
                // A wide gap after the mouse can isolate a key+mouse group.
                // Never anchor a multi-glyph caption to that single icon.
                if((g.right()-group.captionLeft)*2<int(word.size())*pitch)continue;
                int delta=std::abs(g.right()-edge);
                if(delta<best && g.w>=pitch && g.right()>b.box.x && g.x<b.box.right()){
                    best=delta;match=&group;
                }
            }
            int width=int(word.size())*pitch;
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
            if(right<=left)continue;
            Rect r{left,b.box.y,right-left,b.box.h};
            if(std::ranges::any_of(output,[&](auto& prev){
                return guideRow(prev.box,view) && std::abs(prev.box.right()-right)<pitch/2;
            }))continue;
            output.push_back({3,r,word,{},{r}});
        }
    }
    blocks=std::move(output);
}
Blocks narration(Blocks lines, Rect view) {
    Block text{1,{},L"",L""};
    for (auto& line : lines) {
        auto r = line.box;
        if (!japanese(line.ja) || r.h < view.h/50 || r.h > view.h/12 ||
            std::abs(2*(r.x-view.x)+r.w-view.w)>view.w/7) continue;
        if (!text.ja.empty()) text.ja += L'\n';
        text.ja += line.ja;
        text.box = text.box.w ? united(text.box,r) : r;
        text.lines.push_back(r);
    }
    if (text.ja.empty()) return {};
    auto& s = text.ja;
    if (s.front()==L'〈' || s.front()==L'<' || s.front()==L'《') {
        s.front()=L'〈';
        if(s.back()==L'>' || s.back()==L'》')s.back()=L'〉';
    }
    return {std::move(text)};
}

}
