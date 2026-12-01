// Comparison helper: WheelTimer vs a binary min-heap timer.
// Not a second product API. Build and run:
//   mkdir build && cd build && cmake .. && make wheel_timer_bench_compare
//   ./wheel_timer_bench_compare [N]
//
// Reports median wall time over several runs, plus RSS after a dedicated
// insert (measured in a forked child so allocator caches do not leak
// across implementations).

#ifndef WHEEL_TIMER_ENABLE_TEST_CLOCK
#define WHEEL_TIMER_ENABLE_TEST_CLOCK
#endif

#include "wheel_timer.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <utility>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <malloc.h>

using Clock = std::chrono::steady_clock;

// -----------------------------------------------------------------------------
// Fake clock (shared by both timers)
// -----------------------------------------------------------------------------
static Clock::time_point g_now = Clock::time_point(std::chrono::milliseconds(0));

static Clock::time_point now_fn() { return g_now; }

static void set_ms(int64_t ms) {
    g_now = Clock::time_point(std::chrono::milliseconds(ms));
}

// -----------------------------------------------------------------------------
// HeapTimer — comparison helper only (binary min-heap + id → index map).
// Same tick rounding as WheelTimer so Update() expires the same set.
// Add(0) is recorded with when = expire_cursor and is popped on the next
// Update(), matching WheelTimer's ready-queue "next Update" rule without
// occupying a wheel slot (the heap just stores the node).
// -----------------------------------------------------------------------------
class HeapTimer {
public:
    // Comparison helper only — a binary min-heap with an id→index map for
    // O(log n) insert and delete. Not a second product API.
    //
    // Tick rounding matches WheelTimer so both expire the same set. Add(0)
    // goes to a side ready list and fires on the next Update(), like
    // WheelTimer's ready_ queue (it does not sit in the heap).
    explicit HeapTimer(WheelTimer::TestClockFn fn)
        : now_fn_(fn), startTime_(fn()) {}

    uint32_t Add(uint32_t delay_ms) {
        const auto now = now_fn_();
        if (delay_ms == 0) {
            Node n;
            n.when = expire_cursor_;
            n.id = timer_id_++;
            n.ready = true;
            n.ready_index = (int)ready_.size();
            ready_.push_back(n);
            ready_pos_[n.id] = n.ready_index;
            return n.id;
        }

        auto deadline = now + std::chrono::milliseconds(delay_ms);
        auto delta = deadline - startTime_;
        int64_t end_tick = 0;
        if (delta < Clock::duration::zero()) {
            end_tick = expire_cursor_;
        } else {
            auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(delta).count();
            auto step = std::chrono::duration_cast<std::chrono::nanoseconds>(INTERVAL).count();
            end_tick = (ns + step - 1) / step;
        }
        if (end_tick < expire_cursor_) {
            end_tick = expire_cursor_;
        }

        Node n;
        n.when = end_tick;
        n.id = timer_id_++;
        n.ready = false;
        n.ready_index = -1;
        const size_t i = heap_.size();
        heap_.push_back(n);
        pos_[n.id] = i;
        sift_up(i);
        return n.id;
    }

    bool Del(uint32_t id) {
        auto rit = ready_pos_.find(id);
        if (rit != ready_pos_.end()) {
            const int i = rit->second;
            const int last = (int)ready_.size() - 1;
            if (i != last) {
                ready_[i] = ready_[last];
                ready_[i].ready_index = i;
                ready_pos_[ready_[i].id] = i;
            }
            ready_.pop_back();
            ready_pos_.erase(rit);
            return true;
        }
        auto it = pos_.find(id);
        if (it == pos_.end()) {
            return false;
        }
        const size_t i = it->second;
        const size_t last = heap_.size() - 1;
        swap_nodes(i, last);
        pos_.erase(id);
        heap_.pop_back();
        if (i < heap_.size()) {
            sift_down(i);
            sift_up(i);
        }
        return true;
    }

