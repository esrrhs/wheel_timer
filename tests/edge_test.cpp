#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifndef WHEEL_TIMER_ENABLE_TEST_CLOCK
#define WHEEL_TIMER_ENABLE_TEST_CLOCK
#endif

#include "wheel_timer.h"

using Clock = std::chrono::steady_clock;

static int g_passed = 0;
static int g_failed = 0;

struct TestFailure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::ostringstream oss;                                          \
            oss << "CHECK failed: " << #cond << " at " << __FILE__ << ":"    \
                << __LINE__;                                                 \
            throw TestFailure(oss.str());                                    \
        }                                                                    \
    } while (0)

#define CHECK_EQ(a, b)                                                       \
    do {                                                                     \
        const auto &_va = (a);                                               \
        const auto &_vb = (b);                                               \
        if (!(_va == _vb)) {                                                 \
            std::ostringstream oss;                                          \
            oss << "CHECK_EQ failed: " << #a << " == " << #b << " (" << _va  \
                << " != " << _vb << ") at " << __FILE__ << ":" << __LINE__;  \
            throw TestFailure(oss.str());                                    \
        }                                                                    \
    } while (0)

struct FakeClock {
    static Clock::time_point now;

    static Clock::time_point get() { return now; }

    static void set_ms(int64_t ms) {
        now = Clock::time_point(std::chrono::milliseconds(ms));
    }

    static int64_t ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   now.time_since_epoch())
            .count();
    }
};

Clock::time_point FakeClock::now = Clock::time_point(std::chrono::milliseconds(0));

static const int64_t TICK = DEFAULT_TICK_INTERVAL;

static std::vector<uint32_t> update_at(WheelTimer &t, int64_t ms) {
    FakeClock::set_ms(ms);
    return t.Update();
}

static bool has_id(const std::vector<uint32_t> &v, uint32_t id) {
    return std::find(v.begin(), v.end(), id) != v.end();
}

static void expect_exactly(const std::vector<uint32_t> &got,
                           const std::vector<uint32_t> &want) {
    std::multiset<uint32_t> g(got.begin(), got.end());
    std::multiset<uint32_t> w(want.begin(), want.end());
    if (g != w) {
        std::ostringstream oss;
        oss << "id set mismatch, got [";
        for (size_t i = 0; i < got.size(); ++i) {
            if (i) oss << ", ";
            oss << got[i];
        }
        oss << "] want [";
        for (size_t i = 0; i < want.size(); ++i) {
            if (i) oss << ", ";
            oss << want[i];
        }
        oss << "]";
        throw TestFailure(oss.str());
    }
}

// Ceil((add_ms + delay_ms) / TICK) * TICK, which is when Update can first
// observe a due tick for a timer added at add_ms with the given delay.
static int64_t fire_at_ms(int64_t add_ms, uint32_t delay_ms) {
    if (delay_ms == 0) {
        // Unspecified vs an already-advanced expireTick_; computed by tests
        // that care about the due tick explicitly.
        return add_ms;
    }
    const int64_t deadline = add_ms + static_cast<int64_t>(delay_ms);
    return ((deadline + TICK - 1) / TICK) * TICK;
}

// -----------------------------------------------------------------------------
// Zero delay
// -----------------------------------------------------------------------------

static void ZeroDelay_FreshTimer_FiresOnNextUpdate() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto id = t.Add(0);
    CHECK_EQ(t.Size(), 1u);
    auto ret = t.Update();
    expect_exactly(ret, {id});
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
}

static void ZeroDelay_MultipleFireOnceAndClearSize() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 5; ++i) {
        ids.push_back(t.Add(0));
    }
    CHECK_EQ(t.Size(), 5u);
    auto ret = t.Update();
    expect_exactly(ret, ids);
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
}

static void ZeroDelay_AfterTimeAdvancedWithoutUpdate() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    FakeClock::set_ms(1234);
    auto id = t.Add(0);
    CHECK_EQ(t.Size(), 1u);
    auto ret = t.Update();
    expect_exactly(ret, {id});
    CHECK_EQ(t.Size(), 0u);
}

