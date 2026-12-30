#include "ocr.h"
#include "translation.h"
#include "glossary.h"
#include "core/log.h"
namespace md {
// Only the caller reads the desktop, renders, or mutates blocks. Pool threads
// share the WinHTTP connection, but every request owns its callback state.
Result<void> translateUi(Blocks& blocks,Cache& cache,LabelRequest ask,Cancel stop,Progress render,unsigned slots,bool replacing,
                         const TranslationKeys& keys){
    return attempt([&]{
        auto dictionary=currentGlossary();
        GlossaryScope scope(dictionary);
        Blocks visible;
        auto tasks=planLabels(blocks,cache,keys,visible);
        // A replacement must not temporarily erase uncached labels from a
        // visible layer. Keep progressive rendering for the initial scan.
        if((!replacing || tasks.empty()) && !visible.empty() && render && !stop())render(visible);
        if(tasks.empty() || stop())return;
        struct Finished{size_t i;Result<Str> result;};
        std::mutex mutex;std::condition_variable cv;
        std::vector<Finished> done;
        std::exception_ptr failure;
        const size_t pool=std::min<size_t>(std::clamp(slots,1u,4u),tasks.size());
        size_t next=0,running=pool;
        std::atomic_bool halt=false;
        std::vector<std::jthread> workers;
        auto worker=[&](std::stop_token token){
            GlossaryScope workerScope(dictionary);
            std::optional<Apartment> apartment;
            Str initError;
            try{apartment.emplace();}catch(...){initError=errorText();}
            Cancel cancel=[&]{return token.stop_requested() || halt.load();};
            while(!cancel()){
                size_t i;
                {
                    std::lock_guard guard(mutex);
                    if(cancel() || next>=tasks.size())break;
                    i=next++;
                }
                auto reply=attempt([&]{
                    if(!apartment)throw std::runtime_error(utf(initError));
                    Str translated;
                    try{translated=trim(ask(tasks[i].text,cancel));}
                    catch(const TranslationFailure&){
                        std::lock_guard guard(mutex);
                        if(!failure)failure=std::current_exception();
                        halt=true;
                        throw;
                    }
                    require(!translated.empty(),"Empty UI translation");
                    return translated;
                });
                {std::lock_guard guard(mutex);done.push_back({i,std::move(reply)});}
                cv.notify_one();
            }
            {std::lock_guard guard(mutex);--running;}
            cv.notify_one();
        };
        for(size_t n=0;n<pool;++n)workers.emplace_back(worker);
        size_t failed=0;
        auto last=Clock::now()-100ms;
        bool pending=false;
        for(;;){
            if(stop()){halt=true;return;}
            std::vector<Finished> batch;
            {
                std::unique_lock guard(mutex);
                // Provider failures stop claims. Individual label errors leave
                // the queue running. Drain completed replies in either case.
                cv.wait_for(guard,15ms,[&]{return !running || !done.empty();});
                if(!running && done.empty())break;
                batch.swap(done);
            }
            for(auto& item:batch){
                if(stop()){halt=true;return;}
                if(!item.result){++failed;continue;}
                auto& t=tasks[item.i];
                for(size_t i:t.destinations){
                    blocks[i].ko=*item.result;visible.push_back(blocks[i]);
                }
                pending=true;
            }
            if(!replacing && render && pending && ms(last)>=45 && !stop()){
                render(visible);last=Clock::now();pending=false;
            }
        }
        if((replacing || pending) && !visible.empty() && render && !stop())render(visible);
        // The last render validates the captured text again. Discard pending
        // cache writes if the panel grew while HTTP requests were running.
        if(stop())return;
        for(auto& t:tasks){
            auto& ko=blocks[t.destinations.front()].ko;
            if(!ko.empty())cache.set(keys.ui+t.text,ko);
        }
        if(failure)std::rethrow_exception(failure);
        if(failed){
            diag::warn(L"translation",L"UI requests failed={} total={} retaining partial results",failed,tasks.size());
            throw std::runtime_error(utf(L"번역 실패 "+std::to_wstring(failed)+L"건 · 나머지 항목은 유지합니다."));
        }
    });
}
}
