#pragma once

#include "../bpf/shared_structs.h"
#include "timing.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

// 10ms 마다 타우스타를 갱신하는 control plane
// lock free의 더블버퍼 링메모리 구조. malloc 힙할당 없도록 미리 벡터를 reserve로 잡아둠. SPEC v4 §6, §8 참조
// single writer, multiple reader (SWMR) 

// ======락 정책 연산기 A/B======

// A 락. 8개 슬롯 격자 이산 CDF에, 버스트 tf 이진 스위치
// spin하며 타우스타값을 쓰는 전략 vs. budget=0 하고 park하는 전략

// B 락. 연속 CDF(O(M log M))에, EWMA 스무딩, 경과시간 잔여 차감

// 타우스타, 버짓을 리턴하는 함수
    // get_discrete/continuous_spin_budget() : irq_cpu_stats.in_irq_mask != 0 인 경우, 현재 IRQ 경과시간을 계산하여 잔여시간을 차감한 버짓값을 리턴

// ====class ControlPlane===
    // tick() : 10ms마다 호출, irq_cpu_stats를 읽어와서, 샘플링된 소프트IRQ 지연시간을 기반으로 타우스타를 계산하여 더블버퍼에 갱신
    // trace_ 벡터에 로그를 남김. (csv 4열 구조체 CtrlTraceRow)

namespace exp_ctrl {

static constexpr int kNumMonitoredCpus = 4;  // CPU 0..3 (L0..L3)

// SPEC v4 §6 Variant A: fixed 8-point discrete grid (in nanoseconds).
static constexpr size_t kDiscreteGridLen = 8;
static constexpr uint64_t kDiscreteGridNs[kDiscreteGridLen] = {
    0ULL, 2000ULL, 5000ULL, 10000ULL, 20000ULL, 40000ULL, 80000ULL, 200000ULL};

// Lock-free SWMR Double Buffer payload (SPEC v4 §6).
struct alignas(64) PolicyTable {
    // Variant A: irqware_d
    uint64_t budget_normal_disc[kNumMonitoredCpus] = {20000ULL, 20000ULL, 20000ULL, 20000ULL};
    uint64_t budget_in_irq_disc[kNumMonitoredCpus] = {20000ULL, 20000ULL, 20000ULL, 20000ULL};
    // Variant B: irqware_c
    uint64_t tau_base_cont[kNumMonitoredCpus] = {20000ULL, 20000ULL, 20000ULL, 20000ULL};
    uint64_t expected_irq_ns[kNumMonitoredCpus] = {0ULL, 0ULL, 0ULL, 0ULL};
    uint64_t cpark_ns = 18000ULL;
};

class PolicyDoubleBuffer {
public:
    PolicyDoubleBuffer() = default;

    void init_defaults(uint64_t default_tau_ns, uint64_t cpark_ns = 18000ULL) {
        for (int b = 0; b < 2; ++b) {
            for (int c = 0; c < kNumMonitoredCpus; ++c) {
                tables_[b].budget_normal_disc[c] = default_tau_ns;
                tables_[b].budget_in_irq_disc[c] = default_tau_ns;
                tables_[b].tau_base_cont[c] = default_tau_ns;
                tables_[b].expected_irq_ns[c] = 0ULL;
            }
            tables_[b].cpark_ns = cpark_ns;
        }
        active_idx_.store(0, std::memory_order_release);
    }

    inline const PolicyTable& load_active() const {
        uint32_t idx = active_idx_.load(std::memory_order_acquire);
        return tables_[idx & 1u];
    }

    inline PolicyTable& inactive_slot(uint32_t& out_next_idx) {
        uint32_t cur = active_idx_.load(std::memory_order_relaxed);
        out_next_idx = (cur ^ 1u) & 1u;
        return tables_[out_next_idx];
    }

