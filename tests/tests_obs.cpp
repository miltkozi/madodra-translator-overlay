#include "tests.h"
#include "obs_bridge.h"
#include "obs_encoder_probe.h"
#include "presentation.h"
#include <winsock2.h>
#include <format>

namespace md {
namespace {
struct Connection {
    SOCKET s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    Connection(const Connection&)=delete;
    Connection()=default;
    ~Connection(){if(s!=INVALID_SOCKET)closesocket(s);}

    void open(unsigned port,DWORD timeout=3000){
        sockaddr_in addr{};
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        addr.sin_port=htons(u_short(port));
        require(!setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&timeout),sizeof(timeout)) &&
                !connect(s,reinterpret_cast<sockaddr*>(&addr),sizeof(addr)),"OBS test connect");
    }
    void write(std::string_view request){
        require(send(s,request.data(),int(request.size()),0)==int(request.size()),"OBS test request");
    }
    void get(unsigned port,std::string_view path,std::string_view extra={},DWORD timeout=3000){
        open(port,timeout);
        write(std::format("GET {} HTTP/1.1\r\nHost: 127.0.0.1:{}\r\n{}Connection: close\r\n\r\n",path,port,extra));
    }
    bool closed(){
        char byte{};
        int n=recv(s,&byte,1,0);
        return n==0 || (n<0 && WSAGetLastError()==WSAECONNRESET);
    }
    bool waiting(unsigned port){
        // Let the server process another request before inspecting this poll.
        Connection next;
        next.get(port,"/");
        require(next.read().starts_with("HTTP/1.1 200"),"OBS poll ordering");
        WSAPOLLFD fd{s,POLLRDNORM,0};
        return WSAPoll(&fd,1,0)==0;
    }
    std::string read(){
        std::string response;
        char block[8192];
        for(;;){
            int n=recv(s,block,sizeof(block),0);
            require(n>=0,"OBS response timeout");
            if(!n){
                if(response.empty())return response;
                const auto start=response.find("\r\nDate: ");
                require(start<response.find("\r\n\r\n") && response.contains("\r\nVary: Origin\r\n"),
                        "OBS response requires Date and Vary: Origin");
                auto date=wide(response.substr(start+8,29));
                SYSTEMTIME utc{};
                wchar_t canonical[WINHTTP_TIME_FORMAT_BUFSIZE]{};
                require(WinHttpTimeToSystemTime(date.c_str(),&utc) && WinHttpTimeFromSystemTime(&utc,canonical) &&
                        date==canonical && response.substr(start+37,2)=="\r\n","OBS invalid IMF-fixdate");
                // All response comparisons below ignore the varying wall clock.
                response.erase(start,37);
                return response;
            }
            response.append(block,n);
        }
    }
};
std::string get(unsigned port,std::string_view path){
    Connection c;
    c.get(port,path);
    return c.read();
}
std::string request(unsigned port,std::string_view raw){
    Connection c;
    c.open(port);
    c.write(raw);
    return c.read();
}
std::string field(const std::string& response,std::string_view name){
    auto prefix=std::format("\r\n{}: ",name);
    size_t start=response.find(prefix);
    require(start<response.find("\r\n\r\n"),"Missing OBS header");
    start+=prefix.size();
    return response.substr(start,response.find("\r\n",start)-start);
}
std::string revision(const std::string& response){return field(response,"X-Obs-Rev");}
std::string cursor(const std::string& response){
    return "/frame?gen="+field(response,"X-Obs-Gen")+"&after="+revision(response);
}
std::string condition(const std::string& response){return "If-None-Match: "+field(response,"ETag")+"\r\n";}
bool cors(const std::string& response,std::string_view origin){
    return field(response,"Access-Control-Allow-Origin")==origin &&
           field(response,"Access-Control-Expose-Headers")==
           "ETag, X-Obs-Gen, X-Obs-Rev, X-Canvas-W, X-Canvas-H, X-Box-X, X-Box-Y, X-Obs-Visible";
}
OwnedFrame decode(std::string response){
    auto end=response.find("\r\n\r\n");
    require(end!=response.npos,"Missing header terminator");
    auto body=response.data()+end+4;
    com_ptr<IWICImagingFactory> factory;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.put())));
    com_ptr<IWICStream> stream;
    check_hresult(factory->CreateStream(stream.put()));
    check_hresult(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(body),DWORD(response.size()-end-4)));
    com_ptr<IWICBitmapDecoder> decoder;
    check_hresult(factory->CreateDecoderFromStream(stream.get(),nullptr,WICDecodeMetadataCacheOnLoad,decoder.put()));
    com_ptr<IWICBitmapFrameDecode> source;
    check_hresult(decoder->GetFrame(0,source.put()));
    UINT w{},h{};
    check_hresult(source->GetSize(&w,&h));
    com_ptr<IWICBitmapSource> bgra;
    check_hresult(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA,source.get(),bgra.put()));
    OwnedFrame result(w,h);
    check_hresult(bgra->CopyPixels(nullptr,w*4,w*h*4,reinterpret_cast<BYTE*>(result.data.data())));
    return result;
}
DWORD handles(){
    DWORD n{};
    winrt::check_bool(GetProcessHandleCount(GetCurrentProcess(),&n));
    return n;
}
}

