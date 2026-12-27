#include "scene_router.h"
#include "ui_ocr.h"
#include "../ocr_gpu/madodra_ocr_gpu.h"
#include <bit>
#include <dxgi1_2.h>

namespace md {
namespace {
struct Api {
    struct Library {
        HMODULE handle;
        ~Library(){if(handle)FreeLibrary(handle);}
    } library;
    template<class T>T resolve(const char* name){
        auto p=GetProcAddress(library.handle,name);
        require(p!=nullptr,"Incomplete OCR library");
        return std::bit_cast<T>(p);
    }
#define OCR_ENTRY(name) decltype(&madodra_ocr_##name) name=resolve<decltype(name)>("madodra_ocr_" #name)
    OCR_ENTRY(list_adapters);
    OCR_ENTRY(select_adapter);
    OCR_ENTRY(create);
    OCR_ENTRY(destroy);
    OCR_ENTRY(info);
    OCR_ENTRY(last_timing);
    OCR_ENTRY(detect_and_rec);
#undef OCR_ENTRY
    static HMODULE load(const Path& dir){
        const auto dll=fs::absolute(dir)/L"madodra_ocr_gpu.dll";
        auto module=LoadLibraryExW(dll.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        require(module!=nullptr,"Missing OCR runtime");
        return module;
    }
    explicit Api(const Path& dir):library{load(dir)}{}
    Api(const Api&)=delete;
};
Str shortName(Str name){
    for(std::wstring_view prefix:{L"NVIDIA GeForce ",L"NVIDIA ",L"AMD Radeon ",L"Intel(R) "})
        if(name.starts_with(prefix))return name.substr(prefix.size());
    return name;
}
struct Catalog {
    std::vector<OcrChoice> entries{{L"auto",L"GPU 자동"}};
    std::map<Str,Str> aliases;
};
Catalog options(){
    Catalog catalog;
    auto& result=catalog.entries;
    (void)attempt([&]{
        Api api(root/L"ocr_gpu");
        madodra_ocr_config_t cfg=MADODRA_OCR_CONFIG_INIT;
        cfg.adapter_hint="auto";
        madodra_ocr_adapter_t chosen{};
        auto previewTier=[](const madodra_ocr_adapter_t& a){
            return ocrModels(root/L"ocr_gpu",a.index,a.vram_mib).filename()==L"models_v6_medium"?L"v6M":L"v5";
        };
        if(api.select_adapter(&cfg,&chosen)==0 && chosen.index>=0){
            result[0].label+=L" ("+shortName(wide(chosen.name))+L")";
            result[0].previewTier=previewTier(chosen);
        }
        int count=api.list_adapters(nullptr,0);
        if(count<=0)return;
        std::vector<madodra_ocr_adapter_t> adapters(static_cast<size_t>(count));
        int n=api.list_adapters(adapters.data(),count);
        com_ptr<IDXGIFactory1> factory;
        CreateDXGIFactory1(__uuidof(IDXGIFactory1),factory.put_void());
        std::map<uint64_t,Str> physical;
        for(int i=0;i<std::min(n,count);++i){
            auto& a=adapters[i];Str name=wide(a.name),value=L"gpu:"+name;
            if(a.index<0 || name.empty())continue;
            Str key=L"gpu#"+std::to_wstring(a.index);
            com_ptr<IDXGIAdapter1> item;DXGI_ADAPTER_DESC1 desc{};
            uint64_t luid=0;
            if(factory && SUCCEEDED(factory->EnumAdapters1(UINT(a.index),item.put())) &&
               SUCCEEDED(item->GetDesc1(&desc)))luid=std::bit_cast<uint64_t>(desc.AdapterLuid);
            if(luid && physical.contains(luid)){catalog.aliases.emplace(key,physical.at(luid));continue;}
            bool duplicateName=std::ranges::find(result,value,&OcrChoice::value)!=result.end();
            Str label=L"GPU · "+shortName(name);
            if(duplicateName){value=key;label+=L" #"+std::to_wstring(a.index);}
            if(luid)physical.emplace(luid,value);
            catalog.aliases.emplace(key,value);
            result.push_back({value,label,a.index,previewTier(a)});
        }
    });
    result.push_back({L"winrt",L"Windows OCR (CPU)"});
    return catalog;
}
const Catalog& devices(){static const auto catalog=options();return catalog;}
}
bool validBackend(const Str& b){
    return b==L"auto" || b==L"winrt" || b==L"cpu" ||
        (b.starts_with(L"gpu:") && !trim(b.substr(4)).empty()) ||
        (b.starts_with(L"gpu#") && b.size()>4 && b.size()<14 && b.find_first_not_of(L"0123456789",4)==b.npos);
}
const std::vector<OcrChoice>& ocrChoices(){
    return devices().entries;
}
const OcrChoice& ocrChoice(const Str& current,int step){
    static const OcrChoice cpu{L"cpu",L"ONNX (CPU)",-1,L"v5"},missing{L"",L"GPU 연결 확인"};
    auto& choices=ocrChoices();
    auto& aliases=devices().aliases;
    auto& value=aliases.contains(current)?aliases.at(current):current;
    int n=int(choices.size());
    for(int i=0;i<n;++i){
        auto& c=choices[i];
        if(value==c.value)
            return choices[(i+step+n)%n];
    }
    if(step)return step>0?choices.front():choices.back();
    return current==L"cpu"?cpu:missing;
}

Path ocrModels(const Path& directory,int adapterIndex,uint64_t vramMiB){
    auto medium=directory/L"models_v6_medium";
    if(adapterIndex>=0 && vramMiB>=8192){
        std::error_code ec;
        for(auto file:{L"det.onnx",L"rec.onnx",L"dict.txt"})
            if(!fs::is_regular_file(medium/file,ec))return directory/L"models";
        return medium;
    }
    return directory/L"models";
}

class OcrGpu {
    Api api;
    madodra_ocr_t* context{};
    std::vector<madodra_ocr_box_t> boxes;
    std::vector<char> text;
public:
    explicit OcrGpu(const Path& directory):api(directory),boxes(256),text(65536){}
    ~OcrGpu(){if(context)api.destroy(context);}
    Str start(const Str& backend,const Path& directory,Str& tier,const Cancel& cancelled){
        auto hint=utf(backend.starts_with(L"gpu:")?backend.substr(4):backend);
        madodra_ocr_config_t cfg=MADODRA_OCR_CONFIG_INIT;
        cfg.adapter_hint=hint.c_str();cfg.reuse_batches=1;
        if(backend.starts_with(L"gpu#"))cfg.adapter_index=std::stoi(backend.substr(4));
        madodra_ocr_adapter_t selected{};
        require(api.select_adapter(&cfg,&selected)==0 && (backend==L"cpu" || selected.index>=0),"No matching GPU");
        // Keep retries on the adapter selected above. Never switch GPUs on failure.
        cfg.adapter_index=selected.index;
        auto base=fs::absolute(directory);
        auto models=ocrModels(base,selected.index,selected.vram_mib);
        auto open=[&](const Path& folder){
            require(!cancelled(),"OCR initialization cancelled");
            auto path=utf(folder.wstring());
            auto config=cfg;config.model_dir=path.c_str();
            char error[1024]{},name[256]{};int isGpu=0;
            std::unique_ptr<madodra_ocr_t,decltype(api.destroy)> session(
                api.create(&config,error,sizeof(error)),api.destroy);
            require(bool(session),error);
            require(!cancelled(),"OCR initialization cancelled");
            require(api.info(session.get(),name,sizeof(name),&isGpu)==0 && (backend==L"cpu" || isGpu),"GPU session unavailable");
            Str device=isGpu?wide(name):L"ONNX (CPU)";
            tier=folder.filename()==L"models_v6_medium"?L"v6M":L"v5";
            context=session.release();
            return device;
        };
        if(models.filename()==L"models_v6_medium"){
            auto medium=attempt([&]{return open(models);});
            if(medium)return std::move(*medium);
        }
        return open(base/L"models");
    }
    Blocks read(const Frame& frame,Rect roi,bool full,Ocr& stats,bool ui=false,bool battle=false){
        if(roi.w<8 || roi.h<8)return {};
        require(roi.x>=0 && roi.y>=0 && roi.right()<=frame.w && roi.bottom()<=frame.h,"Invalid OCR bounds");
        auto pixels=reinterpret_cast<const uint8_t*>(frame.pixels().data()+size_t(roi.y)*frame.w+roi.x);
        char error[1024]{};int count;
        for(;;){
            count=api.detect_and_rec(context,pixels,roi.w,roi.h,frame.w*4,full?1:0,boxes.data(),int(boxes.size()),
                text.data(),text.size(),error,sizeof(error));
            if(count!=-2 || boxes.size()>=4096)break;
            boxes.resize(boxes.size()*2);text.resize(text.size()*2);
        }
        require(count>=0 && size_t(count)<=boxes.size(),error);
        madodra_ocr_timing_t t{};
        if(api.last_timing(context,&t)==0){stats.inferenceMs+=t.total_ms;stats.reused+=t.reused_batches;}
        Blocks lines;
        for(int i=0;i<count;++i){
            auto& b=boxes[i];
            require(size_t(b.text_offset)+b.text_length<=text.size(),"Invalid OCR output");
            if(b.confidence<.52f || b.w<=0 || b.h<=0 || b.x<0 || b.y<0 || b.x>roi.w-b.w || b.y>roi.h-b.h)continue;
            auto s=trim(wide({text.data()+b.text_offset,b.text_length}));
            Rect r{roi.x+b.x,roi.y+b.y,b.w,b.h};
            Block line{(full || ui)?3:1,r,std::move(s),{},{r}};
            if(!line.ja.empty() && (!(full || ui) || cleanUiLine(line,b.confidence,viewport(frame.w,frame.h),battle)))lines.push_back(std::move(line));
        }
        std::ranges::sort(lines,{},[](auto& b){return b.box.y*2+b.box.h;});
        removeRuby(lines);
        return lines;
    }
};
Ocr::Ocr()=default;
Ocr::~Ocr()=default;
void Ocr::fallback(){
    gpu.reset();titleHash.reset();title.clear();tier.clear();adapter=L"Windows OCR (CPU)";
    notice=L"OCR 엔진 오류 · Windows OCR 사용 중";
}
void Ocr::prepare(const Str& backend,const Path& directory,Cancel cancelled){
    if(cancelled())return;
    requested=backend;gpu.reset();titleHash.reset();title.clear();tier.clear();engine=nullptr;failures={};notice.clear();
    adapter=L"Windows OCR (CPU)";
    if(backend!=L"winrt"){
        auto initialized=attempt([&]{
            gpu=std::make_unique<OcrGpu>(directory);
            adapter=gpu->start(backend,directory,tier,cancelled);
        });
        if(cancelled()){gpu.reset();requested.clear();tier.clear();return;}
        if(!initialized){fallback();return;}
    }
    notice=L"OCR 준비됨 · "+shortName(adapter);
    if(!tier.empty())notice+=L" ("+tier+L")";
}
namespace {
void join(Block& a,const Block& b){
    a.box=united(a.box,b.box);a.ja+=L"\n"+b.ja;a.lines.push_back(b.box);
}
void replaceOnce(Str& s,std::wstring_view from,std::wstring_view to){
    auto i=s.find(from);
    if(i!=s.npos)s.replace(i,from.size(),to);
}
void normalizeLabel(Block& line,int height){
    auto& s=line.ja;
    // Only remove leading accelerator glyphs when followed by a Japanese control.
    for(std::wstring_view key:{L"BSIESC M",L"BSIESC",L"BS ESC",L"Enter",L"Tab",L"QE",L"T",L"M",L"*",L"9"}){
        if(!s.starts_with(key))continue;
        if(key==L"9" && s!=L"9スキップ")continue;
        auto rest=trim(s.substr(key.size()));
        if(rest.empty() || !japanese(std::wstring_view(rest).substr(0,1)))continue;
        // The final small kana of the footer prompt can be lost at the frame edge.
        if(key==L"Enter" && rest==L"次" && line.box.y>height*94/100 && line.box.w>line.box.h*3)rest+=L"へ";
        int pitch=line.box.y>height*94/100?height*26/1000:line.box.h;
        int inset=std::max(0,line.box.w-int(rest.size())*std::max(1,pitch));
        line.box.x+=inset;line.box.w-=inset;line.lines={line.box};
        s=rest;break;
    }
    // Common CTC omissions in fixed system prompts and mixed-script labels.
    replaceOnce(s,L"タップて次へ",L"タップして次へ");
    replaceOnce(s,L"盛リ",L"盛り");
    if(s.ends_with(L"RankUP") || s.ends_with(L"Rank UP")){
        s=trim(s.substr(0,s.rfind(L"Rank")))+L" Rank UP";
    }
    if(s.starts_with(L"Lv.")){
        replaceOnce(s,L"|消費SP",L" | 消費SP");
        auto i=s.find(L"消費SP");
        if(i!=s.npos && i+4<s.size() && iswdigit(s[i+4]))s.insert(i+4,L" ");
    }
}
// Only narrow the default cinematic band if the outer margins have no white
// lettering. A long line, custom ROI or bright background keeps the wide pass.
Rect cinematicBand(const Frame& f,Rect view,Rect band){
    Rect center=Roi{.295,.661333,.410,.220445}.pixels(view);
    const auto defaults=Config{}.layout(true).regions;
    if(band!=united(defaults[0].pixels(view),defaults[1].pixels(view)))return band;
    auto pixels=f.pixels();
    int pad=std::max(1,view.h/25);
    for(int y=band.y;y<band.bottom();y+=2){
        auto row=pixels.data()+size_t(y)*f.w;
        auto white=[&](int start,int end){
            for(int x=start;x<end;x+=2){
                auto rgb=row[x];
                if((rgb&255)>190 && (rgb>>8&255)>190 && (rgb>>16&255)>190)return true;
            }
            return false;
        };
        if(white(band.x,center.x+pad) || white(center.right()-pad,band.right()))return band;
    }
    return center;
}
}
Blocks Ocr::scanGpu(const Frame& f,Rect view,const Config& cfg,bool ui,bool skills,NarrationScan mode){
    if(ui){
        Blocks lines;
        if(skills){
            for(auto roi:skillAreas){
                auto rows=gpu->read(f,roi.pixels(view),false,*this,true);
                for(auto& b:rows){b.kind=3;lines.push_back(std::move(b));}
            }
        }else{
            auto modal=foreground(f,view);
            auto active=modal.bounds.w || gachaMenu(f,view)?Rect{}:f.dualBubble(view);
            if(active.w){
                lines=gpu->read(f,active,false,*this,true);
                lines.append_range(gpu->read(f,bubbleGuide(view),false,*this,true));
            }else{
                auto hud=SceneRouter::anchors(f,view);
                bool battle=!modal.bounds.w && !modal.close &&
                    (hud==SceneKind::BattleCommand || hud==SceneKind::BattleAction);
                lines=gpu->read(f,modal.toast?modal.bounds:f.rect(),!modal.toast,*this,true,battle);
            }
            // A bright hub background often hides the small shop caption
            // in the downscaled detection pass. Recover it from native pixels.
            auto has=[&](std::wstring_view name){
                return std::ranges::any_of(lines,[&](auto& line){return line.ja==name;});
            };
            if(has(L"光の間") && has(L"ユニオン") && !has(L"ショップ")){
                auto shop=Roi{.445,.885,.11,.06}.pixels(view);
                for(auto& b:gpu->read(f,shop,false,*this,true)){
                    if(b.ja!=L"ショップ")continue;
                    std::erase_if(lines,[&](auto& old){return inside(old.box,shop);});
                    lines.push_back(std::move(b));
                    break;
                }
            }
            auto panel=f.speechPanel(view);
            if(!active.w && !modal.bounds.w && !gachaMenu(f,view) && panel.w && panel.x>view.x+view.w*7/10){
                auto crop=Roi{.68,.125,.20,.142}.pixels(view);
                auto rows=gpu->read(f,crop,false,*this,true);
                if(std::ranges::any_of(rows,[](auto& row){return uiLabel(row.ja);})){
                    std::erase_if(lines,[&](auto& row){return inside(row.box,crop);});
                    for(auto& row:rows){row.kind=3;lines.push_back(std::move(row));}
                }
            }
        }
        for(auto& b:lines)if(!guideRow(b.box,view))normalizeLabel(b,view.h);
        arrangeUi(f,view,lines);return lines;
    }
    if(f.speechPanel(view).w)return {};
    auto speaker=cfg.regions[0].pixels(view),dialogue=cfg.regions[1].pixels(view);
    auto band=cfg.subtitles?dialogue:united(speaker,dialogue);
    bool cinematic=cfg.cinematic && !cfg.subtitles && f.cinema(view);
    if(cinematic)band=cinematicBand(f,view,band);
    auto rows=gpu->read(f,band,false,*this);
    std::optional<Block> name,body;
    for(auto& row:rows){
        auto r=row.box;
        if(r.h<view.h/60 || r.h>view.h/12)continue;
        auto& s=row.ja;
        if(!cfg.subtitles && inside(r,speaker) && !name){
            auto first=s.find_first_not_of(L"◇◆+ ー・");
            if(first==s.npos)continue;
            s=s.substr(first,s.find_last_not_of(L"◇◆+ ・")-first+1);
            if(!japanese(s) && (s.size()>24 || s.find_first_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ")==s.npos))continue;
            // The detector sometimes joins one or both nameplate diamonds.
            int width=int(s.size())*r.h*(japanese(s)?85:46)/100;
            int mid=speaker.x+speaker.w/2;
            if(width>0 && width<r.w && mid-width/2>=r.x && mid+width/2<=r.right()){
                row.box={mid-width/2,r.y,width,r.h};row.lines={row.box};
            }
            row.kind=0;name=row;continue;
        }
        if(!inside(r,dialogue) || !japanese(s))continue;
        if(floorLabel(s,r,view) || s==L"次へ" || s==L"閉じる")return {};
        if(r.y>dialogue.bottom()-r.h-1 && r.h<view.h/40)continue;
        std::replace(s.begin(),s.end(),L'~',L'〜');
        if(body)join(*body,row);
        else body=row;
    }
    // A short reaction (e.g. あ…) can disappear in the wide detector pass.
    if (!body && name && !cfg.subtitles && dialogue.w > view.w/3) {
        int width = view.w * 3 / 10;
        Rect tight{dialogue.x+(dialogue.w-width)/2, dialogue.y, width, dialogue.h};
        for (auto& row : gpu->read(f,tight,false,*this)) {
            if (!japanese(row.ja) || row.box.h<view.h/60 || row.box.h>view.h/12 ||
                floorLabel(row.ja,row.box,view) || row.ja==L"次へ" || row.ja==L"閉じる") continue;
            if (body) join(*body,row);
            else body=row;
        }
    }
    Blocks result;
    if(cfg.choices){
        auto choices=cfg.regions[2].pixels(view);
        for(auto& row:gpu->read(f,choices,false,*this)){
            if(!uiLabel(row.ja) || (body && body->ja.contains(row.ja)) || (name && name->ja==row.ja))continue;
            row.kind=2;result.push_back(std::move(row));
        }
        if(result.size()<2)result.clear();
    }
    if(!body){
        if(result.empty() && !name && !cfg.subtitles && allowNarration(mode,f,view))
            return narration(gpu->read(f,narrationBand.pixels(view),false,*this),view);
        return result;
    }
    // Resolve known cast variants before starting a redundant OCR batch.
    if (name && !knownUiTerm(name->ja)) {
        Blocks corrected{*name};
        normalizeGlossary(corrected);
        if (knownUiTerm(corrected.front().ja)) name->ja=std::move(corrected.front().ja);
    }
    // A pale uniform can defeat the first detector. Re-read just the plate
    // with the near-white lettering isolated; do not replace known names.
    if(!cfg.subtitles && (!name || (japanese(name->ja) && !knownUiTerm(name->ja)))){
        Frame plate(speaker.w,speaker.h);
        for(int y=0;y<speaker.h;++y)for(int x=0;x<speaker.w;++x){
            auto px=f.pixels()[size_t(y+speaker.y)*f.w+speaker.x+x];
            auto value=std::clamp((luminance(px)-172)*4,0,255);
            plate.data[size_t(y)*speaker.w+x]=0xff000000u|UINT32(value)*0x010101u;
        }
        for(auto& line:gpu->read(plate,plate.rect(),false,*this)){
            auto& r=line.box;
            if(!knownUiTerm(line.ja) || r.h<view.h/60 || abs(2*r.x+r.w-speaker.w)>speaker.w/3)continue;
            line.kind=0;
            r.x+=speaker.x;r.y+=speaker.y;
            int width=std::min(r.w,int(line.ja.size())*r.h*85/100);
            r.x=speaker.x+(speaker.w-width)/2;r.w=width;line.lines={r};
            name=std::move(line);
            break;
        }
    }
    if(!name && !cinematic && !cfg.subtitles && body->lines.size()==1 &&
       body->ja.find_first_of(L"。、！？」…!?")==Str::npos)return result;
    if(name)result.insert(result.begin(),std::move(*name));
    result.insert(result.begin()+(name?1:0),std::move(*body));
    if(cfg.episode){
        auto box=cfg.regions[3].pixels(view);
        auto signature=f.hash(box,true);
        if(!titleHash || titleBounds!=box || Frame::changed(*titleHash,signature,true)){
            auto headings=gpu->read(f,box,false,*this);
            title.clear();
            for(auto& row:headings){
                if(!uiLabel(row.ja) || row.box.h<view.h/85 || row.box.h>view.h/20)continue;
                row.kind=4;
                replaceOnce(row.ja,L"……Episode",L"… Episode");
                replaceOnce(row.ja,L"…Episode",L"… Episode");
                title.push_back(std::move(row));
            }
            titleHash=signature;titleBounds=box;
        }
        result.insert(result.end(),title.begin(),title.end());
    }
    return result;
}
}