// After an idle Update, expireTick_ is already now_tick+1, but Add(0)
// must still expire on the next Update without waiting for the next tick.
static void ZeroDelay_AfterIdleUpdate_FiresOnNextUpdate() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(t.Update().empty());
    CHECK_EQ(t.Size(), 0u);
    auto id = t.Add(0);
    CHECK_EQ(t.Size(), 1u);
    auto ret = t.Update();
    expect_exactly(ret, {id});
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
}

static void ZeroDelay_AfterIdleUpdate_MultipleFireOnce() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(t.Update().empty());
    std::vector<uint32_t> ids;
    for (int i = 0; i < 5; ++i) {
        ids.push_back(t.Add(0));
    }
    CHECK_EQ(t.Size(), 5u);
    auto ret = t.Update();
    expect_exactly(ret, ids);
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
}

static void ZeroDelay_CancelBeforeUpdate_DoesNotFire() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(t.Update().empty());
    auto a = t.Add(0);
    auto b = t.Add(0);
    auto c = t.Add(0);
    CHECK(t.Del(b));
    CHECK(!t.Del(b));
    CHECK_EQ(t.Size(), 2u);
    auto ret = t.Update();
    expect_exactly(ret, {a, c});
    CHECK(!has_id(ret, b));
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
    CHECK(!t.Del(a));
}

// After an idle Update, expireTick_ == 1, which is also Add(10) at t=0.
// Zero-delay must not share that slot, or the one-tick timer would fire early.
static void ZeroDelay_MixedWithFutureTimers_DoesNotFireEarlyOrDouble() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(t.Update().empty());
    auto z1 = t.Add(0);
    auto future = t.Add(10);
    auto z2 = t.Add(0);
    CHECK_EQ(t.Size(), 3u);

    auto ret = t.Update();
    expect_exactly(ret, {z1, z2});
    CHECK(!has_id(ret, future));
    CHECK_EQ(t.Size(), 1u);
    CHECK(t.Update().empty());
    CHECK_EQ(t.Size(), 1u);
    CHECK(update_at(t, 9).empty());
    auto at10 = update_at(t, 10);
    expect_exactly(at10, {future});
    CHECK(!has_id(at10, z1));
    CHECK(!has_id(at10, z2));
    CHECK_EQ(t.Size(), 0u);
    CHECK(update_at(t, 10).empty());
    CHECK(update_at(t, 20).empty());
}

static void ZeroDelay_AfterIdleUpdate_CancelZeroKeepFuture() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(t.Update().empty());
    auto z = t.Add(0);
    auto future = t.Add(10);
    CHECK(t.Del(z));
    CHECK_EQ(t.Size(), 1u);
    CHECK(t.Update().empty());
    CHECK_EQ(t.Size(), 1u);
    expect_exactly(update_at(t, 10), {future});
    CHECK_EQ(t.Size(), 0u);
}

static void ZeroDelay_AfterIdleUpdateMidTick_MixedWithFuture() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(update_at(t, 5).empty());
    auto z = t.Add(0);
    auto future = t.Add(10);  // deadline 15ms, first due tick is 20ms
    auto ret = t.Update();
    expect_exactly(ret, {z});
    CHECK(!has_id(ret, future));
    CHECK_EQ(t.Size(), 1u);
    CHECK(t.Update().empty());
    CHECK(update_at(t, 19).empty());
    expect_exactly(update_at(t, 20), {future});
    CHECK_EQ(t.Size(), 0u);
}

static void ZeroDelay_IdZeroIsValid() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto id = t.Add(0);
    CHECK_EQ(id, 0u);
    auto ret = t.Update();
    expect_exactly(ret, {0u});
}

// -----------------------------------------------------------------------------
// Tick alignment and non-early expiry
// -----------------------------------------------------------------------------

static void OneTick_DoesNotFireEarly_FiresAtTenMs() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto id = t.Add(10);
    CHECK_EQ(t.Size(), 1u);
    CHECK(update_at(t, 0).empty());
    CHECK(update_at(t, 9).empty());
    CHECK_EQ(t.Size(), 1u);
    auto ret = update_at(t, 10);
    expect_exactly(ret, {id});
    CHECK_EQ(t.Size(), 0u);
}

