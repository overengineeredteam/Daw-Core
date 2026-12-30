#pragma once

#include <atomic>
#include <cstddef>

namespace daw::test {

// Shared allocation-count hook for the daw_tests binary. The single definition of the
// global operator new and of these counters lives in tests/engine/click_track_test.cpp
// (one binary can only define global operator new once); other test files include this
// header to assert allocation-free audio-thread paths against the same counters.
extern std::atomic<std::size_t> gAllocations;
extern std::atomic<bool> gCountAllocations;

inline std::size_t allocationCount() noexcept {
    return gAllocations.load(std::memory_order_relaxed);
}

inline void setCountAllocations(bool enabled) noexcept {
    gCountAllocations.store(enabled, std::memory_order_relaxed);
}

inline void resetAllocationCount() noexcept {
    gAllocations.store(0, std::memory_order_relaxed);
}

// Allocation-failure injection for the same global operator new. Disabled by default;
// while enabled, `gAllocationsUntilFailure` successful allocations are allowed and the
// next one clears the switch before throwing std::bad_alloc (so allocations on the
// unwinding path cannot throw again). Defined in tests/engine/click_track_test.cpp.
extern std::atomic<std::size_t> gAllocationsUntilFailure;
extern std::atomic<bool> gFailAllocations;

inline void failAllocationsAfter(std::size_t allowed) noexcept {
    gAllocationsUntilFailure.store(allowed, std::memory_order_relaxed);
    gFailAllocations.store(true, std::memory_order_relaxed);
}

inline void clearAllocationFailure() noexcept {
    gFailAllocations.store(false, std::memory_order_relaxed);
    gAllocationsUntilFailure.store(0, std::memory_order_relaxed);
}

}  // namespace daw::test
