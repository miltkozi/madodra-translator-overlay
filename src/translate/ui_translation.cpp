#include "ocr.h"
#include "translation.h"
#include "glossary.h"
#include "core/log.h"
namespace md {
// Only the caller reads the desktop, renders, or mutates blocks. Pool threads
// share the WinHTTP connection, but every request owns its callback state.
Result<void> translateUi(Blocks& blocks,Cache& cache,LabelRequest ask,Cancel stop,Progress render,unsigned slots,bool replacing,
                         const TranslationKeys& keys,TranslationCoordinator coordinator,PendingWrites* staged){
    return attempt([&]{
        auto dictionary=currentGlossary();
        GlossaryScope scope(dictionary);
        Blocks visible;
        const auto tasks=planLabels(blocks,cache,keys,visible);
        // A replacement must not temporarily erase uncached labels from a
        // visible layer. Keep progressive rendering for the initial scan.
        if((!replacing || tasks.empty()) && !visible.empty() && render && !stop())render(visible);
        if(tasks.empty() || stop())return;
        TranslationExecutor scoped;
        auto& pool=coordinator.executor?*coordinator.executor:scoped;
        std::exception_ptr failure;
        size_t failed=0;
        auto last=Clock::now()-100ms;
        bool pending=false;
        auto request=[&](size_t index,const Cancel& cancel){
            GlossaryScope workerScope(dictionary);
            Str translated;
            try{translated=trim(ask(tasks[index].text,cancel));}
            catch(const TranslationFailure& error){
                // Keep claiming independent labels. Provider failures still
                // stop all lanes, and the HUD owns its coupled gate separately.
                if(error.kind==FailureKind::Input || error.kind==FailureKind::Protocol)
                    throw std::runtime_error(error.what());
                throw;
            }
            require(!translated.empty(),"Empty UI translation");
            return translated;
        };
        auto consume=[&](size_t index,TranslationExecutor::Reply& reply){
            if(reply.failure){
                ++failed;
                if(reply.fatal && !failure)failure=reply.failure;
                return;
            }
            for(size_t i:tasks[index].destinations){
                blocks[i].ko=reply.text;
                visible.push_back(blocks[i]);
            }
            pending=true;
        };
        auto progress=[&]{
            if(!replacing && render && pending && ms(last)>=45 && !stop()){
                render(visible);
                last=Clock::now();
                pending=false;
            }
        };
        if(!pool.run(tasks.size(),slots,TranslationExecutor::Policy::Labels,request,stop,
                     coordinator.observe,consume,progress))return;
        if((replacing || pending) && !visible.empty() && render && !stop())render(visible);
        // Retry one partial local batch while its full observer still exists.
        // The first paint remains visible, and successful slots never re-enter
        // the queue. Revalidate during backoff just as during a slow request.
        if(coordinator.retryPartialLocal && failed && !failure && !visible.empty() && !stop()){
            std::vector<size_t> missing;
            for(size_t i=0;i<tasks.size();++i)
                if(blocks[tasks[i].destinations.front()].ko.empty())missing.push_back(i);
            auto deadline=Clock::now()+350ms;
            while(Clock::now()<deadline && !stop()){
                std::this_thread::sleep_for(15ms);
                if(coordinator.observe)coordinator.observe();
            }
            failed=0;
            pending=false;
            if(!pool.run(missing.size(),slots,TranslationExecutor::Policy::Labels,
                [&](size_t i,const Cancel& cancel){return request(missing[i],cancel);},stop,coordinator.observe,
                [&](size_t i,TranslationExecutor::Reply& reply){consume(missing[i],reply);},{}))return;
            if(pending && render && !stop())render(visible);
        }
        // Rendering may be withheld for an incomplete popup. The desktop
        // caller revalidates any such staged writes before committing them.
        if(stop())return;
        // Desktop commits the successful slots together under its generation
        // lock, even when a sibling failed. Standalone callers own their cache.
        for(const auto& t:tasks){
            const auto& ko=blocks[t.destinations.front()].ko;
            if(ko.empty())continue;
            if(staged)staged->emplace_back(keys.ui+t.text,ko);
            else cache.set(keys.ui+t.text,ko);
        }
        if(failure)std::rethrow_exception(failure);
        if(failed){
            diag::warn(L"translation",L"UI requests failed={} total={} retaining partial results",failed,tasks.size());
            throw std::runtime_error(utf(L"번역 실패 "+std::to_wstring(failed)+L"건 · 나머지 항목은 유지합니다."));
        }
    });
}
}
