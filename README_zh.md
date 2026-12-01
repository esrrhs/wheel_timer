# WheelTimer

[English](README.md) | 中文

C++ Hashed Hierarchical Wheel Timer, inspired by [Folly HHWheelTimer](https://github.com/facebook/folly/blob/main/folly/io/async/HHWheelTimer.h).
header only, no dependencies.

## 算法演示

交互式可视化（教学尺寸 4 层 × 8 槽），**点开即可操作**：

**[▶ 在线算法演示](https://esrrhs.github.io/wheel_timer/)**

（同源文件也可本地打开 [`docs/wheel_timer_demo.html`](docs/wheel_timer_demo.html)，单文件、无构建、无外部依赖。右上角 **EN | 中文** 切换语言，也可用 `?lang=en` / `?lang=zh`。）

演示覆盖与 `wheel_timer.h` 一致的操作：

- **插入 Insert（Add / AddImpl）**：`Add(0)` 进入 `ready_` 队列（不占时间轮槽），在下一次 `Update()` 到期。正的 `delay_ms` 转为 `end_tick`，按 `diff = end_tick - expireTick_` 落入层 0..3，槽位由 `end_tick` 右移后取 mask；并写入 `timer_map_`。
- **触发 Trigger（Update）**：先排空 `ready_`，再推进 `expireTick_`，弹出层 0 当前槽内到期定时器。
- **轮转 Cascade（CascadeTimers）**：层 0 指针回绕（`idx == 0`）时，从高层对应槽取出定时器并重新 `AddImpl`（向下降级，靠近层 0）。
- **删除 Delete（Del）**：按 id 在 `timer_map_` 定位，从 `ready_` 或 bucket 向量 swap-remove 后擦除 map。

播放控制：**播放 / 暂停**、倍速，以及 **跳到下次到期**（空 tick 会快进；有级联或触发时播放动画）。

> 真实参数：`WHEEL_BUCKETS = 4`，`WHEEL_BITS = 8`（每层 256 槽），`DEFAULT_TICK_INTERVAL = 10ms`。演示页使用缩小的 8 槽以便看清级联，数学与源码一致。

```mermaid
flowchart TB
  Add0["Add(0)"] --> Ready["ready_ 队列"]
  Ready -->|"下次 Update: DrainReady"| Fire["返回 expired ids"]
  subgraph L3["层 3 · 最慢"]
    B3["256 slots"]
  end
  subgraph L2["层 2"]
    B2["256 slots"]
  end
  subgraph L1["层 1"]
    B1["256 slots"]
  end
  subgraph L0["层 0 · 最快 / Update 扫描"]
    B0["256 slots · expireTick_ 指针"]
  end
  L3 -->|Cascade 回绕时降级| L2
  L2 -->|Cascade| L1
  L1 -->|Cascade| L0
  L0 -->|到期触发| Fire
```

## 语义说明

### 滴答、层级与最大延迟

时间轮**不是线程安全的**。`Add` / `Del` / `Update` / `Size` 必须在同一线程使用，或由调用方自行加锁。

滴答间隔为 `DEFAULT_TICK_INTERVAL = 10ms`。共 4 层、每层 256 槽（`WHEEL_BITS = 8`）。层由 `diff = end_tick - expireTick_` 决定：

| 层 | `diff`（tick） | 覆盖范围 |
| --- | ---: | ---: |
| 0 | `< 256` | 2.56 秒 |
| 1 | `< 65,536` | 约 10.9 分钟 |
| 2 | `< 16,777,216` | 约 46.6 小时 |
| 3 | 其余 | 直到 `LARGEST_SLOT` |

若 `diff > LARGEST_SLOT`（`0xffffffff` 个 tick），延迟会被**截断**为 `LARGEST_SLOT`，即 `(2^32 − 1) × 10ms` ≈ **497.10 天**。

正延迟按纳秒向上取整到 tick，因此定时器不会在所请求的 `delay_ms` **之前**到期，而会在覆盖该截止时间的第一个 tick 到期。

### `Add(0)` 与就绪队列

`Add(0)` **不占用**时间轮槽。定时器被放入单独的 `ready_` 队列，在**下一次** `Update()` 到期，即使当前 tick 尚未前进（例如空的 `Update()` 已把 `expireTick_` 推到 `now_tick + 1` 之后）。

这样可以避免把零延迟定时器放进与一个 tick 定时器相同的槽：否则要么让 `Add(0)` 等到下一个 tick，要么提前排空该槽时把尚未到期的正延迟定时器一起触发。零延迟到期不会让正延迟提前触发。`Del` 可在下次 `Update()` 前取消 ready 中的定时器。`Size()` 也会计入 ready（它就是 `timer_map_.size()`）。

### 如何调用 `Update()`

在事件循环里按你需要「观察到到期」的频率调用 `Update()` 即可。不必精确地每 10ms 醒一次；但如果间隔很长，`Update()` 仍会走过**每一个错过的 tick**（包括空槽），并可能在回绕时做级联。因此长时间不调用会更费 CPU，即使到期的定时器并不多。本次调用时已经到期的定时器会在这一次 `Update()` 里全部返回（先 ready 队列，再按 tick 顺序扫轮）。

### 复杂度

以下是按实现给出的摊还复杂度（`std::unordered_map` / `std::vector`）：

| 操作 | 开销 |
| --- | --- |
| `Add` / `Add(0)` | **摊还 O(1)**：计算槽位（或推入 `ready_`），`push_back`，写入哈希表。 |
| `Del` | **摊还 O(1)**：哈希查找，从 `ready_` 或 bucket swap-remove，再擦除哈希项。 |
| `Update` | **O(R + Δticks + C + E)**：排空 `R` 个 ready 定时器；从 `expireTick_` 走到 `now_tick` 共 `Δticks` 个 tick；把 `C` 个级联定时器重新 `AddImpl`；弹出 `E` 个层 0 到期定时器。 |
| `Size` | **O(1)** |

`unordered_map` 在最坏情况下可能退化；表中描述的是通常的平均情况。

## Usage
```cpp
WheelTimer t;

// 零延迟：不占时间轮槽，下一次 Update() 即触发。
auto z = t.Add(0);

// add two timers with 1000ms
auto t1 = t.Add(1000);
auto t2 = t.Add(1000);

// delete the second timer
t.Del(t2);

// 零延迟在这里到期；t1 不会（正延迟不会被提前触发）
auto immediate = t.Update();

// wait for 1000ms; tick granularity is 10ms
std::this_thread::sleep_for(std::chrono::milliseconds(1000));

// update the timer, return the expired timers t1
auto ret = t.Update();
```

## 与最小堆定时器的性能对比

`tests/bench_compare.cpp` 把 `WheelTimer` 和一份紧凑的二叉最小堆辅助实现做对比（`HeapTimer` 只存在于该文件中——**不是**第二套产品 API）。两者使用相同的 10ms tick 取整和假时钟。`HeapTimer` 是二叉堆 + id→下标映射（插入 / 删除 O(log n)），外加一个用于 `Add(0)` 的就绪列表。

复现：

```bash
mkdir build && cd build
cmake ..
make wheel_timer_bench_compare
./wheel_timer_bench_compare          # 默认 N=1000000
./wheel_timer_bench_compare 1000000
```

下表是 **5 次计时取中位数**（另有 1 次预热），以及在全新子进程中测到的 RSS / 分配器用量。记录于 2026-12-01（Asia/Shanghai，UTC+8）：

- 机器：Debian GNU/Linux 13 (trixie)，Linux 6.12 x86_64，8 核 Intel Xeon（虚拟机），15 GiB RAM
- 编译器：g++ 14.2.0，编译选项 `-O2 -DNDEBUG -std=c++11`（与项目 `CMakeLists.txt` 在非 Windows 下一致）
- N = 1,000,000 个定时器。混合延迟是 10..10000 ms 的确定性序列。「删除 N/2」删除每隔一个 id。批量到期是时钟跳到截止时间后的**一次** `Update()`。

| 工作负载 | WheelTimer | HeapTimer |
| --- | ---: | ---: |
| 插入 N（同一 1000 ms 截止） | 50.6 ms | 30.6 ms |
| 删除 N（同一截止） | 33.6 ms | 321.2 ms |
| 批量到期 N，同一截止（一次 Update） | 33.3 ms | 313.6 ms |
| 插入 N（混合 10..10000 ms） | 62.1 ms | 53.5 ms |
| 删除 N/2（混合延迟） | 79.2 ms | 87.6 ms |
| 批量到期剩余的混合延迟（一次 Update） | 292.0 ms | 382.5 ms |
| 插入 N 个同一截止定时器后的 RSS | +118.3 MiB | +64.9 MiB |
| 插入 N 后的分配器用量（mallinfo2） | +91.6 MiB | +41.6 MiB |

阅读这些数字时请注意：

- **插入**在这里更利于堆：`WheelTimer` 的每个节点是 `std::shared_ptr` 外加哈希表项，而 `HeapTimer` 只推入紧凑的 `{when, id}`。时间轮 O(1) 的槽位计算在这个 N 下掩盖不了分配成本。
- **删除**和**同一截止的批量到期**更利于时间轮：swap-remove / 排空向量是每个定时器 O(1)，堆则是 O(log n) 的上浮/下沉或弹出。同一截止到期是时间轮的经典优势（一个槽、N 个定时器）。
- **混合延迟的批量到期**仍然是时间轮更快，但 `Update()` 还要走过大约 1000 个 tick（10 s / 10 ms）并可能级联，所以这一行差距更小。
- 在这台虚拟机上，两次进程运行的墙钟时间大约有 10–20% 波动，但相对快慢关系稳定。请在你的机器上重跑二进制以得到本地数字。RSS / `mallinfo2` 在多次运行中保持稳定。

## Build
```bash
mkdir build
cd build
cmake ..
make

./wheel_timer_edge_test      # 确定性边界测试
./wheel_timer_unit_test      # 原有正确性检查（不含百万定时器基准）
./wheel_timer_bench_compare  # WheelTimer 与最小堆对比
# 可选：原测试 + 进程内百万定时器基准
./wheel_timer_test
```

`cmake_minimum_required` 为 3.10。默认 `ctest` 只跑边界测试和单元测试；对比基准和 `wheel_timer_test` 需手动运行（CI 也会跑 `./wheel_timer_test`）。
