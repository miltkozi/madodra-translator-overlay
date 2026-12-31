#include "obs_bridge.h"
#ifdef MADODRA_TEST_BUILD
#include "obs_encoder_probe.h"
#endif
#include "presentation.h"
#include "core/log.h"
#include <winsock2.h>
#include <bit>
#include <charconv>
#include <emmintrin.h>

namespace md {
bool validObsPort(unsigned port,unsigned managedPort) noexcept {
    // Fetch bad ports above 1023, plus the full X11 display range.
    constexpr unsigned blocked[]{1719,1720,1723,2049,3659,4045,4190,5060,5061,6566,6679,6697,10080,18082};
    return port>=1024 && port<=65535 && port!=managedPort && !std::ranges::contains(blocked,port) &&
           !(port>=6000 && port<=6063) && !(port>=6665 && port<=6669);
}

namespace {
struct Bounds {
    int width{},height{};
    Rect box{};
    uint64_t revision{};

    Rect search(const Frame& frame,const Damage& damage) const {
        if(!revision || revision!=damage.baseline || revision>=damage.revision ||
           width!=frame.w || height!=frame.h || !box.w || !damage.count ||
           damage.count>damage.areas.size())return frame.rect();
        // Pixels outside both the last visible box and all repainted areas are transparent.
        auto r=box;
        for(size_t i=0;i<damage.count;++i){
            auto a=damage.areas[i];
            if(a.x<0 || a.y<0 || a.w<=0 || a.h<=0 || a.w>width-a.x || a.h>height-a.y)return frame.rect();
            const int x=std::min(r.x,a.x),y=std::min(r.y,a.y);
            r={x,y,std::max(r.right(),a.right())-x,std::max(r.bottom(),a.bottom())-y};
        }
        return r;
    }
};

Rect visibleBox(std::span<const uint32_t> pixels,int stride,Rect area){
    int left=area.right(),right=area.x,top=area.bottom(),bottom=area.y;
    // SSE2 is baseline on x64. Skip transparent runs without assuming RGB is zero.
    auto empty=[](const uint32_t* p){
        auto a=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        auto b=_mm_loadu_si128(reinterpret_cast<const __m128i*>(p+4));
        return (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_or_si128(a,b),_mm_setzero_si128()))&0x8888)==0x8888;
    };
    for(int y=area.y;y<area.bottom();++y){
        const auto row=pixels.data()+size_t(y)*stride;
        int x=area.x,end=area.right();
        while(end-x>=8 && empty(row+x))x+=8;
        while(x<end && !(row[x]>>24))++x;
        if(x==end)continue;
        while(end-x>=8 && empty(row+end-8))end-=8;
        while(!(row[end-1]>>24))--end;
        left=std::min(left,x);right=std::max(right,end);
        top=std::min(top,y);bottom=y+1;
    }
    return left<right?Rect{left,top,right-left,bottom-top}:Rect{};
}

struct Snapshot {
    Bounds bounds;
    std::vector<uint32_t> pixels;
    bool fullSurface=false;
#ifdef MADODRA_TEST_BUILD
    std::shared_ptr<ObsEncoderProbe> probe=std::exchange(ObsEncoderProbe::next,{});
#endif
};

using Body=std::shared_ptr<const std::string>;

}
}
#include "obs_png.h"
namespace md {
namespace {
struct Winsock {
    Winsock(){WSADATA data{};require(WSAStartup(MAKEWORD(2,2),&data)==0,"Winsock startup failed");}
    ~Winsock(){WSACleanup();}
};
struct SocketTraits {
    using type=SOCKET;
    static constexpr SOCKET invalid() noexcept{return INVALID_SOCKET;}
    static void close(SOCKET s) noexcept{closesocket(s);}
};
using Socket=winrt::handle_type<SocketTraits>;

sockaddr_in bindLocal(Socket& owner,int type,unsigned port){
    owner.attach(socket(AF_INET,type,0));
    auto s=owner.get();
    u_long nonblocking=1;
    BOOL exclusive=TRUE;
    sockaddr_in addr{};
    addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    addr.sin_port=htons(u_short(port));
    int len=sizeof(addr);
    require(owner && !ioctlsocket(s,FIONBIO,&nonblocking) &&
            !setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<char*>(&exclusive),sizeof(exclusive)) &&
            !bind(s,reinterpret_cast<sockaddr*>(&addr),len) &&
            !getsockname(s,reinterpret_cast<sockaddr*>(&addr),&len),"Loopback bind failed");
    return addr;
}

// FILETIME makes independent process starts distinct. Serialize rapid restarts
// within this process even when the system clock repeats or moves backwards.
uint64_t nextGeneration(){
    static std::atomic_uint64_t last{};
    FILETIME time{};
    GetSystemTimePreciseAsFileTime(&time);
    const auto now=(uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime;
    auto old=last.load();
    while(!last.compare_exchange_weak(old,std::max(now,old+1))){}
    return std::max(now,old+1);
}

struct Output {
    uint64_t gen=nextGeneration(),rev{};
    Bounds bounds;
    Body png;

    std::string tag()const{return std::format("\"{}-{}\"",gen,rev);}
    std::string fields()const{
        return std::format("ETag: {}\r\nX-Obs-Gen: {}\r\nX-Obs-Rev: {}\r\nX-Obs-Visible: {}\r\n",
                           tag(),gen,rev,png?1:0);
    }
};

}
}
#include "obs_http.h"
namespace md {
struct ObsBridge::Server {
    Winsock winsock;
    Socket listener,wake;
    sockaddr_in signalAddress{};
    std::mutex mutex;
    Bounds previous;
    std::optional<Snapshot> pending;
    std::atomic_bool cancelled{};
    std::condition_variable ready;
    std::stop_source stopping;
    std::jthread encoder,network;
    Output current;
    bool listening=false;