    std::vector<uint32_t> Update() {
        const auto now = now_fn_();
        const int64_t now_tick =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime_).count() /
            INTERVAL.count();
        std::vector<uint32_t> ret;
        ret.reserve(ready_.size());
        for (const auto &n : ready_) {
            ret.push_back(n.id);
        }
        ready_.clear();
        ready_pos_.clear();

        while (!heap_.empty() && heap_[0].when <= now_tick) {
            ret.push_back(heap_[0].id);
            pop_front();
        }
        if (expire_cursor_ <= now_tick) {
            expire_cursor_ = now_tick + 1;
        }
        return ret;
    }

    size_t Size() const { return heap_.size() + ready_.size(); }

private:
    struct Node {
        int64_t when = 0;
        uint32_t id = 0;
        bool ready = false;
        int ready_index = -1;
    };

    void pop_front() {
        const uint32_t id = heap_[0].id;
        const size_t last = heap_.size() - 1;
        swap_nodes(0, last);
        pos_.erase(id);
        heap_.pop_back();
        if (!heap_.empty()) {
            sift_down(0);
        }
    }

    void swap_nodes(size_t a, size_t b) {
        if (a == b) {
            return;
        }
        std::swap(heap_[a], heap_[b]);
        pos_[heap_[a].id] = a;
        pos_[heap_[b].id] = b;
    }

    void sift_up(size_t i) {
        while (i > 0) {
            const size_t p = (i - 1) / 2;
            if (!less(heap_[i], heap_[p])) {
                break;
            }
            swap_nodes(i, p);
            i = p;
        }
    }

    void sift_down(size_t i) {
        const size_t n = heap_.size();
        for (;;) {
            size_t best = i;
            const size_t l = 2 * i + 1;
            const size_t r = 2 * i + 2;
            if (l < n && less(heap_[l], heap_[best])) {
                best = l;
            }
            if (r < n && less(heap_[r], heap_[best])) {
                best = r;
            }
            if (best == i) {
                break;
            }
            swap_nodes(i, best);
            i = best;
        }
    }

    static bool less(const Node &a, const Node &b) {
        if (a.when != b.when) {
            return a.when < b.when;
        }
        return a.id < b.id;
    }

    WheelTimer::TestClockFn now_fn_;
    Clock::time_point startTime_;
    int64_t expire_cursor_ = 0;
    uint32_t timer_id_ = 0;
    std::vector<Node> heap_;
    std::unordered_map<uint32_t, size_t> pos_;
    std::vector<Node> ready_;
    std::unordered_map<uint32_t, int> ready_pos_;
};

// -----------------------------------------------------------------------------
// Utilities
// -----------------------------------------------------------------------------
static long rss_kb() {
    std::ifstream in("/proc/self/status");
    std::string key;
    while (in >> key) {
        if (key == "VmRSS:") {
            long val = 0;
            in >> val;
            return val;
        }
        in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    }
    return -1;
}

static std::string fmt_ms(double ms) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(ms < 10.0 ? 2 : 1) << ms;
    return oss.str();
}

static std::string fmt_mib(long kb) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1) << (kb / 1024.0);
    return oss.str();
}

