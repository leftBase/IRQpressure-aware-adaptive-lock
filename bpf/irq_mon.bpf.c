#define __BPF__ 1

#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>
#include <stddef.h>

#include "shared_structs.h"

/*
 * Tracepoint context layouts verified directly against VM kernel:
 *   Ubuntu 24.04.5 LTS / Linux 7.0.0-44-generic (x86_64)
 *   /sys/kernel/tracing/events/{irq,sched}/.../format (docs/gate1/05-troubleshooting-and-gate2-prep.md)
 */

 // 리눅스 커널의 tracepoint 이벤트 구조체 정의 - 실측 오프셋 기반
 //    - tp_irq_handler_entry
 //    - tp_irq_handler_exit
 //    - tp_softirq
 //    - tp_sched_switch : ksoftirqd 스위치 카운트 및 FlexGuard 상태 추적 
struct tp_irq_handler_entry {
    unsigned short common_type;          /* offset 0, size 2 */
    unsigned char common_flags;          /* offset 2, size 1 */
    unsigned char common_preempt_count;  /* offset 3, size 1 */
    int common_pid;                      /* offset 4, size 4 */
    int irq;                             /* offset 8, size 4 */
    unsigned int __data_loc_name;        /* offset 12, size 4 */
};

struct tp_irq_handler_exit {
    unsigned short common_type;          /* offset 0, size 2 */
    unsigned char common_flags;          /* offset 2, size 1 */
    unsigned char common_preempt_count;  /* offset 3, size 1 */
    int common_pid;                      /* offset 4, size 4 */
    int irq;                             /* offset 8, size 4 */
    int ret;                             /* offset 12, size 4 */
};

struct tp_softirq {
    unsigned short common_type;          /* offset 0, size 2 */
    unsigned char common_flags;          /* offset 2, size 1 */
    unsigned char common_preempt_count;  /* offset 3, size 1 */
    int common_pid;                      /* offset 4, size 4 */
    unsigned int vec;                    /* offset 8, size 4 */
};

struct tp_sched_switch {
    unsigned short common_type;          /* offset 0, size 2 */
    unsigned char common_flags;          /* offset 2, size 1 */
    unsigned char common_preempt_count;  /* offset 3, size 1 */
    int common_pid;                      /* offset 4, size 4 */
    char prev_comm[16];                  /* offset 8, size 16 */
    int prev_pid;                        /* offset 24, size 4 */
    int prev_prio;                       /* offset 28, size 4 */
    long prev_state;                     /* offset 32, size 8 */
    char next_comm[16];                  /* offset 40, size 16 */
    int next_pid;                        /* offset 56, size 4 */
    int next_prio;                       /* offset 60, size 4 */
};

_Static_assert(offsetof(struct tp_irq_handler_entry, irq) == 8, "irq_handler_entry.irq offset mismatch");
_Static_assert(offsetof(struct tp_irq_handler_exit, irq) == 8, "irq_handler_exit.irq offset mismatch");
_Static_assert(offsetof(struct tp_softirq, vec) == 8, "softirq.vec offset mismatch");
_Static_assert(offsetof(struct tp_sched_switch, prev_comm) == 8, "sched_switch.prev_comm offset mismatch");
_Static_assert(offsetof(struct tp_sched_switch, prev_pid) == 24, "sched_switch.prev_pid offset mismatch");
_Static_assert(offsetof(struct tp_sched_switch, prev_state) == 32, "sched_switch.prev_state offset mismatch");
_Static_assert(offsetof(struct tp_sched_switch, next_comm) == 40, "sched_switch.next_comm offset mismatch");
_Static_assert(offsetof(struct tp_sched_switch, next_pid) == 56, "sched_switch.next_pid offset mismatch");
_Static_assert(sizeof(struct irq_cpu_stats) == 128, "irq_cpu_stats must be 128 bytes");
_Static_assert(offsetof(struct irq_cpu_stats, hardirq_total_ns) == 64, "irq_cpu_stats cold fields must start at cache line 1 (offset 64)");
_Static_assert(sizeof(struct fg_state) == 128, "fg_state must be 128 bytes");
_Static_assert(sizeof(struct irq_dur_ring) == 320, "irq_dur_ring must be 320 bytes (5 cache lines)");

struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, IRQ_STATS_MAX_CPUS);
    __type(key, exp_u32);
    __type(value, struct irq_cpu_stats);
    __uint(map_flags, BPF_F_MMAPABLE);
} irq_stats_map SEC(".maps"); // 전역변수 irq_stats_map을 실행파일의 .maps 섹션에 배치해 커널이 eBPF 프로그램에서 사용할 수 있도록 합니다. BPF_MAP_TYPE_ARRAY 타입, 최대 엔트리 수 IRQ_STATS_MAX_CPUS, 키 타입 exp_u32, 값 타입 struct irq_cpu_stats, mmap 가능 플래그 설정

struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, 1);
    __type(key, exp_u32);
    __type(value, struct fg_state);
    __uint(map_flags, BPF_F_MMAPABLE);
} fg_state_map SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, IRQ_STATS_MAX_CPUS);
    __type(key, exp_u32);
    __type(value, struct irq_dur_ring);
    __uint(map_flags, BPF_F_MMAPABLE);
} irq_dur_ring_map SEC(".maps");

static __always_inline struct irq_cpu_stats *get_cpu_stats(void)
{
    exp_u32 cpu = bpf_get_smp_processor_id();
    if (cpu >= IRQ_STATS_MAX_CPUS)
        return NULL;
    return bpf_map_lookup_elem(&irq_stats_map, &cpu);
}

static __always_inline struct irq_dur_ring *get_dur_ring(void)
{
    exp_u32 cpu = bpf_get_smp_processor_id();
    if (cpu >= IRQ_STATS_MAX_CPUS)
        return NULL;
    return bpf_map_lookup_elem(&irq_dur_ring_map, &cpu);
}

SEC("tracepoint/irq/irq_handler_entry")
int handle_irq_entry(struct tp_irq_handler_entry *ctx)
{
    (void)ctx;
    struct irq_cpu_stats *st = get_cpu_stats();
    if (!st)
        return 0;

    exp_u32 prev_depth = __sync_fetch_and_add(&st->hardirq_depth, 1);
    if (prev_depth == 0) {
        st->hardirq_start_ns = bpf_ktime_get_ns();
        __sync_fetch_and_or(&st->in_irq_mask, IRQ_MASK_HARDIRQ);
    }
    return 0;
}

SEC("tracepoint/irq/irq_handler_exit")
int handle_irq_exit(struct tp_irq_handler_exit *ctx)
{
    (void)ctx;
    struct irq_cpu_stats *st = get_cpu_stats();
    if (!st)
        return 0;

    if (st->hardirq_depth == 0) {
        /* Attached mid-IRQ before matching entry; keep state clean without underflow. */
        __sync_fetch_and_and(&st->in_irq_mask, ~IRQ_MASK_HARDIRQ);
        st->hardirq_start_ns = 0;
        return 0;
    }

    exp_u32 new_depth = __sync_sub_and_fetch(&st->hardirq_depth, 1);
    if (new_depth == 0) {
        exp_u64 now = bpf_ktime_get_ns();
        exp_u64 start = st->hardirq_start_ns;
        /* Clear mask BEFORE zeroing start_ns so A-2 double-check observes exit cleanly. */
        __sync_fetch_and_and(&st->in_irq_mask, ~IRQ_MASK_HARDIRQ);
        st->hardirq_start_ns = 0;
        if (start > 0 && now > start) {
            st->hardirq_total_ns += (now - start);
        }
        st->hardirq_cnt += 1;
    }
    return 0;
}

SEC("tracepoint/irq/softirq_entry")
int handle_softirq_entry(struct tp_softirq *ctx)
{
    struct irq_cpu_stats *st = get_cpu_stats();
    if (!st)
        return 0;

    exp_u32 prev_depth = __sync_fetch_and_add(&st->softirq_depth, 1);
    st->cur_softirq_vec = ctx->vec;
    if (prev_depth == 0) {
        st->softirq_start_ns = bpf_ktime_get_ns();
        __sync_fetch_and_or(&st->in_irq_mask, IRQ_MASK_SOFTIRQ);
    }
    return 0;
}

