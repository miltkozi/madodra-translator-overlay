#pragma once
#include "result.h"

namespace md {
struct Point { int x{},y{}; };
struct Rect{
    int x{},y{},w{},h{};
    bool operator==(const Rect&) const=default;
    int right() const{return x+w;}
    int bottom() const{return y+h;}
};
struct Insets { int left{},top{},right{},bottom{}; };
// Zero aspect uses the complete safe area. Desktop callers retain 16:9.
Rect viewport(int width,int height,Insets insets={},double aspect=16./9);
inline int scaledInt(int value,int scale,int divisor){
    const int64_t n=int64_t(value)*scale;
    return int((n+(n<0?-divisor/2:divisor/2))/divisor);
}
struct Roi{
    double x,y,w,h;
    Rect pixels(Rect view) const;
    static Roi ratio(Rect,Rect);
};
}
