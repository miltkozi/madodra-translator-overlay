#pragma once
#include "config.h"
#include "block.h"
namespace md {
void applyLocalOverride(Config&,const std::optional<Str>& endpoint,std::optional<unsigned> port);
BlockKind previewKind(double value);
std::map<Str,UINT64> videoMemory();
}
