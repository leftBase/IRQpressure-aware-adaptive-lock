#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "locks.h"
#include "pinning.h"
#include "timing.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kNumLockWorkers = 4;  // L0..L3 on CPU 0..3
constexpr int kNumBgWorkers = 3;    // B1..B3 on CPU 1..3
constexpr int kMainCpu = 4;         // Main thread (+ Control Plane in Gate 2) on CPU 4
constexpr size_t kMaxSamplesPerCore = 2000000;
constexpr size_t kMaxSamplesCsvRows = 50000;

struct Config {
    std::string lock_name = "ttas";
    int cs_us = 20;
    int non_cs_us = 20;
    int duration_sec = 5;
    int cpark_us = 10;
    std::string mode = "none";  // none | fifo99 (veth added in Gate 2)
    int fifo_period_us = 1000;
    int fifo_burst_us = 200;
    std::string out_dir = "results";
    std::string tag = "gate1_run";
    bool calibrate_cpark = false;
};

struct EventSample {
    uint64_t ts_ns;
    uint64_t wait_ns;
    uint64_t wall_hold_ns;
    uint64_t cpu_hold_ns;
    uint64_t stolen_ns;
};

struct alignas(64) LockWorkerResult {
    int core = 0;
    uint64_t ops = 0;
    uint64_t sum_stolen_ns = 0;
    uint64_t thread_cpu_ns = 0;
    long vol_csw = 0;
    long invol_csw = 0;
    uint64_t wait_p50_ns = 0;
    uint64_t wait_p99_ns = 0;
    uint64_t wall_hold_p50_ns = 0;
    uint64_t wall_hold_p99_ns = 0;
    uint64_t cpu_hold_p50_ns = 0;
    uint64_t cpu_hold_p99_ns = 0;
    double stolen_mean_ns = 0.0;
    uint64_t stolen_p99_ns = 0;
    std::vector<EventSample> samples;
};

struct alignas(64) BgWorkerResult {
    int core = 0;
    uint64_t ops = 0;
    uint64_t thread_cpu_ns = 0;
};

struct alignas(64) InterfererResult {
    uint64_t bursts = 0;
    uint64_t burst_cpu_ns = 0;
};

void print_usage(const char* prog) {
    std::fprintf(
        stderr,
        "Usage: sudo %s [options]\n"
        "  --lock <ttas|mutex|adaptive>   Lock algorithm (default: ttas)\n"
        "  --cs_us <int>                  Critical section CPU time in us (default: 20)\n"
        "  --non_cs_us <int>              Non-CS local work CPU time in us (default: 20)\n"
        "  --duration <sec>               Measurement duration in seconds (default: 5)\n"
        "  --cpark_us <int>               Configured C_park cost in us (default: 10)\n"
        "  --mode <none|fifo99>           Interference mode (default: none; veth in Gate 2)\n"
        "  --fifo_period_us <int>         Mode A period in us (default: 1000)\n"
        "  --fifo_burst_us <int>          Mode A busy-wait burst in us (default: 200)\n"
        "  --out_dir <dir>                Output directory for CSV files (default: results)\n"
        "  --tag <run_id>                 Tag identifier for CSV rows/samples (default: gate1_run)\n"
        "  --calibrate-cpark              Run 50,000-round futex ping-pong C_park calibration\n"
        "  --help                         Show this help message\n",
        prog);
}

int parse_int_arg(const char* flag, const char* val) {
    char* end = nullptr;
    errno = 0;
    long v = std::strtol(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0' || v < INT_MIN || v > INT_MAX) {
        std::fprintf(stderr, "FATAL: invalid integer for %s: '%s'\n", flag, val);
        std::exit(1);
    }
    return static_cast<int>(v);
}

