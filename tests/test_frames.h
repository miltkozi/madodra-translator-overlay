#pragma once
#include "frame.h"

namespace md {
using Fixture = std::shared_ptr<const OwnedFrame>;

// Thread-safe cache. Keep the owner alive when binding a reference to its pixels.
Fixture fixtureFrame(const Path&);
Fixture load8(int id,std::wstring_view prefix={});
Fixture replayFixture(const Path&);
void clearFixtures();
void overlapSuites(size_t count,const std::function<void(size_t)>& run,const std::function<void()>& foreground);

// Jobs never touch TestSuite, logs, OCR, or shared rendering state.
void parallelFor(int first,int end,const std::function<void(int)>& job);

class ReplayFrames {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    ReplayFrames(Str phase,size_t expected);
    // Ordered, variable-size read-ahead. No retention or native-size constraint.
    explicit ReplayFrames(std::vector<Path> files);
    template<class File> ReplayFrames(int first,int end,File path):ReplayFrames([&]{
        std::vector<Path> files;
        for(int i=first;i<end;++i)files.emplace_back(path(i));
        return files;
    }()){}
    Fixture map320(const Fixture& native);
    ~ReplayFrames();
    ReplayFrames(const ReplayFrames&)=delete;
    void sequence(std::vector<Path> files);
    Fixture next();
    Fixture get(const Path&);
    Str report() const;
};

// Reuse a single integral image only while the source is immutable.
class AreaScaler {
    struct Pixel { uint32_t b,g,r; };
    const Frame& source;
    std::vector<Pixel> sums;
public:
    explicit AreaScaler(const Frame&);
    OwnedFrame scale(int width,int height=0) const;
    void heights(int first,int last,const std::function<void(const Frame&)>& inspect) const;
};
OwnedFrame scaled6(const Frame&,int width,int height=0);
void reportScaleParity();
}