    inline void publish(uint32_t next_idx) {
        active_idx_.store(next_idx & 1u, std::memory_order_release);
    }

private:
    PolicyTable tables_[2];
    alignas(64) std::atomic<uint32_t> active_idx_{0};
};

// Variant A (SPEC v4 §6): Empirical spin-block loss over fixed 8-point discrete grid.
//   L_hat(tau) = (1/M) * sum_{w_i <= tau} w_i + (tau + C_park) * (1 - F_hat(tau))
// Computed in exact scaled integer arithmetic (M * L_hat(tau)) using __uint128_t.
inline uint64_t compute_discrete_tau_ns(const uint64_t* samples, size_t M, uint64_t cpark_ns) {
    if (M == 0) {
        return cpark_ns;
    }

    uint64_t best_tau = kDiscreteGridNs[0];
    __uint128_t best_loss = ~static_cast<__uint128_t>(0);

    for (size_t g = 0; g < kDiscreteGridLen; ++g) {
        const uint64_t tau = kDiscreteGridNs[g];
        __uint128_t sum_le = 0;
        size_t cnt_gt = 0;
        for (size_t i = 0; i < M; ++i) {
            if (samples[i] <= tau) {
                sum_le += samples[i];
            } else {
                ++cnt_gt;
            }
        }
        __uint128_t loss = sum_le +
                           static_cast<__uint128_t>(tau + cpark_ns) * static_cast<__uint128_t>(cnt_gt);
        if (loss < best_loss) {
            best_loss = loss;
            best_tau = tau;
        }
    }
    return best_tau;
}

// Variant B (SPEC v4 §6): Exact global continuous CDF minimizer in O(M log M).
// Sorts scratch[0..M-1] in place, groups duplicate sample values, and finds exact
// argmin_{tau in {0, w_(1), ..., w_(M)}} [ prefix_sum + (tau + cpark_ns) * (M - k) ].
inline uint64_t compute_exact_continuous_tau_ns(uint64_t* scratch, size_t M, uint64_t cpark_ns) {
    if (M == 0) {
        return cpark_ns;
    }

    std::sort(scratch, scratch + M);

    size_t idx = 0;
    while (idx < M && scratch[idx] == 0) {
        ++idx;
    }

    uint64_t best_tau = 0ULL;
    size_t best_rem = M - idx;
    __uint128_t best_loss =
        static_cast<__uint128_t>(cpark_ns) * static_cast<__uint128_t>(best_rem);

    __uint128_t prefix_sum = 0;
    while (idx < M) {
        const uint64_t tau = scratch[idx];
        while (idx < M && scratch[idx] == tau) {
            prefix_sum += tau;
            ++idx;
        }
        const size_t rem = M - idx;
        const __uint128_t loss =
            prefix_sum +
            static_cast<__uint128_t>(tau + cpark_ns) * static_cast<__uint128_t>(rem);
        if (loss < best_loss) {
            best_loss = loss;
            best_tau = tau;
            best_rem = rem;
        }
    }
    // Flat-plateau extension: if all observed holds are <= best_tau < cpark_ns (zero tail),
    // any tau in [best_tau, cpark_ns] achieves identical empirical single-CS loss; extending
    // to cpark_ns prevents spurious parks under multi-thread queueing when cs_us < cpark_us.
    if (best_rem == 0 && best_tau < cpark_ns) {
        best_tau = cpark_ns;
    }
    return best_tau;
}

// Data Plane Variant A (SPEC v5 A-2/A-3): ~10-20 ns, NO now_ns() call, reads Hot Cache Line 0 only.
inline uint64_t get_discrete_spin_budget(int32_t owner_cpu,
                                         const PolicyDoubleBuffer& policy,
                                         const volatile struct irq_cpu_stats* irq_map) {
    const PolicyTable& tbl = policy.load_active();
    if (owner_cpu < 0 || owner_cpu >= kNumMonitoredCpus) {
        return tbl.budget_normal_disc[0];
    }
    if (irq_map != nullptr &&
        __atomic_load_n(&irq_map[owner_cpu].in_irq_mask, __ATOMIC_ACQUIRE) != 0) {
        return tbl.budget_in_irq_disc[owner_cpu];
    }
    return tbl.budget_normal_disc[owner_cpu];
}

// Data Plane Variant B (SPEC v5 A-2/A-3): ~25-45 ns when in_irq_mask != 0.
// Reads Hot Cache Line 0 only, uses __ATOMIC_ACQUIRE mask double-check against softirq_exit race,
// and guards against VM host stall spikes (elapsed > 5 ms -> 0).
inline uint64_t get_continuous_spin_budget(int32_t owner_cpu,
                                           const PolicyDoubleBuffer& policy,
                                           const volatile struct irq_cpu_stats* irq_map) {
    const PolicyTable& tbl = policy.load_active();
    if (owner_cpu < 0 || owner_cpu >= kNumMonitoredCpus) {
        return tbl.tau_base_cont[0];
    }
    uint64_t budget = tbl.tau_base_cont[owner_cpu];
    if (budget == 0) {
        // Base CS alone already exceeds C_park (parking is optimal even without IRQ).
        // Never allow an active IRQ to re-enable spinning above 0.
        return 0;
    }
    if (irq_map != nullptr) {
        const uint32_t mask1 = __atomic_load_n(&irq_map[owner_cpu].in_irq_mask, __ATOMIC_ACQUIRE);
        if (mask1 != 0) {
            const uint64_t start = (mask1 & IRQ_MASK_SOFTIRQ)
                                       ? irq_map[owner_cpu].softirq_start_ns
                                       : irq_map[owner_cpu].hardirq_start_ns;
            const uint32_t mask2 = __atomic_load_n(&irq_map[owner_cpu].in_irq_mask, __ATOMIC_ACQUIRE);
            if ((mask2 & mask1) == 0) {
                // IRQ already exited while we loaded start_ns -> treat as normal spin.
                return budget;
            }
            const uint64_t now = exp_util::now_mono_ns();
            uint64_t elapsed = (start > 0 && now > start) ? (now - start) : 0;
            constexpr uint64_t kMaxSaneElapsedNs = 5000000ULL;  // 5 ms VM host stall guard (SPEC v5 A-2)
            if (elapsed > kMaxSaneElapsedNs) {
                elapsed = 0;
            }
            const uint64_t exp_irq = tbl.expected_irq_ns[owner_cpu];
            const uint64_t rem_irq = (exp_irq > elapsed) ? (exp_irq - elapsed) : (exp_irq / 2);
            const uint64_t est_total_wait = rem_irq + (budget / 2);
            if (rem_irq >= tbl.cpark_ns || est_total_wait >= tbl.cpark_ns) {
                // Residual IRQ (+ expected remaining CS) exceeds C_park -> park immediately.
                budget = 0;
            } else if (rem_irq > budget) {
                // Even combined wait is shorter than C_park -> spin through short IRQ cleanly.
                budget = rem_irq;
            }
        }
    }
    return budget;
}

// CSV 4 row structure (SPEC v4 §8).
struct CtrlTraceRow {
    uint64_t time_ms;
    double cpu0_irq_pressure;
    double cpu0_mean_D_us;
    double cpu0_E_D2_us2;
    double tau_base_us;
    double in_irq_budget_or_exp_us;
    int burst_regime;
    uint64_t ctrl_compute_ns;
};

enum class PolicyMode {
    kNone,
    kDiscrete,
    kContinuous,
};

// Control Plane updater executed every 10 ms on CPU 4 (zero runtime heap allocation).
class ControlPlane {
public:
    ControlPlane(PolicyDoubleBuffer& policy,
                 const volatile struct irq_cpu_stats* irq_map,
                 const exp_util::SampleRing* rings,
                 uint64_t cpark_ns,
                 PolicyMode mode,
                 size_t max_trace_rows)
        : policy_(policy),
          irq_map_(irq_map),
          rings_(rings),
          cpark_ns_(cpark_ns),
          cpark_us_(static_cast<double>(cpark_ns) / 1000.0),
          mode_(mode) {
        trace_.reserve(max_trace_rows);
        reset_prev_snapshots();
    }

