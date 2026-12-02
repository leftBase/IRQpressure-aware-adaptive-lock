#ifndef IRQ_LOCK_SHARED_STRUCTS_H
#define IRQ_LOCK_SHARED_STRUCTS_H

#ifdef __BPF__
#include <linux/types.h>
typedef __u8 exp_u8;
typedef __u16 exp_u16;
typedef __u32 exp_u32;
typedef __s32 exp_s32;
typedef __u64 exp_u64;
#else
#include <stdint.h>
typedef uint8_t exp_u8;
typedef uint16_t exp_u16;
typedef uint32_t exp_u32;
typedef int32_t exp_s32;
typedef uint64_t exp_u64;
#endif

#define IRQ_STATS_MAX_CPUS 16
#define FG_NUM_WORKERS 4

/* Bitmask values for irq_cpu_stats.in_irq_mask (SPEC v4 §5). */
#define IRQ_MASK_HARDIRQ (1u << 0)
#define IRQ_MASK_SOFTIRQ (1u << 1)

/*
 * Map 1 (irq_stats_map): BPF_MAP_TYPE_ARRAY (max_entries = 16, BPF_F_MMAPABLE).
 * 64-byte aligned (sizeof == 128) to avoid cross-CPU false sharing.
 * Timestamps use bpf_ktime_get_ns() == CLOCK_MONOTONIC in user space.
 */

 // 구조체 시작주소와 전체크기를 64바이트의 배수로 정렬해 구조체 정의 - cpu 캐시라인 1칸 크기 64비트
 // 1. irq_cpu_stats 구조체 정의 - 128 바이트
 // 2. fg_worker_slot 구조체 정의
 // 3. fg_state 구조체 정의 - 128 바이트
 //  cpu가 동시에 같은 캐시라인을 건드려 False Sharing이 발생하는 것을 방지하기 위해 64바이트 정렬
struct irq_cpu_stats {
    exp_u32 in_irq_mask;           /* bit 0 = Hard IRQ active, bit 1 = SoftIRQ active */
    exp_u32 _pad;
    exp_u64 hardirq_start_ns;
    exp_u64 hardirq_total_ns;
    exp_u64 hardirq_cnt;
    exp_u64 softirq_start_ns;
    exp_u64 softirq_total_ns;
    exp_u64 softirq_cnt;
    exp_u64 softirq_sum_sq_us;     /* sum of D_us^2 for 2nd moment E[D^2] */
    exp_u64 softirq_max_ns;
    exp_u64 sched_switch_cnt;
    exp_u64 ksoftirqd_switch_cnt;  /* incremented when next_comm starts with "ksoftirqd" */
} __attribute__((aligned(64)));

/*
 * Map 2 (fg_state_map): BPF_MAP_TYPE_ARRAY (max_entries = 1, BPF_F_MMAPABLE).
 * Faithful SOSP '25 FlexGuard-emulated state (driven strictly by sched_switch).
 * User workers register kernel TID via syscall(SYS_gettid) and toggle in_cs around CS.
 */


 struct fg_worker_slot {
    exp_u32 tid;
    exp_u32 in_cs;
    exp_u32 is_preempted;
    exp_u32 _pad;
};

struct fg_state {
    struct fg_worker_slot workers[FG_NUM_WORKERS];
    exp_s32 num_preempted_cs;
    exp_u32 _pad0;
    exp_u64 total_preempt_events;  /* cumulative count of preempted CS entries (diagnostic) */
} __attribute__((aligned(64)));

#endif /* IRQ_LOCK_SHARED_STRUCTS_H */
