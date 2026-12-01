# WheelTimer

English | [中文](README_zh.md)

C++ Hashed Hierarchical Wheel Timer, inspired by [Folly HHWheelTimer](https://github.com/facebook/folly/blob/main/folly/io/async/HHWheelTimer.h).
Header only, no dependencies.

## Algorithm Demo

Interactive visualization (teaching size: 4 layers × 8 slots). Open and try it:

**[▶ Live algorithm demo](https://esrrhs.github.io/wheel_timer/)**

(Same file can also be opened locally: [`docs/wheel_timer_demo.html`](docs/wheel_timer_demo.html) — single file, no build, no external deps. Language toggle: **EN | 中文**, or `?lang=en` / `?lang=zh`.)

The demo covers the operations that match `wheel_timer.h`:

- **Insert (Add / AddImpl)**: `Add(0)` goes to the `ready_` queue (no wheel slot) and expires on the next `Update()`. A positive `delay_ms` becomes `end_tick` and is placed by `diff = end_tick - expireTick_` into layer 0..3; the slot is taken from `end_tick` after a right-shift and mask. All timers are also recorded in `timer_map_`.
- **Trigger (Update)**: drain `ready_` first, then advance `expireTick_` and pop timers due in the current layer-0 slot.
- **Cascade (CascadeTimers)**: when the layer-0 pointer wraps (`idx == 0`), take timers from the matching higher-layer slot and re-`AddImpl` them (demote downward toward layer 0).
- **Delete (Del)**: look up by id in `timer_map_`, swap-remove from `ready_` or the bucket vector, then erase the map entry.

Playback: **Play / Pause**, a speed control, and **Jump to next expiry** (fast-forwards empty ticks; animates cascade and fire).

> Production parameters: `WHEEL_BUCKETS = 4`, `WHEEL_BITS = 8` (256 slots per layer), `DEFAULT_TICK_INTERVAL = 10ms`. The demo uses a shrunk 8-slot wheel so cascades are easy to see; the math matches the source.

```mermaid
flowchart TB
  Add0["Add(0)"] --> Ready["ready_ queue"]
  Ready -->|"next Update: DrainReady"| Fire["Return expired ids"]
  subgraph L3["Layer 3 · slowest"]
    B3["256 slots"]
  end
  subgraph L2["Layer 2"]
    B2["256 slots"]
  end
  subgraph L1["Layer 1"]
    B1["256 slots"]
  end
  subgraph L0["Layer 0 · fastest / Update scans"]
    B0["256 slots · expireTick_ pointer"]
  end
  L3 -->|Cascade demote on wrap| L2
  L2 -->|Cascade| L1
  L1 -->|Cascade| L0
  L0 -->|Fire due| Fire
```

## Semantics

### Tick, layers, and maximum delay

The wheel is **not thread-safe**. All of `Add`, `Del`, `Update`, and `Size` must run on one thread, or the caller must provide external synchronization.

The tick is `DEFAULT_TICK_INTERVAL = 10ms`. There are 4 layers of 256 slots (`WHEEL_BITS = 8`). A timer's layer is chosen from `diff = end_tick - expireTick_`:

| Layer | `diff` (ticks) | Coverage |
| --- | ---: | ---: |
| 0 | `< 256` | 2.56 s |
| 1 | `< 65,536` | ~10.9 min |
| 2 | `< 16,777,216` | ~46.6 h |
| 3 | otherwise | up to `LARGEST_SLOT` |

If `diff > LARGEST_SLOT` (`0xffffffff` ticks), the delay is **clamped** to `LARGEST_SLOT`. That is `(2^32 − 1) × 10ms` ≈ **497.10 days**.

Positive delays are converted with a nanosecond ceil so a timer never becomes due *before* the requested `delay_ms`. It becomes due on the first tick that covers the deadline.

### `Add(0)` and the ready queue

`Add(0)` does **not** occupy a wheel slot. The timer is pushed onto a separate `ready_` queue and expires on the **next** `Update()`, even if no tick has advanced (for example after an idle `Update()` has already moved `expireTick_` to `now_tick + 1`).

This is required so that a zero-delay timer is not placed in the same slot as a one-tick timer, which would either delay `Add(0)` until the next tick or, if that slot were drained early, fire not-yet-due positive-delay timers. Zero-delay expiry does not make positive delays fire early. `Del` can cancel a ready timer before the next `Update()`. `Size()` counts ready timers as well (it is `timer_map_.size()`).

### Calling `Update()`

Call `Update()` from your event loop as often as you need expiries to be observed. You do not have to wake up on every 10ms tick, but if you skip a long gap, `Update()` still walks **every missed tick** (including empty slots) and may cascade along the way. A long pause is therefore more expensive even when few timers are due. All timers that are due by the time of the call are returned in that one `Update()` (ready queue first, then wheel slots in tick order).

### Complexity

Honest bounds from the implementation, amortized over `std::unordered_map` / `std::vector`:

| Operation | Cost |
| --- | --- |
| `Add` / `Add(0)` | **O(1)** amortized: compute the slot (or push `ready_`), `push_back` on that vector, hash-map insert. |
| `Del` | **O(1)** amortized: hash-map lookup, swap-remove from `ready_` or the bucket, hash-map erase. |
| `Update` | **O(R + Δticks + C + E)**: drain `R` ready timers; walk `Δticks` ticks from `expireTick_` through `now_tick`; re-insert `C` cascaded timers with `AddImpl`; pop `E` expired layer-0 timers. |
| `Size` | **O(1)** |

`unordered_map` can degrade in the worst case; the table describes the usual average-case cost.

## Usage
```cpp
WheelTimer t;

// Zero-delay: does not occupy a wheel slot; fires on the next Update().
auto z = t.Add(0);

// add two timers with 1000ms
auto t1 = t.Add(1000);
auto t2 = t.Add(1000);

// delete the second timer
t.Del(t2);

// zero-delay expires here; t1 does not (positive delay never fires early)
auto immediate = t.Update();

// wait for 1000ms; tick granularity is 10ms
std::this_thread::sleep_for(std::chrono::milliseconds(1000));

// update the timer, return the expired timers t1
auto ret = t.Update();
```

## Performance vs a min-heap timer

`tests/bench_compare.cpp` compares `WheelTimer` with a compact binary min-heap helper (`HeapTimer` in that file only — **not** a second product API). Both use the same 10ms tick rounding and a fake clock. `HeapTimer` is a binary heap plus an id→index map (O(log n) insert and delete) and a small ready list for `Add(0)`.

Reproduce:

```bash
mkdir build && cd build
cmake ..
make wheel_timer_bench_compare
./wheel_timer_bench_compare          # default N=1000000
./wheel_timer_bench_compare 1000000
```

The table below is the **median of 5 timed rounds** after one warmup, plus RSS / allocator measurements in a fresh child process. It was recorded on 2026-12-01 (Asia/Shanghai, UTC+8):

- Machine: Debian GNU/Linux 13 (trixie), Linux 6.12 x86_64, 8-core Intel Xeon (VM), 15 GiB RAM
- Compiler: g++ 14.2.0, flags `-O2 -DNDEBUG -std=c++11` (same as the project `CMakeLists.txt` on non-Windows)
- N = 1,000,000 timers. Mixed delays are a deterministic sequence in 10..10000 ms. “Delete N/2” deletes every other id. Batch expiry is a **single** `Update()` after the clock jumps to the deadline.

| Workload | WheelTimer | HeapTimer |
| --- | ---: | ---: |
| Insert N (same 1000 ms deadline) | 50.6 ms | 30.6 ms |
| Delete N (same deadline) | 33.6 ms | 321.2 ms |
| Batch expire N, same deadline (one Update) | 33.3 ms | 313.6 ms |
| Insert N (mixed 10..10000 ms) | 62.1 ms | 53.5 ms |
| Delete N/2 (mixed delays) | 79.2 ms | 87.6 ms |
| Batch expire remaining mixed (one Update) | 292.0 ms | 382.5 ms |
| RSS after N same-deadline inserts | +118.3 MiB | +64.9 MiB |
| Allocator bytes after N inserts (mallinfo2) | +91.6 MiB | +41.6 MiB |

Notes (so the numbers are not over-read):

- **Insert** favors the heap here because each `WheelTimer` node is a `std::shared_ptr` plus a hash-map entry, while `HeapTimer` pushes a compact `{when, id}` struct. The wheel’s O(1) slot math does not hide that allocator cost at this N.
- **Delete** and **same-deadline batch expiry** favor the wheel: swap-remove / drain a vector is O(1) per timer, versus O(log n) sift or pop on the heap. Same-deadline expiry is the classic wheel win (one slot, N timers).
- **Mixed batch expiry** still favors the wheel, but `Update()` also walks about 1,000 ticks (10 s / 10 ms) and may cascade, which is why this row is closer.
- Wall times on this VM moved by roughly 10–20% between process runs; the ranking above was stable. Re-run the binary on your machine for local numbers. RSS / `mallinfo2` were stable across runs.

## Build
```bash
mkdir build
cd build
cmake ..
make

./wheel_timer_edge_test      # deterministic edge / boundary tests
./wheel_timer_unit_test      # original correctness checks (no million-timer bench)
./wheel_timer_bench_compare  # WheelTimer vs min-heap comparison
# optional: original test + in-process million-timer benchmark
./wheel_timer_test
```

`cmake_minimum_required` is 3.10. The default `ctest` targets are the edge and unit tests only; the comparison bench and `wheel_timer_test` are run manually (CI also runs `./wheel_timer_test`).
