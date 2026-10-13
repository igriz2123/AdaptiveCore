#include "ArrivalScheduler.h"
#include <algorithm>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

struct ArrivalScheduler::Impl {
    std::chrono::microseconds spin;
    std::int64_t busy_ns = 0;
    std::int64_t sleep_ns = 0;
#ifdef _WIN32
    HANDLE timer = nullptr;
#endif
};
ArrivalScheduler::ArrivalScheduler(std::chrono::microseconds spin) : impl_(std::make_unique<Impl>()) {
    if (spin.count() < 0 || spin.count() > 1000) throw std::invalid_argument("Spin window must be 0..1000 us");
    impl_->spin = spin;
#ifdef _WIN32
    impl_->timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS); // HIGH_RESOLUTION, Win10 1803+
#endif
}
ArrivalScheduler::~ArrivalScheduler() {
#ifdef _WIN32
    if (impl_->timer) CloseHandle(impl_->timer);
#endif
}
void ArrivalScheduler::wait_until(std::chrono::steady_clock::time_point deadline, const std::atomic<bool>* stop) {
    using Clock = std::chrono::steady_clock;
    const auto sleep_end = deadline - impl_->spin;
    while (true) {
        if (stop && stop->load()) return;
        const auto now = Clock::now();
        if (now >= deadline) return;
        if (now < sleep_end) {
            const auto chunk_end = std::min(sleep_end, now + std::chrono::milliseconds(50));
#ifdef _WIN32
        if (impl_->timer) {
            const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(chunk_end - now).count();
            LARGE_INTEGER due{};
            due.QuadPart = -((remaining + 99) / 100); // Relative 100 ns units, round upward.
            if (!SetWaitableTimer(impl_->timer, &due, 0, nullptr, nullptr, FALSE) ||
                WaitForSingleObject(impl_->timer, INFINITE) != WAIT_OBJECT_0)
                throw std::runtime_error("Windows scheduled-arrival timer failed");
        } else
#endif
            std::this_thread::sleep_until(chunk_end);
            impl_->sleep_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - now).count();
        } else {
            const auto started = now;
            while (Clock::now() < deadline && (!stop || !stop->load())) { /* Explicit bounded near-deadline busy wait. */ }
            impl_->busy_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started).count();
            return;
        }
    }
}
std::string ArrivalScheduler::mechanism() const {
#ifdef _WIN32
    if (impl_->timer) return "WindowsHighResolutionWaitableTimer";
#endif
    return "SteadyClockSleepUntilFallback";
}
std::int64_t ArrivalScheduler::spin_ns() const { return impl_->busy_ns; }
std::int64_t ArrivalScheduler::sleep_section_ns() const { return impl_->sleep_ns; }