Config parse_args(int argc, char** argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto need_val = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "FATAL: missing value for %s\n", flag);
                std::exit(1);
            }
            return argv[++i];
        };

        if (arg == "--lock") {
            cfg.lock_name = need_val("--lock");
        } else if (arg == "--cs_us") {
            cfg.cs_us = parse_int_arg("--cs_us", need_val("--cs_us"));
        } else if (arg == "--non_cs_us") {
            cfg.non_cs_us = parse_int_arg("--non_cs_us", need_val("--non_cs_us"));
        } else if (arg == "--duration") {
            cfg.duration_sec = parse_int_arg("--duration", need_val("--duration"));
        } else if (arg == "--cpark_us") {
            cfg.cpark_us = parse_int_arg("--cpark_us", need_val("--cpark_us"));
        } else if (arg == "--mode") {
            cfg.mode = need_val("--mode");
        } else if (arg == "--fifo_period_us") {
            cfg.fifo_period_us = parse_int_arg("--fifo_period_us", need_val("--fifo_period_us"));
        } else if (arg == "--fifo_burst_us") {
            cfg.fifo_burst_us = parse_int_arg("--fifo_burst_us", need_val("--fifo_burst_us"));
        } else if (arg == "--out_dir") {
            cfg.out_dir = need_val("--out_dir");
        } else if (arg == "--tag") {
            cfg.tag = need_val("--tag");
        } else if (arg == "--calibrate-cpark") {
            cfg.calibrate_cpark = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "FATAL: unknown argument '%s'\n", arg.c_str());
            print_usage(argv[0]);
            std::exit(1);
        }
    }

    if (cfg.calibrate_cpark) {
        return cfg;
    }

    if (cfg.lock_name != "ttas" && cfg.lock_name != "mutex" && cfg.lock_name != "adaptive") {
        if (cfg.lock_name == "backoff" || cfg.lock_name == "flexguard" || cfg.lock_name == "ours") {
            std::fprintf(stderr, "FATAL: lock '%s' is scheduled for Gate 2 (Gate 1 supports: ttas, mutex, adaptive)\n",
                         cfg.lock_name.c_str());
        } else {
            std::fprintf(stderr, "FATAL: unsupported lock '%s'\n", cfg.lock_name.c_str());
        }
        std::exit(1);
    }

    if (cfg.mode != "none" && cfg.mode != "fifo99") {
        if (cfg.mode == "veth") {
            std::fprintf(stderr, "FATAL: mode 'veth' is scheduled for Gate 2 (Gate 1 supports: none, fifo99)\n");
        } else {
            std::fprintf(stderr, "FATAL: unsupported mode '%s'\n", cfg.mode.c_str());
        }
        std::exit(1);
    }

    if (cfg.cs_us < 0 || cfg.non_cs_us < 0 || cfg.duration_sec <= 0 || cfg.cpark_us < 0) {
        std::fprintf(stderr, "FATAL: invalid negative or zero timing parameter\n");
        std::exit(1);
    }

    if (cfg.mode == "fifo99") {
        if (cfg.fifo_period_us <= 0 || cfg.fifo_burst_us < 0 || cfg.fifo_burst_us >= cfg.fifo_period_us) {
            std::fprintf(stderr,
                         "FATAL: fifo99 requires 0 <= fifo_burst_us (%d) < fifo_period_us (%d)\n",
                         cfg.fifo_burst_us, cfg.fifo_period_us);
            std::exit(1);
        }
    }

    return cfg;
}

void ensure_dir_exists(const std::string& path) {
    if (path.empty() || path == ".") {
        return;
    }
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' || i + 1 == path.size()) {
            if (cur == "/") {
                continue;
            }
            struct stat st {};
            if (stat(cur.c_str(), &st) == 0) {
                if (!S_ISDIR(st.st_mode)) {
                    std::fprintf(stderr, "FATAL: '%s' exists and is not a directory\n", cur.c_str());
                    std::exit(1);
                }
            } else {
                if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) {
                    std::perror(("FATAL: mkdir(" + cur + ") failed").c_str());
                    std::exit(1);
                }
            }
        }
    }
}

bool file_needs_header(const std::string& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) {
        return true;
    }
    return st.st_size == 0;
}

