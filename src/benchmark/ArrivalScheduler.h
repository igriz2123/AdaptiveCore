#pragma once
#include <chrono>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

class ArrivalScheduler {
public:
    explicit ArrivalScheduler(std::chrono::microseconds spin_window);
    ~ArrivalScheduler();
    ArrivalScheduler(const ArrivalScheduler&) = delete;
    ArrivalScheduler& operator=(const ArrivalScheduler&) = delete;
    void wait_until(std::chrono::steady_clock::time_point deadline, const std::atomic<bool>* stop = nullptr);
    std::string mechanism() const;
    std::int64_t spin_ns() const;
    std::int64_t sleep_section_ns() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
