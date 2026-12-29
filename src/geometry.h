#pragma once
#include "result.h"

namespace md {
struct Rect{
    int x{},y{},w{},h{};
    bool operator==(const Rect&) const=default;
    int right() const{return x+w;}
    int bottom() const{return y+h;}
    RECT native() const{return {x,y,right(),bottom()};}
};
Rect viewport(int,int);
struct Roi{
    double x,y,w,h;
    Rect pixels(Rect view) const;
    static Roi ratio(Rect,Rect);
    JsonObject json() const;
};
}
