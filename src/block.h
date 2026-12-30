#pragma once
#include "geometry.h"

namespace md {
enum class BlockKind : uint8_t { Speaker = 0, Dialogue = 1, Choice = 2, Ui = 3, EpisodeTitle = 4 };
struct Block {
    BlockKind kind;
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
    int inkHeight=0; // Source glyphs excluding the detector's vertical padding.
    int eraseBottom=0; // Exclusive boundary above a protected progress rule.
};
using Blocks=std::vector<Block>;
}
