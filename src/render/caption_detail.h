#pragma once
#include "refresh_layer.h"
#include "scene_router.h"
#include "ui_layout.h"

#include "erase.h"

namespace md {
void compositeOverRect(OwnedFrame&,RasterView,Rect);
bool drawTextBlocks(TextRaster&,const Frame&,const Blocks&,const Config&,const EraseEnv&,
                    const std::vector<CaptionInk>&,std::span<RefreshLayer::Patch>,std::span<const Block> obstacles={});
Rect leadingLayout(const Frame&,Rect view,const Block&,const RefreshLayer::LeadingLayout&);
void refitCaption(TextRaster&,RefreshLayer::Patch&,Rect,const Block&,const Config&);
}
