#pragma once
namespace md {
namespace {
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
}
}
