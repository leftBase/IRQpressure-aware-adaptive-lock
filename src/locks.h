#pragma once

#include "../bpf/shared_structs.h"
#include "control_plane.h"
#include "timing.h"

#include <linux/futex.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// 락 보관함
// SPEC v4 §7: All 7 Required Locks sharing a common interface:
//   1. ttas            : 3-state futex lock with budget = UINT64_MAX (pure spin)
//   2. backoff         : TTAS with exponential __builtin_ia32_pause() backoff
//   3. mutex           : Standard pthread_mutex_t
//   4. adaptive        : pthread_mutex_t with PTHREAD_MUTEX_ADAPTIVE_NP
//   5. flexguard       : budget = (fg_map->num_preempted_cs == 0) ? UINT64_MAX : 0
//   6. irqware_d       : Variant A (8-grid discrete CDF + binary in_irq_mask switch)
//   7. irqware_c       : Variant B (exact continuous CDF + elapsed residual IRQ deduction)

namespace exp_lock {

inline void cpu_relax() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    asm volatile("" ::: "memory");
#endif
}

inline void futex_wait_u32(std::atomic<uint32_t>* addr, uint32_t expected) {
    static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t),
                  "futex requires 32-bit atomic storage");
    long rc = syscall(SYS_futex, reinterpret_cast<uint32_t*>(addr), FUTEX_WAIT_PRIVATE,
                      expected, nullptr, nullptr, 0);
    if (rc == -1 && errno != EAGAIN && errno != EINTR) {
        std::perror("FATAL: syscall(SYS_futex, FUTEX_WAIT_PRIVATE) failed");
        std::exit(1);
    }
}

inline void futex_wake_u32(std::atomic<uint32_t>* addr, int count) {
    long rc = syscall(SYS_futex, reinterpret_cast<uint32_t*>(addr), FUTEX_WAKE_PRIVATE,
                      count, nullptr, nullptr, 0);
    if (rc == -1) {
        std::perror("FATAL: syscall(SYS_futex, FUTEX_WAKE_PRIVATE) failed");
        std::exit(1);
    }
}

struct LockContext {
    const volatile struct irq_cpu_stats* irq_map = nullptr;
    volatile struct fg_state* fg_map = nullptr;
    const exp_ctrl::PolicyDoubleBuffer* policy = nullptr;
};

// 3-state (0=unlocked, 1=locked, 2=contended) Futex Spin-then-Park Lock (SPEC v4 §6 & §7).
// Preserves `saw_waiters` across spin loops to guarantee zero lost wakeups.
class IrqAwareFutexLock {
public:
    IrqAwareFutexLock() = default;
    IrqAwareFutexLock(const IrqAwareFutexLock&) = delete;
    IrqAwareFutexLock& operator=(const IrqAwareFutexLock&) = delete;