void TestSuite::obs(){
    auto path=scratch/L"obs.json";
    Config original,loaded;
    original.obsOverlay=true;
    original.obsPort=65535;
    original.save(path);
    loaded.load(path);
    test(loaded.obsOverlay && loaded.obsPort==65535,L"OBS settings round trip");
    saveFile(path,L"{}");
    loaded.load(path);
    test(!loaded.obsOverlay && loaded.obsPort==18089,L"OBS legacy defaults");
    for(auto value:{L"0",L"-1",L"null",L"false",L"\"19000\"",L"1023",L"65536",L"19000.5",L"18082",L"6000",L"6063",L"6669",L"6697",L"10080"}){
        saveFile(path,Str(L"{\"obs_port\":")+value+L"}");
        loaded.obsPort=12345;
        test(attempt([&]{loaded.load(path);}) && loaded.obsPort==18089,Str(L"OBS port safe fallback / ")+value);
    }

    saveFile(path,LR"({"managed_port":18082,"obs_port":18082,"obs_overlay":true})");
    loaded.load(path);
    test(loaded.obsOverlay && loaded.obsPort==18089,L"OBS falls back without losing the enable setting");
    saveFile(path,LR"({"managed_port":19234})");
    test(!attempt([&]{loaded.load(path);}),L"OBS cannot change the managed server allowlist");
    original.savedPort=original.obsPort;
    test(!attempt([&]{original.save(path);}),L"OBS save checks the persisted port under CLI overrides");
    test(validObsPort(1024,18082) && validObsPort(65535,18082) && !validObsPort(6001,18082) &&
         !validObsPort(6665,18082) && !validObsPort(5061,18082),L"OBS browser port policy");

    WSADATA data{};
    require(!WSAStartup(MAKEWORD(2,2),&data),"Test Winsock startup");
    struct Cleanup {~Cleanup(){WSACleanup();}} cleanup;
    ObsBridge bridge;
    OwnedFrame frame(32,8);
    frame.data[3*32+9]=0xff112233;
    frame.data[3*32+11]=0x80402010;
    frame.data[4*32+10]=0x01010001;
    frame.data[4*32+11]=0x7f3f407f;
    frame.data[0]=0x00ffffff;
    bridge.publish(frame,{});
    bridge.clear();
    test(!bridge.active() && !bridge.port(),L"Disabled OBS has no listener");
    test(!bridge.start(18082) && !bridge.start(6000) && !bridge.start(19234,19234) && !bridge.active(),
         L"OBS refuses reserved ports before binding");
    require(bridge.start(0),"OBS start");
    const unsigned port=bridge.port();
    ObsBridge other;
    test(bridge.active() && port && !other.start(port) && !other.active(),L"Exclusive loopback listener / port conflict");
    auto beforeConflict=handles();
    for(int i=0;i<16;++i)require(!other.start(port) && !other.active(),"OBS startup failure cleanup");
    test(handles()<=beforeConflict+2,L"OBS repeated startup failure releases handles");
    auto page=get(port,"/");
    test(page.starts_with("HTTP/1.1 200 OK") && page.contains("<canvas>") && page.contains("createImageBitmap") &&
         page.contains("bmp.close()") && page.contains("object-fit:contain") && page.contains("Number.isFinite") &&
         page.contains("If-None-Match") && page.contains("fetch(endpoint,") && !page.contains("?gen=") &&
         page.contains("Math.min(2000,delay*2)") && get(port,"/obs")==page,L"Self-contained OBS browser page");
    test(get(port,"/frame?after=no").starts_with("HTTP/1.1 400") &&
         get(port,"/bad").starts_with("HTTP/1.1 404"),L"OBS rejects malformed revisions and unknown paths");
    bool rejected=true;
    for(auto host:{"","Host: 127.0.0.1\r\nHOST: localhost\r\n","Host: example.invalid\r\n","Host: localhost:abc\r\n",
                   "Host: localhost:\r\n","Host: localhost:65536\r\n","Host : localhost\r\n","Host: localhost:8:9\r\n"}){
        auto raw=std::format("GET /frame HTTP/1.1\r\n{}\r\n",host);
        rejected&=request(port,raw).starts_with("HTTP/1.1 400");
    }
    test(rejected && request(port,"GET / HTTP/1.1\r\nhOsT: LOCALHOST\r\n\r\n")==page,
         L"OBS requires exactly one valid loopback Host for HTTP/1.1");
    const auto local="http://127.0.0.1:"+std::to_string(port);
    auto withOrigin=[&](std::string_view method,std::string_view origin,bool pna){
        return request(port,std::format("{} /frame HTTP/1.1\r\nHost: localhost:{}\r\nOrigin: {}\r\n{}{}\r\n",
            method,port,origin,method=="OPTIONS"?"Access-Control-Request-Method: GET\r\n"
                "Access-Control-Request-Headers: if-none-match\r\n":"",
            pna?"Access-Control-Request-Private-Network: true\r\n":""));
    };
    for(auto origin:{std::string("http://absolute"),local,"http://localhost:"+std::to_string(port)}){
        auto options=withOrigin("OPTIONS",origin,true);
        auto normal=withOrigin("OPTIONS",origin,false);
        auto direct=withOrigin("GET",origin,true);
        test(options.starts_with("HTTP/1.1 204") && cors(options,origin) && cors(normal,origin) &&
             field(options,"Access-Control-Allow-Headers")=="If-None-Match" &&
             field(options,"Access-Control-Max-Age")=="600" &&
             field(options,"Access-Control-Allow-Private-Network")=="true" &&
             !normal.contains("Access-Control-Allow-Private-Network:") &&
             !direct.contains("Access-Control-Allow-Private-Network:") && cors(direct,origin),
             L"OBS permitted origin and opt-in private-network preflight / "+wide(origin));
    }
    auto noOrigin=request(port,"OPTIONS /frame HTTP/1.1\r\nHost: localhost\r\n"
                               "Access-Control-Request-Private-Network: true\r\n\r\n");
    test(noOrigin.starts_with("HTTP/1.1 204") && !noOrigin.contains("Access-Control-Allow-"),
         L"OBS direct request has no cross-origin grants");
    const std::string deniedOrigins[]{"https://evil.example","null","http://absolute:80","http://absolute.example",
        "http://localhost:"+std::to_string(port==18089?18090:18089),"http://127.0.0.1",
        "http://absolute\r\nOrigin: http://absolute"};
    for(auto& origin:deniedOrigins){
        bool refused=true;
        for(auto method:{"GET","OPTIONS"}){
            auto denied=withOrigin(method,origin,true);
            refused&=denied.starts_with("HTTP/1.1 403 Forbidden") && denied.ends_with("\r\n\r\n") &&
                     !denied.contains("Access-Control-Allow-") && !denied.contains("X-Obs-Rev:");
        }
        test(refused,L"OBS rejects unauthorized or duplicate origins without CORS or PNA grants");
    }
    auto empty=get(port,"/frame");
    test(empty.starts_with("HTTP/1.1 204") && empty.contains("X-Obs-Visible: 0") && !empty.contains("Access-Control-Allow-Origin:"),L"OBS starts transparent");
    bridge.stop();
    require(bridge.start(port),"OBS generation restart");
    Connection restarted;
    restarted.get(port,cursor(empty),condition(empty));
    auto fresh=restarted.read();
    test(fresh.starts_with("HTTP/1.1 204") && revision(fresh)==revision(empty) &&
         field(fresh,"X-Obs-Gen")!=field(empty,"X-Obs-Gen") && field(fresh,"ETag")!=field(empty,"ETag") &&
         get(port,cursor(empty))==fresh,L"OBS new server invalidates previous generation at identical revision");
    auto oldCursor=cursor(empty);
    empty=fresh;
    Connection first;
    first.get(port,cursor(empty),condition(empty));
    test(first.waiting(port),L"OBS long poll waits for a new frame");
    auto start=Clock::now();
    std::jthread([&]{bridge.publish(frame,Damage{1});}).join();
    auto response=first.read();
    test(ms(start)<1000 && response.starts_with("HTTP/1.1 200 OK") && response.contains("Content-Type: image/png") &&
         response.contains("Cache-Control: no-store") && response.contains("X-Canvas-W: 32\r\n") &&
         response.contains("X-Canvas-H: 8\r\n") && response.contains("X-Box-X: 9\r\n") &&
         response.contains("X-Box-Y: 3\r\n") && response.contains("X-Obs-Visible: 1") &&
         revision(response)!=revision(empty),L"OBS publish wakes poll with exact cropped bounds");
    test(field(response,"ETag")=="\""+field(response,"X-Obs-Gen")+"-"+revision(response)+"\"" &&
         cors(withOrigin("GET","http://absolute",false),"http://absolute") &&
         withOrigin("GET","null",false).starts_with("HTTP/1.1 403"),L"OBS visible PNG checks Origin and ETag");
    Connection match,miss,wildcard;
    match.get(port,oldCursor,"If-None-Match: \"old,opaque\", W/"+field(response,"ETag")+"\r\n");
    miss.get(port,cursor(response),condition(empty));
    wildcard.get(port,"/frame","If-None-Match: *\r\n");
    auto notModified=match.read();
    test(notModified.starts_with("HTTP/1.1 304") && field(notModified,"ETag")==field(response,"ETag") &&
         wildcard.read().starts_with("HTTP/1.1 304") && miss.read()==response,
         L"OBS wildcard and weak validator list take precedence over stale generation");
    auto validate=[&](const std::string& list){
        Connection client;
        client.get(port,oldCursor,"If-None-Match: "+list+"\r\n");
        return client.read();
    };
    const auto tag=field(response,"ETag");
    test(validate(", \"1-1\", ,\tW/"+tag+", ,").starts_with("HTTP/1.1 304") &&
         validate("\"a,b\",, "+tag+",").starts_with("HTTP/1.1 304"),
         L"OBS ignores leading, middle and trailing empty validator items");
    test(validate(", \t, ,")==response && validate("")==response && validate(", \"other\",")==response,
         L"OBS empty validator fields and nonmatches leave the representation unchanged");
    test(validate(std::string(32,',')+tag).starts_with("HTTP/1.1 304") &&
         validate(std::string(32,',')+tag+",").starts_with("HTTP/1.1 400") &&
         validate(std::string(16,',')+tag+"\r\nIf-None-Match: "+std::string(17,',')+tag).starts_with("HTTP/1.1 400"),
         L"OBS empty validator budget applies across repeated header lines");
    test(validate(", broken, "+tag).starts_with("HTTP/1.1 400") &&
         validate(tag+", , W/").starts_with("HTTP/1.1 400") &&
         validate(", \"unterminated").starts_with("HTTP/1.1 400"),
         L"OBS rejects malformed nonempty validators");
    const auto upcoming=std::format("\"{}-{}\"",field(response,"X-Obs-Gen"),std::stoull(revision(response))+1);
    Connection multiple,star,fixed;
    multiple.get(port,"/frame","If-None-Match: "+field(response,"ETag")+", "+upcoming+"\r\n");
    star.get(port,cursor(response),"If-None-Match: *\r\n");
    fixed.get(port,"/frame",condition(response));
    require(multiple.waiting(port) && star.waiting(port) && fixed.waiting(port),"OBS conditional wait fixture");
    auto pixels=decode(response);
    test(pixels.w==3 && pixels.h==2 &&
         pixels.data==std::vector<uint32_t>{0xff112233,0,0x80804020,0,0x01ff00ff,0x7f7e81ff},
         L"OBS straight BGRA including translucent edges and interior transparency");

    Damage change{2,1};
    change.add({9,3,3,2});
    change.add({31,7,1,1});
    std::ranges::fill(frame.data,0u);
    frame.data.back()=0xff553311;
    bridge.publish(frame,change);
    auto moved=get(port,"/frame?after="+revision(response));
    auto listReply=multiple.read(),starReply=star.read();
    test(listReply.starts_with("HTTP/1.1 304") && field(listReply,"ETag")==upcoming &&
         starReply.starts_with("HTTP/1.1 304") && field(starReply,"ETag")==upcoming &&
         fixed.read()==moved,L"OBS re-evaluates every validator at long-poll wake");
    test(moved.contains("X-Box-X: 31\r\n") && moved.contains("X-Box-Y: 7\r\n") &&
         decode(moved).data==std::vector<uint32_t>{0xff553311},L"OBS damage can move or shrink bounds");
    {
        std::array<Connection,10> clients;
        for(auto& c:clients)c.get(port,"/frame?after="+revision(moved));
        test(clients.front().waiting(port) && get(port,"/")==page,L"Concurrent OBS polls leave regular HTTP responsive");
        start=Clock::now();
        std::jthread([&]{bridge.clear();}).join();
        bool ok=true;
        for(auto& c:clients){
            auto reply=c.read();
            ok&=reply.starts_with("HTTP/1.1 204") && reply.contains("X-Obs-Visible: 0") &&
                reply.ends_with("\r\n\r\n") && revision(reply)!=revision(moved);
            empty=reply;
        }
        test(ok && ms(start)<1000,L"OBS clear wakes every waiting client");
    }
    bridge.publishSnapshot(frame.clone());
    auto resumed=get(port,"/frame?after="+revision(empty));
    test(resumed.contains("X-Box-X: 31\r\n") && resumed.contains("X-Box-Y: 7\r\n") &&
         decode(resumed).data==std::vector<uint32_t>{0xff553311},L"OBS activation restores last DIB with original stride");
    empty=resumed;
    frame.data.back()=0;
    bridge.publish(frame,{});
    auto blank=get(port,"/frame?after="+revision(empty));
    test(blank.starts_with("HTTP/1.1 204") && blank.contains("X-Obs-Visible: 0"),L"Fully transparent publication clears OBS");

    // Exercise every fixed-code run length, literal, and alpha value. A wide
    // row also verifies that Adler sums survive the largest supported stride.
    OwnedFrame runs(16384,8);
    for(unsigned y=0;y<8;++y){
        auto line=runs.data.begin()+runs.w*y;
        for(unsigned n=1;n<=128;++n){
            const unsigned c=(n+y*128)&255;
            line=std::fill_n(line,n,0xff000000|c*0x10101);
        }
        for(unsigned i=0;i<256;++i)*line++=(i<<24)|(i<<16)|((i/2)<<8)|i;
        while(line!=runs.data.begin()+runs.w*(y+1)){
            auto index=unsigned(line-runs.data.begin());
            *line++=0xff000000|(index*2654435761u&0xffffff);
        }
    }
    bridge.publish(runs,{});
    auto varied=get(port,"/frame?after="+revision(blank));
    auto unpacked=decode(varied);
    bool exact=unpacked.w==runs.w && unpacked.h==runs.h;
    for(size_t i=0;exact && i<runs.data.size();++i){
        auto value=unpacked.data[i],alpha=value>>24;
        auto premultiply=[&](unsigned channel){return ((channel&255)*alpha+127)/255;};
        exact=((alpha<<24)|(premultiply(value>>16)<<16)|(premultiply(value>>8)<<8)|premultiply(value))==runs.data[i];
    }
    test(exact,L"OBS WIC round trip for varied pixels, run lengths, alpha and maximum row width");

    OwnedFrame uhd(3840,2160);
    auto rev=revision(varied);
    for(auto box:{Rect{960,1700,512,80},Rect{960,1700,1920,240}}){
        std::array<double,9> staging{},latency{};
        for(int y=box.y;y<box.bottom();++y)std::fill_n(uhd.data.begin()+y*uhd.w+box.x,box.w,0x80402010);
        for(size_t i=0;i<latency.size();++i){
            Connection c;
            c.get(port,"/frame?after="+rev);
            uhd.data[box.y*uhd.w+box.x]=0xffabcdef-unsigned(i);
            start=Clock::now();
            bridge.publish(uhd,{});
            staging[i]=ms(start);
            auto reply=c.read();
            latency[i]=ms(start);
            rev=revision(reply);
            require(reply.contains("X-Box-X: 960\r\n") && reply.contains("X-Box-Y: 1700\r\n"),"OBS UHD crop");
            if(!i){
                auto decoded=decode(reply);
                test(decoded.w==box.w && decoded.h==box.h && decoded.data.front()==0xffabcdef &&
                     decoded.data.back()==0x80804020,L"OBS UHD cropped PNG dimensions and edge pixels");
            }
        }
        std::ranges::sort(staging);
        std::ranges::sort(latency);
        logLine(std::format(L"OBS UHD / {}x{} / median stage {:.2f} ms, HTTP {:.2f} ms",box.w,box.h,staging[4],latency[4]));
    }
    {
        std::array<Connection,16> slots;
        for(auto& client:slots)client.get(port,"/frame?after="+rev);
        Connection excess;
        excess.open(port);
        test(excess.closed(),L"OBS refuses the seventeenth connection");
        bridge.clear();
        for(auto& client:slots){
            auto reply=client.read();
            require(reply.starts_with("HTTP/1.1 204"),"OBS capacity wake");
            rev=revision(reply);
        }
    }
    bridge.publish(runs,{});
    auto current=get(port,"/frame?after="+rev);
    Connection timeout,plain,partial;
    start=Clock::now();
    timeout.get(port,"/frame","Origin: http://absolute\r\n"+condition(current),18000);
    plain.get(port,cursor(current),{},18000);
    partial.open(port,8000);
    partial.write("GET /frame HTTP/1.1\r\nHost: localhost\r\n");
    Sleep(1000);
    partial.write("X-Wait: ");
    test(get(port,"/")==page && partial.closed() && ms(start)>4500 && ms(start)<7200,
         L"OBS incomplete headers expire after five seconds without extending the deadline");
    auto unchanged=timeout.read(),noCondition=plain.read();
    test(unchanged.starts_with("HTTP/1.1 304 Not Modified") && cors(unchanged,"http://absolute") &&
         field(unchanged,"ETag")==field(current,"ETag") && ms(start)>14500 && ms(start)<17500,
         L"OBS unchanged conditional long poll returns 304 after 15 seconds");
    test(noCondition.starts_with("HTTP/1.1 204") && field(noCondition,"X-Obs-Visible")=="1" &&
         revision(noCondition)==revision(current),L"OBS unconditional timeout is bodyless and never returns 304");
    rev=revision(current);
    Connection pending;
    pending.get(port,"/frame?after="+rev);
    require(pending.waiting(port),"OBS shutdown fixture");
    start=Clock::now();
    bridge.stop();
    test(!bridge.active() && ms(start)<1000 && pending.read().empty(),L"OBS stop interrupts long poll");
    // Hold the old Server through stop/start, then fail the old publication.
    struct DelayedFrame final : Frame {
        winrt::handle entered{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
        winrt::handle resume{CreateEventW(nullptr,TRUE,FALSE,nullptr)};
        DelayedFrame(){w=h=1;}
        std::span<const uint32_t> pixels()const override{
            SetEvent(entered.get());
            WaitForSingleObject(resume.get(),5000);
            throw std::runtime_error("Test stale publication");
        }
    } delayed;
    require(bridge.start(port),"OBS concurrent restart fixture");
    std::jthread old([&]{bridge.publish(delayed,{});});
    require(WaitForSingleObject(delayed.entered.get(),3000)==WAIT_OBJECT_0,"OBS publisher entry");
    bridge.stop();
    require(bridge.start(port),"OBS same-port rebind while old publisher holds server");
    bridge.publish(runs,{});
    auto replacement=get(port,"/frame?after=0");
    SetEvent(delayed.resume.get());
    old.join();
    test(replacement.starts_with("HTTP/1.1 200") && get(port,"/frame")==replacement,
         L"Old publish exception cannot clear the rebound OBS server");
    for(unsigned i=0;i<uhd.data.size();++i)uhd.data[i]=0xff000000|(i*2654435761u&0xffffff);
    auto pauseEncoder=[&]{
        auto probe=std::make_shared<ObsEncoderProbe>();
        ObsEncoderProbe::next=probe;
        bridge.publish(uhd,{});
        require(probe->entered.try_acquire_for(5s),"OBS encoder did not reach its first PNG row");
        return probe;
    };
    auto encoding=pauseEncoder();
    Connection live;
    live.get(port,"/frame",condition(replacement));
    test(get(port,"/")==page && withOrigin("OPTIONS","http://absolute",true).starts_with("HTTP/1.1 204") &&
         get(port,"/frame")==replacement,L"OBS HTTP remains available while the UHD encoder is paused");
    bridge.clear();
    auto cleared=live.read();
    encoding->resume.release();
    require(encoding->finished.try_acquire_for(5s),"OBS encoder did not finish cancellation");
    test(cleared.starts_with("HTTP/1.1 204") && field(cleared,"X-Obs-Visible")=="0" &&
         encoding->released && !encoding->stopped && encoding->aborted && get(port,"/frame")==cleared,
         L"OBS clear wakes clients before the paused encoder resumes and discards its stale PNG");
    auto stopping=pauseEncoder();
    bridge.stop();
    test(!bridge.active() && stopping->released &&
         stopping->stopped && stopping->aborted,L"OBS shutdown interrupts and joins a paused UHD encode");
    auto before=handles();
    for(int i=0;i<20;++i){
        require(bridge.start(port) && get(bridge.port(),"/")==page,"OBS restart");
        bridge.stop();
    }
    test(!bridge.active() && handles()<=before+2,L"Repeated OBS start/stop releases sockets and thread handles");
}
}
