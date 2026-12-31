#include "daw/core/tempo_map.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace daw::core {
namespace {

constexpr long double kMicrosecondsPerSecond = 1000000.0L;

// Elapsed time in "microsecond * tick" units: one tick at microsecondsPerQuarter us
// contributes us units, so the exact elapsed time is U / (kProjectPpq * 1e6) seconds.
// kMaxTick * 0xFFFFFF fits well below 2^52, so a uint64_t holds every U exactly and
// double(U) is exact as well (docs/data-models.md 17.10).
constexpr std::uint64_t kUnitsPerSecond =
    static_cast<std::uint64_t>(kProjectPpq) * 1000000ULL;

long double secondsPerTick(int microsecondsPerQuarter) {
    return static_cast<long double>(microsecondsPerQuarter) /
           (static_cast<long double>(kProjectPpq) * kMicrosecondsPerSecond);
}

// Ticks below 0 read as 0 and ticks past kMaxTick clamp to kMaxTick so U never overflows
// (docs/data-models.md 17.10).
constexpr Tick clampTick(Tick tick) {
    if (tick < 0) return 0;
    if (tick > kMaxTick) return kMaxTick;
    return tick;
}

}  // namespace

TempoMap::TempoMap(std::vector<TempoEvent> events) {
    if (events.empty()) {
        events.push_back(TempoEvent{0, 500000});
    }
    if (events.front().tick != 0) {
        throw std::invalid_argument("TempoMap: first tempo event must be at tick 0");
    }

    segments_.reserve(events.size());
    Tick previousTick = 0;
    int previousMicroseconds = events.front().microsecondsPerQuarter;
    std::uint64_t startUnits = 0;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const TempoEvent& event = events[i];
        if (event.tick < 0) {
            throw std::invalid_argument("TempoMap: tempo event tick must not be negative");
        }
        if (i > 0 && event.tick <= previousTick) {
            throw std::invalid_argument("TempoMap: tempo events must be strictly ascending by tick");
        }
        if (event.microsecondsPerQuarter < 1 || event.microsecondsPerQuarter > 0xFFFFFF) {
            throw std::invalid_argument("TempoMap: microsecondsPerQuarter out of range");
        }
        if (i > 0) {
            // A tick distance may be at most kMaxTick, so this product stays below 2^52.
            startUnits += static_cast<std::uint64_t>(event.tick - previousTick) *
                          static_cast<std::uint64_t>(previousMicroseconds);
        }
        const long double startSeconds =
            static_cast<long double>(startUnits) / static_cast<long double>(kUnitsPerSecond);
        segments_.push_back(
            Segment{event.tick, event.microsecondsPerQuarter, startUnits, startSeconds});
        previousTick = event.tick;
        previousMicroseconds = event.microsecondsPerQuarter;
    }
}

const TempoMap::Segment& TempoMap::segmentAt(Tick tick) const {
    const Tick clamped = tick < 0 ? 0 : tick;
    const auto it = std::upper_bound(
        segments_.begin(), segments_.end(), clamped,
        [](Tick value, const Segment& segment) { return value < segment.tick; });
    return *(it - 1);
}

std::uint64_t TempoMap::elapsedUnitsAt(Tick tick) const {
    const Tick clamped = clampTick(tick);
    const Segment& segment = segmentAt(clamped);
    return segment.startUnits +
           static_cast<std::uint64_t>(clamped - segment.tick) *
               static_cast<std::uint64_t>(segment.microsecondsPerQuarter);
}

double TempoMap::secondsForTick(Tick tick) const {
    // U < 2^52, so double(U) is exact and one IEEE division gives the correctly rounded
    // projection of U / D (at most 0.5 ULP).
    return static_cast<double>(elapsedUnitsAt(tick)) /
           static_cast<double>(kUnitsPerSecond);
}

Tick TempoMap::tickForSeconds(double seconds) const {
    // Written as !(> 0) so NaN also yields the clamped tick 0 instead of an undefined llround.
    if (!(seconds > 0.0)) {
        return 0;
    }
    const long double target = static_cast<long double>(seconds);
    const auto it = std::upper_bound(
        segments_.begin(), segments_.end(), target,
        [](long double value, const Segment& segment) { return value < segment.startSeconds; });
    const Segment& segment = *(it - 1);
    const long double ticks =
        static_cast<long double>(segment.tick) +
        (target - segment.startSeconds) / secondsPerTick(segment.microsecondsPerQuarter);
    return static_cast<Tick>(std::llround(ticks));
}

Frame TempoMap::framesForTick(Tick tick, int sampleRate) const {
    if (sampleRate <= 0) {
        throw std::invalid_argument("TempoMap: sampleRate must be positive");
    }
    const std::uint64_t units = elapsedUnitsAt(tick);
    // Exact rational rounding of (units * sampleRate) / kUnitsPerSecond, half away from
    // zero, using only 64-bit integers: units = wholeSeconds * D + remainder, so only the
    // remainder needs the round-half-up division. All intermediates stay below 2^62
    // (docs/data-models.md 17.10).
    const std::uint64_t rate = static_cast<std::uint64_t>(sampleRate);
    const std::uint64_t wholeSeconds = units / kUnitsPerSecond;
    const std::uint64_t remainder = units % kUnitsPerSecond;
    const std::uint64_t wholeFrames = wholeSeconds * rate;
    const std::uint64_t roundedFrames =
        (2ULL * remainder * rate + kUnitsPerSecond) / (2ULL * kUnitsPerSecond);
    return static_cast<Frame>(wholeFrames + roundedFrames);
}

double TempoMap::framesPerTick(Tick tick, int sampleRate) const {
    if (sampleRate <= 0) {
        throw std::invalid_argument("TempoMap: sampleRate must be positive");
    }
    const Segment& segment = segmentAt(tick);
    const long double frames =
        static_cast<long double>(sampleRate) * secondsPerTick(segment.microsecondsPerQuarter);
    return static_cast<double>(frames);
}

}  // namespace daw::core
