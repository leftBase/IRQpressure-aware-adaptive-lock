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
#define IRQ_DUR_RING_SIZE 64
#define IRQ_DUR_RING_MASK (IRQ_DUR_RING_SIZE - 1)

/* Bitmask values for irq_cpu_stats.in_irq_mask (SPEC v5 §5). */
#define IRQ_MASK_HARDIRQ (1u << 0)
#define IRQ_MASK_SOFTIRQ (1u << 1)
#define IRQ_VEC_NONE 0xFFFFFFFFu

/*
 * Map 1 (irq_stats_map): BPF_MAP_TYPE_ARRAY (max_entries = 16, BPF_F_MMAPABLE).
 * SPEC v5 (A-3): Strict 64B Hot/Cold cache-line split (sizeof == 128):
 *   - Cache line 0 [0..63]   (HOT) : Data Plane reads ONLY these fields on contention.
 *   - Cache line 1 [64..127] (COLD): Control Plane reads every 10 ms on CPU 4.
 * Timestamps use bpf_ktime_get_ns() == CLOCK_MONOTONIC in user space.
 */

 // 구조체 시작주소와 전체크기를 64바이트의 배수로 정렬해 구조체 정의 - cpu 캐시라인 1칸 크기 64바이트
 // 1. irq_cpu_stats 구조체 정의 - 128 바이트 (Hot 64B + Cold 64B 분리)
 // 2. irq_dur_ring 구조체 정의 - 320 바이트 (Gate 4 MRL 비침습 확장 슬롯)
 // 3. fg_worker_slot / fg_state 구조체 정의 - 128 바이트
 // cpu가 동시에 같은 캐시라인을 건드려 False Sharing이 발생하는 것을 방지하기 위해 64바이트 정렬
struct irq_cpu_stats {
    /* --- Cache Line 0 (HOT: 64 bytes, Data Plane fast-path) --- */
    exp_u32 in_irq_mask;           /* offset 0:  bit 0 = Hard IRQ, bit 1 = SoftIRQ */
    exp_u32 cur_softirq_vec;       /* offset 4:  active softirq vec (e.g. 3=NET_RX) or IRQ_VEC_NONE */
    exp_u64 hardirq_start_ns;      /* offset 8:  active Hard IRQ start timestamp */
    exp_u64 softirq_start_ns;      /* offset 16: active SoftIRQ start timestamp */
    exp_u32 hardirq_depth;         /* offset 24: nesting depth for Hard IRQ re-entrancy safety */
    exp_u32 softirq_depth;         /* offset 28: nesting depth for SoftIRQ re-entrancy safety */
    exp_u64 _hot_pad[4];           /* offset 32..63: isolates hot fields onto cache line 0 */

    /* --- Cache Line 1 (COLD: 64 bytes, Control Plane 10ms) --- */
    exp_u64 hardirq_total_ns;      /* offset 64 */
    exp_u64 hardirq_cnt;           /* offset 72 */
    exp_u64 softirq_total_ns;      /* offset 80 */
    exp_u64 softirq_cnt;           /* offset 88 */
    exp_u64 softirq_sum_sq_us;     /* offset 96:  sum of D_us^2 for 2nd moment E[D^2] */
    exp_u64 softirq_max_ns;        /* offset 104 */
    exp_u64 sched_switch_cnt;      /* offset 112 */
    exp_u64 ksoftirqd_switch_cnt;  /* offset 120: incremented when next_comm starts with "ksoftirqd" */
} __attribute__((aligned(64)));

/*
 * Map 3 (irq_dur_ring_map): BPF_MAP_TYPE_ARRAY (max_entries = 16, BPF_F_MMAPABLE).
 * SPEC v5 (B-1): Non-invasive per-CPU 64-slot ring buffer of individual SoftIRQ durations (us)
 * reserved for Gate 4 empirical MRL; completely separated from irq_stats_map hot cache line.
 * sizeof == 320 bytes (5 cache lines, 64-byte aligned).
 */
struct irq_dur_ring {
    exp_u64 write_idx;
    exp_u64 _pad[7];
    exp_u32 dur_us[IRQ_DUR_RING_SIZE];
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