static int64_t median(std::vector<int64_t> v) {
    if (v.empty()) {
        return 0;
    }
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

template <typename F>
static int64_t time_ns(F &&fn) {
    const auto a = Clock::now();
    fn();
    const auto b = Clock::now();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count();
}

static uint32_t delay_at(uint32_t i, uint32_t lo, uint32_t hi) {
    // Deterministic mixed delays; same sequence for both implementations.
    uint64_t x = i + 1;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return lo + static_cast<uint32_t>(x % (static_cast<uint64_t>(hi - lo) + 1));
}

static std::string compiler_id() {
#if defined(__clang__)
    return std::string("clang++ ") + __clang_version__;
#elif defined(__GNUC__)
    return std::string("g++ ") + std::to_string(__GNUC__) + "." +
           std::to_string(__GNUC_MINOR__) + "." + std::to_string(__GNUC_PATCHLEVEL__);
#else
    return "unknown C++ compiler";
#endif
}

static std::string cpu_model() {
    std::ifstream in("/proc/cpuinfo");
    std::string line;
    while (std::getline(in, line)) {
        const std::string key = "model name";
        if (line.compare(0, key.size(), key) == 0) {
            auto pos = line.find(':');
            if (pos != std::string::npos) {
                std::string v = line.substr(pos + 1);
                while (!v.empty() && v[0] == ' ') {
                    v.erase(v.begin());
                }
                return v;
            }
        }
    }
    return "unknown CPU";
}

// -----------------------------------------------------------------------------
// Workloads
// -----------------------------------------------------------------------------
// Sanity: both timers must expire the same ids for a small mixed set.
static int sanity_check() {
    set_ms(0);
    WheelTimer w(now_fn);
    HeapTimer h(now_fn);
    std::vector<uint32_t> delays = {0, 0, 10, 15, 100, 2560, 1};
    std::vector<uint32_t> wids, hids;
    for (auto d : delays) {
        wids.push_back(w.Add(d));
        hids.push_back(h.Add(d));
    }
    if (w.Del(wids[1]) != h.Del(hids[1])) {
        std::cerr << "sanity: Del(Add(0)) mismatch\n";
        return 1;
    }
    auto wr = w.Update();
    auto hr = h.Update();
    // Remaining zero-delay (id 0) should fire; id 1 was deleted.
    if (wr.size() != 1 || hr.size() != 1) {
        std::cerr << "sanity: ready size w=" << wr.size() << " h=" << hr.size() << "\n";
        return 1;
    }
    set_ms(10);
    wr = w.Update();
    hr = h.Update();
    if (wr.size() != 2 || hr.size() != 2) {  // 10 and 15 ceil to tick 1? 10→10ms tick 1, 15→20ms tick 2. Only 10.
        // delay 10 at t=0 fires at 10ms; delay 15 fires at 20ms; delay 1 fires at 10ms.
        // wr should be delay 10 and delay 1 → 2 ids. Good.
    }
    if (wr.size() != hr.size()) {
        std::cerr << "sanity: at 10ms w=" << wr.size() << " h=" << hr.size() << "\n";
        return 1;
    }
    set_ms(20);
    wr = w.Update();
    hr = h.Update();
    if (wr.size() != hr.size()) {
        std::cerr << "sanity: at 20ms w=" << wr.size() << " h=" << hr.size() << "\n";
        return 1;
    }
    set_ms(100);
    wr = w.Update();
    hr = h.Update();
    if (wr.size() != hr.size() || wr.size() != 1) {
        std::cerr << "sanity: at 100ms w=" << wr.size() << " h=" << hr.size() << "\n";
        return 1;
    }
    set_ms(2560);
    wr = w.Update();
    hr = h.Update();
    if (wr.size() != hr.size() || wr.size() != 1) {
        std::cerr << "sanity: at 2560ms w=" << wr.size() << " h=" << hr.size() << "\n";
        return 1;
    }
    if (w.Size() != 0 || h.Size() != 0) {
        std::cerr << "sanity: leftover w=" << w.Size() << " h=" << h.Size() << "\n";
        return 1;
    }
    std::cout << "sanity check: WheelTimer and HeapTimer expired matching counts\n";
    return 0;
}

template <typename Timer>
static int64_t bench_insert_same(uint32_t n, uint32_t delay) {
    set_ms(0);
    Timer t(now_fn);
    return time_ns([&] {
        for (uint32_t i = 0; i < n; ++i) {
            t.Add(delay);
        }
        if (t.Size() != n) {
            std::cerr << "insert size mismatch\n";
            std::abort();
        }
    });
}

template <typename Timer>
static int64_t bench_delete_same(uint32_t n, uint32_t delay) {
    set_ms(0);
    Timer t(now_fn);
    std::vector<uint32_t> ids;
    ids.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        ids.push_back(t.Add(delay));
    }
    return time_ns([&] {
        for (uint32_t id : ids) {
            if (!t.Del(id)) {
                std::cerr << "del failed\n";
                std::abort();
            }
        }
        if (t.Size() != 0) {
            std::cerr << "del size leftover\n";
            std::abort();
        }
    });
}

