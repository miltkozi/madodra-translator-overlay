#include "test_frames.h"
#include <future>
#include <semaphore>
#include "text_raster.h"

namespace md {
namespace {
constexpr size_t MiB=1024*1024;
constexpr size_t frameBytes=3840*2160*4;

// A pinned read handle denies writes and replacement for as long as a cache
// entry is valid. Also check the requested path on hits (including junctions).
struct Entry {
    winrt::file_handle pin;
    BY_HANDLE_FILE_INFORMATION info{};
    Fixture frame;
    static winrt::file_handle open(const Path& path,BY_HANDLE_FILE_INFORMATION& id){
        winrt::file_handle handle(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                                             OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
        if(!handle || !GetFileInformationByHandle(handle.get(),&id))
            throw std::runtime_error(utf(L"Cannot open fixture / "+path.wstring()));
        return handle;
    }
    explicit Entry(const Path& path){
        pin=open(path,info);
        // A junction may change even while the original file is pinned.
        // Decode that exact file and recheck the path before publication.
        frame=std::make_shared<const OwnedFrame>(loadPinned(pin));
        validate(path);
    }
    void validate(const Path& path) const {
        BY_HANDLE_FILE_INFORMATION id{};
        auto handle=open(path,id);
        require(info.dwVolumeSerialNumber==id.dwVolumeSerialNumber &&
                info.nFileIndexHigh==id.nFileIndexHigh && info.nFileIndexLow==id.nFileIndexLow &&
                info.nFileSizeHigh==id.nFileSizeHigh && info.nFileSizeLow==id.nFileSizeLow &&
                CompareFileTime(&info.ftLastWriteTime,&id.ftLastWriteTime)==0,"Fixture changed during test");
    }
    size_t bytes() const {return frame->data.size()*sizeof(uint32_t);}
};

size_t headroom(){
    MEMORYSTATUSEX info{};
    info.dwLength=sizeof(info);
    if(!GlobalMemoryStatusEx(&info))return 0;
    return std::min(info.ullAvailPhys,info.ullAvailPageFile);
}
bool roomFor(size_t bytes){return headroom()>bytes+2048*MiB;}
bool forcedStream(){return GetEnvironmentVariableW(L"MADODRA_TEST_STREAM",nullptr,0)>0;}

// Budget 64 MiB per outstanding 4K image, including WIC workspace. Leave
// 256 MiB free and decode on the caller when two slots no longer fit.
constexpr size_t maxWindow=16;
constexpr size_t windowFor(size_t available){
    constexpr size_t reserve=256*MiB;
    if(available<=reserve)return 1;
    return std::clamp<size_t>((available-reserve)/(64*MiB),1,maxWindow);
}
static_assert(windowFor(0)==1 && windowFor(300*MiB)==1 && windowFor(512*MiB)==4 &&
              windowFor(768*MiB)==8 && windowFor(2048*MiB)==16);

struct Cache {
    std::list<std::pair<Path,std::shared_ptr<Entry>>> entries;
    size_t bytes=0;
};
std::mutex cacheLock;
Cache fixtures,soakNative;
std::map<Path,std::shared_ptr<Entry>> soakPinned;
// Six C07 benchmark sources and two C03a title probes precede the V6
// replay. Hand those entries to the replay instead of decoding them again.
std::map<Path,std::shared_ptr<Entry>> earlyFrames;

// Reserve two hardware threads for the foreground on smaller machines.
const unsigned hardware=std::max(1u,std::thread::hardware_concurrency());
const unsigned concurrency=std::min(hardware>2?hardware-2:1u,12u);
std::counting_semaphore<12> permits(concurrency);
struct Permit {
    Permit(){permits.acquire();}
    ~Permit(){permits.release();}
};
// Construction waits for every apartment. Only a fully initialized pool
// can accept work. On failure, jthreads join before the queue is destroyed.
class Pool {
    std::mutex mutex;
    std::condition_variable_any ready;
    std::deque<std::function<void()>> queue;
    std::vector<std::jthread> threads;
public:
    Pool(unsigned count,bool decode){
        std::vector<std::future<void>> startup;
        for(unsigned i=0;i<count;++i){
            std::promise<void> initialized;
            startup.push_back(initialized.get_future());
            threads.emplace_back([this,decode,init=std::move(initialized)](std::stop_token stop) mutable {
                std::optional<Apartment> apartment;
                try{if(decode)apartment.emplace();}
                catch(...){init.set_exception(std::current_exception());return;}
                init.set_value();
                while(!stop.stop_requested()){
                    std::function<void()> job;
                    {
                        std::unique_lock lock(mutex);
                        if(!ready.wait(lock,stop,[this]{return !queue.empty();}))return;
                        job=std::move(queue.front());
                        queue.pop_front();
                    }
                    Permit permit;
                    job();
                }
            });
        }
        for(auto& worker:startup)worker.wait();
        for(auto& worker:startup)worker.get(); // deterministic worker-index order
    }
    template<class F> auto submit(F fn){
        using ResultType=std::invoke_result_t<F>;
        auto task=std::make_shared<std::packaged_task<ResultType()>>(std::move(fn));
        auto future=task->get_future();
        {
            std::lock_guard lock(mutex);
            queue.emplace_back([task]{(*task)();});
        }
        ready.notify_one();
        return future;
    }
};

// All sequences share the same eight COM apartments, including concurrent
// CPU suites. Futures are consumed strictly in file order.
Pool& decoders(){
    static Pool pool(std::min(8u,concurrency),true);
    return pool;
}
}

// Leave slots for nested decodes and reductions even when every suite
// worker is blocked waiting for a future. The foreground owns the GPU.
void overlapSuites(size_t count,const std::function<void(size_t)>& run,const std::function<void()>& foreground){
    if(!count || concurrency<4){
        for(size_t i=0;i<count;++i)run(i);
        foreground();
        return;
    }
    Pool pool(std::min<unsigned>(2,unsigned(count)),true);
    std::vector<std::future<void>> work;
    for(size_t i=0;i<count;++i)work.push_back(pool.submit([&,i]{
        ScopedWicReadback readback(GetEnvironmentVariableW(L"MADODRA_TEST_WIC_READBACK",nullptr,0)>0);
        run(i);
    }));
    foreground();
    for(auto& item:work)item.wait();
    for(auto& item:work)item.get();
}

void parallelFor(int first,int end,const std::function<void(int)>& job){
    static const unsigned count=concurrency;
    static Pool pool(count,false);
    if(first>=end)return;
    std::atomic_int next=first;
    std::vector<std::exception_ptr> errors(size_t(end-first));
    std::vector<std::future<void>> pending;
    pending.reserve(count);
    try{
        for(unsigned i=0;i<std::min(count,unsigned(end-first));++i)
            pending.push_back(pool.submit([&]{
                for(;;){
                    int index=next++;
                    if(index>=end)return;
                    try{job(index);}catch(...){errors[index-first]=std::current_exception();}
                }
            }));
    }catch(...){
        for(auto& task:pending)task.wait();
        throw;
    }
    for(auto& task:pending)task.wait();
    for(auto& task:pending)task.get();
    for(auto& error:errors)if(error)std::rethrow_exception(error);
}

void clearFixtures(){
    std::lock_guard guard(cacheLock);
    fixtures={};
    soakNative={};
    soakPinned.clear();
    earlyFrames.clear();
}

Fixture replayFixture(const Path& path){
    std::lock_guard guard(cacheLock);
    if(forcedStream() || !roomFor(frameBytes)){
        earlyFrames.clear();
        return Entry(path).frame;
    }
    auto key=fs::absolute(path).lexically_normal();
    if(auto it=earlyFrames.find(key);it!=earlyFrames.end()){
        it->second->validate(path);
        return it->second->frame;
    }
    auto entry=std::make_shared<Entry>(path);
    if(earlyFrames.size()<8 && entry->bytes()==frameBytes)
        earlyFrames.emplace(std::move(key),entry);
    return entry->frame;
}

static Fixture cachedFrame(const Path& path,Cache& store,size_t limit,size_t maxEntries=SIZE_MAX){
    const auto key=fs::absolute(path).lexically_normal();
    auto& cache=store.entries;
    auto hit=[&]()->Fixture{
        for(auto it=cache.begin();it!=cache.end();++it)if(it->first==key){
            it->second->validate(path);
            cache.splice(cache.begin(),cache,it);
            return cache.front().second->frame;
        }
        return {};
    };
    std::unique_lock guard(cacheLock);
    if(auto found=hit())return found;
    guard.unlock();
    auto entry=std::make_shared<Entry>(path);
    guard.lock();
    if(auto found=hit())return found;
    if(!roomFor(limit)){store={};return entry->frame;}
    while(!cache.empty() && (store.bytes+entry->bytes()>limit || cache.size()>=maxEntries)){
        store.bytes-=cache.back().second->bytes();
        cache.pop_back();
    }
    if(entry->bytes()<=limit){
        cache.emplace_front(key,entry);
        store.bytes+=entry->bytes();
    }
    return entry->frame;
}

Fixture fixtureFrame(const Path& path){return cachedFrame(path,fixtures,512*MiB);}

Fixture load8(int id,std::wstring_view prefix){
    auto path=root/L"build/qa/v8-soak"/(Str(prefix)+std::to_wstring(id)+L".png");
    // Keep the cropped headers and sources shared across distant cases
    // separate from the rolling thirteen-frame native flash sequence.
    constexpr int shared[]{52474,52479,52445,52457,52460,52468,52480,11160,20138,20220,
                           22691,22706,9629,9640,9647,3054,3075,6570,6563,27033,33759,30518};
    if(prefix==L"header-" || (prefix.empty() && std::ranges::find(shared,id)!=std::end(shared))){
        std::lock_guard guard(cacheLock);
        if(auto it=soakPinned.find(path);it!=soakPinned.end()){
            it->second->validate(path);
            return it->second->frame;
        }
        auto entry=std::make_shared<Entry>(path);
        if(roomFor(entry->bytes()))soakPinned.emplace(path,entry);
        return entry->frame;
    }
    return cachedFrame(path,soakNative,13*frameBytes,13);
}

struct ReplayFrames::Impl {
    using Item=std::shared_ptr<Entry>;
    struct Slot {
        Path path;
        Item hit;
        std::future<Item> decoded;
    };
    Str phase;
    size_t limit,bytes=0,peak=0,decoded=0,hits=0,index=0,seeded=0;
    std::map<Path,Item> retained;
    std::vector<Path> files;
    std::deque<Slot> ready;
    bool native=true;
    std::map<Fixture,Fixture,std::owner_less<Fixture>> reducedMaps;
    explicit Impl(std::vector<Path> paths):limit(0),files(std::move(paths)),native(false){}
    ~Impl(){
        // A sequence may stop early (e.g. at the first fade). Drain any
        // submitted work without surfacing errors for unconsumed files.
        for(auto& item:ready)if(item.decoded.valid())item.decoded.wait();
    }
    Impl(Str name,size_t expected):phase(std::move(name)),limit(expected*frameBytes){
        if(forcedStream() || !roomFor(limit+maxWindow*frameBytes))
            limit=0;
        std::lock_guard guard(cacheLock);
        if(limit && phase==L"V6"){
            retained.swap(earlyFrames);
            seeded=retained.size();
            bytes=peak=seeded*frameBytes;
        }
        earlyFrames.clear();
    }
    size_t capacity(){
        const auto available=headroom();
        if(limit && available<=maxWindow*frameBytes+2048*MiB){
            reducedMaps.clear();
            retained.clear();
            bytes=limit=0;
        }
        if(available<512*MiB)clearFixtures();
        return windowFor(available);
    }
    Slot request(const Path& file,bool async){
        auto path=fs::absolute(file).lexically_normal();
        if(auto it=retained.find(path);it!=retained.end())return {path,it->second,{}};
        if(!async)return {path,{},{}};
        return {path,{},decoders().submit([path,position=ready.size()]{
            // Pressure can change between admission and execution. Defer
            // unstarted work to the consumer instead of allocating ahead.
            const auto window=windowFor(headroom());
            if(window==1 || position>=window)return Item{};
            return std::make_shared<Entry>(path);
        })};
    }
    Fixture consume(Slot item){
        auto entry=item.hit;
        if(item.decoded.valid())entry=item.decoded.get();
        if(!entry)entry=std::make_shared<Entry>(item.path);
        entry->validate(item.path);
        if(native)require(entry->frame->w==3840 && entry->frame->h==2160,"Expected a native replay frame");
        if(item.hit)++hits;
        else ++decoded;
        if(!item.hit && bytes+entry->bytes()<=limit && retained.emplace(item.path,entry).second){
            bytes+=entry->bytes();
            peak=std::max(peak,bytes);
        }
        return entry->frame;
    }
    void fill(){
        // Drain already admitted slots in order when the budget shrinks.
        // In single-frame mode next() itself decodes the requested frame.
        const size_t window=capacity();
        if(window==1)return;
        while(index<files.size() && ready.size()<window)
            ready.push_back(request(files[index++],true));
    }
};

ReplayFrames::ReplayFrames(Str phase,size_t expected):impl(std::make_unique<Impl>(std::move(phase),expected)){}
ReplayFrames::ReplayFrames(std::vector<Path> files):impl(std::make_unique<Impl>(std::move(files))){}
ReplayFrames::~ReplayFrames()=default;
Fixture ReplayFrames::map320(const Fixture& native){
    // Only reuse reductions of the exact same retained, validated source.
    if(auto it=impl->reducedMaps.find(native);it!=impl->reducedMaps.end())return it->second;
    auto reduced=std::make_shared<const OwnedFrame>(scaled6(*native,320));
    if(impl->limit)impl->reducedMaps.emplace(native,reduced);
    return reduced;
}
void ReplayFrames::sequence(std::vector<Path> files){
    require(impl->ready.empty() && impl->index==impl->files.size(),"Unconsumed replay frames");
    impl->files=std::move(files);
    impl->index=0;
}
Fixture ReplayFrames::next(){
    impl->fill();
    if(impl->ready.empty()){
        require(impl->index<impl->files.size(),"Replay exhausted");
        return impl->consume(impl->request(impl->files[impl->index++],false));
    }
    auto item=std::move(impl->ready.front());
    impl->ready.pop_front();
    return impl->consume(std::move(item));
}
Fixture ReplayFrames::get(const Path& path){
    impl->capacity();
    return impl->consume(impl->request(path,false));
}
Str ReplayFrames::report() const {
    require(impl->ready.empty() && impl->index==impl->files.size(),"Unconsumed replay frames");
    return L"REPLAY  "+impl->phase+(impl->limit?L" retained":L" streaming")+
           L" decoded="+std::to_wstring(impl->decoded)+L" preloaded="+std::to_wstring(impl->seeded)+
           L" hits="+std::to_wstring(impl->hits)+
           L" peak retained MiB="+std::to_wstring(impl->peak/MiB);
}
}