static void SubTickDelays_CeilToNextTick_NeverEarly() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(1);
    auto b = t.Add(9);
    auto c = t.Add(11);
    auto d = t.Add(19);
    auto e = t.Add(20);
    CHECK_EQ(t.Size(), 5u);

    CHECK(update_at(t, 0).empty());
    CHECK(update_at(t, 9).empty());

    auto at10 = update_at(t, 10);
    expect_exactly(at10, {a, b});
    CHECK(!has_id(at10, c));
    CHECK_EQ(t.Size(), 3u);

    CHECK(update_at(t, 19).empty());
    auto at20 = update_at(t, 20);
    expect_exactly(at20, {c, d, e});
    CHECK_EQ(t.Size(), 0u);
}

static void AddMidTick_NeverFiresBeforeRequestedDelay() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(update_at(t, 0).empty());

    FakeClock::set_ms(5);
    auto id = t.Add(10);
    // Deadline is 15ms; ceil-to-tick means it becomes due at 20ms.
    CHECK(update_at(t, 14).empty());
    CHECK_EQ(t.Size(), 1u);
    // 15ms is exactly the delay, but still on tick 1 (floor(15/10)=1), so
    // it must not fire before tick 2.
    CHECK(update_at(t, 15).empty());
    CHECK(update_at(t, 19).empty());
    auto ret = update_at(t, 20);
    expect_exactly(ret, {id});
    CHECK_EQ(t.Size(), 0u);
}

static void PositiveDelay_DoesNotFireOnImmediateUpdate() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    t.Add(1);
    t.Add(10);
    t.Add(100);
    CHECK(t.Update().empty());
    CHECK_EQ(t.Size(), 3u);
}

static void NeverEarly_PropertyOverManyDelaysAndAddTimes() {
    // Add a grid of timers at various offsets, then walk time 1ms at a time
    // up to a couple of ticks past the last deadline. No timer may appear in
    // Update before add_ms + delay_ms, and each must fire exactly once.
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);

    struct Item {
        uint32_t id;
        int64_t add_ms;
        uint32_t delay_ms;
        bool fired;
    };
    std::vector<Item> items;
    const int64_t add_times[] = {0, 1, 5, 9, 10, 11, 25};
    const uint32_t delays[] = {1, 5, 10, 11, 19, 20, 25, 50, 100};

    int64_t max_t = 0;
    for (int64_t add_ms : add_times) {
        FakeClock::set_ms(add_ms);
        for (uint32_t d : delays) {
            Item it;
            it.id = t.Add(d);
            it.add_ms = add_ms;
            it.delay_ms = d;
            it.fired = false;
            items.push_back(it);
            max_t = std::max(max_t, fire_at_ms(add_ms, d));
        }
    }
    CHECK_EQ(t.Size(), items.size());

    std::unordered_set<uint32_t> seen;
    for (int64_t now = 0; now <= max_t; ++now) {
        auto ret = update_at(t, now);
        for (auto id : ret) {
            CHECK(seen.insert(id).second);
            bool found = false;
            for (auto &it : items) {
                if (it.id != id) {
                    continue;
                }
                found = true;
                CHECK(!it.fired);
                it.fired = true;
                CHECK(now >= it.add_ms + static_cast<int64_t>(it.delay_ms));
            }
            CHECK(found);
        }
    }
    for (const auto &it : items) {
        CHECK(it.fired);
    }
    CHECK_EQ(t.Size(), 0u);
    CHECK_EQ(seen.size(), items.size());
}

// -----------------------------------------------------------------------------
// Deletion: unknown, repeat, after expiry, does not fire
// -----------------------------------------------------------------------------

static void Delete_UnknownIdReturnsFalse_SizeUnchanged() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK(!t.Del(0));
    CHECK(!t.Del(1));
    CHECK(!t.Del(0xffffffffu));
    CHECK_EQ(t.Size(), 0u);

    auto id = t.Add(100);
    CHECK_EQ(t.Size(), 1u);
    CHECK(!t.Del(id + 1));
    CHECK(!t.Del(0xffffffffu));
    CHECK_EQ(t.Size(), 1u);
    CHECK(t.Del(id));
    CHECK_EQ(t.Size(), 0u);
}