    void reset_prev_snapshots() {
        for (int c = 0; c < kNumMonitoredCpus; ++c) {
            if (irq_map_ != nullptr) {
                prev_stats_[c] = read_stats_snapshot(irq_map_[c]);
            } else {
                prev_stats_[c] = irq_cpu_stats{};
            }
            ewma_rms_D_us_[c] = 0.0;
            ewma_mean_D_us_[c] = 0.0;
        }
    }

    // Read up to 128 recent wall_hold_ns samples from rings[c] into scratch_ (lock-free SPSC).
    size_t copy_ring_samples(int cpu) {
        const uint64_t widx = rings_[cpu].write_idx.load(std::memory_order_acquire);
        const size_t count =
            static_cast<size_t>(std::min<uint64_t>(widx, exp_util::SampleRing::kCapacity));
        const uint64_t start = widx - count;
        for (size_t i = 0; i < count; ++i) {
            scratch_[i] = rings_[cpu].slots[static_cast<size_t>(start + i) & exp_util::SampleRing::kMask]
                              .load(std::memory_order_relaxed);
        }
        return count;
    }

    void tick(bool record_trace, uint64_t elapsed_measure_ms) {
        const uint64_t t_compute_start = exp_util::now_mono_ns();

        uint32_t next_idx = 0;
        PolicyTable& next_tbl = policy_.inactive_slot(next_idx);
        next_tbl.cpark_ns = cpark_ns_;

        double c0_irq_pressure = 0.0;
        double c0_mean_D_us = 0.0;
        double c0_E_D2_us2 = 0.0;
        int c0_burst_regime = 0;

        for (int c = 0; c < kNumMonitoredCpus; ++c) {
            irq_cpu_stats curr{};
            if (irq_map_ != nullptr) {
                curr = read_stats_snapshot(irq_map_[c]);
            }
            const irq_cpu_stats& prev = prev_stats_[c];

            const uint64_t d_hard_ns =
                (curr.hardirq_total_ns >= prev.hardirq_total_ns)
                    ? (curr.hardirq_total_ns - prev.hardirq_total_ns)
                    : 0;
            const uint64_t d_hard_cnt =
                (curr.hardirq_cnt >= prev.hardirq_cnt) ? (curr.hardirq_cnt - prev.hardirq_cnt) : 0;
            const uint64_t d_soft_ns =
                (curr.softirq_total_ns >= prev.softirq_total_ns)
                    ? (curr.softirq_total_ns - prev.softirq_total_ns)
                    : 0;
            const uint64_t d_soft_cnt =
                (curr.softirq_cnt >= prev.softirq_cnt) ? (curr.softirq_cnt - prev.softirq_cnt) : 0;
            const uint64_t d_sq_us =
                (curr.softirq_sum_sq_us >= prev.softirq_sum_sq_us)
                    ? (curr.softirq_sum_sq_us - prev.softirq_sum_sq_us)
                    : 0;

            prev_stats_[c] = curr;

            // SPEC v4 §6: shared 10 ms telemetry formulas.
            const double irq_pressure = static_cast<double>(d_hard_ns + d_soft_ns) / 10e6;
            const double mean_D_us =
                (d_soft_cnt > 0) ? (static_cast<double>(d_soft_ns) / 1000.0 / static_cast<double>(d_soft_cnt)) : 0.0;
            const double E_D2_us2 =
                (d_soft_cnt > 0) ? (static_cast<double>(d_sq_us) / static_cast<double>(d_soft_cnt)) : 0.0;
            const double rms_D_us = std::sqrt(E_D2_us2);

            const size_t M = copy_ring_samples(c);

            // Binary burst classifier (Variant A + trace logging)
            const bool burst_regime = (mean_D_us >= cpark_us_) || (rms_D_us >= cpark_us_);

            if (mode_ == PolicyMode::kDiscrete) {
                const uint64_t tau_disc = compute_discrete_tau_ns(scratch_, M, cpark_ns_);
                next_tbl.budget_normal_disc[c] = tau_disc;
                next_tbl.budget_in_irq_disc[c] = burst_regime ? 0ULL : tau_disc;
                next_tbl.tau_base_cont[c] = tau_disc;
                next_tbl.expected_irq_ns[c] = static_cast<uint64_t>(rms_D_us * 1000.0);
            } else if (mode_ == PolicyMode::kContinuous) {
                const uint64_t tau_cont = compute_exact_continuous_tau_ns(scratch_, M, cpark_ns_);

                // SPEC v5 (A-1): Clean EWMA decay rule across 10 ms windows (alpha = 0.5).
                //   - d_soft_cnt > 0 (or hardirq fallback): ewma = 0.5 * sample + 0.5 * ewma
                //   - d_soft_cnt == 0 & d_hard_cnt == 0:    ewma *= 0.5 (clamp < 0.5 us to 0.0)
                // Prevents permanent stale lock-in on Heavy->0% transitions (Exp 4) while
                // avoiding instant zero-drop on isolated empty windows between bursts.
                constexpr double kAlpha = 0.5;
                if (d_soft_cnt > 0 || d_hard_cnt > 0) {
                    double sample_rms = rms_D_us;
                    double sample_mean = mean_D_us;
                    if (d_soft_cnt == 0 && d_hard_cnt > 0) {
                        sample_mean =
                            static_cast<double>(d_hard_ns) / 1000.0 / static_cast<double>(d_hard_cnt);
                        sample_rms = sample_mean;
                    }
                    if (ewma_rms_D_us_[c] <= 0.0) {
                        ewma_rms_D_us_[c] = sample_rms;
                        ewma_mean_D_us_[c] = sample_mean;
                    } else {
                        ewma_rms_D_us_[c] = kAlpha * sample_rms + (1.0 - kAlpha) * ewma_rms_D_us_[c];
                        ewma_mean_D_us_[c] =
                            kAlpha * sample_mean + (1.0 - kAlpha) * ewma_mean_D_us_[c];
                    }
                } else {
                    ewma_rms_D_us_[c] *= kAlpha;
                    ewma_mean_D_us_[c] *= kAlpha;
                    if (ewma_rms_D_us_[c] < 0.5) {
                        ewma_rms_D_us_[c] = 0.0;
                    }
                    if (ewma_mean_D_us_[c] < 0.5) {
                        ewma_mean_D_us_[c] = 0.0;
                    }
                }
                const double exp_us =
                    (ewma_rms_D_us_[c] > 0.0) ? ewma_rms_D_us_[c] : ewma_mean_D_us_[c];

                next_tbl.tau_base_cont[c] = tau_cont;
                next_tbl.expected_irq_ns[c] = static_cast<uint64_t>(exp_us * 1000.0);
                next_tbl.budget_normal_disc[c] = tau_cont;
                next_tbl.budget_in_irq_disc[c] = burst_regime ? 0ULL : tau_cont;
            }

            if (c == 0) {
                c0_irq_pressure = irq_pressure;
                c0_mean_D_us = mean_D_us;
                c0_E_D2_us2 = E_D2_us2;
                c0_burst_regime = burst_regime ? 1 : 0;
            }
        }

        policy_.publish(next_idx);
        const uint64_t compute_ns = exp_util::now_mono_ns() - t_compute_start;

        if (record_trace && trace_.size() < trace_.capacity()) {
            const PolicyTable& active = policy_.load_active();
            double tau_base_us = 0.0;
            double in_irq_or_exp_us = 0.0;
            if (mode_ == PolicyMode::kDiscrete) {
                tau_base_us = static_cast<double>(active.budget_normal_disc[0]) / 1000.0;
                in_irq_or_exp_us = static_cast<double>(active.budget_in_irq_disc[0]) / 1000.0;
            } else if (mode_ == PolicyMode::kContinuous) {
                tau_base_us = static_cast<double>(active.tau_base_cont[0]) / 1000.0;
                in_irq_or_exp_us = static_cast<double>(active.expected_irq_ns[0]) / 1000.0;
            }
            trace_.push_back(CtrlTraceRow{
                elapsed_measure_ms,
                c0_irq_pressure,
                c0_mean_D_us,
                c0_E_D2_us2,
                tau_base_us,
                in_irq_or_exp_us,
                c0_burst_regime,
                compute_ns});
        }
    }

