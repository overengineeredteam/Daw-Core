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

namespace {

constexpr std::uint64_t kTestUnitsPerSecond = 960ULL * 1000000ULL;  // D = ppq * 1e6

// Independent oracle: re-accumulates U straight from the event list (never calls TempoMap).
std::uint64_t oracleUnits(const std::vector<TempoEvent>& events, Tick tick) {
    std::size_t segment = 0;
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (events[i].tick <= tick) segment = i;
    }
    std::uint64_t units = 0;
    for (std::size_t i = 1; i <= segment; ++i) {
        units += static_cast<std::uint64_t>(events[i].tick - events[i - 1].tick) *
                 static_cast<std::uint64_t>(events[i - 1].microsecondsPerQuarter);
    }
    units += static_cast<std::uint64_t>(tick - events[segment].tick) *
             static_cast<std::uint64_t>(events[segment].microsecondsPerQuarter);
    return units;
}

// Direct oracle formula without q/r split: llround half away of U * sr / D equals
// (2*U*sr + D) / (2*D). Only valid while 2*U*sr fits in uint64: for U <= 9600*0xFFFFFF and
// sr <= 192000 that is about 6.2e16 < 2^64.
std::uint64_t directOracleFrames(std::uint64_t units, std::uint64_t sampleRate) {
    return (2ULL * units * sampleRate + kTestUnitsPerSecond) /
           (2ULL * kTestUnitsPerSecond);
}

// At kMaxTick 2*U*sr overflows 64 bits, so the test oracle splits U = q*D + r before the
// round-half-up division (kept in the test, independent of the implementation).
std::uint64_t splitOracleFrames(std::uint64_t units, std::uint64_t sampleRate) {
    const std::uint64_t q = units / kTestUnitsPerSecond;
    const std::uint64_t r = units % kTestUnitsPerSecond;
    return q * sampleRate + (2ULL * r * sampleRate + kTestUnitsPerSecond) /
                                (2ULL * kTestUnitsPerSecond);
}

bool withinOneUlp(double actual, double expected) {
    if (actual == expected) return true;
    const double below = std::nextafter(expected, -std::numeric_limits<double>::infinity());
    const double above = std::nextafter(expected, std::numeric_limits<double>::infinity());
    return actual == below || actual == above;
}

}  // namespace

TEST_CASE(tempoMapEquivalentSegmentsAreExactAtHalfFrame) {
    // 625000 us/quarter at 48000 Hz: 3082 ticks is exactly 96312.5 frames. The old long
    // double accumulation rounded the inserted-segment map down to 96312 (single segment:
    // 96313) once a same-tempo event was inserted at tick 960 (issue #128 item 10;
    // docs/data-models.md 17.10).
    const TempoMap single(std::vector<TempoEvent>{{0, 625000}});
    const TempoMap inserted(std::vector<TempoEvent>{{0, 625000}, {960, 625000}, {1440, 625000}});
    CHECK(single.framesForTick(3082, 48000) == 96313);
    CHECK(inserted.framesForTick(3082, 48000) == 96313);
    CHECK(single.framesForTick(3072, 48000) == 96000);
    CHECK(inserted.framesForTick(3072, 48000) == 96000);
    // The exact value at 3082 ticks is 96312.5, so half away from zero rounds up.
    CHECK(directOracleFrames(3082ULL * 625000ULL, 48000ULL) == 96313);
}

TEST_CASE(tempoMapEquivalentSegmentsMatchExactOracleOnGrid) {
    const int sampleRates[] = {8000, 16000, 22050, 44100, 48000, 96000, 192000};
    const int tempos[] = {333333, 500000, 625000, 1000000, 1000001,
                          250000, 750000, 400000, 600000};
    for (const int us : tempos) {
        const std::vector<TempoEvent> singleEvents{{0, us}};
        const std::vector<TempoEvent> splitEvents{{0, us}, {960, us}, {1440, us}};
        const TempoMap single(singleEvents);
        const TempoMap split(splitEvents);
        for (const int rate : sampleRates) {
            for (Tick tick = 0; tick <= 9600; ++tick) {
                const std::uint64_t units = oracleUnits(singleEvents, tick);
                const std::uint64_t expected =
                    directOracleFrames(units, static_cast<std::uint64_t>(rate));
                CHECK(single.framesForTick(tick, rate) == expected);
                CHECK(split.framesForTick(tick, rate) == expected);
                CHECK(single.framesForTick(tick, rate) == split.framesForTick(tick, rate));
                CHECK(single.secondsForTick(tick) == split.secondsForTick(tick));
                // The double projection is within 1 ULP of the exact U / D.
                const double exactSeconds =
                    static_cast<double>(static_cast<long double>(units) /
                                        static_cast<long double>(kTestUnitsPerSecond));
                CHECK(withinOneUlp(single.secondsForTick(tick), exactSeconds));
                // Same tempo in every segment: framesPerTick is identical too.
                CHECK(near(single.framesPerTick(tick, rate),
                           split.framesPerTick(tick, rate), 0.0));
            }
        }
    }
}

