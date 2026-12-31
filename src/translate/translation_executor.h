#pragma once
#include "result.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace md {
struct Apartment;
// One scan coordinator owns a pool and submits one synchronous batch at a
// time. All transport callbacks finish before run returns, even on unwind.
class TranslationExecutor {
    friend struct WorkerTestAccess;
public:
    enum class Policy { Story, Labels };
    struct Reply {
        Str text;
        std::exception_ptr failure;
        bool fatal=false;
    };
    using Request=std::function<Str(size_t,const Cancel&)>;
    using Consume=std::function<void(size_t,Reply&)>;
    using Tick=std::function<void()>;
    bool run(size_t count,unsigned slots,Policy,const Request&,const Cancel& stopped,
             const Tick& observe,const Consume&,const Tick& progress={});
    TranslationExecutor();
    ~TranslationExecutor();
private:
    std::function<void(std::optional<Apartment>&)> initializeApartment;
    struct Batch;
    Batch* current=nullptr;
    std::mutex mutex;
    std::condition_variable work,completed;
    std::vector<std::jthread> workers;
    void serve(size_t lane,std::stop_token);
};

// Only the caller services capture and presentation. One-shot callers
// without a persistent owner use a scoped pool with the same semantics.
struct TranslationCoordinator {
    TranslationExecutor* executor=nullptr;
    TranslationExecutor::Tick observe;
    bool retryPartialLocal=false;
};
}