static void Delete_RepeatReturnsFalse() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto id = t.Add(100);
    CHECK(t.Del(id));
    CHECK_EQ(t.Size(), 0u);
    CHECK(!t.Del(id));
    CHECK(!t.Del(id));
    CHECK_EQ(t.Size(), 0u);
}

static void Delete_AfterExpiryReturnsFalse() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto id = t.Add(10);
    expect_exactly(update_at(t, 10), {id});
    CHECK(!t.Del(id));
    CHECK_EQ(t.Size(), 0u);
}

static void Delete_PreventsFiring() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto keep = t.Add(10);
    auto drop = t.Add(10);
    CHECK(t.Del(drop));
    CHECK_EQ(t.Size(), 1u);
    auto ret = update_at(t, 10);
    expect_exactly(ret, {keep});
    CHECK(!has_id(ret, drop));
    CHECK_EQ(t.Size(), 0u);
}

static void Delete_ThenLongGapDoesNotResurrect() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto drop = t.Add(2560);  // layer 1 (256 ticks)
    auto keep = t.Add(2560);
    CHECK(t.Del(drop));
    auto ret = update_at(t, 100000);
    expect_exactly(ret, {keep});
    CHECK_EQ(t.Size(), 0u);
}

// -----------------------------------------------------------------------------
// Swap-remove correctness
// -----------------------------------------------------------------------------

static void SwapRemove_DeleteMiddleOfSameSlot() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(20);
    auto b = t.Add(20);
    auto c = t.Add(20);
    CHECK(t.Del(b));
    CHECK_EQ(t.Size(), 2u);
    auto ret = update_at(t, 20);
    expect_exactly(ret, {a, c});
    CHECK_EQ(t.Size(), 0u);
}

static void SwapRemove_DeleteFirstThenLast() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(20);
    auto b = t.Add(20);
    auto c = t.Add(20);
    CHECK(t.Del(a));
    CHECK(t.Del(c));
    CHECK_EQ(t.Size(), 1u);
    auto ret = update_at(t, 20);
    expect_exactly(ret, {b});
    CHECK_EQ(t.Size(), 0u);
}

static void SwapRemove_DeleteLastThenFirst() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(20);
    auto b = t.Add(20);
    auto c = t.Add(20);
    CHECK(t.Del(c));
    CHECK(t.Del(a));
    auto ret = update_at(t, 20);
    expect_exactly(ret, {b});
    CHECK_EQ(t.Size(), 0u);
}

static void SwapRemove_DeleteAllInSlot() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(20);
    auto b = t.Add(20);
    auto c = t.Add(20);
    CHECK(t.Del(a));
    CHECK(t.Del(b));
    CHECK(t.Del(c));
    CHECK_EQ(t.Size(), 0u);
    CHECK(update_at(t, 20).empty());
    CHECK(update_at(t, 100).empty());
}

static void SwapRemove_DeleteEveryOtherAmongMany() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 16; ++i) {
        ids.push_back(t.Add(50));
    }
    std::vector<uint32_t> kept;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i % 2 == 0) {
            CHECK(t.Del(ids[i]));
        } else {
            kept.push_back(ids[i]);
        }
    }
    CHECK_EQ(t.Size(), kept.size());
    auto ret = update_at(t, 50);
    expect_exactly(ret, kept);
    CHECK_EQ(t.Size(), 0u);
}

static void SwapRemove_AcrossDifferentSlots() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(10);
    auto b = t.Add(20);
    auto c = t.Add(30);
    auto d = t.Add(20);
    CHECK(t.Del(b));
    expect_exactly(update_at(t, 10), {a});
    expect_exactly(update_at(t, 20), {d});
    expect_exactly(update_at(t, 30), {c});
    CHECK_EQ(t.Size(), 0u);
}

// -----------------------------------------------------------------------------
// Wrap boundaries and cascading
// -----------------------------------------------------------------------------

