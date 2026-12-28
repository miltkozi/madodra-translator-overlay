#pragma once
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <winhttp.h>
#include <wincodec.h>
#include <d2d1.h>
#include <dwrite.h>
#include <psapi.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <atomic>
#include <barrier>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <expected>
#include <span>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace md {
namespace fs=std::filesystem;
using Str=std::wstring;
using namespace std::chrono_literals;
using namespace winrt::Windows::Data::Json;
using winrt::check_hresult;
using winrt::com_ptr;
using Clock=std::chrono::steady_clock;
using Path=fs::path;
using Cancel=std::function<bool()>;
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
inline Path root;
inline const Path runtime=LR"(F:\Local LLM\runtimes\plamo3-fast)";
inline const Path glossary=runtime/L"glossaries/madoka_exedra.txt";
inline void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
Str errorText();
struct Error {Str message;};
template<class T>using Result=std::expected<T,Error>;
// Convert ABI errors from WinRT and COM at subsystem boundaries.
template<class Fn> auto attempt(Fn&& fn)->Result<std::invoke_result_t<Fn>>{
    try{
        if constexpr(std::is_void_v<std::invoke_result_t<Fn>>){fn();return {};}
        else return fn();
    }catch(...){return std::unexpected(Error{errorText()});}
}
Str readFile(const Path&);
void saveFile(const Path&,std::wstring_view);
Str trim(Str s);
bool appendTerm(const Path&,Str,Str);
struct Rect{
    int x{},y{},w{},h{};
    bool operator==(const Rect&) const=default;
    int right() const{return x+w;}
    int bottom() const{return y+h;}
    RECT native() const{return {x,y,right(),bottom()};}
};
Rect viewport(int,int);
struct Roi{
    double x,y,w,h;
    Rect pixels(Rect view) const;
    static Roi ratio(Rect,Rect);
    JsonObject json() const;
};
inline constexpr const wchar_t* names[]={L"speaker",L"dialogue",L"choices",L"episode_title"};
inline constexpr const wchar_t* labels[]={L"화자 이름",L"스토리 대사",L"선택지"};
struct Config {
    std::array<Roi,4> regions{{{.387,.734,.226,.057},{.156,.791,.688,.149},{.26,.756,.48,.105},{.01,.020,.43,.069}}};
    Str titles=L"MadokaExedra|Magia Exedra|マギアエクセドラ",windowClass=L"UnityWndClass";
    Str font=L"Pretendard",host=L"http://127.0.0.1:18082",cache=L"cache.json";
    Str keys=L"STRHOGA",ocrBackend=L"auto",ocrModel=L"auto";
    bool sameOcr(const Config& other)const{
        return ocrBackend==other.ocrBackend && ocrModel==other.ocrModel;
    }
    bool episode=true,autoUi=false;
    unsigned managedPort=18082;
    unsigned serverSlots=4,serverCtx=4096;
    std::optional<Str> savedEndpoint;
    std::optional<unsigned> savedPort;
    
