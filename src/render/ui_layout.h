#pragma once
#include "config.h"
#include "hud_geometry.h"
#include "render.h"

namespace md {
inline TextStyle captionStyle(const Block& b,const Frame& f,Rect v,const Config& cfg,bool banner=false){
    if(b.kind==BlockKind::Speaker)return TextStyle::Speaker;
    if(b.singleLine)return TextStyle::SingleLine;
    if(b.kind==BlockKind::Dialogue){
        if(cfg.subtitles || b.narration || f.cinema(v))return TextStyle::Centered;
        return TextStyle::Dialogue;
    }
    if(b.leading)return TextStyle::Leading;
    return b.kind==BlockKind::EpisodeTitle || (!banner && b.lines.size()>1)?TextStyle::Leading:TextStyle::Ui;
}
}
