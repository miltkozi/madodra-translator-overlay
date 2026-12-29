#pragma once
#include "frame.h"

namespace md {
using Fixture = std::shared_ptr<const Frame>;

// Caller-thread cache. Keep the owner alive when binding a reference to its pixels.
Fixture fixtureFrame(const Path&);
Fixture replayFixture(const Path&);
void clearFixtures();

// Jobs never touch TestSuite, logs, OCR, or shared rendering state.
void parallelFor(int first,int end,const std::function<void(int)>& job);

class ReplayFrames {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    ReplayFrames(Str phase,size_t expected);
    ~ReplayFrames();
    ReplayFrames(const ReplayFrames&)=delete;
    void sequence(std::vector<Path> files);
    Fixture next();
    Fixture get(const Path&);
    void report() const;
};

// Reuse a single integral image only while the source is immutable.
class AreaScaler {
    struct Pixel { uint32_t b,g,r; };
    const Frame& source;
    std::vector<Pixel> sums;
public:
    explicit AreaScaler(const Frame&);
    Frame scale(int width,int height=0) const;
};
Frame scaled6(const Frame&,int width,int height=0);
void reportScaleParity();
}
