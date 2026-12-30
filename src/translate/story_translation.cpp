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
        StoryPlan batch;
        if(!batch.prepare(blocks,cache,keys,stop))return;
        auto& pending=batch.pending;
        auto& plan=batch.items;
        const History empty;
        if(!dispatchStory(pending.size(),stop,[&](size_t index,const Cancel& cancel){
            auto i=pending[index];
            auto& item=plan[i];
            bool dialogue=blocks[i].kind==BlockKind::Dialogue;
            item.result=ask(item.input,dialogue?history:empty,cancel,!dialogue);
            if(item.result.empty()){
                if(onValidated)onValidated(false,item.input);
                throw TranslationFailure(FailureKind::Protocol,"Empty story translation");
            }
        }))return;

        History next=batch.resolved(blocks,history,turns,onValidated);
        if(stop())return;
        if(onValidated){
            for(size_t idx:pending)onValidated(true,plan[idx].input);
        }
        batch.commit(blocks,cache,staged);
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
