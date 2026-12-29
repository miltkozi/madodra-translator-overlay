#pragma once
#include "frame.h"

namespace md {
struct BannerPage {
    Frame::Hash heading{}, cards{};
    std::array<uint8_t, 28> scroll{};
    int bins=0;
    static BannerPage read(const Frame&, Rect);
    bool headingChanged(const BannerPage&) const;
    int scrollShift(const BannerPage&) const; // twice the signed thumb-center displacement
    bool scrollChanged(const BannerPage& next) const{return scrollShift(next)!=0;}
    bool contentChanged(const BannerPage&) const;
    bool changed(const BannerPage&) const;
    bool loading() const {
        return std::ranges::count(heading, uint8_t{240}) * 10 > int(heading.size()) * 9;
    }
};
}
