#include "ocr_cancel.h"
#include "frame_observations.h"
#include "config.h"
#include "core/log.h"
#include "scene_router.h"
#include "ui_text_detail.h"
#include "ocr_gpu_device.h"
#include "ocr_gpu_session.h"
#include "ocr_gpu_story.h"
#include "ocr_gpu_ui.h"

namespace md {
Ocr::Ocr()=default;
Ocr::~Ocr()=default;
void Ocr::resetState(){
    if(gpu)gpu->resetBatches();
    clearSequence();
}
void Ocr::clearSequence(){
    clearTitle();
    failures={};
    lastUi=false;
    inferenceMs=0;
    reused=0;
    notice.clear();
}
void Ocr::fallback(){
    gpu.reset();clearTitle();tier.clear();adapter=L"Windows OCR (CPU)";
    notice=L"OCR 엔진 오류 · Windows OCR 사용 중";
}
void Ocr::prepare(const Str& backend,const Path& directory,const Str& model,Cancel cancelled){
    if(cancelled())return;
    requested=backend;requestedModel=model;gpu.reset();clearSequence();tier.clear();engine=nullptr;
    adapter=L"Windows OCR (CPU)";
    if(backend!=L"winrt"){
        auto initialized=attempt([&]{
            gpu=std::make_unique<OcrGpu>(directory);
            adapter=gpu->start(backend,directory,model,tier,cancelled);
        });
        if(cancelled()){gpu.reset();requested.clear();requestedModel.clear();tier.clear();return;}
        if(!initialized){
            diag::warn(L"ocr",L"Initialization failed, falling back to WinRT: {}",diag::detail(initialized.error().message));
            fallback();return;
        }
    }
    diag::info(L"ocr",L"Selected adapter={} model={}",adapter,tier.empty()?L"WinRT ja":tier.c_str());
    notice=L"OCR 준비됨 · "+shortName(adapter);
    if(!tier.empty())notice+=L" ("+tier+L")";
}
Blocks Ocr::battleCrop(const Frame& f,Rect r){
    lastUi=true;
    auto& failure=failures[1];
    require(!gpu || Clock::now()>=failure.retry,"Battle OCR waiting for retry");
    Blocks rows;
    if(gpu){
        auto result=attempt([&]{return gpu->read(f,r,false,*this,true);});
        if(!result){
            auto& error=result.error().message;
            ocr_detail::checkpoint();
            diag::warn(L"ocr",L"Battle crop failed: {}",diag::detail(error));
            if(failure.failed(Clock::now(),gpuDeviceLost(error)))fallback();
            throw std::runtime_error(utf(error));
        }
        failure={};
        rows=std::move(*result);
    }else rows=read(f,r,false,false);
    for(auto& row:rows){
        row.kind=BlockKind::Ui;
        repair(row.ja,true);
        row.singleLine=row.clipped=true;
    }
    normalizeGlossary(rows);
    return rows;
}

Blocks Ocr::scanGpu(const Frame& f,Rect view,const RecognitionConfig& cfg,bool ui,bool skills,NarrationScan mode){
    if(ui)return scanGpuUi(*gpu,*this,f,view,skills);
    if(f.speechPanel(view).w)return {};
    auto speaker=cfg.regions[0].pixels(view),dialogue=cfg.regions[1].pixels(view);
    auto band=cfg.subtitles?dialogue:united(speaker,dialogue);
    bool cinematic=cfg.cinematic && !cfg.subtitles && f.cinema(view);
    if(cinematic)band=cinematicBand(f,view,band);
    auto plate=cfg.subtitles?Rect{}:speakerCrop(f,view,speaker);
    const bool extended=plate.w>speaker.w;
    if(extended)speaker=plate;
    auto rows=gpu->story(f,band,*this,cfg.subtitles,cfg.subtitles?Rect{}:speaker);
    if(cfg.subtitles && f.film(view) && !f.movie(view))
        recoverFilmLine(f,band,rows,[&](const Frame& mask){return gpu->story(mask,mask.rect(),*this,false);});
    if(!cfg.subtitles){
        gpu->recoverRubyBase(f,band,rows,*this,speaker);
        // A long plate extends beyond the configured short-name ROI.
        // Re-read inside the two stars before any character-level cleanup.
        if(extended){
            auto cropped=gpu->story(f,plate,*this,false,plate);
            if(!cropped.empty()){
                std::erase_if(rows,[&](const Block& row){return inside(row.box,speaker);});
                rows.insert(rows.begin(),cropped.begin(),cropped.end());
            }
        }
    }
    std::optional<Block> name,body;
    if(!cfg.subtitles && !cinematic)
        recoverStoryHead(f,view,dialogue,rows,[&](const Frame& frame,Rect roi){return gpu->story(frame,roi,*this,false);});
    if(!selectStory(f,view,cfg,speaker,rows,name,body))return {};
    if(body && !cfg.subtitles && unclosedDialogue(body->ja) && body->lines.size()>=2){
        // The narrow recognizer sometimes loses the end of a long second line.
        for(const auto& row:gpu->story(f,band,*this,true,speaker))
            if(completeDialogueTail(*body,row))break;
    }
    // A short reaction (e.g. あ…) can disappear in the wide detector pass.
    if (!body && name && !cfg.subtitles && dialogue.w > view.w/3) {
        int width = view.w * 3 / 10;
        Rect tight{dialogue.x+(dialogue.w-width)/2, dialogue.y, width, dialogue.h};
        for (auto& row : gpu->story(f,tight,*this,false,speaker)) {
            if (!japanese(row.ja) || row.box.h<view.h/60 || row.box.h>view.h/12 ||
                floorLabel(row.ja,row.box,view) || row.ja==L"次へ" || row.ja==L"閉じる") continue;
            if (body) joinStory(*body,row);
            else body=row;
        }
    }
    Blocks result;
    if(cfg.choices){
        auto choices=cfg.regions[2].pixels(view);
        for(auto& row:gpu->read(f,choices,false,*this)){
            if(!uiLabel(row.ja) || (body && body->ja.contains(row.ja)) || (name && name->ja==row.ja))continue;
            row.kind=BlockKind::Choice;result.push_back(std::move(row));
        }
        if(result.size()<2)result.clear();
    }
    auto appendTitle=[&](bool requireEpisode){
        if(!cfg.episode)return;
        auto box=cfg.regions[3].pixels(view);
        appendHeading(f,box,requireEpisode,result,[&]{
            auto headings=gpu->read(f,box,false,*this);
            auto invalid=[&](const Block& row){
                return !uiLabel(row.ja) || row.box.h<view.h/85 || row.box.h>view.h/20;
            };
            std::erase_if(headings,invalid);
            for(auto& row:headings){
                row.kind=BlockKind::EpisodeTitle;
                constexpr std::wstring_view token=L"Episode";
                auto marker=row.ja.find(token);
                if(marker==Str::npos || numberedEpisode(row.ja) ||
                   marker+token.size()+1!=row.ja.size() || iswalnum(row.ja.back()))continue;
                // A bracket-like final glyph may be a misread digit.
                auto r=row.box;
                int pad=r.h/4;
                auto matches=[&](Block& retry){
                    repairEpisode(retry.ja);
                    return numberedEpisode(retry.ja) &&
                           trim(retry.ja.substr(0,retry.ja.find(token)))==trim(row.ja.substr(0,marker));
                };
                // A lone lower baseline can also mean the upper one was
                // missed. Keep the full title height on the wide retry.
                if(headings.size()==1 && r.y-box.y>=r.h*2/3){
                    auto full=box;
                    full.w=std::min(box.right(),r.right()+pad)-box.x;
                    auto pair=gpu->wideProbe(f,full,*this);
                    std::erase_if(pair,invalid);
                    if(pair.size()==2 && matches(pair.back()) && inside(pair.back().box,r)){
                        for(auto& line:pair)line.kind=BlockKind::EpisodeTitle;
                        return pair;
                    }
                }
                int x=std::max(box.x,r.x-pad),y=std::max(box.y,r.y-pad);
                Rect band{x,y,std::min(box.right(),r.right()+pad)-x,std::min(box.bottom(),r.bottom()+pad)-y};
                for(auto& retry:gpu->read(f,band,false,*this)){
                    if(!matches(retry))continue;
                    row.ja=std::move(retry.ja);
                    break;
                }
            }
            return headings;
        });
    };
    auto recoverSpeaker=[&]{
        // Resolve known cast variants before starting a redundant OCR batch.
        if (name && !knownUiTerm(name->ja)) {
            Blocks corrected{*name};
            normalizeGlossary(corrected);
            if (knownUiTerm(corrected.front().ja)) name->ja=std::move(corrected.front().ja);
        }
        // A pale uniform can defeat the first detector. Re-read just the plate
        // with the near-white lettering isolated; do not replace known names.
        if(!cfg.subtitles && (!name || (japanese(name->ja) && !knownUiTerm(name->ja)))){
            OwnedFrame plate(speaker.w,speaker.h);
            for(int y=0;y<speaker.h;++y)for(int x=0;x<speaker.w;++x){
                auto px=f.pixels()[size_t(y+speaker.y)*f.w+speaker.x+x];
                auto value=std::clamp((luminance(px)-172)*4,0,255);
                plate.data[size_t(y)*speaker.w+x]=0xff000000u|UINT32(value)*0x010101u;
            }
            for(auto& line:gpu->read(plate,plate.rect(),false,*this)){
                auto& r=line.box;
                repairSpeaker(line.ja);
                if((!knownUiTerm(line.ja) && line.ja!=L"A-Q") || r.h<view.h/60 || abs(2*r.x+r.w-speaker.w)>speaker.w/3)continue;
                line.kind=BlockKind::Speaker;
                r.x+=speaker.x;r.y+=speaker.y;
                int width=fittedGlyphWidth(line.ja,r.h,85,r.w);
                r.x=speaker.x+(speaker.w-width)/2;r.w=width;line.lines={r};
                name=std::move(line);
                break;
            }
        }
    };
    if(!body){
        if(!cfg.subtitles && storyKeys(f,view) && f.hasAdvanceDiamond(view,cinematic)){
            recoverSpeaker();
            if(name){
                result.insert(result.begin(),std::move(*name));
                appendTitle(false);
                return result;
            }
        }
        if(result.empty() && !name && !cfg.subtitles && allowNarration(mode,f,view))
            result=readNarration(f,view,[&](const Frame& frame,Rect r){return gpu->story(frame,r,*this);});
        if(storyKeys(f,view))appendTitle(true);
        return result;
    }
    recoverSpeaker();
    if(!name && !cinematic && !cfg.subtitles && body->lines.size()==1 && !storyKeys(f,view) &&
       body->ja.find_first_of(L"。、！？」…!?")==Str::npos)return result;
    if(name)result.insert(result.begin(),std::move(*name));
    result.insert(result.begin()+(name?1:0),std::move(*body));
    appendTitle(false);
    return result;
}
}