SEC("tracepoint/irq/softirq_exit")
int handle_softirq_exit(struct tp_softirq *ctx)
{
    (void)ctx;
    struct irq_cpu_stats *st = get_cpu_stats();
    if (!st)
        return 0;

    if (st->softirq_depth == 0) {
        /* Attached mid-SoftIRQ before matching entry; keep state clean without underflow. */
        __sync_fetch_and_and(&st->in_irq_mask, ~IRQ_MASK_SOFTIRQ);
        st->softirq_start_ns = 0;
        st->cur_softirq_vec = IRQ_VEC_NONE;
        return 0;
    }

    exp_u32 new_depth = __sync_sub_and_fetch(&st->softirq_depth, 1);
    if (new_depth == 0) {
        exp_u64 now = bpf_ktime_get_ns();
        exp_u64 start = st->softirq_start_ns;
        /* Clear mask BEFORE resetting start_ns/vec so A-2 double-check sees exit cleanly. */
        __sync_fetch_and_and(&st->in_irq_mask, ~IRQ_MASK_SOFTIRQ);
        st->softirq_start_ns = 0;
        st->cur_softirq_vec = IRQ_VEC_NONE;

        if (start > 0 && now > start) {
            exp_u64 dur_ns = now - start;
            st->softirq_total_ns += dur_ns;
            if (dur_ns > st->softirq_max_ns)
                st->softirq_max_ns = dur_ns;
            /* Preserve 0.1us precision for D_us^2 without risking 64-bit overflow. */
            exp_u64 d_01us = dur_ns / 100ULL;
            st->softirq_sum_sq_us += (d_01us * d_01us) / 100ULL;

            /* SPEC v5 (B-1): Non-invasive per-CPU duration ring for Gate 4 empirical age bins. */
            struct irq_dur_ring *ring = get_dur_ring();
            if (ring) {
                exp_u64 idx = ring->write_idx;
                ring->dur_us[idx & IRQ_DUR_RING_MASK] = (exp_u32)(dur_ns / 1000ULL);
                ring->write_idx = idx + 1;
            }
        }
        st->softirq_cnt += 1;
    }
    return 0;
}

SEC("tracepoint/sched/sched_switch")
int handle_sched_switch(struct tp_sched_switch *ctx)
{
    struct irq_cpu_stats *st = get_cpu_stats();
    if (st) {
        st->sched_switch_cnt += 1;
        if (ctx->next_comm[0] == 'k' && ctx->next_comm[1] == 's' &&
            ctx->next_comm[2] == 'o' && ctx->next_comm[3] == 'f' &&
            ctx->next_comm[4] == 't' && ctx->next_comm[5] == 'i' &&
            ctx->next_comm[6] == 'r' && ctx->next_comm[7] == 'q' &&
            ctx->next_comm[8] == 'd') {
            st->ksoftirqd_switch_cnt += 1;
        }
    }

    exp_u32 zero = 0;
    struct fg_state *fg = bpf_map_lookup_elem(&fg_state_map, &zero);
    if (!fg)
        return 0;

    exp_u32 prev_pid = (exp_u32)ctx->prev_pid;
    exp_u32 next_pid = (exp_u32)ctx->next_pid;

    #pragma unroll
    for (int i = 0; i < FG_NUM_WORKERS; ++i) {
        exp_u32 wtid = fg->workers[i].tid;
        if (wtid == 0)
            continue;
        if (prev_pid == wtid && fg->workers[i].in_cs == 1 && fg->workers[i].is_preempted == 0) {
            fg->workers[i].is_preempted = 1;
            __sync_fetch_and_add(&fg->num_preempted_cs, 1);
            __sync_fetch_and_add(&fg->total_preempt_events, 1);
        }
        if (next_pid == wtid && fg->workers[i].is_preempted == 1) {
            fg->workers[i].is_preempted = 0;
            __sync_fetch_and_sub(&fg->num_preempted_cs, 1);
        }
    }

    return 0;
}

char LICENSE[] SEC("license") = "Dual BSD/GPL";
