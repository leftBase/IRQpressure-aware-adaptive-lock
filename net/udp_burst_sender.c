#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/*
 * SPEC v4/v5 Mode B Traffic Generator:
 *   UDP burst generator pinned to CPU 5 (SCHED_OTHER) inside netns `ns_tx`.
 *   Supports 3 traffic modes:
 *     1) Steady Paced / Burst (--burst_pkts K --gap_us G)
 *     2) Periodic Dynamic Step (--step_sec S --warmup_ms W) [Exp 4]
 *     3) Aperiodic Random Envelope (--envelope --seed S ...) [Exp 5]
 *        - Random inter-envelope quiet interval (truncated Exponential -> aperiodic frequency)
 *        - Random episode width (Uniform [width_min_ms, width_max_ms])
 *        - Random peak amplitude (Log-Uniform [k_min, k_max] -> spans Short, Boundary & Heavy)
 *        - Random asymmetric raised-cosine / twin-hump smooth envelope shape + micro-jitter
 *        - Deterministic xorshift64* PRNG so all locks face the EXACT SAME random trace per seed
 *        - Zero runtime malloc / disk I/O (optional ground-truth CSV flushed on exit)
 */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MAX_BURST_CAP 1024
#define MAX_ENV_LOG_ROWS 8192

static volatile sig_atomic_t g_stop = 0;

static void handle_sig(int sig)
{
    (void)sig;
    g_stop = 1;
}

static uint64_t now_mono_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        perror("FATAL: clock_gettime(CLOCK_MONOTONIC)");
        exit(1);
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void sleep_until_ns(uint64_t target_ns, int allow_spin)
{
    /*
     * On VM kernels, clock_nanosleep() alone has ~50 us wakeup slack.
     * When allow_spin != 0, sleep until 50 us before target_ns and spin the final <= 50 us
     * for sub-microsecond pacing accuracy while leaving CPU 5 free for udp_sink.
     */
    const uint64_t spin_guard_ns = allow_spin ? 50000ULL : 0ULL;
    uint64_t now = now_mono_ns();
    if (target_ns > now + spin_guard_ns) {
        uint64_t wake_ns = target_ns - spin_guard_ns;
        struct timespec ts;
        ts.tv_sec = (time_t)(wake_ns / 1000000000ULL);
        ts.tv_nsec = (long)(wake_ns % 1000000000ULL);
        while (!g_stop) {
            int rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
            if (rc == 0) {
                break;
            }
            if (rc == EINTR) {
                if (g_stop) {
                    return;
                }
                continue;
            }
            fprintf(stderr, "FATAL: clock_nanosleep failed: %s (%d)\n", strerror(rc), rc);
            exit(1);
        }
    }
    if (allow_spin) {
        while (!g_stop && now_mono_ns() < target_ns) {
#if defined(__x86_64__) || defined(__i386__)
            __builtin_ia32_pause();
#endif
        }
    }
}

static void pin_to_cpu(int cpu)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        perror("FATAL: sched_setaffinity(udp_burst_sender)");
        exit(1);
    }
}

/* Deterministic xorshift64* PRNG (fast, zero syscalls, reproducible across locks). */
struct rng64 {
    uint64_t state;
};

static void rng_init(struct rng64 *r, uint64_t seed)
{
    r->state = (seed != 0ULL) ? seed : 0x9e3779b97f4a7c15ULL;
    /* Warmup 4 steps to decorrelate adjacent seeds (e.g. 42, 43, 44). */
    for (int i = 0; i < 4; ++i) {
        uint64_t x = r->state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        r->state = x;
    }
}

static uint64_t rng_next_u64(struct rng64 *r)
{
    uint64_t x = r->state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    r->state = x;
    return x * 2685821657736338717ULL;
}

/* Uniform double in (0, 1). */
static double rng_u01(struct rng64 *r)
{
    uint64_t v = rng_next_u64(r) >> 11; /* 53 bits */
    return ((double)v + 0.5) * (1.0 / 9007199254740992.0);
}