static void Wrap_Layer0ToLayer1_BoundaryTicks() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    // 255 / 256 / 257 ticks * 10ms
    const int64_t t255 = 255 * TICK;
    const int64_t t256 = 256 * TICK;
    const int64_t t257 = 257 * TICK;
    auto a = t.Add(static_cast<uint32_t>(t255));
    auto b = t.Add(static_cast<uint32_t>(t256));
    auto c = t.Add(static_cast<uint32_t>(t257));

    CHECK(update_at(t, t255 - 1).empty());
    expect_exactly(update_at(t, t255), {a});
    CHECK_EQ(t.Size(), 2u);

    CHECK(update_at(t, t256 - 1).empty());
    expect_exactly(update_at(t, t256), {b});
    CHECK_EQ(t.Size(), 1u);

    CHECK(update_at(t, t257 - 1).empty());
    expect_exactly(update_at(t, t257), {c});
    CHECK_EQ(t.Size(), 0u);
}

static void Wrap_Layer1ToLayer2_BoundaryTicks() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    const int64_t t65535 = 65535LL * TICK;
    const int64_t t65536 = 65536LL * TICK;
    const int64_t t65537 = 65537LL * TICK;
    auto a = t.Add(static_cast<uint32_t>(t65535));
    auto b = t.Add(static_cast<uint32_t>(t65536));
    auto c = t.Add(static_cast<uint32_t>(t65537));

    CHECK(update_at(t, t65535 - 1).empty());
    expect_exactly(update_at(t, t65535), {a});
    CHECK(update_at(t, t65536 - 1).empty());
    expect_exactly(update_at(t, t65536), {b});
    CHECK(update_at(t, t65537 - 1).empty());
    expect_exactly(update_at(t, t65537), {c});
    CHECK_EQ(t.Size(), 0u);
}

static void Wrap_Layer2ToLayer3_BoundaryTicks() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    const int64_t t16777215 = 16777215LL * TICK;
    const int64_t t16777216 = 16777216LL * TICK;
    // These delays fit in uint32_t (max ~4294967295).
    auto a = t.Add(static_cast<uint32_t>(t16777215));
    auto b = t.Add(static_cast<uint32_t>(t16777216));

    CHECK(update_at(t, t16777215 - 1).empty());
    expect_exactly(update_at(t, t16777215), {a});
    CHECK_EQ(t.Size(), 1u);
    CHECK(update_at(t, t16777216 - 1).empty());
    expect_exactly(update_at(t, t16777216), {b});
    CHECK_EQ(t.Size(), 0u);
}

static void Cascade_Layer1Slot0_At65536() {
    // Timers whose end_tick is in [65536, 65791] land in layer-1 slot 0
    // when added at expireTick_=0, and cascade when expireTick_ hits 65536.
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    const int64_t base = 65536LL * TICK;
    auto a = t.Add(static_cast<uint32_t>(base));
    auto b = t.Add(static_cast<uint32_t>(base + TICK));
    auto c = t.Add(static_cast<uint32_t>(base + 255 * TICK));

    CHECK(update_at(t, base - 1).empty());
    expect_exactly(update_at(t, base), {a});
    expect_exactly(update_at(t, base + TICK), {b});
    CHECK(update_at(t, base + 254 * TICK).empty());
    expect_exactly(update_at(t, base + 255 * TICK), {c});
    CHECK_EQ(t.Size(), 0u);
}

static void Cascade_SeveralHigherLayerTimersReinsertedTogether() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    // All sit in layer 1 slot 1 (ticks 256..511) and cascade together at 256.
    auto a = t.Add(static_cast<uint32_t>(256 * TICK));
    auto b = t.Add(static_cast<uint32_t>(300 * TICK));
    auto c = t.Add(static_cast<uint32_t>(511 * TICK));

    CHECK(update_at(t, 256 * TICK - 1).empty());
    expect_exactly(update_at(t, 256 * TICK), {a});
    CHECK(update_at(t, 300 * TICK - 1).empty());
    expect_exactly(update_at(t, 300 * TICK), {b});
    expect_exactly(update_at(t, 511 * TICK), {c});
    CHECK_EQ(t.Size(), 0u);
}

// -----------------------------------------------------------------------------
// Long gaps before Update
// -----------------------------------------------------------------------------

static void LongGap_FiresAllDueTimersExactlyOnce() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto a = t.Add(10);
    auto b = t.Add(static_cast<uint32_t>(256 * TICK));
    auto c = t.Add(10000);
    auto d = t.Add(static_cast<uint32_t>(65536LL * TICK));
    CHECK_EQ(t.Size(), 4u);

    auto ret = update_at(t, 65536LL * TICK);
    expect_exactly(ret, {a, b, c, d});
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
}