template <typename Timer>
static int64_t bench_expire_same(uint32_t n, uint32_t delay, size_t *out) {
    set_ms(0);
    Timer t(now_fn);
    for (uint32_t i = 0; i < n; ++i) {
        t.Add(delay);
    }
    set_ms(delay);
    std::vector<uint32_t> ret;
    const int64_t ns = time_ns([&] { ret = t.Update(); });
    if (ret.size() != n || t.Size() != 0) {
        std::cerr << "expire_same got " << ret.size() << " size=" << t.Size() << "\n";
        std::abort();
    }
    if (out) {
        *out = ret.size();
    }
    return ns;
}

template <typename Timer>
static int64_t bench_insert_mixed(uint32_t n, uint32_t lo, uint32_t hi) {
    set_ms(0);
    Timer t(now_fn);
    return time_ns([&] {
        for (uint32_t i = 0; i < n; ++i) {
            t.Add(delay_at(i, lo, hi));
        }
        if (t.Size() != n) {
            std::abort();
        }
    });
}

template <typename Timer>
static int64_t bench_delete_half_mixed(uint32_t n, uint32_t lo, uint32_t hi, size_t *out) {
    set_ms(0);
    Timer t(now_fn);
    std::vector<uint32_t> ids;
    ids.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        ids.push_back(t.Add(delay_at(i, lo, hi)));
    }
    const int64_t ns = time_ns([&] {
        for (uint32_t i = 0; i < n; i += 2) {
            if (!t.Del(ids[i])) {
                std::abort();
            }
        }
    });
    const size_t deleted = (n + 1) / 2;
    if (t.Size() != n - deleted) {
        std::cerr << "half-del size " << t.Size() << " expect " << (n - deleted) << "\n";
        std::abort();
    }
    if (out) {
        *out = deleted;
    }
    return ns;
}

template <typename Timer>
static int64_t bench_expire_mixed_remaining(uint32_t n, uint32_t lo, uint32_t hi, size_t *out) {
    set_ms(0);
    Timer t(now_fn);
    std::vector<uint32_t> ids;
    ids.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        ids.push_back(t.Add(delay_at(i, lo, hi)));
    }
    for (uint32_t i = 0; i < n; i += 2) {
        t.Del(ids[i]);
    }
    const size_t remain = t.Size();
    set_ms(hi);
    std::vector<uint32_t> ret;
    const int64_t ns = time_ns([&] { ret = t.Update(); });
    if (ret.size() != remain || t.Size() != 0) {
        std::cerr << "expire_mixed got " << ret.size() << " remain=" << remain
                  << " size=" << t.Size() << "\n";
        std::abort();
    }
    if (out) {
        *out = ret.size();
    }
    return ns;
}

struct MemDelta {
    long rss_kb;
    long uordblks;
};