    // The socket owner closes after poll exits. Wake writes and publication
    // use the same mutex so a producer retained past stop cannot use a stale fd.
    void signalLocked() noexcept {
        if(wake)sendto(wake.get(),"!",1,0,reinterpret_cast<const sockaddr*>(&signalAddress),sizeof(signalAddress));
    }
    void requestStop() noexcept {
        {
            std::lock_guard guard(mutex);
            stopping.request_stop();
            signalLocked();
        }
        ready.notify_all();
    }
    void closeSockets() noexcept {
        std::optional<Snapshot> discarded;
        Body last;
        std::lock_guard guard(mutex);
        listener.close();
        wake.close();
        pending.swap(discarded);
        last.swap(current.png);
    }
    void shutdown() noexcept {
        requestStop();
        if(network.joinable())network.join();
        if(encoder.joinable())encoder.join();
        closeSockets();
    }
    void commitLocked(const Bounds& bounds,Body& png){
        ++current.rev;
        current.bounds=bounds;
        current.png.swap(png);
        signalLocked();
    }
    void stage(Snapshot shot){
        std::optional<Snapshot> next;
        if(!shot.pixels.empty())next.emplace(std::move(shot));
        Body retired;
        {
            std::lock_guard guard(mutex);
            if(stopping.stop_requested())return;
            previous=next?next->bounds:Bounds{};
            pending.swap(next);
            if(!pending){
                // Clear does not queue behind a large PNG. A cancelled encode
                // cannot republish the old pixels even if new work arrives.
                cancelled=true;
                commitLocked({},retired);
                return;
            }
        }
        ready.notify_one();
    }
    void publish(const Frame& frame,const Damage& damage){
        validateSize(frame.w,frame.h);
        auto source=frame.pixels();
        require(source.size()==size_t(frame.w)*frame.h,"Invalid OBS frame");
        Bounds last;
        {
            std::lock_guard guard(mutex);
            if(!wake)return;
            last=previous;
        }
        auto box=visibleBox(source,frame.w,last.search(frame,damage));
        Snapshot shot;
        shot.bounds={frame.w,frame.h,box,damage.revision};
        shot.pixels.reserve(size_t(box.w)*box.h);
        for(int y=box.y;y<box.bottom();++y){
            const auto row=source.data()+size_t(y)*frame.w+box.x;
            shot.pixels.insert(shot.pixels.end(),row,row+box.w);
        }
        stage(std::move(shot));
    }
    void encodeLoop(std::stop_token stop){
        while(!stop.stop_requested()){
            std::optional<Snapshot> shot;
            {
                std::unique_lock guard(mutex);
                ready.wait(guard,[&]{return pending || stop.stop_requested();});
                if(stop.stop_requested())return;
                pending.swap(shot);
                cancelled=false;
            }
            Body png;
            try{
                if(shot->fullSurface){
                    auto& bounds=shot->bounds;
                    bounds.box=visibleBox(shot->pixels,bounds.width,bounds.box);
                }
                if(shot->bounds.box.w)png=Png(stop,cancelled).encode(*shot);
#ifdef MADODRA_TEST_BUILD
                if(shot->probe)shot->probe->aborted=!png && (stop.stop_requested() || cancelled.load());
#endif
            }catch(...){diag::exception(L"obs",L"PNG encoding");}
            {
                std::lock_guard guard(mutex);
                if(!stop.stop_requested() && !cancelled.load())commitLocked(shot->bounds,png);
            }
#ifdef MADODRA_TEST_BUILD
            if(shot->probe)shot->probe->finished.release();
#endif
        }
    }
    void serve(std::stop_token stop,unsigned port){
        const Origins origins(port);
        constexpr size_t limit=16;
        std::vector<Client> clients;
        clients.reserve(limit);
        bool first=true;
        while(!stop.stop_requested()){
            std::array<WSAPOLLFD,limit+2> polls{};
            polls[0]={wake.get(),POLLRDNORM,0};
            polls[1]={listener.get(),POLLRDNORM,0};
            auto until=Clock::now()+1s; // Backstop for a lost nonblocking wake datagram.
            for(size_t i=0;i<clients.size();++i){
                auto& c=clients[i];
                polls[i+2]={c.socket.get(),short(c.header.empty()?POLLRDNORM:POLLWRNORM),0};
                until=std::min(until,c.deadline);
            }
            auto timeout=std::chrono::ceil<std::chrono::milliseconds>(until-Clock::now()).count();
            require(WSAPoll(polls.data(),ULONG(clients.size()+2),first?0:std::max(0,int(timeout)))!=SOCKET_ERROR,
                    "OBS poll failed");
            if(stop.stop_requested())return;
            require(!((polls[0].revents|polls[1].revents)&(POLLERR|POLLNVAL|POLLHUP)),"OBS socket failure");
            if(polls[0].revents&POLLRDNORM){
                char buf[32];
                for(int i=0;i<32 && recv(wake.get(),buf,sizeof(buf),0)>0;++i){}
            }
            Output out=snapshot();
            if(first){
                {
                    std::lock_guard guard(mutex);
                    listening=true;
                }
                ready.notify_all();
                first=false;
            }
            for(size_t i=clients.size();i-->0;){
                if(!clients[i].step(polls[i+2].revents,out,origins))clients.erase(clients.begin()+i);
            }
            if(polls[1].revents&POLLRDNORM){
                Socket peer(accept(listener.get(),nullptr,nullptr));
                u_long nonblocking=1;
                if(peer && clients.size()<limit && !ioctlsocket(peer.get(),FIONBIO,&nonblocking))
                    clients.emplace_back().socket=std::move(peer);
            }
        }
    }
    Output snapshot(){
        std::lock_guard guard(mutex);
        return current;
    }
    bool launch(unsigned port,std::atomic_uint& activePort){
        auto failed=[this,&activePort]{
            requestStop();
            activePort=0;
            diag::exception(L"obs",L"Loopback server");
        };
        encoder=std::jthread([this,failed]{
            try{encodeLoop(stopping.get_token());}catch(...){failed();}
        });
        network=std::jthread([this,failed,port]{
            try{serve(stopping.get_token(),port);}catch(...){failed();}
            closeSockets();
        });
        std::unique_lock guard(mutex);
        ready.wait(guard,[&]{return listening || stopping.stop_requested();});
        if(stopping.stop_requested())return false;
        activePort=port;
        return true;
    }
};

bool ObsBridge::start(unsigned portNumber,unsigned managedPort) noexcept {
    stop();
    std::shared_ptr<Server> next;
    try{
        require(!portNumber || validObsPort(portNumber,managedPort),"Invalid OBS port");
        next=std::make_shared<Server>();
        auto address=bindLocal(next->listener,SOCK_STREAM,portNumber);
        unsigned actual=ntohs(address.sin_port);
        require(validObsPort(actual,managedPort),"Reserved OBS port");
        require(!listen(next->listener.get(),SOMAXCONN),"OBS listen failed");
        next->signalAddress=bindLocal(next->wake,SOCK_DGRAM,0);
        require(next->launch(actual,boundPort),"OBS worker startup failed");
        server.store(next);
        if(active())return true;
        server.store({});
    }catch(...){
        diag::error(L"obs",L"Loopback startup failed on port {}",portNumber);
    }
    if(next)next->shutdown();
    boundPort=0;
    return false;
}

void ObsBridge::stop() noexcept {
    boundPort=0;
    if(auto state=server.exchange({}))state->shutdown();
}

void ObsBridge::publish(const Frame& frame,const Damage& damage) noexcept {
    if(!active())return;
    auto state=server.load();
    if(!state)return;
    try{
        state->publish(frame,damage);
    }catch(...){
        diag::exception(L"obs",L"Stage frame");
        state->stage({});
    }
}
void ObsBridge::publishSnapshot(OwnedFrame&& frame) noexcept {
    auto state=server.load();
    if(!state)return;
    try{
        validateSize(frame.w,frame.h);
        require(frame.data.size()==size_t(frame.w)*frame.h,"Invalid OBS snapshot");
        // Transfer the DIB copy directly. The encoder finds its visible bounds.
        Snapshot shot;
        shot.bounds={frame.w,frame.h,frame.rect(),0};
        shot.pixels=std::move(frame.data);
        shot.fullSurface=true;
        state->stage(std::move(shot));
    }catch(...){
        diag::exception(L"obs",L"Stage display snapshot");
        state->stage({});
    }
}
void ObsBridge::clear() noexcept {
    if(!active())return;
    if(auto state=server.load())state->stage({});
}
}
