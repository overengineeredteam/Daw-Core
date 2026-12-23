#include "test_framework.hpp"

#include "daw/core/tempo_map.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace daw::core;
using namespace daw::test;

namespace {

bool near(double actual, double expected, double tolerance = 1e-9) {
    return std::fabs(actual - expected) <= tolerance;
}

template <typename Fn>
bool throwsInvalidArgument(Fn&& fn) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

}  // namespace

TEST_CASE(tempoMap120BpmConversions) {
    const TempoMap map(std::vector<TempoEvent>{{0, 500000}});
    CHECK(near(map.secondsForTick(0), 0.0));
    CHECK(near(map.secondsForTick(1920), 1.0));
    CHECK(near(map.secondsForTick(960), 0.5));
    CHECK(map.framesForTick(1920, 48000) == 48000);
    CHECK(map.framesForTick(0, 48000) == 0);
    CHECK(near(map.framesPerTick(0, 48000), 25.0));
    CHECK(near(map.framesPerTick(1920, 48000), 25.0));
    CHECK(map.tickForSeconds(1.0) == 1920);
    CHECK(std::llabs(map.tickForSeconds(1.0) - 1920) <= 1);
    CHECK(map.tickForSeconds(0.0) == 0);
}

TEST_CASE(tempoMapMultiSegmentSecondsAndFrames) {
    const TempoMap map(std::vector<TempoEvent>{{0, 500000}, {960, 1000000}});
    CHECK(near(map.secondsForTick(0), 0.0));
    CHECK(near(map.secondsForTick(960), 0.5));
    CHECK(near(map.secondsForTick(1920), 1.5));
    CHECK(map.framesForTick(960, 48000) == 24000);
    CHECK(map.framesForTick(1920, 48000) == 72000);
    CHECK(near(map.framesPerTick(959, 48000), 25.0));
    CHECK(near(map.framesPerTick(960, 48000), 50.0));
    CHECK(near(map.framesPerTick(1920, 48000), 50.0));
}

TEST_CASE(tempoMapTickForSecondsSegmentsAndExtrapolation) {
    const TempoMap map(std::vector<TempoEvent>{{0, 500000}, {960, 1000000}});
    CHECK(map.tickForSeconds(0.0) == 0);
    CHECK(map.tickForSeconds(0.5) == 960);
    CHECK(map.tickForSeconds(1.0) == 1440);
    CHECK(map.tickForSeconds(1.5) == 1920);
    CHECK(map.tickForSeconds(-1.0) == 0);
    CHECK(map.tickForSeconds(std::numeric_limits<double>::quiet_NaN()) == 0);
    // Past the last tempo event, extrapolation keeps the last segment's 1000000 us/quarter.
    CHECK(map.tickForSeconds(2.5) == 2880);
    CHECK(map.tickForSeconds(3.0) == 3360);
    CHECK(near(map.secondsForTick(map.tickForSeconds(2.5)), 2.5));
}

TEST_CASE(tempoMapOutOfRangeTicks) {
    const TempoMap map(std::vector<TempoEvent>{{0, 500000}, {960, 1000000}});
    CHECK(near(map.secondsForTick(-1920), 0.0));
    CHECK(map.framesForTick(-960, 48000) == 0);
    CHECK(near(map.framesPerTick(-10, 48000), 25.0));
    CHECK(map.secondsForTick(-1) == map.secondsForTick(0));

    CHECK(near(map.secondsForTick(2880), 2.5));
    CHECK(map.framesForTick(2880, 48000) == 120000);
    CHECK(near(map.framesPerTick(2880, 48000), 50.0));
    CHECK(near(map.framesPerTick(kMaxTick, 48000), 50.0));
}

TEST_CASE(tempoMapRoundTripWithinOneTick) {
    const TempoMap map(std::vector<TempoEvent>{{0, 500000}, {960, 750000}, {2400, 1000000}});
    const Tick ticks[] = {
        0, 1, 480, 959, 960, 961, 1440, 2399, 2400, 2401, 2880, 9600, 19200, kMaxTick,
    };
    for (const Tick tick : ticks) {
        const Tick roundTripped = map.tickForSeconds(map.secondsForTick(tick));
        CHECK(std::llabs(roundTripped - tick) <= 1);
    }
}

