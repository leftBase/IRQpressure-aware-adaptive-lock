#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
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
 * SPEC v4 §2 & §4:
 *   UDP burst generator pinned to CPU 5 (SCHED_OTHER) inside netns `ns_tx`.
 *   Uses sendmmsg() to send bursts of K 64-byte UDP packets every G microseconds,
 *   with optional --step_sec S for Exp 4 dynamic ON/OFF adaptation (0% <-> Heavy Burst).
 */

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

static void sleep_until_ns(uint64_t target_ns)
{
    /*
     * On VM kernels, clock_nanosleep() alone suffers ~50-80 us wakeup slack, which halves
     * the true PPS of short-gap Paced profiles (e.g. gap=100 us) relative to Heavy (gap=1600 us).
     * Since udp_burst_sender runs on dedicated generator CPU 5, sleep until 80 us before
     * target_ns and spin-wait the final <= 80 us for sub-microsecond pacing accuracy.
     */
    const uint64_t spin_guard_ns = 80000ULL;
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
    while (!g_stop && now_mono_ns() < target_ns) {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#endif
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

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --dst <ip>           Destination IP (default: 10.10.0.2)\n"
            "  --port <int>         Destination UDP port (default: 9000)\n"
            "  --burst_pkts <int>   Packets per sendmmsg burst K (default: 50)\n"
            "  --gap_us <int>       Inter-burst period/gap in us G (default: 1000)\n"
            "  --pkt_bytes <int>    UDP payload size in bytes (default: 64)\n"
            "  --cpu <int>          CPU to pin sender (default: 5)\n"
            "  --warmup_ms <int>    Initial warmup ms before step timer starts (default: 0)\n"
            "  --step_sec <int>     Dynamic ON/OFF toggle period in sec (0=always ON; Exp 4 uses 3)\n"
            "  --duration <sec>     Run duration in sec (0=until SIGTERM/SIGINT)\n"
            "  --quiet              Suppress summary print on exit\n",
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

int main(int argc, char **argv)
{
    const char *dst_ip = "10.10.0.2";
    int port = 9000;
    int burst_pkts = 50;
    int gap_us = 1000;
    int pkt_bytes = 64;
    int cpu = 5;
    int warmup_ms = 0;
    int step_sec = 0;
    int duration_sec = 0;
    int quiet = 0;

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
        } else if (strcmp(argv[i], "--warmup_ms") == 0 && i + 1 < argc) {
            warmup_ms = parse_int("--warmup_ms", argv[++i]);
        } else if (strcmp(argv[i], "--step_sec") == 0 && i + 1 < argc) {
            step_sec = parse_int("--step_sec", argv[++i]);
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            duration_sec = parse_int("--duration", argv[++i]);
        } else if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "FATAL: unknown or incomplete arg '%s'\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (burst_pkts <= 0 || burst_pkts > 1024 || gap_us < 0 || pkt_bytes <= 0 || pkt_bytes > 1472 ||
        warmup_ms < 0 || step_sec < 0 || duration_sec < 0) {
        fprintf(stderr, "FATAL: invalid sender parameters\n");
        return 1;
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
    /* Minimize Linux kernel timer slack (default 50 us -> 1 ns) for accurate Exp 1 pacing. */
    prctl(PR_SET_TIMERSLACK, 1UL, 0UL, 0UL, 0UL);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("FATAL: socket(SOCK_DGRAM)");
        return 1;
    }

    int sndbuf = 4 * 1024 * 1024;
    if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) != 0) {
        perror("WARNING: setsockopt(SO_SNDBUF)");
    }

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, dst_ip, &dst.sin_addr) != 1) {
        fprintf(stderr, "FATAL: invalid destination IP '%s'\n", dst_ip);
        close(fd);
        return 1;
    }

    if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) != 0) {
        perror("FATAL: connect(UDP)");
        close(fd);
        return 1;
    }

    /* Pre-allocate sendmmsg structures (zero malloc in send loop). */
    unsigned char *payload = (unsigned char *)calloc(1, (size_t)pkt_bytes);
    struct iovec *iovs = (struct iovec *)calloc((size_t)burst_pkts, sizeof(struct iovec));
    struct mmsghdr *msgs = (struct mmsghdr *)calloc((size_t)burst_pkts, sizeof(struct mmsghdr));
    if (!payload || !iovs || !msgs) {
        perror("FATAL: calloc");
        close(fd);
        return 1;
    }
    memset(payload, 0x5A, (size_t)pkt_bytes);

    for (int i = 0; i < burst_pkts; ++i) {
        iovs[i].iov_base = payload;
        iovs[i].iov_len = (size_t)pkt_bytes;
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }

    const uint64_t t_start = now_mono_ns();
    const uint64_t warmup_ns = (uint64_t)warmup_ms * 1000000ULL;
    const uint64_t step_ns = (uint64_t)step_sec * 1000000000ULL;
    const uint64_t end_ns = (duration_sec > 0)
                                ? (t_start + warmup_ns + (uint64_t)duration_sec * 1000000000ULL)
                                : 0;
    const uint64_t gap_ns = (uint64_t)gap_us * 1000ULL;

    uint64_t total_bursts = 0;
    uint64_t total_pkts = 0;
    uint64_t next_send_ns = t_start;

    while (!g_stop) {
        uint64_t now = now_mono_ns();
        if (end_ns > 0 && now >= end_ns) {
            break;
        }

        int send_active = 1;
        if (step_ns > 0) {
            /*
             * Exp 4 Dynamic Step (SPEC v4 §9):
             *   Warmup [0, warmup_ms): OFF (0%)
             *   Measure [0, step_sec): OFF (0%)
             *   [step_sec, 2*step_sec): ON (Heavy Burst)
             *   [2*step_sec, 3*step_sec): OFF (0%)
             *   [3*step_sec, 4*step_sec): ON (Heavy Burst)
             */
            if (now < t_start + warmup_ns) {
                send_active = 0;
            } else {
                uint64_t meas_elapsed = now - (t_start + warmup_ns);
                uint64_t phase_idx = meas_elapsed / step_ns;
                send_active = ((phase_idx % 2ULL) == 1ULL) ? 1 : 0;
            }
        }

        if (send_active) {
            int remaining = burst_pkts;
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
                    perror("FATAL: sendmmsg");
                    close(fd);
                    return 1;
                }
                offset += sent;
                remaining -= sent;
                total_pkts += (uint64_t)sent;
            }
            total_bursts += 1;
        }

        if (gap_ns > 0) {
            next_send_ns += gap_ns;
            uint64_t after = now_mono_ns();
            if (next_send_ns < after) {
                /* Catch up cleanly if burst send took longer than gap_ns. */
                next_send_ns = after + gap_ns;
            }
            sleep_until_ns(next_send_ns);
        } else if (!send_active) {
            /* Idle sleep (5 ms) during OFF phase when gap_us == 0. */
            sleep_until_ns(now + 5000000ULL);
        }
    }

    if (!quiet) {
        fprintf(stderr, "[udp_burst_sender] done: bursts=%llu pkts=%llu (K=%d gap_us=%d step_sec=%d)\n",
                (unsigned long long)total_bursts,
                (unsigned long long)total_pkts,
                burst_pkts, gap_us, step_sec);
    }

    free(msgs);
    free(iovs);
    free(payload);
    close(fd);
    return 0;
}