static void LongGap_PartialJumpFiresOnlyDueTimers() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto early = t.Add(100);
    auto mid = t.Add(static_cast<uint32_t>(256 * TICK));
    auto late = t.Add(static_cast<uint32_t>(2000 * TICK));

    auto ret = update_at(t, 256 * TICK);
    expect_exactly(ret, {early, mid});
    CHECK(!has_id(ret, late));
    CHECK_EQ(t.Size(), 1u);

    CHECK(update_at(t, 2000 * TICK - 1).empty());
    expect_exactly(update_at(t, 2000 * TICK), {late});
    CHECK_EQ(t.Size(), 0u);
}

static void LongGap_DoesNotFireBeforeDeadlineAfterCatchUp() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto id = t.Add(static_cast<uint32_t>(1000 * TICK));
    CHECK(update_at(t, 1000 * TICK - 1).empty());
    CHECK_EQ(t.Size(), 1u);
    expect_exactly(update_at(t, 1000 * TICK), {id});
}

// -----------------------------------------------------------------------------
// Exactly-once and Size invariants
// -----------------------------------------------------------------------------

static void ExactlyOnce_AcrossMultipleUpdates() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    std::vector<uint32_t> ids;
    ids.push_back(t.Add(10));
    ids.push_back(t.Add(10));
    ids.push_back(t.Add(50));
    ids.push_back(t.Add(static_cast<uint32_t>(256 * TICK)));

    std::unordered_set<uint32_t> seen;
    for (int64_t ms = 0; ms <= 256 * TICK; ms += TICK) {
        auto ret = update_at(t, ms);
        for (auto id : ret) {
            CHECK(seen.insert(id).second);
        }
        CHECK(t.Update().empty());  // same tick, no double fire
    }
    CHECK_EQ(seen.size(), ids.size());
    for (auto id : ids) {
        CHECK(seen.count(id) == 1);
    }
    CHECK_EQ(t.Size(), 0u);
}

static void SizeInvariant_MixedAddsDeletesAndExpiries() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    std::unordered_set<uint32_t> pending;

    auto track_add = [&](uint32_t delay) {
        auto id = t.Add(delay);
        pending.insert(id);
        CHECK_EQ(t.Size(), pending.size());
        return id;
    };
    auto track_del = [&](uint32_t id) {
        CHECK(t.Del(id));
        pending.erase(id);
        CHECK_EQ(t.Size(), pending.size());
    };

    auto a = track_add(10);
    auto b = track_add(20);
    auto c = track_add(30);
    auto d = track_add(40);
    track_del(c);

    auto ret = update_at(t, 10);
    expect_exactly(ret, {a});
    pending.erase(a);
    CHECK_EQ(t.Size(), pending.size());

    auto e = track_add(20);  // added at t=10ms, delay 20 -> due at 30ms ceil
    ret = update_at(t, 20);
    expect_exactly(ret, {b});
    pending.erase(b);
    CHECK_EQ(t.Size(), pending.size());

    ret = update_at(t, 30);
    // c was deleted; e is due at fire_at_ms(10, 20)=30
    expect_exactly(ret, {e});
    pending.erase(e);
    CHECK_EQ(t.Size(), pending.size());

    ret = update_at(t, 40);
    expect_exactly(ret, {d});
    pending.erase(d);
    CHECK_EQ(t.Size(), 0u);
    CHECK(pending.empty());
}

static void Size_EmptyUpdateAndNoTimers() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
    CHECK(update_at(t, 1000).empty());
    CHECK_EQ(t.Size(), 0u);
}

static void IdsAreUnique_AndRemainSoAfterExpiry() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    std::unordered_set<uint32_t> ids;
    for (int i = 0; i < 50; ++i) {
        CHECK(ids.insert(t.Add(10)).second);
    }
    auto first_wave = update_at(t, 10);
    CHECK_EQ(first_wave.size(), 50u);
    for (int i = 0; i < 50; ++i) {
        CHECK(ids.insert(t.Add(10)).second);
    }
    CHECK_EQ(ids.size(), 100u);
    auto second_wave = update_at(t, 20);
    CHECK_EQ(second_wave.size(), 50u);
    for (auto id : second_wave) {
        CHECK(ids.count(id) == 1);
        CHECK(!has_id(first_wave, id));
    }
}