    double scale=1, opacity=1;
    static constexpr int defaultPollMs=25;
    int poll=defaultPollMs, debounce=210, turns=4;
    int pollMs(bool foreground)const{
        if(!foreground)return std::max(100,poll);
        // Existing installations saved 100 ms as their original default.
        return poll==100?defaultPollMs:poll;
    }
    bool story=true,choices=false,original=false,always=false,autostart=false,contrast=true,cinematic=true;
    bool subtitles=false;
    int bgRefresh=1; // 0: off, 1: normal (~15Hz), 2: smooth (~30Hz)
    Config layout(bool letterbox,bool film=false)const;
    void load(const Path&);
    void save(const Path&) const;
};
struct Frame{
    int w{},h{};
    std::vector<uint32_t> data;
    // Captures borrow a thread-local DIB until the next capture on that thread.
    std::span<const uint32_t> dib{};
    std::span<const uint32_t> pixels()const{return dib.empty()?std::span<const uint32_t>(data):dib;}
    Frame()=default;
    Frame(int width,int height);
    Rect rect()const{return {0,0,w,h};}
    static Frame load(const Path&);
    static Result<Frame> capture(Rect);
    bool cinema(Rect view)const;
    bool film(Rect view)const;
    bool movie(Rect view)const;
    Rect plateInterior(Rect view,Rect band)const;
    bool whiteout(Rect view)const;
    bool hasAdvanceDiamond(Rect view,bool cinematic)const;
    Rect speechPanel(Rect view)const;
    Rect speechInkBounds(Rect panel)const;
    Rect dualBubble(Rect view)const;
    int strokeCount(Rect)const;
    unsigned pickupRows(Rect)const;
    void save(const Path&)const;
    using Hash=std::array<uint8_t,96*24>;
    Hash hash(Rect,bool text,bool outline=true,bool color=false,bool pill=false)const;
    Hash episodeHash(Rect)const;
    Hash narrationHash(Rect r)const{return hash(r,true,true,true);}
    static bool changed(const Hash&,const Hash&,bool text);
    static bool interiorChanged(const Hash&,const Hash&);
    static bool sceneCut(const Hash&,const Hash&,int percent);
};
struct Block {
    int kind;
    Rect box;
    Str ja,ko;
    std::vector<Rect> lines{};
    bool clipped=false;
    bool battleBanner=false;
    bool singleLine=false;
    bool leading=false;
    bool noErase=false;
    bool narration=false;
    float confidence=0;
    std::vector<Rect> ruby{}; // Erasure only. Never count readings as translated lines.
};
using Blocks=std::vector<Block>;
class GlossaryMatcher{
    friend bool knownUiTerm(const Str&);
    friend Str glossaryLabel(const Str&);
    struct Term{Str source,folded;bool properName;};
    std::vector<Term> terms;
    std::map<Str,Str> labels;
    std::vector<Str> speakers;
    std::unordered_map<wchar_t,std::vector<size_t>> starts;
public:
    explicit GlossaryMatcher(const Str& text={});
    Str speakerMatch(const Str&,bool* ambiguous=nullptr)const;
    Str normalize(Str text,bool shortLabel,bool speaker=false)const;
};
void normalizeGlossary(Blocks&);
void splitGuides(const Frame&,Rect,Blocks&);
bool floorLabel(const Str&,Rect,Rect);
Str clean(Str);
bool japanese(std::wstring_view);
bool uiLabel(std::wstring_view);
void removeRuby(Blocks&);
struct OcrChoice {Str value,label;int index=-1;Str previewTier{};};
const std::vector<OcrChoice>& ocrChoices();
const OcrChoice& ocrChoice(const Str&,int step=0);
bool validBackend(const Str&);
struct OcrModel {std::wstring_view value,label,folder,tier;};
const OcrModel& ocrModelChoice(std::wstring_view,int step=0);
Path ocrModels(const Path&,int adapterIndex,uint64_t vramMiB,std::wstring_view model=L"auto");
Str previewOcrTier(const Config&,const Path& directory=root/L"ocr_gpu");
// A title's original stroke-to-gap contrast is stable even when the
// background itself has a large number of gold edges.
class TitleInk {
    struct Pair { size_t ink, gap; int contrast; };
    std::vector<Pair> strokes;
    Str caption;
    bool strong=false;
    int width=0,height=0;
public:
    void remember(const Frame&,const Block&);
    bool lost(const Frame&,int percent=35) const;
    bool fresh() const{return strong;}
    bool matches(const Str& text) const{return caption==text;}
    bool present(const Frame& f) const{return strokes.size()>=8 && !lost(f);}
};