static double rng_uniform(struct rng64 *r, double lo, double hi)
{
    if (hi <= lo) {
        return lo;
    }
    return lo + (hi - lo) * rng_u01(r);
}

static double rng_log_uniform(struct rng64 *r, double lo, double hi)
{
    if (lo <= 0.0 || hi <= lo) {
        return lo;
    }
    return lo * exp(rng_u01(r) * log(hi / lo));
}

static double rng_trunc_exp(struct rng64 *r, double lo, double hi)
{
    if (hi <= lo) {
        return lo;
    }
    double mean = 0.42 * (lo + hi);
    double u = rng_u01(r);
    double val = lo - mean * log(1.0 - u * (1.0 - exp(-(hi - lo) / (mean > 1e-6 ? mean : 1.0))));
    if (val < lo) val = lo;
    if (val > hi) val = hi;
    return val;
}

/*
 * Realistic asymmetric unimodal / twin-hump smooth envelope E(u) in [0, 1] for u in [0, 1].
 *   shape == 0: Asymmetric raised-cosine with random peak position u_peak in [0.15, 0.80]
 *   shape == 1: Double-hump / modulated wave (burst-dip-burst micro-envelope)
 */
static double eval_envelope(double u, double u_peak, int shape)
{
    if (u <= 0.0 || u >= 1.0) {
        return 0.0;
    }
    double base = 0.0;
    if (u <= u_peak) {
        base = 0.5 * (1.0 - cos(M_PI * (u / u_peak)));
    } else {
        base = 0.5 * (1.0 + cos(M_PI * ((u - u_peak) / (1.0 - u_peak))));
    }
    if (shape == 1) {
        /* Modulate with 2-peak ripple while staying strictly in [0, 1]. */
        double ripple = 0.72 + 0.28 * cos(4.0 * M_PI * (u - u_peak));
        base *= ripple;
    }
    if (base < 0.0) base = 0.0;
    if (base > 1.0) base = 1.0;
    return base;
}

struct env_log_row {
    uint64_t time_ms;
    uint32_t env_active;
    uint32_t env_id;
    uint32_t env_shape;
    uint32_t k_sent;
    uint32_t gap_us;
    float env_amp;
};

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --dst <ip>                Destination IP (default: 10.10.0.2)\n"
            "  --port <int>              Destination UDP port (default: 9000)\n"
            "  --burst_pkts <int>        Packets per sendmmsg burst K (default: 50)\n"
            "  --gap_us <int>            Inter-burst period/gap in us G (default: 1000)\n"
            "  --pkt_bytes <int>         UDP payload size in bytes (default: 64)\n"
            "  --cpu <int>               CPU to pin sender (default: 5)\n"
            "  --rss_flows <int>         Number of UDP source-port flows for multi-CPU RPS (default: 1, max: 32)\n"
            "  --warmup_ms <int>         Initial quiet warmup ms before step/envelope starts (default: 0)\n"
            "  --step_sec <int>          Dynamic ON/OFF toggle period in sec (0=always ON; Exp 4 uses 3)\n"
            "  --duration <sec>          Run duration in sec (0=until SIGTERM/SIGINT)\n"
            "  --quiet                   Suppress summary print on exit\n"
            "\n"
            "Aperiodic Random Envelope Mode (Exp 5):\n"
            "  --envelope                Enable stochastic random-width/height/frequency envelope mode\n"
            "  --seed <u64>              Deterministic PRNG seed (default: 42)\n"
            "  --env_k_min <int>         Min envelope peak packets K (default: 25)\n"
            "  --env_k_max <int>         Max envelope peak packets K (default: 320)\n"
            "  --env_width_min_ms <int>  Min envelope duration width in ms (default: 50)\n"
            "  --env_width_max_ms <int>  Max envelope duration width in ms (default: 450)\n"
            "  --env_quiet_min_ms <int>  Min quiet gap between envelopes in ms (default: 60)\n"
            "  --env_quiet_max_ms <int>  Max quiet gap between envelopes in ms (default: 500)\n"
            "  --env_gap_peak_us <int>   Sub-burst gap at envelope peak in us (default: 500)\n"
            "  --env_gap_edge_us <int>   Sub-burst gap at envelope edges in us (default: 1400)\n"
            "  --env_bg_k <int>          Background trickle packets during quiet valleys (default: 0)\n"
            "  --env_bg_gap_us <int>     Background trickle gap in us (default: 2500)\n"
            "  --env_bimodal             Bimodal mixture inside envelopes (75%% tiny k_min + 25%% heavy k_max)\n"
            "  --env_log <path>          Write 10ms ground-truth envelope waveform CSV on exit\n",
            prog);
}

