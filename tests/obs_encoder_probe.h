#pragma once
#ifndef MADODRA_TEST_BUILD
#error The OBS encoder probe is only available to MadodraTests
#endif
#include <chrono>
#include <memory>
#include <semaphore>
#include <stop_token>

namespace md {
// Attach to one publication on the calling thread. The snapshot owns the
// rendezvous until encoding ends, even if the test unwinds before stop().
struct ObsEncoderProbe {
    static inline thread_local std::shared_ptr<ObsEncoderProbe> next;
    std::binary_semaphore entered{0},finished{0};
    std::counting_semaphore<2> resume{0};
    bool released=false,stopped=false,aborted=false;

    void pause(std::stop_token stop){
        std::stop_callback wake(stop,[this]{resume.release();});
        entered.release();
        released=resume.try_acquire_for(std::chrono::seconds(10));
        stopped=stop.stop_requested();
    }
};
}