    const std::vector<CtrlTraceRow>& trace() const { return trace_; }

    double mean_compute_us() const {
        if (trace_.empty()) {
            return 0.0;
        }
        uint64_t sum = 0;
        for (const auto& r : trace_) {
            sum += r.ctrl_compute_ns;
        }
        return (static_cast<double>(sum) / static_cast<double>(trace_.size())) / 1000.0;
    }

    static inline irq_cpu_stats read_stats_snapshot(const volatile irq_cpu_stats& src) {
        irq_cpu_stats dst{};
        dst.in_irq_mask = src.in_irq_mask;
        dst.cur_softirq_vec = src.cur_softirq_vec;
        dst.hardirq_start_ns = src.hardirq_start_ns;
        dst.hardirq_total_ns = src.hardirq_total_ns;
        dst.hardirq_cnt = src.hardirq_cnt;
        dst.softirq_start_ns = src.softirq_start_ns;
        dst.softirq_total_ns = src.softirq_total_ns;
        dst.softirq_cnt = src.softirq_cnt;
        dst.softirq_sum_sq_us = src.softirq_sum_sq_us;
        dst.softirq_max_ns = src.softirq_max_ns;
        dst.sched_switch_cnt = src.sched_switch_cnt;
        dst.ksoftirqd_switch_cnt = src.ksoftirqd_switch_cnt;
        return dst;
    }

private:
    PolicyDoubleBuffer& policy_;
    const volatile struct irq_cpu_stats* irq_map_;
    const exp_util::SampleRing* rings_;
    uint64_t cpark_ns_;
    double cpark_us_;
    PolicyMode mode_;

    irq_cpu_stats prev_stats_[kNumMonitoredCpus]{};
    double ewma_rms_D_us_[kNumMonitoredCpus]{};
    double ewma_mean_D_us_[kNumMonitoredCpus]{};
    uint64_t scratch_[exp_util::SampleRing::kCapacity]{};
    std::vector<CtrlTraceRow> trace_;
};

}  // namespace exp_ctrl
