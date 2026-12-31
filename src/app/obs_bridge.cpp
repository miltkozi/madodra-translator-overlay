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
constexpr char page[]=R"html(<!doctype html>
<meta charset="utf-8">
<style>
html,body{margin:0;width:100%;height:100%;background:transparent;overflow:hidden}
body{display:grid;place-items:center}
canvas{width:100vw;height:100vh;object-fit:contain;display:block}
</style>
<canvas></canvas>
<script>
const endpoint='/frame';
const canvas=document.querySelector('canvas'), ctx=canvas.getContext('2d');
function clear(){ctx.clearRect(0,0,canvas.width,canvas.height)}
async function poll(){
  let tag='',delay=500;
  for(;;){
    try{
      const response=await fetch(endpoint,{credentials:'omit',signal:AbortSignal.timeout(20000),
        headers:tag?{'If-None-Match':tag}:{}});
      const header=name=>response.headers.get('X-'+name);
      const number=(name,min)=>{
        const raw=header(name), n=Number(raw);
        if(!/^\d+$/.test(raw) || !Number.isFinite(n) || n<min || n>16384)throw Error();
        return n;
      };
      const gen=header('Obs-Gen'), rev=header('Obs-Rev'), etag=response.headers.get('ETag');
      if(!/^\d+$/.test(gen) || !/^\d+$/.test(rev) || etag!=='"'+gen+'-'+rev+'"')throw Error();
      if(response.status===304){
        if(!tag || tag!==etag)throw Error();
      }else if(response.status===204 && header('Obs-Visible')==='0'){
        clear();
      }else if(response.status===200 && header('Obs-Visible')==='1'){
        const w=number('Canvas-W',1),h=number('Canvas-H',1),x=number('Box-X',0),y=number('Box-Y',0);
        if(w*h>67000000 || x>=w || y>=h)throw Error();
        const bmp=await createImageBitmap(await response.blob());
        try{
          if(x+bmp.width>w || y+bmp.height>h)throw Error();
          if(canvas.width!==w || canvas.height!==h){canvas.width=w;canvas.height=h}
          else clear();
          ctx.drawImage(bmp,x,y);
        }finally{bmp.close()}
      }else throw Error();
      tag=etag;
      delay=500;
    }catch{
      clear();
      tag='';
      await new Promise(resolve=>setTimeout(resolve,delay));
      delay=Math.min(2000,delay*2);
    }
  }
}
poll();
</script>)html";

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

// PNG with one fixed-Huffman DEFLATE block. The desktop PNG codec's default
// compression search costs more than a frame budget even for a flat dialogue
// panel. Only match repeated RGBA pixels at distance four (RFC 1951, 3.2.5-6).
class Png {
    std::stop_token stop;
    const std::atomic_bool& cancelled;
    bool interrupted() const noexcept{return stop.stop_requested() || cancelled.load(std::memory_order_relaxed);}
    std::string bytes;
    unsigned bits{},count{};
    uint64_t a=1,b=0; // Adler-32 over uncompressed scanlines