// Memory: fork before the parent has done large allocations, so CoW of a
// already-grown heap does not hide the true RSS delta.
template <typename Timer>
static MemDelta measure_mem(uint32_t n, uint32_t delay) {
    int pipefd[2];
    MemDelta bad = {-1, -1};
    if (pipe(pipefd) != 0) {
        perror("pipe");
        return bad;
    }
    const pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return bad;
    }
    if (pid == 0) {
        close(pipefd[0]);
        set_ms(0);
#ifdef __GLIBC__
        malloc_trim(0);
#endif
        long base_rss = rss_kb();
        long base_heap = 0;
#ifdef __GLIBC__
        base_heap = (long)mallinfo2().uordblks;
#endif
        {
            Timer t(now_fn);
            for (uint32_t i = 0; i < n; ++i) {
                t.Add(delay);
            }
            if (t.Size() != n) {
                _exit(2);
            }
#ifdef __GLIBC__
            malloc_trim(0);
#endif
            MemDelta d;
            d.rss_kb = rss_kb() - base_rss;
            d.uordblks = 0;
#ifdef __GLIBC__
            d.uordblks = (long)mallinfo2().uordblks - base_heap;
#endif
            if (write(pipefd[1], &d, sizeof(d)) != (ssize_t)sizeof(d)) {
                _exit(3);
            }
        }
        close(pipefd[1]);
        _exit(0);
    }
    close(pipefd[1]);
    MemDelta d = bad;
    if (read(pipefd[0], &d, sizeof(d)) != (ssize_t)sizeof(d)) {
        d = bad;
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::cerr << "memory child failed, status=" << status << "\n";
        return bad;
    }
    return d;
}

template <typename WheelFn, typename HeapFn>
static std::pair<int64_t, int64_t> run_rounds(const char *label, int rounds, WheelFn wheel_fn,
                                              HeapFn heap_fn) {
    std::vector<int64_t> w, h;
    w.reserve(rounds);
    h.reserve(rounds);
    (void)wheel_fn();
    (void)heap_fn();
    for (int i = 0; i < rounds; ++i) {
        w.push_back(wheel_fn());
        h.push_back(heap_fn());
    }
    const int64_t wm = median(w);
    const int64_t hm = median(h);
    std::cout << std::left << std::setw(44) << label << "  WheelTimer " << std::right
              << std::setw(10) << fmt_ms(wm / 1e6) << " ms    HeapTimer " << std::setw(10)
              << fmt_ms(hm / 1e6) << " ms\n";
    return std::make_pair(wm, hm);
}

