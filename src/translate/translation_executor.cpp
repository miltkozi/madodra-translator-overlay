#include "translation_executor.h"
#include "translation_plan.h"
#include "windows_support.h"

namespace md {
struct TranslationExecutor::Batch {
    const Request& request;
    const Policy policy;
    const size_t lanes;
    std::vector<Reply> replies;
    std::vector<size_t> ready;
    std::atomic_bool halt=false;
    size_t next=0,active=0;

    Batch(const Request& ask,Policy mode,size_t limit,size_t count)
        :request(ask),policy(mode),lanes(limit),replies(count){ready.reserve(count);}
};

TranslationExecutor::TranslationExecutor()
    :initializeApartment([](std::optional<Apartment>& apartment){apartment.emplace();}){}

TranslationExecutor::~TranslationExecutor(){
    {
        std::lock_guard lock(mutex);
        for(auto& worker:workers)worker.request_stop();
    }
    work.notify_all();
    workers.clear();
}

void TranslationExecutor::serve(size_t lane,std::stop_token stop){
    std::optional<Apartment> apartment;
    std::unique_lock lock(mutex);
    for(;;){
        work.wait(lock,[&]{
            return stop.stop_requested() || (current && lane<current->lanes &&
                !current->halt && current->next<current->replies.size());
        });
        if(stop.stop_requested())return;
        auto& batch=*current;
        const auto index=batch.next++;
        ++batch.active;
        lock.unlock();
        auto& reply=batch.replies[index];
        try{
            // A failed emplacement leaves the lane uninitialized. Retry on
            // its next claim and keep a successful apartment until exit.
            if(!apartment)initializeApartment(apartment);
            reply.text=batch.request(index,[&batch]{return batch.halt.load();});
            reply.fatal=batch.policy==Policy::Story && reply.text.empty();
        }catch(const TranslationFailure&){
            reply.failure=std::current_exception();
            reply.fatal=true;
        }catch(...){
            reply.failure=std::current_exception();
            reply.fatal=batch.policy==Policy::Story;
        }
        lock.lock();
        if(reply.fatal)batch.halt=true;
        batch.ready.push_back(index);
        --batch.active;
        completed.notify_one();
    }
}

bool TranslationExecutor::run(size_t count,unsigned slots,Policy policy,const Request& request,
                              const Cancel& stopped,const Tick& observe,const Consume& consume,const Tick& progress){
    if(stopped())return false;
    if(!count)return true;
    const auto lanes=std::min<size_t>(count,std::clamp(slots,1u,4u));
    Batch batch(request,policy,lanes,count);
    const auto interval=policy==Policy::Story?10ms:15ms;
    {
        std::lock_guard lock(mutex);
        require(!current,"Translation batch already active");
        while(workers.size()<lanes)
            workers.emplace_back([this,lane=workers.size()](std::stop_token token){serve(lane,token);});
        current=&batch;
    }
    work.notify_all();
    // The batch borrows the immutable request and owns indexed replies for
    // this call. Never release that storage while a transport is unwinding.
    auto drain=[&]{
        std::unique_lock lock(mutex);
        batch.halt=true;
        current=nullptr;
        completed.wait(lock,[&]{return batch.active==0;});
    };
    size_t cursor=0;
    try{
        for(;;){
            if(!stopped() && observe)observe();
            if(stopped()){drain();return false;}
            std::unique_lock lock(mutex);
            auto finished=[&]{return !batch.active && (batch.halt || batch.next==count);};
            completed.wait_for(lock,interval,[&]{return batch.ready.size()!=cursor || finished();});
            if(batch.ready.size()==cursor && finished())break;
            const auto end=batch.ready.size();
            while(cursor<end){
                const auto index=batch.ready[cursor++];
                lock.unlock();
                if(stopped()){drain();return false;}
                consume(index,batch.replies[index]);
                lock.lock();
            }
            lock.unlock();
            if(progress && !stopped())progress();
        }
    }catch(...){
        drain();
        throw;
    }
    drain();
    return !stopped();
}
}