    void word(uint32_t n){
        for(int shift:{24,16,8,0})bytes.push_back(char(n>>shift));
    }
    size_t begin(const char* type){
        auto offset=bytes.size();
        word(0);
        bytes.append(type,4);
        return offset;
    }
    bool finish(size_t offset){
        static constexpr auto crc=[]{
            std::array<uint32_t,256> table{};
            for(uint32_t i=0;i<256;++i){
                uint32_t x=i;
                for(int j=0;j<8;++j)x=(x>>1)^((x&1)?0xedb88320u:0u);
                table[i]=x;
            }
            return table;
        }();
        auto size=uint32_t(bytes.size()-offset-8);
        for(int i=0;i<4;++i)bytes[offset+i]=char(size>>(24-8*i));
        uint32_t sum=~0u;
        for(size_t i=offset+4;i<bytes.size();){
            if(interrupted())return false;
            auto end=std::min(bytes.size(),i+65536);
            for(;i<end;++i)sum=(sum>>8)^crc[(sum^uint8_t(bytes[i]))&255];
        }
        word(~sum);
        return true;
    }
    void append(unsigned value,unsigned length){
        bits|=value<<count;
        count+=length;
        while(count>=8){
            bytes.push_back(char(bits));
            bits>>=8;
            count-=8;
        }
    }
    void symbol(unsigned code){
        // Canonical Huffman codes are transmitted MSB first, unlike extra bits.
        struct Code {unsigned value,length;};
        static constexpr auto codes=[]{
            std::array<Code,288> table{};
            for(unsigned i=0;i<table.size();++i){
                unsigned n=i<144?8:i<256?9:i<280?7:8;
                unsigned v=i<144?48+i:i<256?400+i-144:i<280?i-256:192+i-280;
                unsigned reversed=0;
                for(unsigned j=0;j<n;++j)reversed=(reversed<<1)|((v>>j)&1);
                table[i]={reversed,n};
            }
            return table;
        }();
        append(codes[code].value,codes[code].length);
    }
    void repeat(unsigned pixels){
        // 1..64 copies, hence a length of 4..256 bytes.
        unsigned n=pixels*4-3;
        unsigned extra=n<8?0:std::bit_width(n)-3;
        symbol(257+4*extra+(n>>extra));
        append(n&((1u<<extra)-1),extra);
        append(0b11000,5); // distance symbol 3
    }
    void row(std::span<const uint32_t> line){
        symbol(0); // no PNG filter
        b+=a;
        while(!line.empty()){
            const auto p=line.front();
            unsigned run=1;
            while(run<line.size() && line[run]==p)++run;
            line=line.subspan(run);
            unsigned alpha=p>>24;
            auto channel=[alpha](unsigned c){
                return alpha?std::min(255u,((c&255)*255+alpha/2)/alpha):0u;
            };
            unsigned r=channel(p>>16),g=channel(p>>8),blue=channel(p);
            symbol(r);symbol(g);symbol(blue);symbol(alpha);
            // Sum an arithmetic progression instead of rereading each identical byte.
            const uint64_t sum=r+g+blue+alpha;
            b+=run*(4*a+4*r+3*g+2*blue+alpha+2*(run-1)*sum);
            a+=run*sum;
            for(--run;run>=64;run-=64)repeat(64);
            if(run)repeat(run);
        }
        a%=65521;
        b%=65521;
    }
public:
    Png(std::stop_token token,const std::atomic_bool& cancel):stop(token),cancelled(cancel){}
    Body encode(const Snapshot& shot){
        auto box=shot.bounds.box;
        bytes="\x89PNG\r\n\x1a\n";
        auto header=begin("IHDR");
        word(box.w);word(box.h);
        bytes.append("\x08\x06\0\0\0",5); // RGBA8, non-interlaced
        if(!finish(header))return {};
        auto image=begin("IDAT");
        bytes.append("\x78\x01",2);
        append(3,3); // final, fixed Huffman
        for(int y=0;y<box.h;++y){
            if(interrupted())return {};
            auto offset=shot.fullSurface?size_t(box.y+y)*shot.bounds.width+box.x:size_t(y)*box.w;
            row(std::span(shot.pixels).subspan(offset,box.w));
#ifdef MADODRA_TEST_BUILD
            if(!y && shot.probe)shot.probe->pause(stop);
#endif
        }
        symbol(256);
        if(count)append(0,8-count);
        word(uint32_t((b<<16)|a));
        if(!finish(image) || !finish(begin("IEND")))return {};
        return std::make_shared<const std::string>(std::move(bytes));
    }
};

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

using View=std::string_view;
View trimOws(View value){
    auto start=value.find_first_not_of(" \t");
    if(start==value.npos)return {};
    return value.substr(start,value.find_last_not_of(" \t")-start+1);
}
bool equalAscii(View a,View b){
    return a.size()==b.size() && !_strnicmp(a.data(),b.data(),b.size());
}
bool decimal(View text,uint64_t& value){
    if(text.empty())return false;
    auto end=text.data()+text.size();
    auto [ptr,ec]=std::from_chars(text.data(),end,value);
    return ec==std::errc{} && ptr==end;
}
bool loopback(View authority){
    auto colon=authority.find(':');
    auto host=authority.substr(0,colon);
    if(host!="127.0.0.1" && !equalAscii(host,"localhost"))return false;
    uint64_t port{};
    return colon==authority.npos || (decimal(authority.substr(colon+1),port) && port && port<=65535);
}
// Own the opaque tags: queued clients can move when other sockets close.
// If-None-Match uses weak comparison. A quoted tag may itself contain commas.
struct Validators {
    std::vector<std::string> tags;
    bool any=false;
    unsigned emptyItems{};

