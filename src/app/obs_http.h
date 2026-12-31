#pragma once
namespace md {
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
}
