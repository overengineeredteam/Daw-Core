#include "daw/core/tempo_map.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace daw::core {
namespace {

// Microseconds are stored per quarter note, so ticks must be scaled by PPQ before they
// can be turned into seconds.
constexpr long double kMicrosecondsPerSecond = 1000000.0L;

long double secondsPerTick(int microsecondsPerQuarter) {
    return static_cast<long double>(microsecondsPerQuarter) /
           (static_cast<long double>(kProjectPpq) * kMicrosecondsPerSecond);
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
    long double startSeconds = 0.0L;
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
            const long double micros =
                static_cast<long double>(event.tick - previousTick) *
                static_cast<long double>(previousMicroseconds);
            startSeconds += micros / (static_cast<long double>(kProjectPpq) * kMicrosecondsPerSecond);
        }
        segments_.push_back(Segment{event.tick, event.microsecondsPerQuarter, startSeconds});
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

long double TempoMap::secondsAt(Tick tick) const {
    const Tick clamped = tick < 0 ? 0 : tick;
    const Segment& segment = segmentAt(clamped);
    const long double micros =
        static_cast<long double>(clamped - segment.tick) *
        static_cast<long double>(segment.microsecondsPerQuarter);
    return segment.startSeconds +
           micros / (static_cast<long double>(kProjectPpq) * kMicrosecondsPerSecond);
}

double TempoMap::secondsForTick(Tick tick) const {
    return static_cast<double>(secondsAt(tick));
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
    const long double frames = secondsAt(tick) * static_cast<long double>(sampleRate);
    return static_cast<Frame>(std::llround(frames));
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
