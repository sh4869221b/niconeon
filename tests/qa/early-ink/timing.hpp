#pragma once
#include <atomic>
#include <chrono>

// Test-only, one independent process per native pose. No text, font or image logging.
namespace EarlyClock {
using namespace std::chrono;
inline long long ns() {
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
struct Once {
    std::atomic<long long> first{0};
    std::atomic<int> count{0};
    void mark() {
        if (count.fetch_add(1) == 0)
            first.store(ns());
    }
};
inline Once request, start, sized, paint, publish, claim, handoff, cancelled, actual, rendered;
inline std::atomic<int> produced{0}, mismatch{0}, preempt{0};
} // namespace EarlyClock
