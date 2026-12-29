#pragma once
#include "result.h"

namespace md {
inline bool jp(wchar_t c){
    return (c>=0x3041&&c<=0x3096)||(c>=0x30a1&&c<=0x30fa)||(c>=0x3400&&c<=0x9fff)||(c>=0xff66&&c<=0xff9d);
}
}
