#include "translation.h"
#include "ui_ocr.h"

namespace md {
Str parseResponse(const JsonObject& json){
    auto choice=json.GetNamedArray(L"choices").GetObjectAt(0);
    require(str(choice,L"finish_reason")==L"stop","Translation incomplete");
    auto result=trim(str(choice.GetNamedObject(L"message"),L"content"));
    validateTranslationText(result);return result;
}
namespace {
bool speakerEcho(std::wstring_view label,std::wstring_view prefix,std::wstring_view translated){
    if(label.empty() || prefix.empty() || (prefix.back()!=L'：' && prefix.back()!=L':'))return false;
    prefix.remove_suffix(1);
    if(prefix.empty())return false;
    Str canonical(prefix);
    repairSpeaker(canonical);
    if(label==prefix || label==translated || label==glossaryLabel(canonical))return true;
    // Legacy model spellings observed on the two event nameplates.
    return (prefix==L"凪星そらな" && label==L"굴성지나") ||
           (prefix==L"エリュー・アリアドネ・ミクニ" && label.ends_with(L"아리아드네 미쿠니"));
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
        auto remainder=trim(s.substr(colon+1));
        if(remainder.empty())throw TranslationFailure(FailureKind::Protocol,"Empty dialogue");
        // Keep the original ambiguity guard for dialogue containing labels.
        auto pos=body.find_first_of(L"：:");
        while(pos!=body.npos && numeric(body,pos))pos=body.find_first_of(L"：:",pos+1);
        if(pos==body.npos)s=std::move(remainder);
    }
    if(s.empty())throw TranslationFailure(FailureKind::Protocol,"Empty dialogue");
    return s;
}
namespace {
// Desktop inspection in stop() belongs to the scan thread. Workers only
// observe the shared cancellation flag and write their own result slots.
bool dispatchStory(size_t count,const Cancel& stop,const auto& request){
    if(count<2){
        if(count)request(0,stop);
        return !stop();
    }
    std::atomic_size_t next{};
    std::atomic_bool halt{};
    std::mutex mutex;
    std::condition_variable cv;
    std::exception_ptr failure;
    size_t running=std::min<size_t>(4,count);
    std::vector<std::jthread> workers;
    auto worker=[&](std::stop_token token){
        try{
            Apartment apartment;
            Cancel cancel=[&]{return halt.load() || token.stop_requested();};
            while(!cancel()){
                auto i=next++;
                if(i>=count)break;
                request(i,cancel);
            }
        }catch(...){
            std::lock_guard guard(mutex);
            if(!failure)failure=std::current_exception();
            halt=true;
        }
        {std::lock_guard guard(mutex);--running;}
        cv.notify_one();
    };
    const size_t slots=running;
    for(size_t i=0;i<slots;++i)workers.emplace_back(worker);
    for(;;){
        if(stop()){halt=true;return false;}
        std::unique_lock guard(mutex);
        if(cv.wait_for(guard,10ms,[&]{return running==0;}))break;
    }
    if(failure)std::rethrow_exception(failure);
    return !stop();
}
}

Result<void> translateStory(Blocks& blocks,const StoryRequest& ask,Cache& cache,History& history,int turns,
                            Cancel stop,PendingWrites* staged,const TranslationKeys& keys,
                            const ValidationCallback& onValidated){
    return attempt([&]{
        struct Item{Str prefix,input,key,result;bool fresh=false;};
        std::vector<Item> plan(blocks.size());
        std::vector<size_t> pending;
        Str speaker;
        for(size_t i=0;i<blocks.size();++i){
            if(stop())return;
            auto& b=blocks[i];
            auto& item=plan[i];
            if(b.kind==0){
                if(!knownUiTerm(b.ja))b.ja=fuzzySpeakerMatch(b.ja);
                speaker=b.ja;
                item.result=unknownSpeaker(speaker)?speaker:glossaryLabel(speaker);
            }else item.result=b.ko;
            if(b.kind==1 && !speaker.empty())item.prefix=speaker+L"：";
            item.input=item.prefix+b.ja;
            item.key=(b.kind==1?keys.story:keys.ui)+item.input;
            if(item.result.empty())item.result=cache.get(item.key);
            item.fresh=item.result.empty();
            if(!item.fresh)continue;
            if(japanese(item.input))pending.push_back(i);
            else item.result=item.input;
        }
        const History empty;
        if(!dispatchStory(pending.size(),stop,[&](size_t index,const Cancel& cancel){
            auto i=pending[index];
            auto& item=plan[i];
            bool dialogue=blocks[i].kind==1;
            item.result=ask(item.input,dialogue?history:empty,cancel,!dialogue);
            if(item.result.empty()){
                if(onValidated)onValidated(false,item.input);
                throw TranslationFailure(FailureKind::Protocol,"Empty story translation");
            }
        }))return;

        History next=history;
        Str name;
        for(size_t i=0;i<blocks.size();++i){
            auto& b=blocks[i];
            auto& item=plan[i];
            if(b.kind==0)name=item.result;
            if(b.kind!=1)continue;
            if(item.fresh){
                try{item.result=stripSpeaker(std::move(item.result),item.prefix,b.ja,name);}
                catch(...){
                    if(onValidated)onValidated(false,item.input);
                    throw;
                }
            }
            if(next.empty() || next.back().first!=item.input){
                next.emplace_back(item.input,(name.empty()?L"":name+L"：")+item.result);
                while(next.size()>size_t(turns))next.pop_front();
            }
        }
        if(stop())return;
        if(onValidated){
            for(size_t idx:pending)onValidated(true,plan[idx].input);
        }
        for(size_t i=0;i<blocks.size();++i){
            auto& item=plan[i];
            blocks[i].ko=std::move(item.result);
            if(!item.fresh)continue;
            if(staged)staged->emplace_back(item.key,blocks[i].ko);
            else cache.set(item.key,blocks[i].ko);
        }
        history=std::move(next);
    });
}

Result<void> translate(Blocks& blocks,Server& server,Cache& cache,History& history,int turns,Cancel stop,PendingWrites* staged){
    const auto batch=server.beginBatch(blocks);
    return translateStory(blocks,[&](const Str& input,const History& context,const Cancel& cancel,bool ui){
        return server.translate(input,context,cancel,ui,batch,true);
    },cache,history,turns,std::move(stop),staged,server.cacheKeys(),[&](bool ok,std::wstring_view item){
        if(ok)server.acknowledge(item);
        else server.reportProtocolFailure(batch,item);
    });
}
}
