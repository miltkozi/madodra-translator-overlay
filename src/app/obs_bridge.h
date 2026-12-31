#pragma once
#include <atomic>
#include <memory>

namespace md {
struct Frame;
struct OwnedFrame;
struct Damage;
bool validObsPort(unsigned port,unsigned managedPort) noexcept;

// start/stop are serialized by the desktop owner. Publication never waits for I/O.
class ObsBridge {
    struct Server;
    std::atomic<std::shared_ptr<Server>> server;
    std::atomic_uint boundPort{};
public:
    ~ObsBridge(){stop();}
    bool start(unsigned port,unsigned managedPort=18082) noexcept;
    void stop() noexcept;
    unsigned port() const noexcept{return boundPort.load();}
    bool active() const noexcept{return port()!=0;}
    void publish(const Frame&,const Damage&) noexcept;
    void publishSnapshot(OwnedFrame&&) noexcept;
    void clear() noexcept;
};
}