static void SameDeadline_AllFireTogetherOnce() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    std::vector<uint32_t> ids;
    for (int i = 0; i < 8; ++i) {
        ids.push_back(t.Add(100));
    }
    CHECK(update_at(t, 99).empty());
    auto ret = update_at(t, 100);
    expect_exactly(ret, ids);
    CHECK(update_at(t, 100).empty());
    CHECK(update_at(t, 200).empty());
    CHECK_EQ(t.Size(), 0u);
}

// Port of the original test.cpp functional scenario, without sleeping.
static void ExistingScenario_StaggeredTimeoutsAndDelete() {
    FakeClock::set_ms(0);
    WheelTimer t(FakeClock::get);
    auto t1 = t.Add(1000);
    auto t2 = t.Add(2000);
    auto t3 = t.Add(3000);
    CHECK_EQ(t.Size(), 3u);

    expect_exactly(update_at(t, 1000), {t1});
    CHECK_EQ(t.Size(), 2u);
    expect_exactly(update_at(t, 2000), {t2});
    CHECK_EQ(t.Size(), 1u);

    FakeClock::set_ms(3000);
    CHECK(t.Del(t3));
    CHECK_EQ(t.Size(), 0u);
    CHECK(t.Update().empty());
}

// Smoke test with the production clock (no injection).
static void RealClock_ZeroDelayAndPositiveDelayDoesNotFireImmediately() {
    WheelTimer t;
    auto zero = t.Add(0);
    auto later = t.Add(1000);
    auto ret = t.Update();
    expect_exactly(ret, {zero});
    CHECK(!has_id(ret, later));
    CHECK_EQ(t.Size(), 1u);
    CHECK(t.Del(later));
    CHECK_EQ(t.Size(), 0u);
}

// -----------------------------------------------------------------------------
// Runner
// -----------------------------------------------------------------------------

