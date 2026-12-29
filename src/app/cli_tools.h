#pragma once
#include "config.h"
namespace md {
void applyLocalOverride(Config&,const std::optional<Str>& endpoint,std::optional<unsigned> port);
int previewKind(double value);
std::map<Str,UINT64> videoMemory();
}