static int parse_int(const char *flag, const char *val)
{
    char *end = NULL;
    errno = 0;
    long v = strtol(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0') {
        fprintf(stderr, "FATAL: invalid integer for %s: '%s'\n", flag, val);
        exit(1);
    }
    return (int)v;
}

static uint64_t parse_u64(const char *flag, const char *val)
{
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0') {
        fprintf(stderr, "FATAL: invalid uint64 for %s: '%s'\n", flag, val);
        exit(1);
    }
    return (uint64_t)v;
}

static int send_k_packets(int fd, struct mmsghdr *msgs, int k, uint64_t *total_pkts)
{
    int remaining = k;
    int offset = 0;
    while (remaining > 0 && !g_stop) {
        int sent = sendmmsg(fd, &msgs[offset], (unsigned int)remaining, 0);
        if (sent < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == ENOBUFS) {
                break;
            }
            return -1;
        }
        offset += sent;
        remaining -= sent;
        *total_pkts += (uint64_t)sent;
    }
    return offset;
}

int main(int argc, char **argv)
{
    const char *dst_ip = "10.10.0.2";
    int port = 9000;
    int burst_pkts = 50;
    int gap_us = 1000;
    int pkt_bytes = 64;
    int cpu = 5;
    int rss_flows = 1;
    int warmup_ms = 0;
    int step_sec = 0;
    int duration_sec = 0;
    int quiet = 0;

    /* Envelope mode defaults (calibrated for 6-vCPU VM: stays inline, avoids ksoftirqd spillover). */
    int envelope = 0;
    uint64_t seed = 42ULL;
    int env_k_min = 25;
    int env_k_max = 320;
    int env_width_min_ms = 50;
    int env_width_max_ms = 450;
    int env_quiet_min_ms = 60;
    int env_quiet_max_ms = 500;
    int env_gap_peak_us = 500;
    int env_gap_edge_us = 1400;
    int env_bg_k = 0;
    int env_bg_gap_us = 2500;
    int env_bimodal = 0;
    const char *env_log_path = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--dst") == 0 && i + 1 < argc) {
            dst_ip = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = parse_int("--port", argv[++i]);
        } else if (strcmp(argv[i], "--burst_pkts") == 0 && i + 1 < argc) {
            burst_pkts = parse_int("--burst_pkts", argv[++i]);
        } else if (strcmp(argv[i], "--gap_us") == 0 && i + 1 < argc) {
            gap_us = parse_int("--gap_us", argv[++i]);
        } else if (strcmp(argv[i], "--pkt_bytes") == 0 && i + 1 < argc) {
            pkt_bytes = parse_int("--pkt_bytes", argv[++i]);
        } else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc) {
            cpu = parse_int("--cpu", argv[++i]);
        } else if (strcmp(argv[i], "--rss_flows") == 0 && i + 1 < argc) {
            rss_flows = parse_int("--rss_flows", argv[++i]);
        } else if (strcmp(argv[i], "--warmup_ms") == 0 && i + 1 < argc) {
            warmup_ms = parse_int("--warmup_ms", argv[++i]);
        } else if (strcmp(argv[i], "--step_sec") == 0 && i + 1 < argc) {
            step_sec = parse_int("--step_sec", argv[++i]);
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            duration_sec = parse_int("--duration", argv[++i]);
        } else if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--envelope") == 0) {
            envelope = 1;
        } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            seed = parse_u64("--seed", argv[++i]);
        } else if (strcmp(argv[i], "--env_k_min") == 0 && i + 1 < argc) {
            env_k_min = parse_int("--env_k_min", argv[++i]);
        } else if (strcmp(argv[i], "--env_k_max") == 0 && i + 1 < argc) {
            env_k_max = parse_int("--env_k_max", argv[++i]);
        } else if (strcmp(argv[i], "--env_width_min_ms") == 0 && i + 1 < argc) {
            env_width_min_ms = parse_int("--env_width_min_ms", argv[++i]);
        } else if (strcmp(argv[i], "--env_width_max_ms") == 0 && i + 1 < argc) {
            env_width_max_ms = parse_int("--env_width_max_ms", argv[++i]);
        } else if (strcmp(argv[i], "--env_quiet_min_ms") == 0 && i + 1 < argc) {
            env_quiet_min_ms = parse_int("--env_quiet_min_ms", argv[++i]);
        } else if (strcmp(argv[i], "--env_quiet_max_ms") == 0 && i + 1 < argc) {
            env_quiet_max_ms = parse_int("--env_quiet_max_ms", argv[++i]);
        } else if (strcmp(argv[i], "--env_gap_peak_us") == 0 && i + 1 < argc) {
            env_gap_peak_us = parse_int("--env_gap_peak_us", argv[++i]);
        } else if (strcmp(argv[i], "--env_gap_edge_us") == 0 && i + 1 < argc) {
            env_gap_edge_us = parse_int("--env_gap_edge_us", argv[++i]);
        } else if (strcmp(argv[i], "--env_bg_k") == 0 && i + 1 < argc) {
            env_bg_k = parse_int("--env_bg_k", argv[++i]);
        } else if (strcmp(argv[i], "--env_bg_gap_us") == 0 && i + 1 < argc) {
            env_bg_gap_us = parse_int("--env_bg_gap_us", argv[++i]);
        } else if (strcmp(argv[i], "--env_bimodal") == 0) {
            env_bimodal = 1;
        } else if (strcmp(argv[i], "--env_log") == 0 && i + 1 < argc) {
            env_log_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "FATAL: unknown or incomplete arg '%s'\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (burst_pkts <= 0 || burst_pkts > MAX_BURST_CAP || gap_us < 0 || pkt_bytes <= 0 || pkt_bytes > 1472 ||
        rss_flows <= 0 || rss_flows > 32 || warmup_ms < 0 || step_sec < 0 || duration_sec < 0) {
        fprintf(stderr, "FATAL: invalid sender parameters\n");
        return 1;
    }
    if (envelope) {
        if (env_k_min <= 0 || env_k_max < env_k_min || env_k_max > MAX_BURST_CAP ||
            env_width_min_ms <= 0 || env_width_max_ms < env_width_min_ms ||
            env_quiet_min_ms < 0 || env_quiet_max_ms < env_quiet_min_ms ||
            env_gap_peak_us < 100 || env_gap_edge_us < env_gap_peak_us ||
            env_bg_k < 0 || env_bg_k > MAX_BURST_CAP || env_bg_gap_us < 200) {
            fprintf(stderr, "FATAL: invalid --envelope parameters\n");
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* interrupt clock_nanosleep immediately on SIGTERM/SIGINT */
    if (sigaction(SIGINT, &sa, NULL) != 0 || sigaction(SIGTERM, &sa, NULL) != 0) {
        perror("FATAL: sigaction");
        return 1;
    }

    pin_to_cpu(cpu);
    /* Minimize Linux kernel timer slack (default 50 us -> 1 ns) for accurate pacing. */
    prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL);

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, dst_ip, &dst.sin_addr) != 1) {
        fprintf(stderr, "FATAL: invalid destination IP '%s'\n", dst_ip);
        return 1;
    }

    int fds[32];
    int sndbuf = 4 * 1024 * 1024;
    for (int f = 0; f < rss_flows; ++f) {
        fds[f] = socket(AF_INET, SOCK_DGRAM, 0);
        if (fds[f] < 0) {
            perror("FATAL: socket(SOCK_DGRAM)");
            for (int j = 0; j < f; ++j) close(fds[j]);
            return 1;
        }
        if (setsockopt(fds[f], SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) != 0) {
            perror("WARNING: setsockopt(SO_SNDBUF)");
        }
        if (connect(fds[f], (struct sockaddr *)&dst, sizeof(dst)) != 0) {
            perror("FATAL: connect(UDP)");
            for (int j = 0; j <= f; ++j) close(fds[j]);
            return 1;
        }
    }

    int alloc_k = burst_pkts;
    if (envelope) {
        if (env_k_max > alloc_k) alloc_k = env_k_max;
        if (env_bg_k > alloc_k) alloc_k = env_bg_k;
    }

    /* Pre-allocate sendmmsg structures & optional trace buffer (zero malloc in send loop). */
    unsigned char *payload = (unsigned char *)calloc(1, (size_t)pkt_bytes);
    struct iovec *iovs = (struct iovec *)calloc((size_t)alloc_k, sizeof(struct iovec));
    struct mmsghdr *msgs = (struct mmsghdr *)calloc((size_t)alloc_k, sizeof(struct mmsghdr));
    struct env_log_row *env_logs = NULL;
    size_t env_log_cnt = 0;
    if (envelope && env_log_path != NULL) {
        env_logs = (struct env_log_row *)calloc(MAX_ENV_LOG_ROWS, sizeof(struct env_log_row));
        if (!env_logs) {
            perror("FATAL: calloc(env_logs)");
            for (int f = 0; f < rss_flows; ++f) close(fds[f]);
            return 1;
        }
    }
    if (!payload || !iovs || !msgs) {
        perror("FATAL: calloc");
        for (int f = 0; f < rss_flows; ++f) close(fds[f]);
        return 1;
    }
    memset(payload, 0x5A, (size_t)pkt_bytes);

    for (int i = 0; i < alloc_k; ++i) {
        iovs[i].iov_base = payload;
        iovs[i].iov_len = (size_t)pkt_bytes;
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }

    const uint64_t t_start = now_mono_ns();
    const uint64_t warmup_ns = (uint64_t)warmup_ms * 1000000ULL;
    const uint64_t meas_start_ns = t_start + warmup_ns;
    const uint64_t step_ns = (uint64_t)step_sec * 1000000000ULL;
    const uint64_t end_ns = (duration_sec > 0)
                                ? (meas_start_ns + (uint64_t)duration_sec * 1000000000ULL)
                                : 0;
    const uint64_t gap_ns = (uint64_t)gap_us * 1000ULL;

    uint64_t total_bursts = 0;
    uint64_t total_pkts = 0;
    uint32_t total_envelopes = 0;

    if (!envelope) {
        uint64_t next_send_ns = t_start;
        while (!g_stop) {
            uint64_t now = now_mono_ns();
            if (end_ns > 0 && now >= end_ns) {
                break;
            }

            int send_active = 1;
            if (step_ns > 0) {
                if (now < meas_start_ns) {
                    send_active = 0;
                } else {
                    uint64_t meas_elapsed = now - meas_start_ns;
                    uint64_t phase_idx = meas_elapsed / step_ns;
                    send_active = ((phase_idx % 2ULL) == 1ULL) ? 1 : 0;
                }
            }

            if (send_active) {
                int cur_fd = fds[total_bursts % (uint64_t)rss_flows];
                if (send_k_packets(cur_fd, msgs, burst_pkts, &total_pkts) < 0) {
                    perror("FATAL: sendmmsg");
                    break;
                }
                total_bursts += 1;
            }

            if (gap_ns > 0) {
                next_send_ns += gap_ns;
                uint64_t after = now_mono_ns();
                if (next_send_ns < after) {
                    next_send_ns = after + gap_ns;
                }
                sleep_until_ns(next_send_ns, send_active);
            } else if (!send_active) {
                sleep_until_ns(now + 5000000ULL, 0);
            }
        }
    } else {
        /*
         * Aperiodic Stochastic Envelope Mode (Exp 5):
         *   1) Stay quiet during [t_start, meas_start_ns) to align cleanly with bench measure phase.
         *   2) Alternate between random quiet valleys and random smooth envelope episodes.
         *   3) Every envelope has random arrival time, random width, random peak K, and random shape.
         */
        struct rng64 rng;
        rng_init(&rng, seed);

        /* Wait cleanly through warmup without burning CPU 5. */
        while (!g_stop && now_mono_ns() < meas_start_ns) {
            uint64_t now = now_mono_ns();
            uint64_t rem = (meas_start_ns > now) ? (meas_start_ns - now) : 0ULL;
            uint64_t step = (rem > 5000000ULL) ? 5000000ULL : rem;
            if (step > 0) {
                sleep_until_ns(now + step, 0);
            }
        }

        /* Schedule first quiet lead-in (half of normal quiet range so first envelope starts quickly). */
        int in_env = 0;
        uint32_t env_id = 0;
        uint64_t env_start_ns = meas_start_ns + (uint64_t)(rng_uniform(&rng,
            0.5 * (double)env_quiet_min_ms, 0.5 * (double)env_quiet_max_ms) * 1e6);
        uint64_t env_end_ns = env_start_ns;
        double env_peak_k = (double)env_k_min;
        double env_u_peak = 0.5;
        int env_shape = 0;

        uint64_t next_log_ns = meas_start_ns;
        uint64_t next_send_ns = meas_start_ns;

        while (!g_stop) {
            uint64_t now = now_mono_ns();
            if (end_ns > 0 && now >= end_ns) {
                break;
            }

            if (!in_env && now >= env_start_ns) {
                in_env = 1;
                env_id += 1;
                total_envelopes += 1;
                double width_ms = rng_uniform(&rng, (double)env_width_min_ms, (double)env_width_max_ms);
                env_end_ns = now + (uint64_t)(width_ms * 1e6);
                env_peak_k = rng_log_uniform(&rng, (double)env_k_min, (double)env_k_max);
                env_u_peak = rng_uniform(&rng, 0.18, 0.78);
                env_shape = (rng_u01(&rng) < 0.28) ? 1 : 0; /* 72% unimodal asymmetric, 28% twin-hump */
                next_send_ns = now;
            } else if (in_env && now >= env_end_ns) {
                in_env = 0;
                double quiet_ms = rng_trunc_exp(&rng, (double)env_quiet_min_ms, (double)env_quiet_max_ms);
                env_start_ns = now + (uint64_t)(quiet_ms * 1e6);
                next_send_ns = now;
            }

            int k_to_send = 0;
            int cur_gap_us = env_bg_gap_us;
            double amp = 0.0;

            if (in_env) {
                double dur_ns = (double)(env_end_ns > env_start_ns ? (env_end_ns - env_start_ns) : 1ULL);
                double u = (double)(now >= env_start_ns ? (now - env_start_ns) : 0ULL) / dur_ns;
                amp = eval_envelope(u, env_u_peak, env_shape);
                double jitter = 1.0 + rng_uniform(&rng, -0.12, 0.12);
                double raw_k = 0.0;
                if (env_bimodal) {
                    /* Bimodal mixture: 75% harmless short micro-burst (k_min) + 25% heavy wave (k_max * amp). */
                    if (rng_u01(&rng) < 0.25) {
                        raw_k = (double)env_k_min + (double)(env_k_max - env_k_min) * (0.45 + 0.55 * amp) * jitter;
                    } else {
                        raw_k = (double)env_k_min * jitter;
                    }
                } else {
                    raw_k = (double)(env_bg_k > 4 ? env_bg_k : 4) + (env_peak_k - 4.0) * amp * jitter;
                }
                k_to_send = (int)llround(raw_k);
                if (k_to_send < 1) k_to_send = 1;
                if (k_to_send > alloc_k) k_to_send = alloc_k;
                cur_gap_us = (int)llround((double)env_gap_edge_us -
                                          (double)(env_gap_edge_us - env_gap_peak_us) * amp);
                if (cur_gap_us < 100) cur_gap_us = 100;
            } else if (env_bg_k > 0) {
                k_to_send = env_bg_k;
                cur_gap_us = env_bg_gap_us;
            }

            if (k_to_send > 0) {
                int cur_fd = fds[total_bursts % (uint64_t)rss_flows];
                if (send_k_packets(cur_fd, msgs, k_to_send, &total_pkts) < 0) {
                    perror("FATAL: sendmmsg(envelope)");
                    break;
                }
                total_bursts += 1;
            }

            /* Record 10ms sampled ground-truth waveform in pre-allocated RAM buffer. */
            if (env_logs != NULL && now >= next_log_ns && env_log_cnt < MAX_ENV_LOG_ROWS) {
                env_logs[env_log_cnt].time_ms = (now >= meas_start_ns) ? ((now - meas_start_ns) / 1000000ULL) : 0ULL;
                env_logs[env_log_cnt].env_active = (uint32_t)in_env;
                env_logs[env_log_cnt].env_id = in_env ? env_id : 0U;
                env_logs[env_log_cnt].env_shape = in_env ? (uint32_t)env_shape : 0U;
                env_logs[env_log_cnt].k_sent = (uint32_t)k_to_send;
                env_logs[env_log_cnt].gap_us = (uint32_t)cur_gap_us;
                env_logs[env_log_cnt].env_amp = (float)amp;
                env_log_cnt += 1;
                next_log_ns = now + 10000000ULL;
            }

            if (in_env || env_bg_k > 0) {
                uint64_t step_gap_ns = (uint64_t)cur_gap_us * 1000ULL;
                next_send_ns += step_gap_ns;
                uint64_t after = now_mono_ns();
                if (next_send_ns < after) {
                    next_send_ns = after + step_gap_ns;
                }
                sleep_until_ns(next_send_ns, in_env);
            } else {
                /* Quiet valley with 0 background: sleep cleanly without spinning CPU 5. */
                uint64_t after = now_mono_ns();
                uint64_t rem = (env_start_ns > after) ? (env_start_ns - after) : 0ULL;
                uint64_t nap = (rem > 5000000ULL) ? 5000000ULL : rem;
                if (nap > 0) {
                    sleep_until_ns(after + nap, 0);
                }
            }
        }
    }

    /* Flush ground-truth envelope trace AFTER loop exits (zero runtime I/O). */
    if (env_logs != NULL && env_log_path != NULL) {
        FILE *fp = fopen(env_log_path, "w");
        if (fp != NULL) {
            fprintf(fp, "time_ms,env_active,env_id,env_shape,k_sent,gap_us,env_amp\n");
            for (size_t i = 0; i < env_log_cnt; ++i) {
                fprintf(fp, "%llu,%u,%u,%u,%u,%u,%.4f\n",
                        (unsigned long long)env_logs[i].time_ms,
                        env_logs[i].env_active,
                        env_logs[i].env_id,
                        env_logs[i].env_shape,
                        env_logs[i].k_sent,
                        env_logs[i].gap_us,
                        (double)env_logs[i].env_amp);
            }
            fclose(fp);
        } else {
            perror("WARNING: fopen(env_log_path)");
        }
    }

    if (!quiet) {
        fprintf(stderr,
                "[udp_burst_sender] done: mode=%s bursts=%llu pkts=%llu envelopes=%u (seed=%llu)\n",
                envelope ? "envelope" : (step_sec > 0 ? "step" : "steady"),
                (unsigned long long)total_bursts,
                (unsigned long long)total_pkts,
                total_envelopes,
                (unsigned long long)seed);
    }

    free(env_logs);
    free(msgs);
    free(iovs);
    free(payload);
    for (int f = 0; f < rss_flows; ++f) {
        close(fds[f]);
    }
    return 0;
}