int main() {
    struct Case {
        const char *name;
        void (*fn)();
    };
    const Case cases[] = {
        {"ZeroDelay_FreshTimer_FiresOnNextUpdate", ZeroDelay_FreshTimer_FiresOnNextUpdate},
        {"ZeroDelay_MultipleFireOnceAndClearSize", ZeroDelay_MultipleFireOnceAndClearSize},
        {"ZeroDelay_AfterTimeAdvancedWithoutUpdate", ZeroDelay_AfterTimeAdvancedWithoutUpdate},
        {"ZeroDelay_AfterIdleUpdate_FiresOnNextUpdate", ZeroDelay_AfterIdleUpdate_FiresOnNextUpdate},
        {"ZeroDelay_AfterIdleUpdate_MultipleFireOnce", ZeroDelay_AfterIdleUpdate_MultipleFireOnce},
        {"ZeroDelay_CancelBeforeUpdate_DoesNotFire", ZeroDelay_CancelBeforeUpdate_DoesNotFire},
        {"ZeroDelay_MixedWithFutureTimers_DoesNotFireEarlyOrDouble", ZeroDelay_MixedWithFutureTimers_DoesNotFireEarlyOrDouble},
        {"ZeroDelay_AfterIdleUpdate_CancelZeroKeepFuture", ZeroDelay_AfterIdleUpdate_CancelZeroKeepFuture},
        {"ZeroDelay_AfterIdleUpdateMidTick_MixedWithFuture", ZeroDelay_AfterIdleUpdateMidTick_MixedWithFuture},
        {"ZeroDelay_IdZeroIsValid", ZeroDelay_IdZeroIsValid},
        {"OneTick_DoesNotFireEarly_FiresAtTenMs", OneTick_DoesNotFireEarly_FiresAtTenMs},
        {"SubTickDelays_CeilToNextTick_NeverEarly", SubTickDelays_CeilToNextTick_NeverEarly},
        {"AddMidTick_NeverFiresBeforeRequestedDelay", AddMidTick_NeverFiresBeforeRequestedDelay},
        {"PositiveDelay_DoesNotFireOnImmediateUpdate", PositiveDelay_DoesNotFireOnImmediateUpdate},
        {"NeverEarly_PropertyOverManyDelaysAndAddTimes", NeverEarly_PropertyOverManyDelaysAndAddTimes},
        {"Delete_UnknownIdReturnsFalse_SizeUnchanged", Delete_UnknownIdReturnsFalse_SizeUnchanged},
        {"Delete_RepeatReturnsFalse", Delete_RepeatReturnsFalse},
        {"Delete_AfterExpiryReturnsFalse", Delete_AfterExpiryReturnsFalse},
        {"Delete_PreventsFiring", Delete_PreventsFiring},
        {"Delete_ThenLongGapDoesNotResurrect", Delete_ThenLongGapDoesNotResurrect},
        {"SwapRemove_DeleteMiddleOfSameSlot", SwapRemove_DeleteMiddleOfSameSlot},
        {"SwapRemove_DeleteFirstThenLast", SwapRemove_DeleteFirstThenLast},
        {"SwapRemove_DeleteLastThenFirst", SwapRemove_DeleteLastThenFirst},
        {"SwapRemove_DeleteAllInSlot", SwapRemove_DeleteAllInSlot},
        {"SwapRemove_DeleteEveryOtherAmongMany", SwapRemove_DeleteEveryOtherAmongMany},
        {"SwapRemove_AcrossDifferentSlots", SwapRemove_AcrossDifferentSlots},
        {"Wrap_Layer0ToLayer1_BoundaryTicks", Wrap_Layer0ToLayer1_BoundaryTicks},
        {"Wrap_Layer1ToLayer2_BoundaryTicks", Wrap_Layer1ToLayer2_BoundaryTicks},
        {"Wrap_Layer2ToLayer3_BoundaryTicks", Wrap_Layer2ToLayer3_BoundaryTicks},
        {"Cascade_Layer1Slot0_At65536", Cascade_Layer1Slot0_At65536},
        {"Cascade_SeveralHigherLayerTimersReinsertedTogether", Cascade_SeveralHigherLayerTimersReinsertedTogether},
        {"LongGap_FiresAllDueTimersExactlyOnce", LongGap_FiresAllDueTimersExactlyOnce},
        {"LongGap_PartialJumpFiresOnlyDueTimers", LongGap_PartialJumpFiresOnlyDueTimers},
        {"LongGap_DoesNotFireBeforeDeadlineAfterCatchUp", LongGap_DoesNotFireBeforeDeadlineAfterCatchUp},
        {"ExactlyOnce_AcrossMultipleUpdates", ExactlyOnce_AcrossMultipleUpdates},
        {"SizeInvariant_MixedAddsDeletesAndExpiries", SizeInvariant_MixedAddsDeletesAndExpiries},
        {"Size_EmptyUpdateAndNoTimers", Size_EmptyUpdateAndNoTimers},
        {"IdsAreUnique_AndRemainSoAfterExpiry", IdsAreUnique_AndRemainSoAfterExpiry},
        {"SameDeadline_AllFireTogetherOnce", SameDeadline_AllFireTogetherOnce},
        {"ExistingScenario_StaggeredTimeoutsAndDelete", ExistingScenario_StaggeredTimeoutsAndDelete},
        {"RealClock_ZeroDelayAndPositiveDelayDoesNotFireImmediately", RealClock_ZeroDelayAndPositiveDelayDoesNotFireImmediately},
    };

    const int n = static_cast<int>(sizeof(cases) / sizeof(cases[0]));
    for (int i = 0; i < n; ++i) {
        FakeClock::set_ms(0);
        std::cout << "[RUN ] " << cases[i].name << std::endl;
        try {
            cases[i].fn();
            ++g_passed;
            std::cout << "[PASS] " << cases[i].name << std::endl;
        } catch (const std::exception &ex) {
            ++g_failed;
            std::cout << "[FAIL] " << cases[i].name << ": " << ex.what()
                      << std::endl;
        }
    }

    std::cout << std::endl
              << "Passed: " << g_passed << "  Failed: " << g_failed
              << "  Total: " << n << std::endl;
    return g_failed == 0 ? 0 : 1;
}