// SPEC 3.4: 2-thread ping-pong futex_wait/futex_wake benchmark pinned to CPU 0 & CPU 1
// over 50,000 rounds -> prints measured median & mean C_park in us.
int run_calibrate_cpark() {
    alarm(30);  // VM Freeze Guard

    int ncpus = exp_util::get_online_cpu_count();
    if (ncpus < 2) {
        std::fprintf(stderr, "FATAL: --calibrate-cpark requires at least 2 CPUs (found %d)\n", ncpus);
        return 1;
    }
    if (ncpus > kMainCpu) {
        exp_util::pin_and_set_policy(kMainCpu, SCHED_OTHER, 0);
    }

    constexpr size_t kWarmupRounds = 1000;
    constexpr size_t kMeasureRounds = 50000;

    alignas(64) std::atomic<uint32_t> turn{0};
    alignas(64) std::atomic<uint32_t> peer_ready{0};

    std::vector<uint64_t> rtt_ns;
    rtt_ns.reserve(kMeasureRounds);

    std::thread responder([&]() {
        exp_util::pin_and_set_policy(1, SCHED_FIFO, 10);
        peer_ready.store(1, std::memory_order_release);
        for (size_t i = 0; i < kWarmupRounds + kMeasureRounds; ++i) {
            while (turn.load(std::memory_order_acquire) != 1) {
                exp_lock::futex_wait_u32(&turn, 0);
            }
            turn.store(0, std::memory_order_release);
            exp_lock::futex_wake_u32(&turn, 1);
        }
    });

    std::thread initiator([&]() {
        exp_util::pin_and_set_policy(0, SCHED_FIFO, 10);
        while (peer_ready.load(std::memory_order_acquire) == 0) {
            exp_lock::cpu_relax();
        }
        // Let responder enter futex_wait cleanly before round 0.
        exp_util::sleep_ns_monotonic(5000000ULL);

        for (size_t i = 0; i < kWarmupRounds + kMeasureRounds; ++i) {
            uint64_t t0 = exp_util::now_mono_ns();
            turn.store(1, std::memory_order_release);
            exp_lock::futex_wake_u32(&turn, 1);
            while (turn.load(std::memory_order_acquire) != 0) {
                exp_lock::futex_wait_u32(&turn, 1);
            }
            uint64_t t1 = exp_util::now_mono_ns();
            if (i >= kWarmupRounds) {
                rtt_ns.push_back(t1 - t0);
            }
        }
    });

    initiator.join();
    responder.join();

    uint64_t sum_ns = 0;
    for (uint64_t v : rtt_ns) {
        sum_ns += v;
    }
    std::sort(rtt_ns.begin(), rtt_ns.end());

    double rtt_med_us = static_cast<double>(exp_util::percentile_sorted(rtt_ns, 50.0)) / 1000.0;
    double rtt_mean_us = (static_cast<double>(sum_ns) / static_cast<double>(rtt_ns.size())) / 1000.0;
    double rtt_p99_us = static_cast<double>(exp_util::percentile_sorted(rtt_ns, 99.0)) / 1000.0;

    // One full ping-pong RTT contains two futex_wait + futex_wake transitions.
    std::printf("[calibrate-cpark] rounds=%zu (CPU 0 <-> CPU 1, SCHED_FIFO 10)\n", kMeasureRounds);
    std::printf("[calibrate-cpark] futex_rtt_us: median=%.3f mean=%.3f p99=%.3f\n",
                rtt_med_us, rtt_mean_us, rtt_p99_us);
    std::printf("[calibrate-cpark] cpark_us (one-way = rtt/2): median=%.3f mean=%.3f p99=%.3f\n",
                rtt_med_us / 2.0, rtt_mean_us / 2.0, rtt_p99_us / 2.0);
    return 0;
}

