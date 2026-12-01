#pragma once

#include <pthread.h>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>


// 스레드를 cpu 0~5에 고정하고 `SCHE_FIFO`, `SHED_IDLE`을 L, B 워커에 설정
// cpu 4, 5에 fifo 우선순위가 배치되면 즉시 거부한다(VM Freeze Guard)
namespace exp_util {

inline pid_t get_linux_tid() {
    return static_cast<pid_t>(syscall(SYS_gettid));
}

inline int get_online_cpu_count() {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 0) {
        std::perror("FATAL: sysconf(_SC_NPROCESSORS_ONLN) failed");
        std::exit(1);
    }
    return static_cast<int>(n);
}

inline void pin_current_thread_to_cpu(int cpu_id) {
    if (cpu_id < 0 || cpu_id >= CPU_SETSIZE) {
        std::fprintf(stderr, "FATAL: invalid cpu_id=%d (CPU_SETSIZE=%d)\n", cpu_id, CPU_SETSIZE);
        std::exit(1);
    }

    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(cpu_id, &cpuset);

    int rc = pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset);
    if (rc != 0) {
        std::fprintf(stderr, "FATAL: pthread_setaffinity_np(cpu=%d) failed: %s (%d)\n",
                     cpu_id, std::strerror(rc), rc);
        std::exit(1);
    }
}

inline void set_current_thread_policy(int policy, int priority) {
    struct sched_param param {};
    param.sched_priority = priority;

    int rc = pthread_setschedparam(pthread_self(), policy, &param);
    if (rc != 0) {
        std::fprintf(stderr,
                     "FATAL: pthread_setschedparam(policy=%d, prio=%d) failed: %s (%d) "
                     "(did you run with sudo / CAP_SYS_NICE?)\n",
                     policy, priority, std::strerror(rc), rc);
        std::exit(1);
    }
}

// Guardrail (SPEC 0.3): Never pin SCHED_FIFO/SCHED_RR threads to CPU 4 or CPU 5.
inline void pin_and_set_policy(int cpu_id, int policy, int priority) {
    if ((policy == SCHED_FIFO || policy == SCHED_RR) && (cpu_id == 4 || cpu_id == 5)) {
        std::fprintf(stderr,
                     "FATAL: VM Freeze Guard violation: SCHED_FIFO/SCHED_RR forbidden on CPU %d\n",
                     cpu_id);
        std::exit(1);
    }
    pin_current_thread_to_cpu(cpu_id);
    set_current_thread_policy(policy, priority);
}

}  // namespace exp_util
