#pragma once

#include <sys/resource.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// `CLOCK_MONOTONIC` vs `CLOCK_THREAD_CPUTIME_ID` + 고정 반복 캘리브레이션 + `SampleRing`(128칸, 1/1 매 반복 기록)

//선점돼도 `cpu_hold_ns`는 고정, `wall_hold_ns`만 팽창 (v4 반응성 10배 개선)

namespace exp_util {

inline uint64_t now_ns(clockid_t clk) {
    struct timespec ts {};
    if (clock_gettime(clk, &ts) != 0) {
        std::perror("FATAL: clock_gettime failed");
        std::exit(1);
    }
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

inline uint64_t now_mono_ns() {
    return now_ns(CLOCK_MONOTONIC);
}

inline uint64_t now_thread_cpu_ns() {
    return now_ns(CLOCK_THREAD_CPUTIME_ID);
}

inline struct rusage get_thread_rusage() {
    struct rusage ru {};
    if (getrusage(RUSAGE_THREAD, &ru) != 0) {
        std::perror("FATAL: getrusage(RUSAGE_THREAD) failed");
        std::exit(1);
    }
    return ru;
}

inline void sleep_ns_monotonic(uint64_t ns, const std::atomic<bool>* stop_flag = nullptr) {
    if (ns == 0) {
        return;
    }
    struct timespec req {};
    req.tv_sec = static_cast<time_t>(ns / 1000000000ULL);
    req.tv_nsec = static_cast<long>(ns % 1000000000ULL);

    while (true) {
        struct timespec rem {};
        int rc = clock_nanosleep(CLOCK_MONOTONIC, 0, &req, &rem);
        if (rc == 0) {
            return;
        }
        if (rc == EINTR) {
            if (stop_flag != nullptr && stop_flag->load(std::memory_order_relaxed)) {
                return;
            }
            req = rem;
            continue;
        }
        std::fprintf(stderr, "FATAL: clock_nanosleep failed: %s (%d)\n", std::strerror(rc), rc);
        std::exit(1);
    }
}

// 256-byte shared array (32 * 8 bytes = 4 cache lines) for Critical Section work (SPEC 3.1).
static constexpr size_t kWorkBufElems = 32;
static constexpr size_t kWorkBufMask = kWorkBufElems - 1;

// Fixed-iteration deterministic CPU compute kernel.
// MUST NOT check CLOCK_MONOTONIC inside CS so IRQ preemption accurately inflates wall_hold_ns
// while preserving constant cpu_hold_ns.
inline uint64_t run_compute_iters(uint64_t iters, uint64_t* buf, size_t mask, uint64_t seed) {
    uint64_t acc = (seed != 0) ? seed : 0x9e3779b97f4a7c15ULL;
    for (uint64_t i = 0; i < iters; ++i) {
        acc ^= acc << 13;
        acc ^= acc >> 7;
        acc ^= acc << 17;
        size_t idx = static_cast<size_t>(i) & mask;
        buf[idx] ^= acc;
        acc += buf[idx];
        asm volatile("" : "+r"(acc) : : "memory");
    }
    return acc;
}

// Calibrate iterations per microsecond of pure CPU time using CLOCK_THREAD_CPUTIME_ID.
// MUST be invoked single-threaded while pinned to quiet IRQ-free CPU 4 (NOT CPU 0).
inline double calibrate_iters_per_us() {
    alignas(64) uint64_t cal_buf[kWorkBufElems] = {};
    for (size_t i = 0; i < kWorkBufElems; ++i) {
        cal_buf[i] = 0x123456789abcdef0ULL ^ (static_cast<uint64_t>(i) * 0x9e3779b97f4a7c15ULL);
    }

    uint64_t seed = 0xfeedfacecafebeefULL;
    // Warmup to stabilize caches & CPU frequency scaling.
    seed = run_compute_iters(2000000ULL, cal_buf, kWorkBufMask, seed);

    // Choose trial iteration count so each measurement takes ~40 ms of thread CPU time.
    uint64_t probe_iters = 2000000ULL;
    uint64_t t0 = now_thread_cpu_ns();
    seed = run_compute_iters(probe_iters, cal_buf, kWorkBufMask, seed);
    uint64_t probe_ns = now_thread_cpu_ns() - t0;
    if (probe_ns == 0) {
        probe_ns = 1;
    }

    constexpr uint64_t kTargetTrialNs = 40000000ULL;  // 40 ms
    uint64_t trial_iters = static_cast<uint64_t>(
        static_cast<double>(probe_iters) * (static_cast<double>(kTargetTrialNs) / static_cast<double>(probe_ns)));
    if (trial_iters < 1000000ULL) {
        trial_iters = 1000000ULL;
    }

    constexpr int kTrials = 5;
    std::vector<double> rates;
    rates.reserve(kTrials);
    for (int t = 0; t < kTrials; ++t) {
        uint64_t start_cpu = now_thread_cpu_ns();
        seed = run_compute_iters(trial_iters, cal_buf, kWorkBufMask, seed);
        uint64_t elapsed_ns = now_thread_cpu_ns() - start_cpu;
        if (elapsed_ns == 0) {
            std::fprintf(stderr, "FATAL: calibration measured 0 ns thread CPU time\n");
            std::exit(1);
        }
        double iters_per_us = (static_cast<double>(trial_iters) * 1000.0) / static_cast<double>(elapsed_ns);
        rates.push_back(iters_per_us);
    }

    std::sort(rates.begin(), rates.end());
    double median_rate = rates[kTrials / 2];
    if (!(median_rate > 0.0) || !std::isfinite(median_rate)) {
        std::fprintf(stderr, "FATAL: invalid calibrated iters_per_us=%f\n", median_rate);
        std::exit(1);
    }
    // Prevent dead-code elimination of seed.
    asm volatile("" : "+r"(seed) : : "memory");
    return median_rate;
}

// Per-CPU lock-free SPSC circular buffer for wall_hold_ns samples (SPEC v4 §3.3 & §6).
// Producer: Lock Worker on CPU c on EVERY iteration (1/1 sampling, 128 slots -> 13-43 ms refresh).
// Consumer: Control Plane on CPU 4 (Gate 2).
struct alignas(64) SampleRing {
    static constexpr size_t kCapacity = 128;
    static constexpr size_t kMask = kCapacity - 1;

    std::atomic<uint64_t> write_idx{0};
    std::atomic<uint64_t> slots[kCapacity];

    SampleRing() {
        for (size_t i = 0; i < kCapacity; ++i) {
            slots[i].store(0, std::memory_order_relaxed);
        }
    }

    inline void push(uint64_t wall_hold_ns) {
        uint64_t idx = write_idx.load(std::memory_order_relaxed);
        slots[static_cast<size_t>(idx) & kMask].store(wall_hold_ns, std::memory_order_relaxed);
        write_idx.store(idx + 1, std::memory_order_release);
    }
};

inline uint64_t percentile_sorted(const std::vector<uint64_t>& sorted_vals, double pct) {
    if (sorted_vals.empty()) {
        return 0;
    }
    if (pct <= 0.0) {
        return sorted_vals.front();
    }
    if (pct >= 100.0) {
        return sorted_vals.back();
    }
    double rank = (pct / 100.0) * static_cast<double>(sorted_vals.size() - 1);
    size_t idx = static_cast<size_t>(std::llround(rank));
    if (idx >= sorted_vals.size()) {
        idx = sorted_vals.size() - 1;
    }
    return sorted_vals[idx];
}

}  // namespace exp_util
