#include "setup_downloader.h"
#include "core/log.h"
#include <set>

namespace md::setup {
namespace {
using Bytes=std::span<const uint8_t>;
void valid(bool condition){require(condition,"잘못된 ZIP 형식 또는 압축 해제 제한 초과입니다.");}
void cancelled(const std::atomic_bool& stop){require(!stop.load(),"설치를 취소했습니다.");}
Bytes slice(Bytes in,size_t offset,size_t length){
    valid(offset<=in.size() && length<=in.size()-offset);
    return in.subspan(offset,length);
}
uint16_t u16(Bytes in,size_t pos){
    auto s=slice(in,pos,2);return uint16_t(s[0]|(s[1]<<8));
}
uint32_t u32(Bytes in,size_t pos){
    return u16(in,pos)|(uint32_t(u16(in,pos+2))<<16);
}

// Raw RFC 1951. Tables contain canonical codes in wire bit order. Padded lookahead
// does not count as input: every actual bit consumption is bounds checked.
struct Bits {
    Bytes input;
    size_t position=0;
    unsigned peek()const{
        size_t p=position/8;
        unsigned value=0;
        if(p+3<=input.size())value=input[p]|(input[p+1]<<8)|(input[p+2]<<16);
        else for(size_t i=p;i<input.size();++i)value|=unsigned(input[i])<<(8*(i-p));
        return value>>(position%8);
    }
    unsigned take(unsigned n){
        valid(position+n<=input.size()*8);
        unsigned value=peek()&((1u<<n)-1);
        position+=n;return value;
    }
};
struct Codes {
    struct Entry {uint16_t symbol;uint8_t length;};
    std::vector<Entry> table;
    explicit Codes(Bytes lengths,bool allowEmpty=false){
        unsigned counts[16]{},next[16]{},longest=0;
        for(unsigned length:lengths){
            valid(length<=15);
            if(length){++counts[length];longest=std::max(longest,length);}
        }
        unsigned end=0;
        for(unsigned i=1;i<=longest;++i){
            next[i]=end*2;end=next[i]+counts[i];valid(end<=(1u<<i));
        }
        valid((!longest && allowEmpty) || longest==1 || end==(1u<<longest));
        table.resize(size_t{1}<<longest);
        for(uint16_t i=0;i<lengths.size();++i){
            unsigned n=lengths[i];if(!n)continue;
            unsigned code=next[n]++,reverse=0;
            for(unsigned j=0;j<n;++j){reverse=(reverse<<1)|(code&1);code>>=1;}
            for(unsigned k=reverse;k<table.size();k+=1u<<n)table[k]={i,uint8_t(n)};
        }
    }
    unsigned decode(Bits& bits)const{
        auto entry=table[bits.peek()&(table.size()-1)];
        valid(entry.length && bits.position+entry.length<=bits.input.size()*8);
        bits.position+=entry.length;return entry.symbol;
    }
};
struct Output {
    std::array<uint8_t,65536> buffer{};
    const std::atomic_bool& stop;
    HANDLE file;
    size_t count=0,limit;
    uint32_t crc=~0u;
    Output(const std::atomic_bool& s,HANDLE f,size_t size):stop(s),file(f),limit(size){}
    void flush(size_t n){
        cancelled(stop);
        static constexpr auto crcTable=[]{
            std::array<uint32_t,256> values{};
            for(uint32_t i=0;i<256;++i){
                uint32_t x=i;
                for(int j=0;j<8;++j)x=(x>>1)^((x&1)?0xedb88320u:0u);
                values[i]=x;
            }
            return values;
        }();
        for(size_t i=0;i<n;++i)crc=(crc>>8)^crcTable[(crc^buffer[i])&255];
        DWORD done{};
        winrt::check_bool(WriteFile(file,buffer.data(),DWORD(n),&done,nullptr));
        require(done==n,"런타임 파일 쓰기 실패");
    }
    void emit(uint8_t b){
        valid(count<limit);
        buffer[count++%buffer.size()]=b;
        if(count%buffer.size()==0)flush(buffer.size());
    }
    void copy(unsigned distance,unsigned length){
        valid(distance<=count && distance<=32768);
        while(length--)emit(buffer[(count-distance)%buffer.size()]);
    }
};
void compressed(Bits& bits,Output& out,const Codes& literals,const Codes& distances){
    constexpr unsigned lengths[]{3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    constexpr unsigned bases[]{1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    for(;;){
        auto code=literals.decode(bits);
        if(code<256){out.emit(uint8_t(code));continue;}
        if(code==256)return;
        valid(code<=285);
        auto i=code-257;
        unsigned length=lengths[i]+bits.take(i<8 || i==28?0:i/4-1);
        auto d=distances.decode(bits);valid(d<30);
        out.copy(bases[d]+bits.take(d<4?0:d/2-1),length);
    }
}
void dynamicBlock(Bits& bits,Output& out){
    unsigned nl=bits.take(5)+257,nd=bits.take(5)+1,nc=bits.take(4)+4;
    valid(nl<=286 && nd<=32);
    constexpr int order[]{16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    uint8_t sizes[19]{};
    for(unsigned i=0;i<nc;++i)sizes[order[i]]=uint8_t(bits.take(3));
    Codes lengths(sizes);
    std::vector<uint8_t> all;
    while(all.size()<nl+nd){
        auto code=lengths.decode(bits);
        if(code<16){all.push_back(uint8_t(code));continue;}
        valid(code!=16 || !all.empty());
        unsigned repeat=code==16?bits.take(2)+3:code==17?bits.take(3)+3:bits.take(7)+11;
        valid(all.size()+repeat<=nl+nd);
        uint8_t value=code==16?all.back():0;
        all.insert(all.end(),repeat,value);
    }
    valid(all[256]!=0);
    compressed(bits,out,Codes(Bytes(all).first(nl)),Codes(Bytes(all).subspan(nl),true));
}
void inflate(Bytes input,Output& out){
    Bits bits{input};
    bool last=false;
    unsigned blocks=0;
    while(!last){
        cancelled(out.stop);valid(++blocks<=100000);
        last=bits.take(1)!=0;auto type=bits.take(2);
        if(!type){
            bits.position=(bits.position+7)&~size_t(7);
            unsigned n=bits.take(16);valid((n^bits.take(16))==65535);
            while(n--)out.emit(uint8_t(bits.take(8)));
        }else if(type==1){
            static const auto literals=[]{
                std::array<uint8_t,288> lens{};
                for(int i=0;i<288;++i)lens[i]=i<144?8:i<256?9:i<280?7:8;
                return Codes(lens);
            }();
            static const Codes distances(std::vector<uint8_t>(32,5));
            compressed(bits,out,literals,distances);
        }else if(type==2)dynamicBlock(bits,out);
        else valid(false);
    }
    valid((bits.position+7)/8==input.size());
}

bool allowed(std::string_view name,Package package){
    if(package==Package::CudaRuntime)return name==cudaFiles[0];
    if(package==Package::Cublas)return name==cudaFiles[1] || name==cudaFiles[2];
    if(std::ranges::find(vulkanFiles,name)!=std::end(vulkanFiles))return true;
    // The upstream ZIP also ships unrelated utilities. Never extract those,
    // and reject unexpected ggml plugins even in an otherwise valid archive.
    valid(!(name.starts_with("ggml") && name.ends_with(".dll")));
    return false;
}
std::string_view filename(Bytes bytes){
    std::string_view path(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    valid(!path.empty() && path.size()<=1024 && path.find_first_of("\\:")==path.npos &&
          path.find('\0')==path.npos && path.find("..")==path.npos);
    for(;;){
        auto sep=path.find('/');
        auto part=path.substr(0,sep);
        valid(!part.empty() && !part.ends_with('.') && !part.ends_with(' '));
        if(sep==path.npos)return part;
        path.remove_prefix(sep+1);
        if(path.empty())return {}; // Explicit directory
    }
}
void validateOverlayPath(std::string_view path){
    valid(path.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-/")==path.npos);
    while(!path.empty()){
        auto end=path.find('/');
        auto stem=path.substr(0,end);
        Str base=wide(stem.substr(0,stem.find('.')));
        for(auto& c:base)if(c>=L'a' && c<=L'z')c-=32;
        valid(base!=L"CON" && base!=L"NUL" && base!=L"PRN" && base!=L"AUX" &&
              !(base.size()==4 && (base.starts_with(L"COM") || base.starts_with(L"LPT")) && iswdigit(base[3])));
        if(end==path.npos)break;
        path.remove_prefix(end+1);
    }
}
struct File {Str name;Bytes data;unsigned method,size,crc;};
std::vector<File> directory(Bytes zip,Package package){
    valid(zip.size()>=22);
    auto end=zip.size()-22;
    while(u32(zip,end)!=0x06054b50 || end+22+u16(zip,end+20)!=zip.size()){
        valid(end && zip.size()-end<65557);--end;
    }
    size_t count=u16(zip,end+10),pos=u32(zip,end+16);
    valid(!u32(zip,end+4) && u16(zip,end+8)==count && count<=4096 && pos+u32(zip,end+12)==end);
    std::vector<File> files;
    std::set<Str> seen;
    uint64_t total=0;
    auto localArea=zip.first(pos);
    for(size_t i=0;i<count;++i){
        valid(u32(zip,pos)==0x02014b50);
        unsigned flags=u16(zip,pos+8),method=u16(zip,pos+10),crc=u32(zip,pos+16);
        unsigned packed=u32(zip,pos+20),size=u32(zip,pos+24),attr=u32(zip,pos+38);
        size_t len=u16(zip,pos+28),local=u32(zip,pos+42);
        auto name=slice(zip,pos+46,len);
        auto leaf=filename(name);
        valid(!(flags&~0x080eu) && (method==0 || method==8) && !u16(zip,pos+34) &&
              ((attr>>16)&0170000)!=0120000 && !(attr&FILE_ATTRIBUTE_REPARSE_POINT));
        total+=size;valid(size<=1024u*1024*1024 && total<=((package==Package::Overlay?1ull:2ull)<<30));
        if(package==Package::Overlay){
            std::string_view path(reinterpret_cast<const char*>(name.data()),len);
            validateOverlayPath(path);
            if(!leaf.empty())leaf=path;
        }
        valid(u32(localArea,local)==0x04034b50 && u16(localArea,local+6)==flags &&
              u16(localArea,local+8)==method && u16(localArea,local+26)==len &&
              std::ranges::equal(slice(localArea,local+30,len),name));
        if(!(flags&8))valid(u32(localArea,local+14)==crc && u32(localArea,local+18)==packed &&
                             u32(localArea,local+22)==size);
        auto data=slice(localArea,local+30+len+u16(localArea,local+28),packed);
        if(!method)valid(size==packed);
        if(!leaf.empty() && (package==Package::Overlay || allowed(leaf,package))){
            Str lower=wide(leaf);
            for(auto& c:lower)if(c>=L'A' && c<=L'Z')c+=32;
            valid((size || package==Package::Overlay) && seen.insert(lower).second);
            files.push_back({wide(leaf),data,method,size,crc});
        }
        pos+=46+len+u16(zip,pos+30)+u16(zip,pos+32);
    }
    valid(pos==end && !files.empty());
    if(package==Package::Overlay){
        auto prefix=files.front().name.substr(0,files.front().name.find('/')+1);
        if(!prefix.empty() && std::ranges::all_of(files,[&](const File& f){return f.name.starts_with(prefix);}))
            for(auto& f:files)f.name.erase(0,prefix.size());
    }
    return files;
}
}
void extractArchive(const Path& archive,const Path& target,Package package,const std::atomic_bool& stop) try {
    cancelled(stop);
    auto attr=GetFileAttributesW(target.c_str());
    valid(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY) && !(attr&FILE_ATTRIBUTE_REPARSE_POINT));
    auto raw=CreateFileW(archive.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(raw==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    winrt::handle input(raw);
    LARGE_INTEGER size{};winrt::check_bool(GetFileSizeEx(raw,&size));
    valid(size.QuadPart>=22 && size.QuadPart<=(1ll<<30));
    winrt::handle mapping(CreateFileMappingW(raw,nullptr,PAGE_READONLY,0,0,nullptr));
    winrt::check_bool(bool(mapping));
    std::unique_ptr<void,decltype(&UnmapViewOfFile)> view(MapViewOfFile(mapping.get(),FILE_MAP_READ,0,0,0),UnmapViewOfFile);
    winrt::check_pointer(view.get());
    auto files=directory({static_cast<const uint8_t*>(view.get()),size_t(size.QuadPart)},package);
    if(package==Package::Overlay)valid(fs::is_empty(target));
    std::vector<Path> created;
    try{
        for(auto& f:files){
            cancelled(stop);
            auto path=target/f.name;
            if(package==Package::Overlay){
                auto dir=target;
                for(auto& component:Path(f.name).parent_path()){
                    dir/=component;
                    fs::create_directory(dir);
                    auto flags=GetFileAttributesW(dir.c_str());
                    valid(flags!=INVALID_FILE_ATTRIBUTES && (flags&FILE_ATTRIBUTE_DIRECTORY) &&
                          !(flags&FILE_ATTRIBUTE_REPARSE_POINT));
                }
            }
            auto h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(h==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            winrt::handle file(h);created.push_back(path);
            Output out(stop,h,f.size);
            if(f.method)inflate(f.data,out);
            else for(auto b:f.data)out.emit(b);
            if(auto tail=out.count%out.buffer.size())out.flush(tail);
            valid(out.count==f.size && ~out.crc==f.crc);
        }
        cancelled(stop);
    }catch(...){
        for(auto& path:created)DeleteFileW(path.c_str());
        throw;
    }
}catch(...){
    if(!stop)diag::exception(L"setup",L"Archive extraction");
    throw;
}
}