TEST_CASE(tempoMapFramesForTickRoundsHalfAwayFromZero) {
    // 1000000 us/quarter at 44100 Hz gives 45.9375 frames per tick; 8 ticks is exactly 367.5.
    const TempoMap map(std::vector<TempoEvent>{{0, 1000000}});
    CHECK(map.framesForTick(1, 44100) == 46);
    CHECK(map.framesForTick(8, 44100) == 368);
    CHECK(near(map.framesPerTick(0, 44100), 45.9375));

    // 333333 us/quarter at 48000 Hz: rounding must match llround of the exact value.
    const TempoMap odd(std::vector<TempoEvent>{{0, 333333}});
    for (const Tick tick : {1, 2, 3, 7, 13, 100, 1000}) {
        const long double exact =
            static_cast<long double>(tick) * static_cast<long double>(333333) *
            static_cast<long double>(48000) /
            (static_cast<long double>(kProjectPpq) * 1000000.0L);
        CHECK(odd.framesForTick(tick, 48000) ==
              static_cast<Frame>(std::llround(exact)));
    }
}

TEST_CASE(tempoMapFramesForTickDoesNotAccumulateSegmentRounding) {
    // Each segment's frame count is fractional at 44100 Hz; rounding the total elapsed
    // time must not drift from the exact value.
    const TempoMap map(std::vector<TempoEvent>{{0, 333333}, {1, 333333}, {2, 333333}, {3, 333333}});
    const long double exact =
        4.0L * static_cast<long double>(333333) * static_cast<long double>(44100) /
        (static_cast<long double>(kProjectPpq) * 1000000.0L);
    CHECK(map.framesForTick(4, 44100) == static_cast<Frame>(std::llround(exact)));
}

TEST_CASE(tempoMapEmptyAndSingleTempo) {
    const Project project;
    const TempoMap empty;
    CHECK(near(empty.secondsForTick(1920), 1.0));
    CHECK(empty.framesForTick(1920, 48000) == 48000);
    CHECK(near(empty.framesPerTick(0, 48000), 25.0));
    CHECK(empty.tickForSeconds(1.0) == 1920);

    const TempoMap fromProject(project.tempoMap);
    CHECK(fromProject.framesForTick(1920, 48000) == 48000);
    CHECK(near(fromProject.secondsForTick(1920), 1.0));

    const TempoMap slow(std::vector<TempoEvent>{{0, 1000000}});
    CHECK(near(slow.secondsForTick(960), 1.0));
    CHECK(near(slow.framesPerTick(0, 48000), 50.0));
    CHECK(slow.tickForSeconds(1.0) == 960);
}

TEST_CASE(tempoMapRejectsInvalidInput) {
    const auto reject = [](std::initializer_list<TempoEvent> events) {
        return throwsInvalidArgument([&] { (void)TempoMap(std::vector<TempoEvent>(events)); });
    };
    CHECK(reject({{960, 500000}}));
    CHECK(reject({{0, 500000}, {480, 500000}, {480, 400000}}));
    CHECK(reject({{0, 500000}, {960, 400000}, {480, 300000}}));
    CHECK(reject({{-1, 500000}}));
    CHECK(reject({{0, 0}}));
    CHECK(reject({{0, 0x1000000}}));

    const TempoMap map(std::vector<TempoEvent>{{0, 500000}});
    CHECK(throwsInvalidArgument([&] { map.framesForTick(0, 0); }));
    CHECK(throwsInvalidArgument([&] { map.framesForTick(0, -48000); }));
    CHECK(throwsInvalidArgument([&] { map.framesPerTick(0, 0); }));
    CHECK(throwsInvalidArgument([&] { map.framesPerTick(0, -1); }));
}