TEST_CASE(tempoMapMultiSegmentMatchesExactOracle) {
    // Real tempo changes: inserting same-tempo events must not move any tick's result,
    // and every sample must match the independent rational oracle.
    const std::vector<TempoEvent> base{{0, 500000},
                                       {480, 333333},
                                       {1440, 1000000},
                                       {9600, 625000}};
    const std::vector<TempoEvent> withInserts{{0, 500000},    {240, 500000},
                                              {480, 333333},  {960, 333333},
                                              {1440, 1000000}, {4320, 1000000},
                                              {9600, 625000}, {10000, 625000}};
    const TempoMap baseMap(base);
    const TempoMap insertMap(withInserts);
    const int sampleRates[] = {8000, 22050, 44100, 48000, 96000, 192000};
    for (const int rate : sampleRates) {
        for (Tick tick = 0; tick <= 12000; tick += (tick < 2000 ? 1 : 37)) {
            const std::uint64_t units = oracleUnits(base, tick);
            const std::uint64_t expected =
                directOracleFrames(units, static_cast<std::uint64_t>(rate));
            CHECK(baseMap.framesForTick(tick, rate) == expected);
            CHECK(insertMap.framesForTick(tick, rate) == expected);
            CHECK(baseMap.framesForTick(tick, rate) == insertMap.framesForTick(tick, rate));
            CHECK(baseMap.secondsForTick(tick) == insertMap.secondsForTick(tick));
        }
    }
}

TEST_CASE(tempoMapClampsPastMaxTick) {
    // U <= kMaxTick * 0xFFFFFF < 2^52 keeps every intermediate in 64 bits.
    CHECK(static_cast<std::uint64_t>(kMaxTick) * 0xFFFFFFULL < (1ULL << 52));

    const std::vector<TempoEvent> fast{{0, 0xFFFFFF}};
    const TempoMap fastMap(fast);
    const std::uint64_t fastUnits = oracleUnits(fast, kMaxTick);
    CHECK(fastUnits == static_cast<std::uint64_t>(kMaxTick) * 0xFFFFFFULL);
    CHECK(fastMap.framesForTick(kMaxTick, 48000) == splitOracleFrames(fastUnits, 48000ULL));
    CHECK(fastMap.framesForTick(kMaxTick, 44100) == splitOracleFrames(fastUnits, 44100ULL));
    CHECK(fastMap.framesForTick(kMaxTick, 96000) == splitOracleFrames(fastUnits, 96000ULL));

    const std::vector<TempoEvent> multi{{0, 500000}, {960, 1000000}, {kMaxTick / 2, 250000}};
    const TempoMap multiMap(multi);
    const std::uint64_t multiUnits = oracleUnits(multi, kMaxTick);
    CHECK(multiMap.framesForTick(kMaxTick, 48000) == splitOracleFrames(multiUnits, 48000ULL));
    CHECK(multiMap.framesForTick(kMaxTick, 44100) == splitOracleFrames(multiUnits, 44100ULL));
    CHECK(multiMap.framesForTick(kMaxTick, 96000) == splitOracleFrames(multiUnits, 96000ULL));

    // Ticks past kMaxTick clamp to kMaxTick instead of overflowing U.
    CHECK(fastMap.framesForTick(kMaxTick + 100, 48000) == fastMap.framesForTick(kMaxTick, 48000));
    CHECK(multiMap.framesForTick(kMaxTick + 100, 48000) ==
          multiMap.framesForTick(kMaxTick, 48000));
    CHECK(fastMap.secondsForTick(kMaxTick + 100) == fastMap.secondsForTick(kMaxTick));
    CHECK(multiMap.secondsForTick(kMaxTick + 100) == multiMap.secondsForTick(kMaxTick));

    // Negative ticks clamp to 0.
    CHECK(fastMap.framesForTick(-1, 48000) == 0);
    CHECK(fastMap.framesForTick(-960, 48000) == 0);
    CHECK(multiMap.framesForTick(-1, 48000) == 0);
    CHECK(multiMap.framesForTick(-960, 48000) == 0);
    CHECK(multiMap.secondsForTick(kMaxTick * 2) == multiMap.secondsForTick(kMaxTick));
}

TEST_CASE(tempoMapHalfFrameBoundariesRoundUp) {
    // 625000 us/quarter at 48000 Hz: tick 3082 is exactly 96312.5 frames.
    const TempoMap mid(std::vector<TempoEvent>{{0, 625000}});
    CHECK(mid.framesForTick(3082, 48000) == 96313);
    CHECK(splitOracleFrames(oracleUnits({{0, 625000}}, 3082), 48000ULL) == 96313);
    CHECK(mid.framesForTick(3072, 48000) == 96000);

    // 1000000 us/quarter at 44100 Hz: 45.9375 frames per tick; tick 8 = 367.5 -> 368.
    const TempoMap slow(std::vector<TempoEvent>{{0, 1000000}});
    CHECK(slow.framesForTick(1, 44100) == 46);
    CHECK(slow.framesForTick(8, 44100) == 368);
    CHECK(slow.framesForTick(16, 44100) == 735);

    // 500000 us/quarter at 48000 Hz is exactly 25 frames per tick.
    const TempoMap exact(std::vector<TempoEvent>{{0, 500000}});
    for (const Tick tick : {0, 1, 7, 960, 1920, 9600}) {
        CHECK(exact.framesForTick(tick, 48000) == static_cast<Frame>(tick) * 25ULL);
    }
    // 500000 us/quarter at 44100 Hz: 735/32 frames per tick; tick 16 = 367.5 -> 368.
    CHECK(exact.framesForTick(16, 44100) == 368);
    CHECK(splitOracleFrames(oracleUnits({{0, 500000}}, 16), 44100ULL) == 368);

    // Very fast tempo: 1 us/quarter makes a single tick a tiny fraction of a frame.
    const TempoMap tiny(std::vector<TempoEvent>{{0, 1}});
    CHECK(tiny.framesForTick(1, 48000) == 0);
    CHECK(tiny.framesForTick(960, 48000) == 0);
    // 19200 ticks at 1 us/quarter = 20 us -> 0.96 frames at 48 kHz, rounds to 1.
    CHECK(tiny.framesForTick(19200, 48000) == 1);
}
