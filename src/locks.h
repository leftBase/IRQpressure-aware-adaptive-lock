#pragma once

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

// 3-state (0=unlocked, 1=locked, 2=contended) Futex Spin-then-Park Lock (SPEC 6.2 & 7).
// Preserves `saw_waiters` across spin loops to guarantee zero lost wakeups.
class IrqAwareFutexLock {
public:
    IrqAwareFutexLock() = default;
    IrqAwareFutexLock(const IrqAwareFutexLock&) = delete;
    IrqAwareFutexLock& operator=(const IrqAwareFutexLock&) = delete;

    inline void lock_with_budget(int my_cpu, uint64_t budget_ns) {
        // Fast path: uncontended 0 -> 1
        uint32_t expected = 0;
        if (state_.compare_exchange_strong(expected, 1,
                                           std::memory_order_acquire,
                                           std::memory_order_relaxed)) {
            owner_cpu_.store(my_cpu, std::memory_order_relaxed);
            return;
        }

        bool saw_waiters = (expected == 2);
        uint64_t spin_start = (budget_ns > 0 && budget_ns != UINT64_MAX)
                                  ? exp_util::now_mono_ns()
                                  : 0;

        for (;;) {
            // Spin phase while budget remains
            if (budget_ns > 0) {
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
                    if (budget_ns != UINT64_MAX) {
                        if (exp_util::now_mono_ns() - spin_start >= budget_ns) {
                            break;
                        }
                    }
                    cpu_relax();
                }
            }

            // Park phase: force state=2 (contended) before sleeping to prevent lost wakeups
            saw_waiters = true;
            uint32_t prev = state_.exchange(2, std::memory_order_acquire);
            if (prev == 0) {
                owner_cpu_.store(my_cpu, std::memory_order_relaxed);
                return;
            }
            futex_wait_u32(&state_, 2);

            if (budget_ns > 0 && budget_ns != UINT64_MAX) {
                spin_start = exp_util::now_mono_ns();
            }
        }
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

// 1) ttas: 3-state futex lock with budget = UINT64_MAX (pure TTAS spinlock, SPEC 7)
class TtasLock {
public:
    inline void lock(int my_cpu) {
        futex_lock_.lock_with_budget(my_cpu, UINT64_MAX);
    }

    inline void unlock() {
        futex_lock_.unlock();
    }

private:
    IrqAwareFutexLock futex_lock_;
};

// 2) mutex: Standard pthread_mutex_t (SPEC 7)
class MutexLock {
public:
    MutexLock() {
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

// 3) adaptive: pthread_mutex_t with PTHREAD_MUTEX_ADAPTIVE_NP (SPEC 7)
class AdaptiveMutexLock {
public:
    AdaptiveMutexLock() {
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

}  // namespace exp_lock
