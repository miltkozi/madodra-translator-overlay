#include "translation_plan.h"
#include "ui_ocr.h"

namespace md {
namespace {
constexpr std::wstring_view speakerSpaces=L" \t\r\n　\u00a0\u202f";
bool speakerEcho(std::wstring_view label,std::wstring_view prefix,std::wstring_view translated){
    if(label.empty() || prefix.empty() || (prefix.back()!=L'：' && prefix.back()!=L':'))return false;
    prefix.remove_suffix(1);
    if(prefix.empty())return false;
    Str canonical(prefix);
    repairSpeaker(canonical);
    auto compact=[](std::wstring_view s){
        Str result(s);
        std::erase_if(result,[](wchar_t c){return speakerSpaces.contains(c);});
        return result;
    };
    auto key=compact(label),source=compact(prefix);
    if(!key.empty() && (key==source || key==compact(translated) ||
                        key==compact(glossaryLabel(canonical))))return true;
    // Legacy model spellings observed on the two event nameplates.
    return (source==L"凪星そらな" && key==L"굴성지나") ||
           (source==L"エリュー・アリアドネ・ミクニ" && key.ends_with(L"아리아드네미쿠니"));
}
}
Str stripSpeaker(Str s,std::wstring_view prefix,std::wstring_view body,std::wstring_view translatedName){
    auto colon=s.find_first_of(L"：:");
    auto numeric=[](std::wstring_view text,size_t pos){
        auto digit=[](wchar_t c){return (c>=L'0' && c<=L'9') || (c>=L'０' && c<=L'９');};
        return pos>0 && pos+1<text.size() && digit(text[pos-1]) && digit(text[pos+1]);
    };
    if(!prefix.empty() && colon<s.find_first_of(L"\r\n") && !numeric(s,colon) &&
       speakerEcho(trim(s.substr(0,colon)),prefix,translatedName)){
        auto begin=s.find_first_not_of(speakerSpaces,colon+1);
        if(begin==Str::npos)throw TranslationFailure(FailureKind::Protocol,"Empty dialogue");
        auto remainder=s.substr(begin,s.find_last_not_of(speakerSpaces)-begin+1);
        // Keep the original ambiguity guard for dialogue containing labels.
        auto pos=body.find_first_of(L"：:");
        while(pos!=body.npos && numeric(body,pos))pos=body.find_first_of(L"：:",pos+1);
        if(pos==body.npos)s=std::move(remainder);
    }
    if(s.find_first_not_of(speakerSpaces)==Str::npos)throw TranslationFailure(FailureKind::Protocol,"Empty dialogue");
    return s;
}

bool StoryPlan::prepare(Blocks& blocks,Cache& cache,const TranslationKeys& keys,const Cancel& stop){
    items.assign(blocks.size(),{});
    pending.clear();
    Str speaker,translatedName;
    for(size_t i=0;i<blocks.size();++i){
        if(stop())return false;
        auto& b=blocks[i];
        auto& item=items[i];
        if(b.kind==BlockKind::Speaker){
            if(!knownUiTerm(b.ja))b.ja=fuzzySpeakerMatch(b.ja);
            speaker=b.ja;
            item.result=unknownSpeaker(speaker)?speaker:glossaryLabel(speaker);
        }else item.result=b.ko;
        if(b.kind==BlockKind::Dialogue && !speaker.empty())item.prefix=speaker+L"：";
        item.input=item.prefix+b.ja;
        item.key=(b.kind==BlockKind::Dialogue?keys.story:keys.ui)+item.input;
        if(item.result.empty())item.result=cache.get(item.key);
        if(b.kind==BlockKind::Speaker)translatedName=item.result;
        if(b.kind==BlockKind::Dialogue && !item.result.empty()){
            // A legacy cache value may contain just the speaker echo.
            // Re-request it in this batch, even if the name is still
            // pending. Only a validated reply may replace the cache.
            auto colon=item.result.find_first_of(L"：:");
            if(item.result.find_first_not_of(speakerSpaces)==Str::npos ||
               (!item.prefix.empty() && colon<item.result.find_first_of(L"\r\n") &&
                item.result.find_first_not_of(speakerSpaces,colon+1)==Str::npos &&
                (translatedName.empty() || speakerEcho(trim(item.result.substr(0,colon)),item.prefix,translatedName))))
                item.result.clear();
        }
        item.fresh=item.result.empty();
        if(!item.fresh)continue;
        if(japanese(item.input))pending.push_back(i);
        else item.result=item.input;
    }
    return true;
}

History StoryPlan::resolved(const Blocks& blocks,const History& history,int turns,const ValidationCallback& onValidated){
    History next=history;
    Str name;
    for(size_t i=0;i<blocks.size();++i){
        auto& b=blocks[i];
        auto& item=items[i];
        if(b.kind==BlockKind::Speaker)name=item.result;
        if(b.kind!=BlockKind::Dialogue)continue;
        // Existing caches may still contain an echo with different spacing.
        try{item.result=stripSpeaker(std::move(item.result),item.prefix,b.ja,name);}
        catch(...){
            if(item.fresh && onValidated)onValidated(false,item.input);
            throw;
        }
        if(next.empty() || next.back().first!=item.input){
            next.emplace_back(item.input,(name.empty()?L"":name+L"：")+item.result);
            while(next.size()>size_t(turns))next.pop_front();
        }
    }
    return next;
}

void StoryPlan::commit(Blocks& blocks,Cache& cache,PendingWrites* staged){
    for(size_t i=0;i<blocks.size();++i){
        auto& item=items[i];
        blocks[i].ko=std::move(item.result);
        if(!item.fresh)continue;
        if(staged)staged->emplace_back(item.key,blocks[i].ko);
        else cache.set(item.key,blocks[i].ko);
    }
}

std::vector<LabelTask> planLabels(Blocks& blocks,Cache& cache,const TranslationKeys& keys,Blocks& visible){
    std::vector<LabelTask> tasks;
    std::unordered_map<Str,size_t> index;
    // Progress exposes only drawable rows. Keep the full detection list
    // in blocks in its original order for obstacle checks and retirement.
    for(size_t i=0;i<blocks.size();++i){
        auto& b=blocks[i];
        if(b.ko.empty())b.ko=cache.get(keys.ui+b.ja);
        if(!b.ko.empty()){visible.push_back(b);continue;}
        if(!japanese(b.ja))continue;
        auto [it,inserted]=index.emplace(b.ja,tasks.size());
        if(inserted)tasks.push_back({b.ja,{}});
        tasks[it->second].destinations.push_back(i);
    }
    std::ranges::stable_sort(tasks,[](const LabelTask& a,const LabelTask& b){return scalarCount(a.text)>scalarCount(b.text);});
    return tasks;
}
}
