#include "ui_ocr.h"
#include <set>
#include <sstream>

namespace md {

namespace {
wchar_t foldKana(wchar_t c) {
    switch (c) {
    case L'ベ':
        return L'べ';
    case L'ヘ':
        return L'へ';
    case L'リ':
        return L'り';
    case L'ウ':
        return L'ゥ';
    default:
        return c;
    }
}

bool bmpOnly(std::wstring_view text){
    return std::ranges::all_of(text,[](wchar_t c){
        const auto value=uint32_t(c);
        return value<=0xffff && (value<0xd800 || value>0xdfff);
    });
}
bool kanji(wchar_t c) {
    return c >= 0x3400 && c <= 0x9fff;
}
bool katakana(wchar_t c){
    // Include small kana and length marks. The middle dot separates names.
    return (c>=0x30a1 && c<=0x30ff && c!=L'・') || (c>=0x31f0 && c<=0x31ff) ||
           (c>=0xff66 && c<=0xff9f);
}
bool hiragana(wchar_t c){
    return (c>=0x3041 && c<=0x3096) || (c>=0x309d && c<=0x309f);
}
bool kanaBoundary(std::wstring_view text,size_t pos,std::wstring_view word){
    auto before=pos?text[pos-1]:L'\0';
    auto tail=text.substr(pos+word.size());
    if(katakana(word.front()) && std::ranges::all_of(word,[](wchar_t c){return katakana(c) || c==L'・';}))
        return !katakana(before) && (tail.empty() || !katakana(tail.front()));
    if(word.size()>4 || !std::ranges::all_of(word,hiragana))return true;

    // A topic or case particle can introduce another name. Decide from
    // the sentence alone, independently of longest-first alias coverage.
    constexpr std::wstring_view particles=L"のはがをにともでへや";
    auto prefix=text.substr(0,pos);
    if(hiragana(before) && !particles.contains(before) && !prefix.ends_with(L"から"))return false;
    // In もういや / もういか… the も belongs to the adverb もう.
    // A real particle needs a preceding word, as in 私もういちゃん.
    if(word==L"うい" && before==L'も'){
        auto prior=pos>=2?text[pos-2]:L'\0';
        if(!(kanji(prior) || hiragana(prior) || katakana(prior)) ||
           tail.starts_with(L"や") || tail.starts_with(L"か"))return false;
    }
    if(word==L"さな"){
        if(before==L'小' || tail.starts_with(L"がら"))return false;
        // 強さ + なの / なんだ is a nominalized adjective, unlike 二葉さなの.
        if(kanji(before) && !prefix.ends_with(L"二葉") &&
           (tail.starts_with(L"の") || tail.starts_with(L"ん")))return false;
    }
    if(tail.empty() || !hiragana(tail.front()))return true;
    if(particles.contains(tail.front()) || std::wstring_view(L"かだよね").contains(tail.front()))return true;
    for(auto suffix:{L"ちゃん",L"さん",L"さま",L"くん",L"せんぱい",L"って",L"まで",
                     L"なの",L"なん",L"なら",L"じゃ"})
        if(tail.starts_with(suffix))return true;
    return false;
}
}

GlossaryMatcher::GlossaryMatcher(const Str& text) {
    require(text.empty() || validTranslationText(text),"Invalid glossary text");
    std::wistringstream input(text);
    std::map<Str, Str> aliases;
    std::set<Str> seen;
    bool characters = false;
    for (Str line; std::getline(input, line);) {
        if (line.starts_with(L"# ===")) {
            characters = line.contains(L"등장인물");
            continue;
        }
        auto pos = line.find(L"=>");
        if (pos == Str::npos) continue;
        Str source = trim(line.substr(0, pos)), dest = trim(line.substr(pos + 2));
        if (source.empty() || source.front() == L'#' || dest.empty() ||
            source.contains(L"<|") || dest.contains(L"<|")) continue;
        // First valid entry wins for both prompt terms and UI labels, as in appendTerm.
        if(!seen.insert(source).second)continue;
        longestFirst.push_back(translations.size());
        translations.emplace_back(source,dest);
        if(!japanese(source))continue;
        labels.emplace(source, dest);
        // Fuzzy OCR corrections below operate on single BMP glyphs. Keep
        // supplementary names intact for exact matching and prompt selection.
        if(source.size()<4 || !bmpOnly(source))continue;
        if(characters)speakers.push_back(source);
        Str folded = source;
        for (auto& c : folded) c = foldKana(c);
        // First spelling wins only for aliases that have the same translation.
        if (!aliases.emplace(folded + L"\n" + dest, source).second) continue;
        starts[folded.front()].push_back(terms.size());
        // Two kanji plus kana is also a common verb form. Only the glossary's
        // explicit cast sections authorize unrestricted one-glyph correction.
        bool proper = characters && kanji(source[0]) && kanji(source[1]);
        terms.push_back({source, folded, proper});
    }
    std::stable_sort(longestFirst.begin(),longestFirst.end(),[&](size_t a,size_t b){
        return scalarCount(translations[a].first)>scalarCount(translations[b].first);
    });
    // Event cast members can be registered alongside UI terms. Require
    // either both name components or a separate alias before a middle dot.
    for(const auto& [key,value]:labels){
        if(key.size()<4 || !bmpOnly(key))continue;
        auto dot=key.find(L'・');
        bool alias=dot!=Str::npos && labels.contains(key.substr(0,dot));
        // An event surname and given name can be separate glossary entries.
        if(kanji(key[0]) && kanji(key[1]) && key[2]>=L'ぁ' && key[2]<=L'ゖ')
            alias=labels.contains(key.substr(0,2)) && labels.contains(key.substr(2));
        if(alias && std::ranges::find(speakers,key)==speakers.end())speakers.push_back(key);
    }
}

std::vector<std::pair<Str,Str>> GlossaryMatcher::translationTerms(const Str& context)const{
    // Only valid occurrences cover shorter aliases. Emit the original file order.
    std::vector<uint8_t> covered(context.size());
    std::vector<size_t> selected;
    for(auto i:longestFirst){
        auto& source=translations[i].first;
        bool matched=false;
        for(size_t pos=context.find(source);pos!=Str::npos;pos=context.find(source,pos+1)){
            if(!kanaBoundary(context,pos,source))continue;
            for(size_t j=pos;j<pos+source.size();++j){
                if(!covered[j])matched=true;
                covered[j]=1;
            }
        }
        if(matched)selected.push_back(i);
    }
    std::ranges::sort(selected);
    std::vector<std::pair<Str,Str>> result;
    for(auto i:selected)result.push_back(translations[i]);
    return result;
}

Str GlossaryMatcher::speakerMatch(const Str& text,bool* ambiguous)const{
    if(ambiguous)*ambiguous=false;
    if(text.size()<=3 || !bmpOnly(text) || labels.contains(text) || !japanese(text))return text;
    const size_t limit=text.size()<7?1:2;
    size_t best=limit+1;
    const Str* match=nullptr;
    std::vector<size_t> cost(text.size()+1);
    for(const auto& candidate:speakers){
        if(candidate.size()>text.size()+limit || text.size()>candidate.size()+limit)continue;
        for(size_t j=0;j<cost.size();++j)cost[j]=j;
        for(auto c:candidate){
            size_t diagonal=cost[0]++;
            for(size_t j=1;j<cost.size();++j){
                auto prior=cost[j];
                cost[j]=std::min({prior+1,cost[j-1]+1,diagonal+(c!=text[j-1])});
                diagonal=prior;
            }
        }
        if(cost.back()<best){best=cost.back();match=&candidate;}
        else if(cost.back()==best)match=nullptr;
    }
    if(ambiguous)*ambiguous=best<=limit && !match;
    return match?*match:text;
}

Str GlossaryMatcher::normalize(Str text, bool shortLabel, bool speaker) const {
    if(!bmpOnly(text))return text;
    if (speaker && (text == L"美樹寸や" || text == L"美樹寸や加")) text[2] = L'さ';
    if(speaker){
        if(labels.contains(text))return text;
        bool ambiguous=false;
        auto match=speakerMatch(text,&ambiguous);
        if(ambiguous || match!=text)return match;
    }
    if (speaker && text == L"エイミ" && labels.contains(L"エイミー")) return L"エイミー";
    if (speaker && text == L"暁美ほむ５" && labels.contains(L"暁美ほむら")) return L"暁美ほむら";
    if (text == L"ャンセル") text = L"キャンセル";
    for (size_t i = 0; i < text.size(); ++i) {
        auto tail = std::wstring_view(text).substr(i);
        if (tail.starts_with(L"ほむち") && !tail.starts_with(L"ほむちゃ")) text[i+2] = L'ら';
        if (tail.starts_with(L"瓜殺技")) text[i] = L'必';
        if (tail.starts_with(L"寸やか") || tail.starts_with(L"寸あか")) {
            text[i] = L'さ';
            text[i+1] = L'や';
        }
        if (tail.starts_with(L"暁美マん") || tail.starts_with(L"暁美丈ん") || tail.starts_with(L"暁美文ん")) text[i+2] = L'さ';
        if ((!tail.starts_with(L"まやか") && !tail.starts_with(L"みやか")) || tail.starts_with(L"まやかし")) continue;
        bool surname = i >= 2 && text.compare(i-2, 2, L"美樹") == 0;
        if (surname || (speaker && text.size() == 3) || tail.substr(3).starts_with(L"ちゃん") ||
            tail.starts_with(L"まやかさん")) text[i] = L'さ';
    }
    for (size_t i = 0; i < text.size();) {
        auto end = text.find(L'\n', i);
        if (end == Str::npos) end = text.size();
        // Match a whole UI caption. Never expand small kana globally in speech.
        if (shortLabel && (!i || text[i - 1] == L'\n')) {
            const auto line = std::wstring_view(text).substr(i, end - i);
            if (line == L"クェスト" || line == L"キォク" || line == L"与ぇる") {
                text[i + 1] = line.front() == L'ク' ? L'エ' : line.front() == L'キ' ? L'オ' : L'え';
                i = end;
                continue;
            }
            if (line.contains(L"クェスト") || line.contains(L"キォク")) {
                Str candidate(line);
                for (auto part : {L"クェスト", L"キォク"}) {
                    auto pos = candidate.find(part);
                    if (pos != Str::npos) candidate[pos + 1] = part[0] == L'ク' ? L'エ' : L'オ';
                }
                if (std::ranges::find(terms, candidate, &Term::source) != terms.end()) {
                    text.replace(i, line.size(), candidate);
                    i = end;
                    continue;
                }
            }
        }
        bool whole = shortLabel && (!i || text[i - 1] == L'\n') && end - i >= 4 && end - i <= 8;
        const Term* best = nullptr;
        int score = -1;
        bool tied = false;
        auto consider = [&](const Term& term) {
            const auto& word = term.source;
            size_t n = word.size();
            if (n > end - i) return;
            int diff = 0;
            size_t mismatch = 0;
            for (size_t j = 0; j < n; ++j)
                if (foldKana(text[i + j]) != term.folded[j]) {
                    if (++diff > 1) return;
                    mismatch = j;
                }
            if (diff) {
                auto number = [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'０' && c <= L'９'); };
                if (text[i+mismatch]==L'ち' && i+mismatch+1<end && text[i+mismatch+1]==L'ゃ') return;
                if (number(word[mismatch]) || number(text[i + mismatch])) return;
            }
            bool name = whole && n == end - i && term.properName;
            if (diff && !name) {
                if (mismatch < 2 || !kanji(word[0]) || !kanji(word[1])) return;
                auto a = text[i + mismatch], b = word[mismatch];
                if (!((b == L'さ' && (a == L'寸' || a == L'マ' || a == L'才')) || (b == L'ら' && a == L'ち') ||
                      (b == L'か' && (a == L'.' || a == L'刻' || a == L'カ'))))
                    return;
            }
            int rank = int(n) * 3 + (diff ? 0 : text.compare(i, n, word) == 0 ? 2 : 1);
            if (rank > score) {
                score = rank;
                best = &term;
                tied = false;
            } else if (rank == score && best->source != word)
                tied = true;
        };
        if (whole) {
            for (auto& t : terms) consider(t);
        } else if (auto it = starts.find(foldKana(text[i])); it != starts.end())
            for (auto k : it->second) consider(terms[k]);
        if (best && !tied) {
            text.replace(i, best->source.size(), best->source);
            i += best->source.size();
        } else
            ++i;
    }
    return text;
}