    bool add(View values){
        for(;;){
            // RFC 9110 §5.6.1.2. Bound empty slots across repeated fields,
            // including the trailing slot after a final comma.
            if(values.empty() || values.starts_with(',')){
                if(++emptyItems>32)return false;
            }else if(values.starts_with('*')){
                any=true;
                values.remove_prefix(1);
            }else{
                if(values.starts_with("W/"))values.remove_prefix(2);
                if(!values.starts_with('"'))return false;
                auto end=values.find('"',1);
                if(end==values.npos)return false;
                tags.emplace_back(values.substr(0,end+1));
                values.remove_prefix(end+1);
            }
            values=trimOws(values);
            if(values.empty())break;
            if(!values.starts_with(','))return false;
            values=trimOws(values.substr(1));
        }
        return true;
    }
    bool present()const{return any || !tags.empty();}
    bool matches(const Output& out)const{
        return any || (!tags.empty() && std::ranges::contains(tags,out.tag()));
    }
};

struct Origins {
    std::string address,localhost;
    explicit Origins(unsigned port):address(std::format("http://127.0.0.1:{}",port)),
                                    localhost(std::format("http://localhost:{}",port)){}
    bool accepts(View value)const{
        return value=="http://absolute" || value==address || value==localhost;
    }
};

std::string httpDate(){
    constexpr View days[]{"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    constexpr View months[]{"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    SYSTEMTIME now{};
    GetSystemTime(&now);
    return std::format("{}, {:02} {} {:04} {:02}:{:02}:{:02} GMT",days[now.wDayOfWeek],now.wDay,
                       months[now.wMonth-1],now.wYear,now.wHour,now.wMinute,now.wSecond);
}

struct FrameQuery {
    std::optional<uint64_t> gen,after;
    bool parse(View query){
        for(;;){
            auto end=query.find('&');
            auto item=query.substr(0,end);
            auto sep=item.find('=');
            uint64_t value{};
            if(sep==item.npos || !decimal(item.substr(sep+1),value))return false;
            auto name=item.substr(0,sep);
            if(name=="gen" && !gen)gen=value;
            else if(name=="after" && !after)after=value;
            else return false;
            if(end==query.npos)return true;
            query.remove_prefix(end+1);
        }
    }
};

struct Client {
    Socket socket;
    Clock::time_point deadline=Clock::now()+5s;
    std::string request,header;
    Body body;
    size_t sent{};
    std::optional<uint64_t> after;
    Validators validators;
    std::string allowedOrigin;
    bool privateNetwork=false;

    void respond(View status,std::string fields={},Body data={}){
        body=std::move(data);
        if(body)fields+=std::format("Content-Length: {}\r\n",body->size());
        if(!allowedOrigin.empty()){
            fields+="Access-Control-Allow-Origin: "+allowedOrigin+"\r\n";
            fields+="Access-Control-Expose-Headers: ETag, X-Obs-Gen, X-Obs-Rev, X-Canvas-W, X-Canvas-H, "
                    "X-Box-X, X-Box-Y, X-Obs-Visible\r\n";
        }
        header=std::format("HTTP/1.1 {}\r\nDate: {}\r\nConnection: close\r\nCache-Control: no-store\r\n"
                           "Vary: Origin\r\nCross-Origin-Resource-Policy: same-origin\r\n{}\r\n",
                           status,httpDate(),fields);
        deadline=Clock::now()+5s;
    }
    void preflight(){
        std::string fields;
        if(!allowedOrigin.empty()){
            fields="Access-Control-Allow-Methods: GET, OPTIONS\r\nAccess-Control-Allow-Headers: If-None-Match\r\n"
                   "Access-Control-Max-Age: 600\r\n";
            if(privateNetwork)fields+="Access-Control-Allow-Private-Network: true\r\n";
        }
        respond("204 No Content",std::move(fields));
    }
    void frame(const Output& out,bool timeout=false){
        auto fields=out.fields();
        if(validators.matches(out))return respond("304 Not Modified",fields);
        if(!out.png || (timeout && !validators.present()))return respond("204 No Content",fields);
        auto& b=out.bounds;
        fields+=std::format("Content-Type: image/png\r\nX-Canvas-W: {}\r\nX-Canvas-H: {}\r\n"
                            "X-Box-X: {}\r\nX-Box-Y: {}\r\n",b.width,b.height,b.box.x,b.box.y);
        respond("200 OK",fields,out.png);
    }
    enum class Check { ok,invalid,forbidden };
    Check headers(View rest,bool needsHost,const Origins& origins){
        bool host=false;
        std::optional<View> origin;
        for(;;){
            auto end=rest.find("\r\n");
            if(!end)break;
            if(end==rest.npos)return Check::invalid;
            auto field=rest.substr(0,end);
            rest.remove_prefix(end+2);
            auto colon=field.find(':');
            if(!colon || colon==field.npos || field.find_first_of(" \t\r\n")<colon)return Check::invalid;
            auto name=field.substr(0,colon),value=trimOws(field.substr(colon+1));
            if(equalAscii(name,"Host")){
                if(host || !loopback(value))return Check::invalid;
                host=true;
            }else if(equalAscii(name,"Origin")){
                if(origin || !origins.accepts(value))return Check::forbidden;
                origin=value;
            }else if(equalAscii(name,"Access-Control-Request-Private-Network")){
                privateNetwork=value=="true";
            }else if(equalAscii(name,"If-None-Match")){
                if(!validators.add(value))return Check::invalid;
            }
        }
        if(needsHost && !host)return Check::invalid;
        if(origin)allowedOrigin=*origin;
        return Check::ok;
    }
    void parse(const Output& out,const Origins& origins){
        View raw=request;
        auto end=raw.find("\r\n");
        auto line=raw.substr(0,end);
        const bool http11=line.ends_with(" HTTP/1.1");
        if(raw.contains('\0') || (!http11 && !line.ends_with(" HTTP/1.0")))return respond("400 Bad Request");
        auto result=headers(raw.substr(end+2),http11,origins);
        if(result==Check::forbidden)return respond("403 Forbidden");
        if(result!=Check::ok)return respond("400 Bad Request");
        line.remove_suffix(9);
        const bool options=line.starts_with("OPTIONS ");
        if(!options && !line.starts_with("GET "))return respond("405 Method Not Allowed","Allow: GET, OPTIONS\r\n");
        auto path=line.substr(options?8:4);
        if(path.starts_with("http://")){
            path.remove_prefix(7);
            auto slash=path.find('/');
            if(!loopback(path.substr(0,slash)))return respond("400 Bad Request");
            path=slash==path.npos?View("/"):path.substr(slash);
        }
        if(!options && (path=="/" || path=="/obs")){
            static const auto html=std::make_shared<const std::string>(page);
            return respond("200 OK","Content-Type: text/html; charset=utf-8\r\n",html);
        }
        auto sep=path.find('?');
        if(path.substr(0,sep)!="/frame")return respond("404 Not Found");
        FrameQuery query;
        if(sep!=path.npos && !query.parse(path.substr(sep+1)))return respond("400 Bad Request");
        if(options)return preflight();
        // The browser polls a stable URL. Legacy cursors may shorten a wait,
        // but never override the validators on the actual response.
        if((query.gen && *query.gen!=out.gen) || (query.after && *query.after!=out.rev))return frame(out);
        if(validators.present()){
            if(!validators.matches(out) || (validators.any && !query.after))return frame(out);
        }else if(!query.after)return frame(out);
        after=out.rev;
        deadline=Clock::now()+15s;
    }
    bool step(short events,const Output& out,const Origins& origins){
        if(events&(POLLERR|POLLHUP|POLLNVAL))return false;
        if(header.empty() && !after && Clock::now()>=deadline)return false;
        if(header.empty() && (events&POLLRDNORM)){
            char buffer[4096];
            int n=recv(socket.get(),buffer,sizeof(buffer),0);
            if(n<0)return WSAGetLastError()==WSAEWOULDBLOCK;
            if(!n || after)return false;
            request.append(buffer,n);
            if(request.size()>8192)return false;
            if(request.contains("\r\n\r\n"))parse(out,origins);
        }
        if(header.empty() && after){
            if(*after!=out.rev)frame(out);
            else if(Clock::now()>=deadline)frame(out,true);
        }
        if(Clock::now()>=deadline)return false;
        if(header.empty())return true;
        std::string_view bytes=header;
        if(sent>=header.size()){
            if(!body)return false;
            bytes=std::string_view(*body).substr(sent-header.size());
        }else bytes.remove_prefix(sent);
        int n=send(socket.get(),bytes.data(),int(bytes.size()),0);
        if(n<0)return WSAGetLastError()==WSAEWOULDBLOCK;
        sent+=n;
        return n && sent<header.size()+(body?body->size():0);
    }
};
}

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
