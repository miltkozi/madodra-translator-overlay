#include "portable/protocol_json.h"
#include <sstream>

namespace md::protocol {
namespace {
void expect(bool valid){require(valid,"Invalid JSON");}
struct Reader {
    std::wstring_view s;
    // Bound structural overhead independently from the HTTP byte budget.
    size_t nodes=0;
    wchar_t peek()const{return s.empty()?0:s.front();}
    wchar_t take(){
        expect(!s.empty());
        auto c=s.front();
        s.remove_prefix(1);
        return c;
    }
    bool eat(wchar_t c){
        if(peek()!=c)return false;
        take();
        return true;
    }
    void space(){while(!s.empty() && std::wstring_view(L" \r\n\t").contains(peek()))take();}
    uint32_t hex(){
        uint32_t n=0;
        for(int i=0;i<4;++i){
            auto c=take();
            if(c>=L'0' && c<=L'9')n=16*n+c-L'0';
            else if(c>=L'a' && c<=L'f')n=16*n+c-L'a'+10;
            else if(c>=L'A' && c<=L'F')n=16*n+c-L'A'+10;
            else expect(false);
        }
        return n;
    }
    Str string(){
        expect(eat(L'"'));
        Str result;
        while(!eat(L'"')){
            auto c=take();
            expect(c>=32);
            if(c!=L'\\'){result+=c;continue;}
            switch(c=take()){
            case L'/':case L'"':case L'\\':result+=c;break;
            case L'b':result+=L'\b';break;
            case L'f':result+=L'\f';break;
            case L'n':result+=L'\n';break;
            case L'r':result+=L'\r';break;
            case L't':result+=L'\t';break;
            case L'u':{
                auto scalar=hex();
                expect(scalar!=0 && (scalar<0xdc00 || scalar>0xdfff));
                if(scalar>=0xd800 && scalar<=0xdbff){
                    expect(eat(L'\\') && eat(L'u'));
                    auto low=hex();
                    expect(low>=0xdc00 && low<=0xdfff);
                    if constexpr(sizeof(wchar_t)==2){result+=wchar_t(scalar);scalar=low;}
                    else scalar=0x10000+((scalar-0xd800)<<10)+low-0xdc00;
                }
                result+=wchar_t(scalar);
                break;
            }
            default:expect(false);
            }
        }
        return result;
    }
    void digits(){
        auto before=s.size();
        while(peek()>=L'0' && peek()<=L'9')take();
        expect(before!=s.size());
    }
    Json read(unsigned depth){
        expect(depth<=48 && ++nodes<=65536);
        space();
        Json out;
        if(eat(L'{')){
            out.type=Json::Object;
            space();
            if(!eat(L'}')){
                do{
                    space();
                    auto key=string();
                    space();
                    expect(eat(L':'));
                    expect(out.fields.emplace(std::move(key),read(depth+1)).second);
                    space();
                }while(eat(L','));
                expect(eat(L'}'));
            }
        }else if(eat(L'[')){
            out.type=Json::Array;
            space();
            if(!eat(L']')){
                do{
                    out.items.push_back(read(depth+1));
                    space();
                }while(eat(L','));
                expect(eat(L']'));
            }
        }else if(peek()==L'"'){
            out.type=Json::String;
            out.value=string();
        }else if(s.starts_with(L"null")){
            out.type=Json::Null;
            s.remove_prefix(4);
        }else if(s.starts_with(L"true") || s.starts_with(L"false")){
            out.type=Json::Boolean;
            out.value=s.substr(0,peek()==L't'?4:5);
            s.remove_prefix(out.value.size());
        }else{
            auto start=s;
            eat(L'-');
            if(!eat(L'0'))digits();
            if(eat(L'.'))digits();
            if(eat(L'e') || eat(L'E')){
                if(!eat(L'+'))eat(L'-');
                digits();
            }
            out.type=Json::Number;
            out.value=start.substr(0,start.size()-s.size());
        }
        return out;
    }
};
}
Json readJson(std::string_view bytes){
    auto text=utf8ToStr(bytes);
    Reader parser{text};
    auto result=parser.read(0);
    parser.space();
    expect(parser.s.empty());
    return result;
}
const Json& Json::operator[](std::wstring_view key)const{
    static const Json missing;
    auto it=fields.find(key);
    return it==fields.end()?missing:it->second;
}
const Json& Json::single()const{
    expect(type==Array && items.size()==1);
    return items.front();
}
const Str& Json::string()const{
    expect(type==String);
    return value;
}
double Json::number()const{
    if(type!=Number)return NAN;
    std::wistringstream stream(value);
    stream.imbue(std::locale::classic());
    double n;
    return stream>>n && std::isfinite(n)?n:NAN;
}
std::string quote(std::string_view text){
    constexpr char hex[]="0123456789abcdef";
    std::string s="\"";
    for(char c:text){
        auto byte=uint8_t(c);
        if(c=='\n')s+="\\n";
        else if(c=='\r')s+="\\r";
        else if(c=='\t')s+="\\t";
        else if(byte<32){s+="\\u00";s+=hex[byte>>4];s+=hex[byte&15];}
        else{
            if(c=='"' || c=='\\')s+='\\';
            s+=c;
        }
    }
    return s+'"';
}
}
