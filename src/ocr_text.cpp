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
void repair(Str& s,bool ui){
    auto change=[&](std::wstring_view a,std::wstring_view b){
        for(size_t i=0;(i=s.find(a,i))!=Str::npos;i+=b.size())s.replace(i,a.size(),b);
    };
    change(L"中て逢",L"中で逢");change(L"..…",L"…");change(L"・・・",L"…");
    change(L"~フ!",L"〜っ!");change(L"ラ~ん",L"う〜ん");
    change(L"に硤",L"には");change(L"そラ",L"そう");change(L"茯ん",L"なん");change(L"んサY",L"だけど");
    change(L"! ?",L"!?");change(L"…•",L"… ");change(L"的硤",L"的には");
    change(L"プわあ",L"うわぁ");change(L"よ刻フ",L"よかっ");change(L"っ方わ",L"ったわ");
    change(L"記檍",L"記憶");change(L"記億",L"記憶");
    change(L"み方い",L"みたい");change(L"たいんね",L"たいだね");
    change(L"まフて",L"まって");change(L"まフ方",L"まった");change(L"て守方",L"てきた");
    change(L"んいぶ",L"だいぶ");change(L"ん凵ぶ",L"だいぶ");
    if(!ui)return;
    change(L"インビジプル",L"インビジブル");change(L"盛リ",L"盛り");
    change(L"ルべー",L"ルベー");change(L"、ツション",L"ミッション");
    change(L"、ンヨン",L"ション");change(L"ノヾーティ",L"パーティ");
    if(s.ends_with(L"ション・"))s.pop_back();
    if(s==L"ッション")s=L"ミッション";
    change(L"ごツション",L"ミッション");
    change(L".…..",L"…");change(L"/ヾーティ",L"パーティ");
    change(L"ッフ。",L"ップ");change(L"キャンべーン",L"キャンペーン");
    change(L"キャンペーン-",L"キャンペーン");change(L"お、ノレプ",L"ヘルプ");
    change(L"、ンヨップ",L"ショップ");change(L"プロフィ-ノレ",L"プロフィール");
    change(L"0ホーム",L"ホーム");if(s==L"ーゲット変更")s=L"ターゲット変更";
    change(L"プレイクゲージ",L"ブレイクゲージ");change(L"確率て",L"確率で");
    change(L"防御カ",L"防御力");change(L"通リ",L"通り");change(L"タメージ",L"ダメージ");
    change(L"被タメ",L"被ダメ");change(L"ス十ル",L"スキル");
    change(L"アレイヤー",L"プレイヤー");change(L"後からても",L"後からでも");
    change(L"ソウル・サルペ",L"ソウル・サルベ");change(L"鉱夢",L"夢");
    change(L"自動て",L"自動で");change(L"タップて",L"タップで");change(L"となリ",L"となり");
    change(L"オートて",L"オートで");change(L"八トル",L"バトル");change(L"FU LL",L"FULL");change(L"SEMー",L"SEMI");
    if(s.starts_with(L"*") || s.starts_with(L"②") || s.starts_with(L"%"))s.erase(0,1);
    change(L"てす。",L"です。");change(L"てきます",L"できます");change(L"てきる",L"できる");
    change(L"あリます",L"あります");change(L"になリ",L"になり");change(L"によリ",L"により");
    change(L"キャンセノレ",L"キャンセル");
    change(L"マギアポックス",L"マギアボックス");
    change(L"薔薇園の魔文",L"薔薇園の魔女");
    change(L"薔薇園の度女",L"薔薇園の魔女");change(L"鹿目まY・カ",L"鹿目まどか");
    change(L"ゆ記憶",L"の記憶");change(L"ディリー",L"デイリー");change(L"べージ",L"ページ");
    change(L"AーQ",L"A-Q");change(L"何刻言",L"何か言");change(L"言フ方",L"言った");
    if(s==L"ヒ戦")s=L"挑戦";
    if(s.ends_with(L"メニ"))s+=L"ュー";
    if(s.starts_with(L"①") || s.starts_with(L"⑨"))s.erase(0,1);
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
            // Mobile OCR can omit the Y/mouse separator, or read it as リ.
            // Keep the two commands on their own sides of that keycap.
            if(word==L"早送りスキップ" || word==L"早送りリスキップ"){
                captions.emplace_back(L"早送り",first+3);
                word=L"スキップ";
            }
            if(word==L"日ガチャの切替" || word==L"旧ガチャの切替")word.erase(0,1);
            if(word==L"早送リ")word=L"早送り";
            if(word==L"スキッブ")word=L"スキップ";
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
// Fixed keyboard commands have stable caption slots. Detect their ink and
// reuse the same keycap-aware reconstruction as full-screen OCR.
Blocks storyGuides(const Frame& frame, Rect view, Cache* cache) {
    if (!storyKeys(frame, view)) return {};
    struct Slot { int left, right; const wchar_t* ja; const wchar_t* ko; };
    constexpr Slot slots[]{{1472,1706,L"UI非表示",L"UI 숨기기"}, {1974,2216,L"会話ログ",L"대화 기록"},
                           {2780,2954,L"早送り",L"빨리 감기"}, {3212,3456,L"スキップ",L"건너뛰기"},
                           {3680,3808,L"次へ",L"다음"}};
    Blocks boxes;
    for (const auto& slot : slots) {
        auto r = Roi{slot.left/3840.,2050./2160.,(slot.right-slot.left)/3840.,96./2160.}.pixels(view);
        if (frame.strokeCount(r) >= 10) boxes.push_back({3,r,slot.ja,{}, {r}});
    }
    splitGuides(frame, view, boxes);
    for (auto& b : boxes) {
        auto it = std::ranges::find(slots, b.ja, &Slot::ja);
        if (it == std::end(slots)) continue;
        int right = std::min(b.box.right(), view.x + it->right * view.w / 3840);
        b.box.w = right - b.box.x;
        b.lines = {b.box};
        Str key = L"ui|" + b.ja;
        if (cache) b.ko = cache->get(key);
        if (b.ko.empty()) {
            b.ko = it->ko;
            if (cache) cache->set(key,b.ko);
        }
    }
    std::erase_if(boxes, [](const Block& b){return b.box.w<=0 || b.ko.empty();});
    return boxes;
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