template <typename LockT>
void run_benchmark(const Config& cfg, double iters_per_us) {
    const uint64_t cs_iters =
        static_cast<uint64_t>(std::llround(iters_per_us * static_cast<double>(cfg.cs_us)));
    const uint64_t non_cs_iters =
        static_cast<uint64_t>(std::llround(iters_per_us * static_cast<double>(cfg.non_cs_us)));
    const bool use_fifo99 = (cfg.mode == "fifo99" && cfg.fifo_burst_us > 0);
    const uint64_t fifo_burst_iters =
        use_fifo99
            ? static_cast<uint64_t>(std::llround(iters_per_us * static_cast<double>(cfg.fifo_burst_us)))
            : 0;

    // Pre-compute per-core sample capacity (SPEC 0.4: zero malloc inside measurement loop).
    const double approx_cycle_us = std::max(1.0, static_cast<double>(cfg.cs_us + cfg.non_cs_us));
    const size_t est_iters_per_core = static_cast<size_t>(
        (static_cast<double>(cfg.duration_sec) * 1e6 / approx_cycle_us) * 1.5 + 65536.0);
    const size_t reserve_cap = std::min(est_iters_per_core, kMaxSamplesPerCore);

    LockT lock;
    alignas(64) uint64_t shared_counter = 0;
    alignas(64) uint64_t shared_buf[exp_util::kWorkBufElems] = {};
    for (size_t i = 0; i < exp_util::kWorkBufElems; ++i) {
        shared_buf[i] = 0x55aa55aa12345678ULL ^ (static_cast<uint64_t>(i) * 0x9e3779b97f4a7c15ULL);
    }

    exp_util::SampleRing sample_rings[kNumLockWorkers];

    alignas(64) std::atomic<uint32_t> ready_count{0};
    alignas(64) std::atomic<uint32_t> start_futex{0};
    alignas(64) std::atomic<bool> stop_flag{false};

    LockWorkerResult lock_res[kNumLockWorkers];
    BgWorkerResult bg_res[kNumBgWorkers];
    InterfererResult fifo_res;

    // 1) Launch Background Workers B1..B3 on CPU 1..3 (SCHED_IDLE 0) first so they finish
    //    setup & park on start_futex before SCHED_FIFO lock workers start spinning.
    std::vector<std::thread> bg_threads;
    bg_threads.reserve(kNumBgWorkers);
    for (int i = 0; i < kNumBgWorkers; ++i) {
        int cpu = i + 1;
        bg_res[i].core = cpu;
        bg_threads.emplace_back([&, i, cpu]() {
            exp_util::pin_and_set_policy(cpu, SCHED_IDLE, 0);

            // 4 KB thread-local array (512 * 8B = 4096B -> fits in 48KB L1d, zero L3 pollution).
            constexpr size_t kBgElems = 512;
            constexpr size_t kBgMask = kBgElems - 1;
            alignas(64) uint64_t bg_buf[kBgElems] = {};
            for (size_t k = 0; k < kBgElems; ++k) {
                bg_buf[k] = 0xa5a5a5a5deadbeefULL ^ (static_cast<uint64_t>(k) * 0x9e3779b97f4a7c15ULL);
            }

            // Capture thread CPU time before parking on start_futex so even 100%-starved
            // workers produce an accurate ~0% CPU share upon shutdown.
            uint64_t cpu_start = exp_util::now_thread_cpu_ns();
            ready_count.fetch_add(1, std::memory_order_release);
            while (start_futex.load(std::memory_order_acquire) == 0) {
                exp_lock::futex_wait_u32(&start_futex, 0);
            }

            uint64_t ops = 0;
            uint64_t acc = 0x13579bdf2468ace0ULL ^ static_cast<uint64_t>(cpu);
            size_t pos = 0;
            while (!stop_flag.load(std::memory_order_relaxed)) {
                // 1 op = 500 xorshift/accumulate iterations (~0.5-1 us, SPEC 3.3).
                for (int step = 0; step < 500; ++step) {
                    acc ^= acc << 13;
                    acc ^= acc >> 7;
                    acc ^= acc << 17;
                    size_t idx = (pos++) & kBgMask;
                    bg_buf[idx] ^= acc;
                    acc += bg_buf[idx];
                }
                asm volatile("" : "+r"(acc) : : "memory");
                ++ops;
            }

            uint64_t cpu_end = exp_util::now_thread_cpu_ns();
            bg_res[i].ops = ops;
            bg_res[i].thread_cpu_ns = (cpu_end >= cpu_start) ? (cpu_end - cpu_start) : 0;
        });
    }

    // 2) Launch Lock Workers L0..L3 on CPU 0..3 (SCHED_FIFO 10).
    std::vector<std::thread> lock_threads;
    lock_threads.reserve(kNumLockWorkers);
    for (int c = 0; c < kNumLockWorkers; ++c) {
        lock_res[c].core = c;
        lock_threads.emplace_back([&, c]() {
            exp_util::pin_current_thread_to_cpu(c);

            // Pre-allocate and pre-fault all pages locally BEFORE entering SCHED_FIFO measurement.
            lock_res[c].samples.resize(reserve_cap);
            lock_res[c].samples.clear();

            alignas(64) uint64_t local_buf[exp_util::kWorkBufElems] = {};
            for (size_t k = 0; k < exp_util::kWorkBufElems; ++k) {
                local_buf[k] = 0x33cc33cc87654321ULL ^
                               (static_cast<uint64_t>(k + static_cast<size_t>(c)) * 0x9e3779b97f4a7c15ULL);
            }

            exp_util::set_current_thread_policy(SCHED_FIFO, 10);

            ready_count.fetch_add(1, std::memory_order_release);
            while (start_futex.load(std::memory_order_acquire) == 0) {
                exp_lock::futex_wait_u32(&start_futex, 0);
            }

            struct rusage ru_start = exp_util::get_thread_rusage();
            uint64_t cpu_start = exp_util::now_thread_cpu_ns();

            uint64_t ops = 0;
            uint64_t sum_stolen = 0;
            uint64_t cs_seed = 0x1111222233334444ULL ^ static_cast<uint64_t>(c);
            uint64_t non_cs_seed = 0x9999888877776666ULL ^ static_cast<uint64_t>(c);
            auto& local_samples = lock_res[c].samples;

            while (!stop_flag.load(std::memory_order_relaxed)) {
                uint64_t t_wait_start = exp_util::now_mono_ns();
                lock.lock(c);
                uint64_t t_wall_start = exp_util::now_mono_ns();
                uint64_t t_cpu_start = exp_util::now_thread_cpu_ns();

                // Critical Section: increment shared_counter + exact fixed-iteration CPU loop.
                shared_counter += 1;
                cs_seed = exp_util::run_compute_iters(cs_iters, shared_buf, exp_util::kWorkBufMask, cs_seed);

                uint64_t t_wall_end = exp_util::now_mono_ns();
                uint64_t t_cpu_end = exp_util::now_thread_cpu_ns();
                lock.unlock();

                uint64_t wait_ns = (t_wall_start >= t_wait_start) ? (t_wall_start - t_wait_start) : 0;
                uint64_t wall_hold_ns = (t_wall_end >= t_wall_start) ? (t_wall_end - t_wall_start) : 0;
                uint64_t cpu_hold_ns = (t_cpu_end >= t_cpu_start) ? (t_cpu_end - t_cpu_start) : 0;
                uint64_t stolen_ns = (wall_hold_ns > cpu_hold_ns) ? (wall_hold_ns - cpu_hold_ns) : 0;

                sum_stolen += stolen_ns;
                if ((ops & 15ULL) == 0ULL) {
                    sample_rings[c].push(wall_hold_ns);
                }
                if (local_samples.size() < local_samples.capacity()) {
                    local_samples.push_back(EventSample{
                        t_wall_end, wait_ns, wall_hold_ns, cpu_hold_ns, stolen_ns});
                }
                ++ops;

                // Non-CS: fixed-iteration local work.
                non_cs_seed = exp_util::run_compute_iters(
                    non_cs_iters, local_buf, exp_util::kWorkBufMask, non_cs_seed);
            }

            uint64_t cpu_end = exp_util::now_thread_cpu_ns();
            struct rusage ru_end = exp_util::get_thread_rusage();

            asm volatile("" : "+r"(cs_seed), "+r"(non_cs_seed) : : "memory");
            lock_res[c].ops = ops;
            lock_res[c].sum_stolen_ns = sum_stolen;
            lock_res[c].thread_cpu_ns = (cpu_end >= cpu_start) ? (cpu_end - cpu_start) : 0;
            lock_res[c].vol_csw = ru_end.ru_nvcsw - ru_start.ru_nvcsw;
            lock_res[c].invol_csw = ru_end.ru_nivcsw - ru_start.ru_nivcsw;
        });
    }

    // 3) Optional Mode A Interferer on CPU 0 (SCHED_FIFO 99).
    std::thread fifo_thread;
    if (use_fifo99) {
        fifo_thread = std::thread([&]() {
            exp_util::pin_and_set_policy(0, SCHED_FIFO, 99);

            alignas(64) uint64_t int_buf[exp_util::kWorkBufElems] = {};
            for (size_t k = 0; k < exp_util::kWorkBufElems; ++k) {
                int_buf[k] = 0x7777666655554444ULL ^ (static_cast<uint64_t>(k) * 0x9e3779b97f4a7c15ULL);
            }

            const uint64_t sleep_ns =
                static_cast<uint64_t>(cfg.fifo_period_us - cfg.fifo_burst_us) * 1000ULL;

            ready_count.fetch_add(1, std::memory_order_release);
            while (start_futex.load(std::memory_order_acquire) == 0) {
                exp_lock::futex_wait_u32(&start_futex, 0);
            }

            uint64_t seed = 0xabcdef0123456789ULL;
            uint64_t bursts = 0;
            uint64_t burst_cpu_ns = 0;
            while (!stop_flag.load(std::memory_order_relaxed)) {
                exp_util::sleep_ns_monotonic(sleep_ns, &stop_flag);
                if (stop_flag.load(std::memory_order_relaxed)) {
                    break;
                }
                uint64_t b0 = exp_util::now_thread_cpu_ns();
                seed = exp_util::run_compute_iters(fifo_burst_iters, int_buf, exp_util::kWorkBufMask, seed);
                uint64_t b1 = exp_util::now_thread_cpu_ns();
                burst_cpu_ns += (b1 >= b0) ? (b1 - b0) : 0;
                ++bursts;
            }
            asm volatile("" : "+r"(seed) : : "memory");
            fifo_res.bursts = bursts;
            fifo_res.burst_cpu_ns = burst_cpu_ns;
        });
    }

    const uint32_t expected_ready =
        static_cast<uint32_t>(kNumBgWorkers + kNumLockWorkers + (use_fifo99 ? 1 : 0));
    while (ready_count.load(std::memory_order_acquire) < expected_ready) {
        exp_util::sleep_ns_monotonic(1000000ULL);
    }
    // Brief settle so all threads enter futex_wait before broadcast wake.
    exp_util::sleep_ns_monotonic(10000000ULL);

    // Start measurement window on CPU 4.
    const uint64_t t_bench_start = exp_util::now_mono_ns();
    start_futex.store(1, std::memory_order_release);
    exp_lock::futex_wake_u32(&start_futex, INT_MAX);

    exp_util::sleep_ns_monotonic(static_cast<uint64_t>(cfg.duration_sec) * 1000000000ULL);

    stop_flag.store(true, std::memory_order_release);
    const uint64_t t_bench_end = exp_util::now_mono_ns();

    // Join in strict descending priority order: FIFO 99 -> FIFO 10 -> IDLE 0.
    if (use_fifo99) {
        fifo_thread.join();
    }
    for (auto& t : lock_threads) {
        t.join();
    }
    for (auto& t : bg_threads) {
        t.join();
    }

    // SPEC 0.6: Mandatory Correctness Invariant
    uint64_t total_lock_ops = 0;
    for (int c = 0; c < kNumLockWorkers; ++c) {
        total_lock_ops += lock_res[c].ops;
    }
    if (shared_counter != total_lock_ops) {
        std::fprintf(stderr,
                     "FATAL: Integrity Assert FAILED! shared_counter=%llu != sum(lock_worker_ops)=%llu\n",
                     static_cast<unsigned long long>(shared_counter),
                     static_cast<unsigned long long>(total_lock_ops));
        std::exit(1);
    }

    // Post-processing (all workers joined -> allocation & CSV I/O permitted).
    const double elapsed_sec =
        static_cast<double>(t_bench_end - t_bench_start) / 1e9;
    const double elapsed_ns = static_cast<double>(t_bench_end - t_bench_start);

    std::vector<uint64_t> all_waits;
    size_t total_samples = 0;
    for (int c = 0; c < kNumLockWorkers; ++c) {
        total_samples += lock_res[c].samples.size();
    }
    all_waits.reserve(total_samples);

    double sum_lock_cpu_pct = 0.0;
    for (int c = 0; c < kNumLockWorkers; ++c) {
        auto& lr = lock_res[c];
        std::vector<uint64_t> waits;
        std::vector<uint64_t> walls;
        std::vector<uint64_t> cpus;
        std::vector<uint64_t> stolens;
        waits.reserve(lr.samples.size());
        walls.reserve(lr.samples.size());
        cpus.reserve(lr.samples.size());
        stolens.reserve(lr.samples.size());

        for (const auto& s : lr.samples) {
            waits.push_back(s.wait_ns);
            walls.push_back(s.wall_hold_ns);
            cpus.push_back(s.cpu_hold_ns);
            stolens.push_back(s.stolen_ns);
            all_waits.push_back(s.wait_ns);
        }

        std::sort(waits.begin(), waits.end());
        std::sort(walls.begin(), walls.end());
        std::sort(cpus.begin(), cpus.end());
        std::sort(stolens.begin(), stolens.end());

        lr.wait_p50_ns = exp_util::percentile_sorted(waits, 50.0);
        lr.wait_p99_ns = exp_util::percentile_sorted(waits, 99.0);
        lr.wall_hold_p50_ns = exp_util::percentile_sorted(walls, 50.0);
        lr.wall_hold_p99_ns = exp_util::percentile_sorted(walls, 99.0);
        lr.cpu_hold_p50_ns = exp_util::percentile_sorted(cpus, 50.0);
        lr.cpu_hold_p99_ns = exp_util::percentile_sorted(cpus, 99.0);
        lr.stolen_mean_ns =
            (lr.ops > 0) ? (static_cast<double>(lr.sum_stolen_ns) / static_cast<double>(lr.ops)) : 0.0;
        lr.stolen_p99_ns = exp_util::percentile_sorted(stolens, 99.0);

        sum_lock_cpu_pct += 100.0 * static_cast<double>(lr.thread_cpu_ns) / elapsed_ns;
    }

    std::sort(all_waits.begin(), all_waits.end());
    const uint64_t agg_p50_wait_ns = exp_util::percentile_sorted(all_waits, 50.0);
    const uint64_t agg_p99_wait_ns = exp_util::percentile_sorted(all_waits, 99.0);

    uint64_t total_bg_ops = 0;
    double sum_bg_cpu_pct = 0.0;
    for (int i = 0; i < kNumBgWorkers; ++i) {
        total_bg_ops += bg_res[i].ops;
        sum_bg_cpu_pct += 100.0 * static_cast<double>(bg_res[i].thread_cpu_ns) / elapsed_ns;
    }

    const double total_lock_ops_s = static_cast<double>(total_lock_ops) / elapsed_sec;
    const double total_bg_ops_s = static_cast<double>(total_bg_ops) / elapsed_sec;
    const double avg_bg_cpu_pct = sum_bg_cpu_pct / static_cast<double>(kNumBgWorkers);
    const double avg_lock_cpu_pct = sum_lock_cpu_pct / static_cast<double>(kNumLockWorkers);
    const int burst_param = (cfg.mode == "fifo99") ? cfg.fifo_burst_us : 0;

    // Gate 1 uses L0 rusage context switches as CPU 0 switch proxy; Gate 2 replaces with eBPF counter.
    const long cpu0_sched_switch_cnt = lock_res[0].vol_csw + lock_res[0].invol_csw;

    // Ensure output directory exists and dump CSV 1..3 (SPEC 8).
    ensure_dir_exists(cfg.out_dir);

    // CSV 1: summary.csv
    {
        std::string path = cfg.out_dir + "/summary.csv";
        bool need_hdr = file_needs_header(path);
        std::ofstream ofs(path, std::ios::app);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        if (need_hdr) {
            ofs << "tag,lock,mode,cs_us,burst_param,total_lock_ops_s,total_bg_ops_s,"
                   "avg_bg_cpu_pct,avg_lock_cpu_pct,p50_wait_ns,p99_wait_ns,"
                   "cpu0_wall_p99_ns,cpu0_cpu_p99_ns,cpu0_stolen_mean_ns,"
                   "cpu0_softirq_ns,cpu0_softirq_cnt,cpu0_E_D2_us2,"
                   "cpu0_sched_switch_cnt,cpu0_ksoftirqd_cnt,ctrl_mean_us\n";
        }
        ofs << std::fixed << std::setprecision(2)
            << cfg.tag << ","
            << cfg.lock_name << ","
            << cfg.mode << ","
            << cfg.cs_us << ","
            << burst_param << ","
            << total_lock_ops_s << ","
            << total_bg_ops_s << ","
            << avg_bg_cpu_pct << ","
            << avg_lock_cpu_pct << ","
            << agg_p50_wait_ns << ","
            << agg_p99_wait_ns << ","
            << lock_res[0].wall_hold_p99_ns << ","
            << lock_res[0].cpu_hold_p99_ns << ","
            << lock_res[0].stolen_mean_ns << ","
            << 0 << ","
            << 0 << ","
            << 0.0 << ","
            << cpu0_sched_switch_cnt << ","
            << 0 << ","
            << 0.0 << "\n";
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // CSV 2: per_core.csv
    {
        std::string path = cfg.out_dir + "/per_core.csv";
        bool need_hdr = file_needs_header(path);
        std::ofstream ofs(path, std::ios::app);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        if (need_hdr) {
            ofs << "tag,lock,core,lock_ops_s,bg_ops_s,lock_cpu_pct,bg_cpu_pct,"
                   "vol_csw,invol_csw,wait_p50_ns,wait_p99_ns,"
                   "wall_hold_p50_ns,wall_hold_p99_ns,cpu_hold_p50_ns,cpu_hold_p99_ns,"
                   "stolen_mean_ns,stolen_p99_ns\n";
        }
        ofs << std::fixed << std::setprecision(2);
        for (int c = 0; c < kNumLockWorkers; ++c) {
            const auto& lr = lock_res[c];
            double lock_ops_s = static_cast<double>(lr.ops) / elapsed_sec;
            double lock_cpu_pct = 100.0 * static_cast<double>(lr.thread_cpu_ns) / elapsed_ns;
            double bg_ops_s = 0.0;
            double bg_cpu_pct = 0.0;
            if (c >= 1 && c <= kNumBgWorkers) {
                const auto& br = bg_res[c - 1];
                bg_ops_s = static_cast<double>(br.ops) / elapsed_sec;
                bg_cpu_pct = 100.0 * static_cast<double>(br.thread_cpu_ns) / elapsed_ns;
            }
            ofs << cfg.tag << ","
                << cfg.lock_name << ","
                << c << ","
                << lock_ops_s << ","
                << bg_ops_s << ","
                << lock_cpu_pct << ","
                << bg_cpu_pct << ","
                << lr.vol_csw << ","
                << lr.invol_csw << ","
                << lr.wait_p50_ns << ","
                << lr.wait_p99_ns << ","
                << lr.wall_hold_p50_ns << ","
                << lr.wall_hold_p99_ns << ","
                << lr.cpu_hold_p50_ns << ","
                << lr.cpu_hold_p99_ns << ","
                << lr.stolen_mean_ns << ","
                << lr.stolen_p99_ns << "\n";
        }
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // CSV 3: <tag>_samples.csv (subsampled up to 50,000 rows/run)
    {
        std::string filename = cfg.tag.empty() ? "samples.csv" : (cfg.tag + "_samples.csv");
        std::string path = cfg.out_dir + "/" + filename;
        std::ofstream ofs(path, std::ios::trunc);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        ofs << "timestamp_ns,core,lock_wait_ns,wall_hold_ns,cpu_hold_ns,stolen_ns\n";

        const size_t stride = std::max<size_t>(
            1, (total_samples + kMaxSamplesCsvRows - 1) / kMaxSamplesCsvRows);
        size_t emitted = 0;
        size_t global_idx = 0;
        for (int c = 0; c < kNumLockWorkers; ++c) {
            for (const auto& s : lock_res[c].samples) {
                if ((global_idx++ % stride) == 0 && emitted < kMaxSamplesCsvRows) {
                    uint64_t rel_ts = (s.ts_ns >= t_bench_start) ? (s.ts_ns - t_bench_start) : 0;
                    ofs << rel_ts << ","
                        << c << ","
                        << s.wait_ns << ","
                        << s.wall_hold_ns << ","
                        << s.cpu_hold_ns << ","
                        << s.stolen_ns << "\n";
                    ++emitted;
                }
            }
        }
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // Human-readable stdout summary
    std::printf(
        "[gate1] tag=%s lock=%s mode=%s cs_us=%d burst_us=%d elapsed=%.3fs\n"
        "  integrity: PASS (shared_counter=%llu == sum_ops)\n"
        "  throughput: lock_ops/s=%.1f  bg_ops/s=%.1f  avg_bg_cpu=%.2f%%  avg_lock_cpu=%.2f%%\n"
        "  wait_ns:    p50=%llu  p99=%llu\n"
        "  cpu0_hold:  wall_p50=%.2fus wall_p99=%.2fus | cpu_p50=%.2fus cpu_p99=%.2fus | stolen_mean=%.2fus\n"
        "  cpu0_csw:   L0 vol=%ld invol=%ld",
        cfg.tag.c_str(), cfg.lock_name.c_str(), cfg.mode.c_str(), cfg.cs_us, burst_param, elapsed_sec,
        static_cast<unsigned long long>(shared_counter),
        total_lock_ops_s, total_bg_ops_s, avg_bg_cpu_pct, avg_lock_cpu_pct,
        static_cast<unsigned long long>(agg_p50_wait_ns),
        static_cast<unsigned long long>(agg_p99_wait_ns),
        static_cast<double>(lock_res[0].wall_hold_p50_ns) / 1000.0,
        static_cast<double>(lock_res[0].wall_hold_p99_ns) / 1000.0,
        static_cast<double>(lock_res[0].cpu_hold_p50_ns) / 1000.0,
        static_cast<double>(lock_res[0].cpu_hold_p99_ns) / 1000.0,
        lock_res[0].stolen_mean_ns / 1000.0,
        lock_res[0].vol_csw, lock_res[0].invol_csw);
    if (use_fifo99) {
        double avg_burst_us =
            (fifo_res.bursts > 0)
                ? (static_cast<double>(fifo_res.burst_cpu_ns) / static_cast<double>(fifo_res.bursts) / 1000.0)
                : 0.0;
        std::printf(" | fifo99 bursts=%llu avg_burst=%.2fus",
                    static_cast<unsigned long long>(fifo_res.bursts), avg_burst_us);
    }
    std::printf("\n");
}

}  // namespace

int main(int argc, char** argv) {
    Config cfg = parse_args(argc, argv);

    if (cfg.calibrate_cpark) {
        return run_calibrate_cpark();
    }

    // SPEC 0.3: VM Freeze Guard — unconditionally terminate if SCHED_FIFO ever hangs.
    alarm(static_cast<unsigned int>(cfg.duration_sec + 15));

    int ncpus = exp_util::get_online_cpu_count();
    if (ncpus < 5) {
        std::fprintf(stderr,
                     "FATAL: Gate 1 requires at least 5 online CPUs (CPU 0..4; 6 vCPUs recommended). Found %d.\n",
                     ncpus);
        return 1;
    }
    if (ncpus < 6) {
        std::fprintf(stderr,
                     "WARNING: Spec recommends 6 vCPUs (CPU 0..5). Running Gate 1 on %d CPUs.\n",
                     ncpus);
    }

    // SPEC 3.1: Calibrate fixed-iteration CPU loop single-threaded on CPU 0 before spawning workers.
    exp_util::pin_and_set_policy(0, SCHED_OTHER, 0);
    double iters_per_us = exp_util::calibrate_iters_per_us();
    std::printf("[calibration] CPU 0 iters_per_us=%.3f (cs_us=%d -> %llu iters, non_cs_us=%d -> %llu iters)\n",
                iters_per_us,
                cfg.cs_us,
                static_cast<unsigned long long>(std::llround(iters_per_us * cfg.cs_us)),
                cfg.non_cs_us,
                static_cast<unsigned long long>(std::llround(iters_per_us * cfg.non_cs_us)));

    // Move main thread to CPU 4 (SPEC 2) before launching any worker threads.
    exp_util::pin_and_set_policy(kMainCpu, SCHED_OTHER, 0);

    if (cfg.lock_name == "ttas") {
        run_benchmark<exp_lock::TtasLock>(cfg, iters_per_us);
    } else if (cfg.lock_name == "mutex") {
        run_benchmark<exp_lock::MutexLock>(cfg, iters_per_us);
    } else if (cfg.lock_name == "adaptive") {
        run_benchmark<exp_lock::AdaptiveMutexLock>(cfg, iters_per_us);
    }

    return 0;
}
