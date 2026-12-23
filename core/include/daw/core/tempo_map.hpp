#pragma once

#include "daw/core/document.hpp"

#include <cstdint>
#include <vector>

namespace daw::core {

// Piecewise-constant tempo conversion between ticks, seconds and audio frames
// (docs/requirements.md v0.2.0 FR-6; docs/decisions/0001-model-v2-decisions.md decision 4).
//
// Each TempoEvent holds from its tick until the next event; ticks < 0 clamp to tick 0 and
// ticks past the last event extrapolate at the last tempo. An empty map means the default
// 500000 microseconds per quarter at tick 0, matching the importer's missing-tempo rule.
// Throws std::invalid_argument if the first event is not at tick 0, ticks are not strictly
// ascending, or microsecondsPerQuarter is outside 1..0xFFFFFF
// (docs/requirements.md v0.1.0 FR-3 tempo range, carried into v2 timeline).
//
// framesForTick and tickForSeconds round half away from zero with std::llround.
// framesForTick rounds the exact elapsed time at the requested tick, not a sum of rounded
// per-segment frames, so rounding error never accumulates across tempo changes.
// tickForSeconds maps negative and NaN seconds to tick 0; finite seconds beyond the last
// tempo event extrapolate at the last tempo. Infinite input is not supported.
// framesForTick and framesPerTick throw std::invalid_argument when sampleRate <= 0.
class TempoMap {
public:
    explicit TempoMap(std::vector<TempoEvent> events = {});

    double secondsForTick(Tick tick) const;
    Tick tickForSeconds(double seconds) const;
    Frame framesForTick(Tick tick, int sampleRate) const;
    // Frames per tick under the tempo segment that contains tick; not cumulative.
    double framesPerTick(Tick tick, int sampleRate) const;

private:
    struct Segment;

    long double secondsAt(Tick tick) const;
    const Segment& segmentAt(Tick tick) const;

    struct Segment {
        Tick tick = 0;
        int microsecondsPerQuarter = 500000;
        long double startSeconds = 0.0L;
    };

    std::vector<Segment> segments_;
};

}  // namespace daw::core
