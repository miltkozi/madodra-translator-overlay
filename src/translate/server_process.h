#pragma once
#include "result.h"

namespace md {
PROCESS_INFORMATION spawnServer(const Path& exe,Str& command,const Path& directory,
                                wchar_t* environment,std::wstring_view summary,const Cancel& stop={});
}