namespace {
thread_local GlossarySnapshot bound;
GlossarySnapshot (*loadGlossary)()=nullptr;
}
void setGlossaryLoader(GlossarySnapshot(*load)()){loadGlossary=load;}
GlossaryScope::GlossaryScope(GlossarySnapshot snapshot):prior(std::exchange(bound,std::move(snapshot))){}
GlossaryScope::~GlossaryScope(){bound=std::move(prior);}
GlossarySnapshot currentGlossary(){
    if(bound)return bound;
    if(loadGlossary)return loadGlossary();
    static const auto empty=std::make_shared<const GlossaryMatcher>();
    return empty;
}

Str fuzzySpeakerMatch(const Str& ocrName){
    return currentGlossary()->speakerMatch(ocrName);
}

bool knownUiTerm(const Str& word) {
    return currentGlossary()->labels.contains(word);
}

Str glossaryLabel(const Str& word) {
    auto snapshot=currentGlossary();
    const auto& mapping = snapshot->labels;
    auto it = mapping.find(word);
    return it == mapping.end() ? Str{} : it->second;
}

void normalizeGlossary(Blocks& blocks) {
    auto matcher = currentGlossary();
    for (auto& b : blocks) b.ja = matcher->normalize(std::move(b.ja), b.kind == BlockKind::Speaker || b.kind == BlockKind::Ui, b.kind == BlockKind::Speaker);
}
}
