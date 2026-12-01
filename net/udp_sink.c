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
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/*
 * SPEC v4 §2 & §4:
 *   UDP receiver sink pinned to CPU 5 (SCHED_OTHER) in root namespace.
 *   Drains incoming UDP packets on 10.10.0.2:9000 via recvmmsg() without touching CPU 0..3.
 */

#define SINK_BATCH 64
#define SINK_BUF_SIZE 256

static volatile sig_atomic_t g_stop = 0;

static void handle_sig(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void pin_to_cpu(int cpu)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        perror("FATAL: sched_setaffinity(udp_sink)");
        exit(1);
    }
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
    const char *bind_ip = "10.10.0.2";
    int port = 9000;
    int cpu = 5;
    int quiet = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--ip") == 0 && i + 1 < argc) {
            bind_ip = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = parse_int("--port", argv[++i]);
        } else if (strcmp(argv[i], "--cpu") == 0 && i + 1 < argc) {
            cpu = parse_int("--cpu", argv[++i]);
        } else if (strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            fprintf(stderr, "Usage: %s [--ip 10.10.0.2] [--port 9000] [--cpu 5] [--quiet]\n", argv[0]);
            return 0;
        } else {
            fprintf(stderr, "FATAL: unknown arg '%s'\n", argv[i]);
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) != 0 || sigaction(SIGTERM, &sa, NULL) != 0) {
        perror("FATAL: sigaction");
        return 1;
    }

    pin_to_cpu(cpu);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("FATAL: socket(SOCK_DGRAM)");
        return 1;
    }

    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) != 0) {
        perror("FATAL: setsockopt(SO_REUSEADDR)");
        close(fd);
        return 1;
    }

    int rcvbuf = 8 * 1024 * 1024;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) != 0) {
        perror("WARNING: setsockopt(SO_RCVBUF)");
    }

    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = 200000; /* 200 ms poll timeout for clean SIGTERM exit */
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0) {
        perror("FATAL: setsockopt(SO_RCVTIMEO)");
        close(fd);
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
        fprintf(stderr, "FATAL: invalid bind IP '%s'\n", bind_ip);
        close(fd);
        return 1;
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("FATAL: bind(UDP sink)");
        close(fd);
        return 1;
    }

    static unsigned char bufs[SINK_BATCH][SINK_BUF_SIZE];
    struct iovec iovs[SINK_BATCH];
    struct mmsghdr msgs[SINK_BATCH];
    memset(msgs, 0, sizeof(msgs));
    for (int i = 0; i < SINK_BATCH; ++i) {
        iovs[i].iov_base = bufs[i];
        iovs[i].iov_len = SINK_BUF_SIZE;
        msgs[i].msg_hdr.msg_iov = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }

    uint64_t total_rx = 0;
    while (!g_stop) {
        int n = recvmmsg(fd, msgs, SINK_BATCH, MSG_WAITFORONE, NULL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            perror("FATAL: recvmmsg");
            close(fd);
            return 1;
        }
        total_rx += (uint64_t)n;
    }

    if (!quiet) {
        fprintf(stderr, "[udp_sink] done: drained=%llu pkts (%s:%d cpu=%d)\n",
                (unsigned long long)total_rx, bind_ip, port, cpu);
    }

    close(fd);
    return 0;
}