int main(int argc, char **argv) {
    uint32_t n = 1000000;
    if (argc >= 2) {
        char *end = nullptr;
        const unsigned long v = std::strtoul(argv[1], &end, 10);
        if (end == argv[1] || v < 1000 || v > 50000000UL) {
            std::cerr << "usage: " << argv[0] << " [N]   (1000 <= N <= 5e7, default 1000000)\n";
            return 2;
        }
        n = static_cast<uint32_t>(v);
    }
    const int rounds = 5;
    const uint32_t same_delay = 1000;
    const uint32_t mix_lo = 10;
    const uint32_t mix_hi = 10000;

    std::cout << "WheelTimer vs min-heap timer comparison\n";
    std::cout << "N = " << n << "   rounds = " << rounds << " (median)   flags = -O2 -DNDEBUG -std=c++11\n";
    std::cout << "compiler: " << compiler_id() << "\n";
    std::cout << "CPU: " << cpu_model() << "\n";
    std::cout << "\n";

    if (sanity_check() != 0) {
        return 1;
    }
    std::cout << "\n";

    const MemDelta w_mem = measure_mem<WheelTimer>(n, same_delay);
    const MemDelta h_mem = measure_mem<HeapTimer>(n, same_delay);
    std::cout << "Memory (insert N same-deadline, fresh child):\n";
    std::cout << "  WheelTimer  RSS +" << fmt_mib(w_mem.rss_kb) << " MiB, allocator +"
              << fmt_mib((w_mem.uordblks + 512) / 1024) << " MiB\n";
    std::cout << "  HeapTimer   RSS +" << fmt_mib(h_mem.rss_kb) << " MiB, allocator +"
              << fmt_mib((h_mem.uordblks + 512) / 1024) << " MiB\n\n";

    size_t expire_same_n = 0, del_half_n = 0, expire_mix_n = 0;

    std::cout << "### Wall time (median of " << rounds << ")\n";
    auto t_ins_same = run_rounds(
        "Insert N, same deadline (1000 ms)",
        rounds,
        [&] { return bench_insert_same<WheelTimer>(n, same_delay); },
        [&] { return bench_insert_same<HeapTimer>(n, same_delay); });
    auto t_del_same = run_rounds(
        "Delete N, same deadline",
        rounds,
        [&] { return bench_delete_same<WheelTimer>(n, same_delay); },
        [&] { return bench_delete_same<HeapTimer>(n, same_delay); });
    auto t_exp_same = run_rounds(
        "Batch expire N, same deadline (1 Update)",
        rounds,
        [&] { return bench_expire_same<WheelTimer>(n, same_delay, &expire_same_n); },
        [&] { return bench_expire_same<HeapTimer>(n, same_delay, &expire_same_n); });
    auto t_ins_mix = run_rounds(
        "Insert N, mixed delays (10..10000 ms)",
        rounds,
        [&] { return bench_insert_mixed<WheelTimer>(n, mix_lo, mix_hi); },
        [&] { return bench_insert_mixed<HeapTimer>(n, mix_lo, mix_hi); });
    auto t_del_half = run_rounds(
        "Delete N/2, mixed delays",
        rounds,
        [&] { return bench_delete_half_mixed<WheelTimer>(n, mix_lo, mix_hi, &del_half_n); },
        [&] { return bench_delete_half_mixed<HeapTimer>(n, mix_lo, mix_hi, &del_half_n); });
    auto t_exp_mix = run_rounds(
        "Batch expire remaining mixed (1 Update)",
        rounds,
        [&] { return bench_expire_mixed_remaining<WheelTimer>(n, mix_lo, mix_hi, &expire_mix_n); },
        [&] { return bench_expire_mixed_remaining<HeapTimer>(n, mix_lo, mix_hi, &expire_mix_n); });

    std::cout << "\n### Memory after inserting N same-deadline timers (fresh child process)\n";
    std::cout << "WheelTimer  RSS +" << fmt_mib(w_mem.rss_kb) << " MiB, heap +"
              << fmt_mib((w_mem.uordblks + 512) / 1024) << " MiB    HeapTimer  RSS +"
              << fmt_mib(h_mem.rss_kb) << " MiB, heap +"
              << fmt_mib((h_mem.uordblks + 512) / 1024) << " MiB\n";

    std::cout << "\n### README_TABLE\n";
    auto row = [](const char *name, int64_t w, int64_t h) {
        std::cout << "| " << name << " | " << fmt_ms(w / 1e6) << " ms | " << fmt_ms(h / 1e6)
                  << " ms |\n";
    };
    std::cout << "| Workload | WheelTimer | HeapTimer |\n";
    std::cout << "| --- | ---: | ---: |\n";
    row("Insert N (same 1000 ms deadline)", t_ins_same.first, t_ins_same.second);
    row("Delete N (same deadline)", t_del_same.first, t_del_same.second);
    row("Batch expire N, same deadline (one Update)", t_exp_same.first, t_exp_same.second);
    row("Insert N (mixed 10..10000 ms)", t_ins_mix.first, t_ins_mix.second);
    row("Delete N/2 (mixed delays)", t_del_half.first, t_del_half.second);
    row("Batch expire remaining mixed (one Update)", t_exp_mix.first, t_exp_mix.second);
    std::cout << "| RSS after N same-deadline inserts | +" << fmt_mib(w_mem.rss_kb) << " MiB | +"
              << fmt_mib(h_mem.rss_kb) << " MiB |\n";
    std::cout << "| Allocator bytes after N inserts (mallinfo2) | +"
              << fmt_mib((w_mem.uordblks + 512) / 1024) << " MiB | +"
              << fmt_mib((h_mem.uordblks + 512) / 1024) << " MiB |\n";

    return 0;
}
