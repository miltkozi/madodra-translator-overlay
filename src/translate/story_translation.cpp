#include "translation.h"
#include "ui_ocr.h"
#include "glossary.h"

namespace md {
Result<void> translateStory(Blocks& blocks,const StoryRequest& ask,Cache& cache,History& history,int turns,
                            Cancel stop,PendingWrites* staged,const TranslationKeys& keys,
                            const ValidationCallback& onValidated,TranslationCoordinator coordinator,unsigned slots){
    return attempt([&]{
        auto dictionary=currentGlossary();
        GlossaryScope scope(dictionary);
        if(!stop() && coordinator.observe)coordinator.observe();
        StoryPlan batch;
        if(!batch.prepare(blocks,cache,keys,stop))return;
        const auto& pending=batch.pending;
        const auto& plan=batch.items;
        const auto& sources=std::as_const(blocks);
        const auto& prior=std::as_const(history);
        const History empty;
        TranslationExecutor scoped;
        auto& pool=coordinator.executor?*coordinator.executor:scoped;
        // Workers only read the frozen plan and history. Resolve replies in
        // source order after the entire batch has succeeded.
        auto request=[&](size_t index,const Cancel& cancel){
            GlossaryScope workerScope(dictionary);
            const auto i=pending[index];
            const bool dialogue=sources[i].kind==BlockKind::Dialogue;
            return ask(plan[i].input,dialogue?prior:empty,cancel,!dialogue);
        };
        auto consume=[&](size_t index,TranslationExecutor::Reply& reply){
            if(reply.failure)std::rethrow_exception(reply.failure);
            auto& item=batch.items[pending[index]];
            if(reply.text.empty()){
                if(onValidated)onValidated(false,item.input);
                throw TranslationFailure(FailureKind::Protocol,"Empty story translation");
            }
            item.result=std::move(reply.text);
        };
        if(!pool.run(pending.size(),slots,TranslationExecutor::Policy::Story,request,stop,coordinator.observe,consume))return;

        History next=batch.resolved(blocks,history,turns,onValidated);
        if(stop())return;
        if(onValidated){
            for(size_t idx:pending)onValidated(true,plan[idx].input);
        }
        batch.commit(blocks,cache,staged);
        history=std::move(next);
    });
}

Result<void> translate(Blocks& blocks,Server& server,Cache& cache,History& history,int turns,Cancel stop,
                       PendingWrites* staged,TranslationCoordinator coordinator,unsigned slots,bool* translated){
    if(translated)*translated=false;
    const auto batch=server.beginBatch(blocks,true);
    return translateStory(blocks,[&](const Str& input,const History& context,const Cancel& cancel,bool ui){
        return server.translate(input,context,cancel,ui,batch,true);
    },cache,history,turns,std::move(stop),staged,server.cacheKeys(),[&](bool ok,std::wstring_view item){
        if(ok){
            // Validated on the coordinator, once per actual request. Cache
            // hits and non-Japanese passthroughs never enter the pending list.
            server.acknowledge(item);
            if(translated)*translated=true;
        }
        else server.reportProtocolFailure(batch,item);
    },std::move(coordinator),slots);
}
}
