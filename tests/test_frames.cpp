#include "test_frames.h"
#include <future>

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
        frame=std::make_shared<const Frame>(Frame::load(path));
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
Cache fixtures;
// Six C07 benchmark sources and two C03a title probes precede the V6
// replay. Hand those entries to the replay instead of decoding them again.
std::map<Path,std::shared_ptr<Entry>> earlyFrames;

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
}

void parallelFor(int first,int end,const std::function<void(int)>& job){
    static const unsigned count=std::clamp(std::thread::hardware_concurrency(),1u,12u);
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
    fixtures={};
    earlyFrames.clear();
}

Fixture replayFixture(const Path& path){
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

Fixture fixtureFrame(const Path& path){
    const auto key=fs::absolute(path).lexically_normal();
    auto& cache=fixtures.entries;
    for(auto it=cache.begin();it!=cache.end();++it)if(it->first==key){
        it->second->validate(path);
        cache.splice(cache.begin(),cache,it);
        return cache.front().second->frame;
    }
    auto entry=std::make_shared<Entry>(path);
    constexpr size_t limit=512*MiB;
    if(!roomFor(limit)){clearFixtures();return entry->frame;}
    while(!cache.empty() && fixtures.bytes+entry->bytes()>limit){
        fixtures.bytes-=cache.back().second->bytes();
        cache.pop_back();
    }
    if(entry->bytes()<=limit){
        cache.emplace_front(key,entry);
        fixtures.bytes+=entry->bytes();
    }
    return entry->frame;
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
    std::unique_ptr<Pool> pool;
    Impl(Str name,size_t expected):phase(std::move(name)),limit(expected*frameBytes){
        if(forcedStream() || !roomFor(limit+maxWindow*frameBytes))
            limit=0;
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
        if(!pool)pool=std::make_unique<Pool>(8,true);
        return {path,{},pool->submit([path,position=ready.size()]{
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
        require(entry->frame->w==3840 && entry->frame->h==2160,"Expected a native replay frame");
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
ReplayFrames::~ReplayFrames()=default;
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
void ReplayFrames::report() const {
    require(impl->ready.empty() && impl->index==impl->files.size(),"Unconsumed replay frames");
    output(L"REPLAY  "+impl->phase+(impl->limit?L" retained":L" streaming")+
           L" decoded="+std::to_wstring(impl->decoded)+L" preloaded="+std::to_wstring(impl->seeded)+
           L" hits="+std::to_wstring(impl->hits)+
           L" peak retained MiB="+std::to_wstring(impl->peak/MiB));
}
}