    template <typename BudgetFn>
    inline void lock_with_policy(int my_cpu, BudgetFn&& get_budget) {
        // Fast path: uncontended 0 -> 1 (zero eBPF/clock overhead!)
        uint32_t expected = 0;
        if (state_.compare_exchange_strong(expected, 1,
                                           std::memory_order_acquire,
                                           std::memory_order_relaxed)) {
            owner_cpu_.store(my_cpu, std::memory_order_relaxed);
            return;
        }

        bool saw_waiters = (expected == 2);

        for (;;) {
            uint64_t budget_ns = get_budget(owner_cpu_.load(std::memory_order_relaxed));

            if (budget_ns > 0) {
                uint64_t spin_start =
                    (budget_ns != UINT64_MAX) ? exp_util::now_mono_ns() : 0ULL;
                uint32_t spin_iter = 0;

                for (;;) {
                    uint32_t s = state_.load(std::memory_order_relaxed);
                    if (s == 0) {
                        uint32_t desired = saw_waiters ? 2u : 1u;
                        if (state_.compare_exchange_weak(s, desired,
                                                         std::memory_order_acquire,
                                                         std::memory_order_relaxed)) {
                            owner_cpu_.store(my_cpu, std::memory_order_relaxed);
                            return;
                        }
                    }
                    if (s == 2) {
                        saw_waiters = true;
                    }

                    // Re-evaluate dynamic budget periodically (every 8 spins) so an IRQ/preemption
                    // arriving mid-spin immediately cuts remaining spin budget without hurting 0-IRQ.
                    if ((++spin_iter & 7u) == 0u) {
                        budget_ns = get_budget(owner_cpu_.load(std::memory_order_relaxed));
                        if (budget_ns == 0) {
                            break;
                        }
                        if (budget_ns != UINT64_MAX) {
                            if (spin_start == 0ULL) {
                                spin_start = exp_util::now_mono_ns();
                            } else if (exp_util::now_mono_ns() - spin_start >= budget_ns) {
                                break;
                            }
                        }
                    }
                    cpu_relax();
                }
            }

            // Park phase: force state=2 (contended) before sleeping to prevent lost wakeups.
            saw_waiters = true;
            uint32_t prev = state_.exchange(2, std::memory_order_acquire);
            if (prev == 0) {
                owner_cpu_.store(my_cpu, std::memory_order_relaxed);
                return;
            }
            futex_wait_u32(&state_, 2);
        }
    }

    inline void lock_with_budget(int my_cpu, uint64_t budget_ns) {
        lock_with_policy(my_cpu, [budget_ns](int32_t) -> uint64_t { return budget_ns; });
    }

    inline void unlock() {
        owner_cpu_.store(-1, std::memory_order_relaxed);
        uint32_t prev = state_.exchange(0, std::memory_order_release);
        if (prev == 2) {
            futex_wake_u32(&state_, 1);
        }
    }

    inline int32_t owner_cpu() const {
        return owner_cpu_.load(std::memory_order_relaxed);
    }

private:
    alignas(64) std::atomic<uint32_t> state_{0};
    alignas(64) std::atomic<int32_t> owner_cpu_{-1};
};

// 1) ttas: 3-state futex lock with budget = UINT64_MAX (pure TTAS spinlock, SPEC v4 §7)
class TtasLock {
public:
    explicit TtasLock(const LockContext& /*ctx*/) {}

    inline void lock(int my_cpu) {
        futex_lock_.lock_with_budget(my_cpu, UINT64_MAX);
    }
    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}
    inline void unlock() {
        futex_lock_.unlock();
    }

private:
    IrqAwareFutexLock futex_lock_;
};

// 2) backoff: TTAS with exponential __builtin_ia32_pause() backoff (SPEC v4 §7)
class BackoffLock {
public:
    explicit BackoffLock(const LockContext& /*ctx*/) {}

    inline void lock(int /*my_cpu*/) {
        uint32_t expected = 0;
        if (state_.compare_exchange_strong(expected, 1,
                                           std::memory_order_acquire,
                                           std::memory_order_relaxed)) {
            return;
        }
        uint32_t delay = 1;
        constexpr uint32_t kMaxDelay = 1024;
        for (;;) {
            while (state_.load(std::memory_order_relaxed) != 0) {
                for (uint32_t i = 0; i < delay; ++i) {
                    cpu_relax();
                }
                if (delay < kMaxDelay) {
                    delay <<= 1;
                }
            }
            expected = 0;
            if (state_.compare_exchange_weak(expected, 1,
                                             std::memory_order_acquire,
                                             std::memory_order_relaxed)) {
                return;
            }
            for (uint32_t i = 0; i < delay; ++i) {
                cpu_relax();
            }
            if (delay < kMaxDelay) {
                delay <<= 1;
            }
        }
    }

    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}

    inline void unlock() {
        state_.store(0, std::memory_order_release);
    }

private:
    alignas(64) std::atomic<uint32_t> state_{0};
};

// 3) mutex: Standard pthread_mutex_t (SPEC v4 §7)
class MutexLock {
public:
    explicit MutexLock(const LockContext& /*ctx*/) {
        int rc = pthread_mutex_init(&mtx_, nullptr);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_init failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }

    ~MutexLock() {
        int rc = pthread_mutex_destroy(&mtx_);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_destroy failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }

    MutexLock(const MutexLock&) = delete;
    MutexLock& operator=(const MutexLock&) = delete;

    inline void lock(int /*my_cpu*/) {
        int rc = pthread_mutex_lock(&mtx_);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_lock failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }
    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}
    inline void unlock() {
        int rc = pthread_mutex_unlock(&mtx_);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_unlock failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }

private:
    alignas(64) pthread_mutex_t mtx_;
};

// 4) adaptive: pthread_mutex_t with PTHREAD_MUTEX_ADAPTIVE_NP (SPEC v4 §7)
class AdaptiveMutexLock {
public:
    explicit AdaptiveMutexLock(const LockContext& /*ctx*/) {
        pthread_mutexattr_t attr;
        int rc = pthread_mutexattr_init(&attr);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutexattr_init failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
        rc = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ADAPTIVE_NP);
        if (rc != 0) {
            std::fprintf(stderr,
                         "FATAL: pthread_mutexattr_settype(PTHREAD_MUTEX_ADAPTIVE_NP) failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
        rc = pthread_mutex_init(&mtx_, &attr);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_init(adaptive) failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
        rc = pthread_mutexattr_destroy(&attr);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutexattr_destroy failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }

    ~AdaptiveMutexLock() {
        int rc = pthread_mutex_destroy(&mtx_);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_destroy(adaptive) failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }

    AdaptiveMutexLock(const AdaptiveMutexLock&) = delete;
    AdaptiveMutexLock& operator=(const AdaptiveMutexLock&) = delete;

    inline void lock(int /*my_cpu*/) {
        int rc = pthread_mutex_lock(&mtx_);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_lock(adaptive) failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }
    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}
    inline void unlock() {
        int rc = pthread_mutex_unlock(&mtx_);
        if (rc != 0) {
            std::fprintf(stderr, "FATAL: pthread_mutex_unlock(adaptive) failed: %s (%d)\n",
                         std::strerror(rc), rc);
            std::exit(1);
        }
    }

private:
    alignas(64) pthread_mutex_t mtx_;
};

// 5) flexguard: SOSP '25 FlexGuard-emulated (SPEC v4 §5 & §7)
//    budget = (fg_map->num_preempted_cs == 0) ? UINT64_MAX : 0
//    Strictly driven by sched_switch eBPF; blind to Hard IRQ and inline SoftIRQ.
class FlexGuardLock {
public:
    explicit FlexGuardLock(const LockContext& ctx) : fg_map_(ctx.fg_map) {
        if (fg_map_ == nullptr) {
            std::fprintf(stderr, "FATAL: FlexGuardLock requires mmap'd fg_state_map\n");
            std::exit(1);
        }
    }

    inline void lock(int my_cpu) {
        volatile struct fg_state* fg = fg_map_;
        futex_lock_.lock_with_policy(my_cpu, [fg](int32_t) -> uint64_t {
            return (fg->num_preempted_cs == 0) ? UINT64_MAX : 0ULL;
        });
    }

    inline void on_enter_cs(int my_cpu) {
        if (my_cpu >= 0 && my_cpu < FG_NUM_WORKERS) {
            __atomic_store_n(&fg_map_->workers[my_cpu].in_cs, 1u, __ATOMIC_RELEASE);
        }
    }

    inline void on_exit_cs(int my_cpu) {
        if (my_cpu >= 0 && my_cpu < FG_NUM_WORKERS) {
            __atomic_store_n(&fg_map_->workers[my_cpu].in_cs, 0u, __ATOMIC_RELEASE);
        }
    }

    inline void unlock() {
        futex_lock_.unlock();
    }

private:
    IrqAwareFutexLock futex_lock_;
    volatile struct fg_state* fg_map_;
};

