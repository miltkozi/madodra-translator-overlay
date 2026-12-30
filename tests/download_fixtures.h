#pragma once
#include "updater.h"
#include <winsock2.h>

namespace md::fixtures {
struct Winsock {
    Winsock(){WSADATA data{};require(WSAStartup(MAKEWORD(2,2),&data)==0,"Winsock");}
    ~Winsock(){WSACleanup();}
};
struct Socket {
    SOCKET value;
    ~Socket(){if(value!=INVALID_SOCKET)closesocket(value);}
};
struct Internet {
    HINTERNET value;
    ~Internet(){if(value)WinHttpCloseHandle(value);}
};
// Only the test executable has a plain HTTP client. The production response sink
// receives actual WinHTTP bytes, including multiple chunks from a loopback socket.
inline void mockTransfer(const Path& file,bool tamper,std::atomic_bool& stop,const SetupCallback& callback,bool updater=false,
                         Clock::duration limit=30s,bool stall=false){
    Winsock wsa;
    Socket listener{socket(AF_INET,SOCK_STREAM,IPPROTO_TCP)};
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    int len=sizeof(address);
    require(bind(listener.value,reinterpret_cast<sockaddr*>(&address),len)==0 && listen(listener.value,1)==0 &&
        getsockname(listener.value,reinterpret_cast<sockaddr*>(&address),&len)==0,"Loopback bind");
    std::jthread server([&]{
        fd_set pending{};FD_ZERO(&pending);FD_SET(listener.value,&pending);
        timeval timeout{5,0};
        if(select(0,&pending,nullptr,nullptr,&timeout)!=1)return;
        Socket client{accept(listener.value,nullptr,nullptr)};
        DWORD msLimit=5000;
        for(auto option:{SO_RCVTIMEO,SO_SNDTIMEO})
            setsockopt(client.value,SOL_SOCKET,option,reinterpret_cast<const char*>(&msLimit),sizeof(msLimit));
        char request[4096]{};
        if(recv(client.value,request,sizeof(request),0)<=0)return;
        std::string reply="HTTP/1.1 200 OK\r\nContent-Length: 1000000\r\nConnection: close\r\n\r\n";
        reply.append(stall?4096:1000000,'a');if(tamper)reply.back()='b';
        for(size_t pos=0;pos<reply.size();){
            int n=send(client.value,reply.data()+pos,int(std::min<size_t>(32768,reply.size()-pos)),0);
            if(n<=0)return;
            pos+=n;
        }
        if(stall){
            // Do not send the rest. Cancellation must close the client
            // request before the ordinary receive timeout elapses.
            Sleep(100);
            stop=true;
            recv(client.value,request,sizeof(request),0);
        }
        shutdown(client.value,SD_SEND);
    });
    Internet session{WinHttpOpen(L"MadodraTests",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC)};
    winrt::check_bool(WinHttpSetTimeouts(session.value,3000,3000,5000,5000));
    Internet conn{WinHttpConnect(session.value,L"127.0.0.1",ntohs(address.sin_port),0)};
    Internet req{WinHttpOpenRequest(conn.value,L"GET",L"/test",nullptr,nullptr,nullptr,0)};
    if(updater){
        update::receiveResponse(req.value,[&]{return stop.load();},false,[&](HINTERNET handle,const setup::AsyncRead& read){
            setup::receiveFile(handle,file,{L"",L"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",1000000},
                               stop,callback,read);
        },Clock::now()+limit);
        return;
    }
    auto read=setup::startDownload(req.value,stop);
    setup::receiveFile(req.value,file,{L"",L"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",1000000},
                stop,callback,read,false);
}
struct ZipEntry {
    std::string name,data="hello";
    unsigned method=0,size=5,crc=0x3610a686,attr=0;
};
inline void zipFile(const Path& path,const std::vector<ZipEntry>& files){
    auto word=[](unsigned n){return std::string{char(n),char(n>>8)};};
    auto dword=[&](unsigned n){return word(n)+word(n>>16);};
    std::string bytes,central;
    for(auto& f:files){
        auto common=word(20)+word(0)+word(f.method)+dword(0)+dword(f.crc)+dword(unsigned(f.data.size()))+
                    dword(f.size)+word(unsigned(f.name.size()))+word(0);
        central+=dword(0x02014b50)+word(0x0314)+common+dword(0)+word(0)+dword(f.attr)+dword(unsigned(bytes.size()))+f.name;
        bytes+=dword(0x04034b50)+common+f.name+f.data;
    }
    std::ofstream out(path,std::ios::binary);
    auto n=word(unsigned(files.size()));
    out<<bytes<<central<<dword(0x06054b50)<<dword(0)<<n<<n<<dword(unsigned(central.size()))<<dword(unsigned(bytes.size()))<<word(0);
}
}