class OcrGpu;
struct OcrFailures{
    unsigned count=0;
    Clock::time_point retry{};
    bool failed(Clock::time_point now,bool deviceLost){
        retry=now+std::chrono::milliseconds(120*(1<<std::min(count,2u)));
        return deviceLost || ++count>=3;
    }
};
enum class NarrationScan { Auto, Skip, Confirmed };
class Ocr{
    std::array<OcrFailures,2> failures{};
    bool lastUi=false;
    Result<Blocks> scanRaw(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
    std::unique_ptr<OcrGpu> gpu;
    Blocks scanGpu(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
    void fallback();
    winrt::Windows::Media::Ocr::OcrEngine engine{nullptr};
    std::optional<Frame::Hash> titleHash;
    Rect titleBounds{};
    Blocks title;
    TitleInk cachedInk;
    void appendHeading(const Frame&,Rect,bool,Blocks&,const std::function<Blocks()>&);
    Blocks read(const Frame&,Rect,bool,bool,double forcedScale=0);
    void refineLabels(const Frame&,Rect,Blocks&);
public:
    Ocr();
    ~Ocr();
    void clearTitle();
    Str requested,requestedModel,adapter,notice,tier;
    double inferenceMs=0;
    int reused=0;
    bool accelerated()const{return bool(gpu);}
    Clock::time_point retryAt()const{return gpu?failures[lastUi].retry:Clock::time_point{};}
    void prepare(const Str&,const Path& directory=root/L"ocr_gpu",const Str& model=L"auto",Cancel cancelled=[]{return false;});
    Result<Blocks> scan(const Frame&,Rect,const Config&,bool,bool skills=false,NarrationScan narrationMode=NarrationScan::Auto);
};
enum class TextStyle { Ui, SingleLine, Leading, Speaker, Dialogue, Centered };
class Canvas {
    struct Impl;
    std::unique_ptr<Impl> p;
public:
    explicit Canvas(Frame&);
    ~Canvas();
    void finish();
    void clip(Rect);
    void unclip();
    void panel(Rect,UINT32,UINT32,float);
    float textWidth(const Str&,const Str&,float)const;
    bool text(Rect,const Str&,const Str&,float,UINT32,TextStyle style=TextStyle::Ui);
};
bool draw(Frame&,const Frame&,const Blocks&,const Config&,Rect={});
struct CaptionInk {
    UINT32 color=0xfff6f7fb;
    int span=0,margin=INT_MAX;
};
struct RefreshLayer {
    struct InkLine {
        Rect box;
        bool protectedInk=false;
        std::vector<uint32_t> glyphs; // linear offsets of visible glyph cores
    };
    struct Patch {
        Rect bounds,layout;
        std::vector<InkLine> lines;
        std::vector<UINT32> samples;
        CaptionInk ink;
    };
    Frame textLayer;
    // The worker is the sole writer. A pending or presenting Reply holds
    // a const reference, during which optional refreshes are skipped.
    std::shared_ptr<Frame> composite;
    Blocks blocks;
    Config cfg;
    Rect view{};
    std::vector<Patch> patches;
    Clock::time_point lastRefresh{};
    Clock::duration backoff{},budget=6ms;
    size_t cursor=0;
    bool valid=false;
    void clear(){*this={};}
};
bool drawCached(RefreshLayer&,const Frame&,const Blocks&,const Config&,Rect={});
bool refreshBackground(RefreshLayer&,const Frame&,Clock::time_point,
                       Clock::time_point deadline=Clock::time_point::max());
void output(Str);
void validateEndpoint(const Str&);
void calibration(Frame&,Rect,const Config&,int active=-1);
void present(HWND,Rect,const Frame&);
template<class Show>bool retryPresent(Show show){
    for(int i=0;i<3;++i){if(show())return true;if(i<2)Sleep(5);}
    return false;
}
class Cache{
    using Rows=std::list<std::pair<Str,Str>>;
    Rows rows;
    std::unordered_map<Str,Rows::iterator> index;
    Path file;
    size_t cap;
    std::mutex mutex;
    bool dirty=false;
    Clock::time_point since{};
public:
    bool recovered=false,writable=true;
    explicit Cache(Path,size_t=20000,bool readOnly=false);
    Str get(const Str&);
    void set(const Str&,const Str&);
    void clear();
    size_t size(){std::lock_guard guard(mutex);return rows.size();}
    void flush(bool force=false);
};
Blocks storyGuides(const Frame&, Rect, Cache* = nullptr);
Str glossaryLabel(const Str&);
Str fuzzySpeakerMatch(const Str&);
using History=std::deque<std::pair<Str,Str>>;
JsonObject payload(const Str&,const History&,bool ui=false);
bool managedEndpoint(const Config&);
Str serverArguments(const Config&);
Str parseResponse(const JsonObject&);
Str stripSpeaker(Str,std::wstring_view prefix,std::wstring_view body,std::wstring_view translatedName={});
class Server{
    HINTERNET session{},connection{};
    Str host;
    winrt::handle job;
    std::string request(const wchar_t*,std::string_view,Cancel);
public:
    explicit Server(const Str&);
    Server(const Server&)=delete;
    ~Server();
    std::atomic<double> speed=0;
    bool healthy(Cancel stop=[]{return false;});
    void launch(const Config&,Cancel);
    void shutdown(){job.close();}
    bool ownsJob()const;
    Str translate(const Str&,const History&,Cancel,bool ui=false);
};
using Progress=std::function<void(const Blocks&)>;
using LabelRequest=std::function<Str(const Str&,const Cancel&)>;
using StoryRequest=std::function<Str(const Str&,const History&,const Cancel&,bool)>;
using PendingWrites=std::vector<std::pair<Str,Str>>;
Result<void> translateUi(Blocks&,Cache&,LabelRequest,Cancel,Progress={},unsigned slots=4,bool replacing=false);
Result<void> translateStory(Blocks&,const StoryRequest&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr);
Result<void> translate(Blocks&,Server&,Cache&,History&,int,Cancel,PendingWrites* staged=nullptr);
int cli(const std::vector<Str>&,const Config&);
int desktop(HINSTANCE,Config,bool probe=false);
}