// 6) irqware_d: Variant A (SPEC v4 §6 & §7)
//    8-grid discrete CDF + binary in_irq_mask switch (NO now_ns() on budget lookup).
class IrqwareDiscreteLock {
public:
    explicit IrqwareDiscreteLock(const LockContext& ctx)
        : irq_map_(ctx.irq_map), policy_(ctx.policy) {
        if (irq_map_ == nullptr || policy_ == nullptr) {
            std::fprintf(stderr, "FATAL: IrqwareDiscreteLock requires irq_stats_map and policy\n");
            std::exit(1);
        }
    }

    inline void lock(int my_cpu) {
        const exp_ctrl::PolicyDoubleBuffer& pol = *policy_;
        const volatile struct irq_cpu_stats* imap = irq_map_;
        futex_lock_.lock_with_policy(my_cpu, [&pol, imap](int32_t oc) -> uint64_t {
            return exp_ctrl::get_discrete_spin_budget(oc, pol, imap);
        });
    }
    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}
    inline void unlock() {
        futex_lock_.unlock();
    }

private:
    IrqAwareFutexLock futex_lock_;
    const volatile struct irq_cpu_stats* irq_map_;
    const exp_ctrl::PolicyDoubleBuffer* policy_;
};

// 7) irqware_c: Variant B (SPEC v4 §6 & §7)
//    Exact continuous CDF tau* + elapsed-time residual IRQ deduction.
class IrqwareContinuousLock {
public:
    explicit IrqwareContinuousLock(const LockContext& ctx)
        : irq_map_(ctx.irq_map), policy_(ctx.policy) {
        if (irq_map_ == nullptr || policy_ == nullptr) {
            std::fprintf(stderr, "FATAL: IrqwareContinuousLock requires irq_stats_map and policy\n");
            std::exit(1);
        }
    }

    inline void lock(int my_cpu) {
        const exp_ctrl::PolicyDoubleBuffer& pol = *policy_;
        const volatile struct irq_cpu_stats* imap = irq_map_;
        futex_lock_.lock_with_policy(my_cpu, [&pol, imap](int32_t oc) -> uint64_t {
            return exp_ctrl::get_continuous_spin_budget(oc, pol, imap);
        });
    }
    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}
    inline void unlock() {
        futex_lock_.unlock();
    }

private:
    IrqAwareFutexLock futex_lock_;
    const volatile struct irq_cpu_stats* irq_map_;
    const exp_ctrl::PolicyDoubleBuffer* policy_;
};

// 8) irqware_p: Variant P (Gate 4 — Dimensionless IRQ Pressure P(t) + 4-bin age table)
//    Proactive pressure-attenuated spin budget + zero-clock high-P fast-park + mixed-envelope age lookup.
class IrqwarePressureLock {
public:
    explicit IrqwarePressureLock(const LockContext& ctx)
        : irq_map_(ctx.irq_map), policy_(ctx.policy) {
        if (irq_map_ == nullptr || policy_ == nullptr) {
            std::fprintf(stderr, "FATAL: IrqwarePressureLock requires irq_stats_map and policy\n");
            std::exit(1);
        }
    }

    inline void lock(int my_cpu) {
        const exp_ctrl::PolicyDoubleBuffer& pol = *policy_;
        const volatile struct irq_cpu_stats* imap = irq_map_;
        futex_lock_.lock_with_policy(my_cpu, [&pol, imap](int32_t oc) -> uint64_t {
            return exp_ctrl::get_pressure_spin_budget(oc, pol, imap);
        });
    }
    inline void on_enter_cs(int /*my_cpu*/) {}
    inline void on_exit_cs(int /*my_cpu*/) {}
    inline void unlock() {
        futex_lock_.unlock();
    }

private:
    IrqAwareFutexLock futex_lock_;
    const volatile struct irq_cpu_stats* irq_map_;
    const exp_ctrl::PolicyDoubleBuffer* policy_;
};

}  // namespace exp_lock
