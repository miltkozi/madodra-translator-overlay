#pragma once
#include "result.h"
#include "geometry.h"

namespace md {
namespace fs=std::filesystem;
using namespace winrt::Windows::Data::Json;
using winrt::check_hresult;
using winrt::com_ptr;
using Path=fs::path;
inline bool suppressMenu(UINT m,WPARAM w){
    return m==WM_CONTEXTMENU || m==WM_NCRBUTTONUP || (m==WM_NCLBUTTONDOWN && w==HTSYSMENU) ||
        (m==WM_SYSCOMMAND && ((w&0xfff0)==SC_KEYMENU || (w&0xfff0)==SC_MOUSEMENU));
}
void releaseGraphics()noexcept;
struct Apartment {
    Apartment(){winrt::init_apartment(winrt::apartment_type::multi_threaded);}
    Apartment(const Apartment&)=delete;
    ~Apartment(){releaseGraphics();winrt::uninit_apartment();}
};
inline double ms(Clock::time_point t){return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
inline Str wide(std::string_view s){return Str(winrt::to_hstring(s));}
inline std::string utf(std::wstring_view s){return winrt::to_string(s);}
inline Str str(JsonObject const& o,const wchar_t* k,Str def={}){return Str(o.GetNamedString(k,def));}
inline void put(JsonObject const& o,const wchar_t* k,std::wstring_view s){o.SetNamedValue(k,JsonValue::CreateStringValue(s));}
inline void num(JsonObject const& o,const wchar_t* k,double v){o.SetNamedValue(k,JsonValue::CreateNumberValue(v));}
inline void flag(JsonObject const& o,const wchar_t* k,bool v){o.SetNamedValue(k,JsonValue::CreateBooleanValue(v));}
inline RECT nativeRect(Rect a){return {a.x,a.y,a.right(),a.bottom()};}
inline JsonObject roiJson(Roi r){
    JsonObject o;num(o,L"x",r.x);num(o,L"y",r.y);num(o,L"w",r.w);num(o,L"h",r.h);return o;
}
struct OwnedFrame;
OwnedFrame loadPinned(const winrt::file_handle&);
struct DesktopConfig;
using Config=DesktopConfig;
int desktop(HINSTANCE,Config,bool probe=false,const Str& updateToken={});
void useDesktopGlossary();
inline Path root;
inline const Path runtime=LR"(F:\Local LLM\runtimes\plamo3-fast)";
inline constexpr auto glossaryRelative=L"glossaries/madoka_exedra.txt";
inline const Path glossary=runtime/glossaryRelative;
Path glossaryFile();
void setConfiguredGlossary(Path);
void setActiveGlossary(std::optional<Path>);
Str errorText();
// Convert ABI errors from WinRT and COM at subsystem boundaries.
template<class Fn> auto attempt(Fn&& fn)->Result<std::invoke_result_t<Fn>>{
    try{
        if constexpr(std::is_void_v<std::invoke_result_t<Fn>>){fn();return {};}
        else return fn();
    }catch(...){return std::unexpected(Error{errorText()});}
}
Str readFile(const Path&);
Str decodeUtf8(std::string_view);
void saveFile(const Path&,std::wstring_view);
bool appendTerm(const Path&,Str,Str);
void output(Str);
}
