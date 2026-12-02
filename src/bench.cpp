#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../bpf/shared_structs.h"
#include "control_plane.h"
#include "locks.h"
#include "pinning.h"
#include "timing.h"

#include <bpf/libbpf.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <string>
#include <thread>
#include <vector>

// SPEC v4 Orchestrator (Gate 1 + Gate 2):
//   - 7 locks: ttas, backoff, mutex, adaptive, flexguard, irqware_d, irqware_c
//   - 3 modes: none, fifo99 (Mode A), veth (Mode B inline NET_RX_SOFTIRQ)
//   - 2-phase execution: --warmup_ms (default 500) + --duration (default 5)
//   - eBPF BPF_MAP_TYPE_ARRAY + mmap (irq_stats_map, fg_state_map)
//   - 10 ms Control Plane on CPU 4 (Discrete 8-grid vs Exact Continuous CDF + SWMR double buffer)
//   - Micro-calibrations: --calibrate-cpark, --bench-overhead
//   - 4 CSV writers: summary.csv, per_core.csv, <tag>_samples.csv, <tag>_ctrl_trace.csv

// eBPF mmap 구조체 정렬 검증
// irq_cpu_stats, fg_state 구조체가 64바이트 정렬(128바이트)인지 확인
// irq 발사하는 상황의 
// Config, EventSample, LockWorkerResult, BgWorkerResult, InterfererResult 구조체
// 벡터화된 샘플링 결과를 CSV로 기록하기 위한 구조체
// csv : 
    //Config: CLI 옵션 저장용    
    //EventSample: 락 1회 기록 → CSV 3 (<tag>_samples.csv) 
    //LockWorkerResult + BgWorkerResult: 코어별 집계 → CSV 1 (summary.csv), CSV 2 (per_core.csv)   
    //InterfererResult: Mode A(fifo99) 버스트 통계 → 터미널 요약 출력용          
    //CSV 4 (<tag>_ctrl_trace.csv) 는 src/control_plane.h:195-204의 CtrlTraceRow 구조체로 만듬     
// 벤치 돌리고 join 기다려줌 

static_assert(sizeof(struct irq_cpu_stats) == 128 && (sizeof(struct irq_cpu_stats) % 64) == 0,
              "irq_cpu_stats must be 64-byte aligned (128 bytes)");
static_assert(offsetof(struct irq_cpu_stats, hardirq_total_ns) == 64,
              "irq_cpu_stats cold fields must start at offset 64 (SPEC v5 A-3)");
static_assert(sizeof(struct fg_state) == 128 && (sizeof(struct fg_state) % 64) == 0,
              "fg_state must be 64-byte aligned (128 bytes)");
static_assert(sizeof(struct irq_dur_ring) == 320 && (sizeof(struct irq_dur_ring) % 64) == 0,
              "irq_dur_ring must be 64-byte aligned (320 bytes, SPEC v5 B-1)");

namespace {

constexpr int kNumLockWorkers = 4;  // L0..L3 on CPU 0..3
constexpr int kNumBgWorkers = 3;    // B1..B3 on CPU 1..3
constexpr int kMainCpu = 4;         // Main thread + Control Plane on CPU 4
constexpr size_t kMaxSamplesPerCore = 2000000;
constexpr size_t kMaxSamplesCsvRows = 50000;
constexpr uint64_t kControlPeriodNs = 10000000ULL;  // 10 ms (SPEC v4 §6)

struct Config {
    std::string lock_name = "ttas";
    int cs_us = 20;
    int non_cs_us = 20;
    int warmup_ms = 500;
    int duration_sec = 5;
    int cpark_us = 18;  // VM calibrated median=17.844us (override via --cpark_us)
    std::string mode = "none";  // none | fifo99 | veth
    int fifo_period_us = 1000;
    int fifo_burst_us = 200;
    int burst_param = -1;  // optional explicit burst_param for Mode B summary.csv
    std::string bpf_obj = "bpf/irq_mon.bpf.o";
    std::string out_dir = "results";
    std::string tag = "gate2_run";
    double iters_per_us_override = 0.0;  // optional fixed calibration rate (>0 skips per-run recalibration)
    double pressure_kappa = 2.0;         // Gate 4 irqware_p proactive attenuation sensitivity
    double pressure_pcrit = 0.25;        // Gate 4 irqware_p high-pressure immediate-park threshold
    bool calibrate_cpark = false;
    bool bench_overhead = false;
};

struct EventSample {
    uint64_t ts_ns;
    uint64_t wait_ns;
    uint64_t wall_hold_ns;
    uint64_t cpu_hold_ns;
    uint64_t stolen_ns;
};

struct alignas(64) LockWorkerResult {
    int core = 0;
    uint64_t total_ops = 0;  // warmup + measure (for shared_counter integrity assert)
    uint64_t ops = 0;        // measure phase only (for throughput & stolen_mean)
    uint64_t sum_stolen_ns = 0;
    uint64_t thread_cpu_ns = 0;
    long vol_csw = 0;
    long invol_csw = 0;
    uint64_t wait_p50_ns = 0;
    uint64_t wait_p99_ns = 0;
    uint64_t wall_hold_p50_ns = 0;
    uint64_t wall_hold_p99_ns = 0;
    uint64_t cpu_hold_p50_ns = 0;
    uint64_t cpu_hold_p99_ns = 0;
    double stolen_mean_ns = 0.0;
    uint64_t stolen_p99_ns = 0;
    std::vector<EventSample> samples;
};

struct alignas(64) BgWorkerResult {
    int core = 0;
    uint64_t ops = 0;
    uint64_t thread_cpu_ns = 0;
};

struct alignas(64) InterfererResult {
    uint64_t bursts = 0;
    uint64_t burst_cpu_ns = 0;
};

void print_usage(const char* prog) {
    std::fprintf(
        stderr,
        "Usage: sudo %s [options]\n"
        "  --lock <ttas|backoff|mutex|adaptive|flexguard|irqware_d|irqware_c|irqware_p>\n"
        "                                 Lock algorithm (default: ttas)\n"
        "  --cs_us <int>                  Critical section CPU time in us (default: 20)\n"
        "  --non_cs_us <int>              Non-CS local work CPU time in us (default: 20)\n"
        "  --warmup_ms <int>              Warmup duration in ms before measurement (default: 500)\n"
        "  --duration <sec>               Measurement duration in seconds (default: 5)\n"
        "  --cpark_us <int>               Configured C_park cost in us (default: 18)\n"
        "  --mode <none|fifo99|veth>      Interference mode (default: none)\n"
        "  --fifo_period_us <int>         Mode A period in us (default: 1000)\n"
        "  --fifo_burst_us <int>          Mode A busy-wait burst in us (default: 200)\n"
        "  --burst_param <int>            Burst parameter logged in summary.csv (Mode B K pkts)\n"
        "  --bpf_obj <path>               Path to compiled eBPF object (default: bpf/irq_mon.bpf.o)\n"
        "  --out_dir <dir>                Output directory for CSV files (default: results)\n"
        "  --tag <run_id>                 Tag identifier for CSV rows/samples (default: gate2_run)\n"
        "  --iters_per_us <double>        Optional fixed loop calibration rate (0=auto on CPU 4)\n"
        "  --pressure_kappa <double>      Gate 4 irqware_p proactive attenuation kappa (default: 2.0)\n"
        "  --pressure_pcrit <double>      Gate 4 irqware_p high-P fast-park threshold (default: 0.25)\n"
        "  --calibrate-cpark              Run 50,000-round futex ping-pong C_park calibration\n"
        "  --bench-overhead               Measure irqware_d vs irqware_c lookup & CDF cost\n"
        "  --help                         Show this help message\n",
        prog);
}

int parse_int_arg(const char* flag, const char* val) {
    char* end = nullptr;
    errno = 0;
    long v = std::strtol(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0' || v < INT_MIN || v > INT_MAX) {
        std::fprintf(stderr, "FATAL: invalid integer for %s: '%s'\n", flag, val);
        std::exit(1);
    }
    return static_cast<int>(v);
}

bool is_valid_lock(const std::string& name) {
    return name == "ttas" || name == "backoff" || name == "mutex" || name == "adaptive" ||
           name == "flexguard" || name == "irqware_d" || name == "irqware_c" || name == "irqware_p";
}

Config parse_args(int argc, char** argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto need_val = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "FATAL: missing value for %s\n", flag);
                std::exit(1);
            }
            return argv[++i];
        };

        if (arg == "--lock") {
            cfg.lock_name = need_val("--lock");
        } else if (arg == "--cs_us") {
            cfg.cs_us = parse_int_arg("--cs_us", need_val("--cs_us"));
        } else if (arg == "--non_cs_us") {
            cfg.non_cs_us = parse_int_arg("--non_cs_us", need_val("--non_cs_us"));
        } else if (arg == "--warmup_ms") {
            cfg.warmup_ms = parse_int_arg("--warmup_ms", need_val("--warmup_ms"));
        } else if (arg == "--duration") {
            cfg.duration_sec = parse_int_arg("--duration", need_val("--duration"));
        } else if (arg == "--cpark_us") {
            cfg.cpark_us = parse_int_arg("--cpark_us", need_val("--cpark_us"));
        } else if (arg == "--mode") {
            cfg.mode = need_val("--mode");
        } else if (arg == "--fifo_period_us") {
            cfg.fifo_period_us = parse_int_arg("--fifo_period_us", need_val("--fifo_period_us"));
        } else if (arg == "--fifo_burst_us") {
            cfg.fifo_burst_us = parse_int_arg("--fifo_burst_us", need_val("--fifo_burst_us"));
        } else if (arg == "--burst_param") {
            cfg.burst_param = parse_int_arg("--burst_param", need_val("--burst_param"));
        } else if (arg == "--bpf_obj") {
            cfg.bpf_obj = need_val("--bpf_obj");
        } else if (arg == "--out_dir") {
            cfg.out_dir = need_val("--out_dir");
        } else if (arg == "--tag") {
            cfg.tag = need_val("--tag");
        } else if (arg == "--iters_per_us") {
            const char* val = need_val("--iters_per_us");
            char* end = nullptr;
            errno = 0;
            double v = std::strtod(val, &end);
            if (errno != 0 || end == val || *end != '\0' || !std::isfinite(v) || v < 0.0) {
                std::fprintf(stderr, "FATAL: invalid double for --iters_per_us: '%s'\n", val);
                std::exit(1);
            }
            cfg.iters_per_us_override = v;
        } else if (arg == "--pressure_kappa") {
            const char* val = need_val("--pressure_kappa");
            char* end = nullptr;
            errno = 0;
            double v = std::strtod(val, &end);
            if (errno != 0 || end == val || *end != '\0' || !std::isfinite(v) || v < 0.0) {
                std::fprintf(stderr, "FATAL: invalid double for --pressure_kappa: '%s'\n", val);
                std::exit(1);
            }
            cfg.pressure_kappa = v;
        } else if (arg == "--pressure_pcrit") {
            const char* val = need_val("--pressure_pcrit");
            char* end = nullptr;
            errno = 0;
            double v = std::strtod(val, &end);
            if (errno != 0 || end == val || *end != '\0' || !std::isfinite(v) || v <= 0.0) {
                std::fprintf(stderr, "FATAL: invalid double for --pressure_pcrit: '%s'\n", val);
                std::exit(1);
            }
            cfg.pressure_pcrit = v;
        } else if (arg == "--calibrate-cpark") {
            cfg.calibrate_cpark = true;
        } else if (arg == "--bench-overhead") {
            cfg.bench_overhead = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "FATAL: unknown argument '%s'\n", arg.c_str());
            print_usage(argv[0]);
            std::exit(1);
        }
    }

    if (cfg.calibrate_cpark || cfg.bench_overhead) {
        return cfg;
    }

    if (!is_valid_lock(cfg.lock_name)) {
        std::fprintf(stderr, "FATAL: unsupported lock '%s'\n", cfg.lock_name.c_str());
        std::exit(1);
    }

    if (cfg.mode != "none" && cfg.mode != "fifo99" && cfg.mode != "veth") {
        std::fprintf(stderr, "FATAL: unsupported mode '%s'\n", cfg.mode.c_str());
        std::exit(1);
    }

    if (cfg.cs_us < 0 || cfg.non_cs_us < 0 || cfg.warmup_ms < 0 || cfg.duration_sec <= 0 || cfg.cpark_us < 0) {
        std::fprintf(stderr, "FATAL: invalid negative or zero timing parameter\n");
        std::exit(1);
    }

    if (cfg.mode == "fifo99") {
        if (cfg.fifo_period_us <= 0 || cfg.fifo_burst_us < 0 || cfg.fifo_burst_us >= cfg.fifo_period_us) {
            std::fprintf(stderr,
                         "FATAL: fifo99 requires 0 <= fifo_burst_us (%d) < fifo_period_us (%d)\n",
                         cfg.fifo_burst_us, cfg.fifo_period_us);
            std::exit(1);
        }
    }

    return cfg;
}

void ensure_dir_exists(const std::string& path) {
    if (path.empty() || path == ".") {
        return;
    }
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' || i + 1 == path.size()) {
            if (cur == "/") {
                continue;
            }
            struct stat st {};
            if (stat(cur.c_str(), &st) == 0) {
                if (!S_ISDIR(st.st_mode)) {
                    std::fprintf(stderr, "FATAL: '%s' exists and is not a directory\n", cur.c_str());
                    std::exit(1);
                }
            } else {
                if (mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST) {
                    std::perror(("FATAL: mkdir(" + cur + ") failed").c_str());
                    std::exit(1);
                }
            }
        }
    }
}

bool file_needs_header(const std::string& path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) {
        return true;
    }
    return st.st_size == 0;
}

bool file_exists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

void sleep_until_mono_ns(uint64_t target_ns) {
    struct timespec ts {};
    ts.tv_sec = static_cast<time_t>(target_ns / 1000000000ULL);
    ts.tv_nsec = static_cast<long>(target_ns % 1000000000ULL);
    while (true) {
        int rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
        if (rc == 0) {
            return;
        }
        if (rc == EINTR) {
            continue;
        }
        std::fprintf(stderr, "FATAL: clock_nanosleep(TIMER_ABSTIME) failed: %s (%d)\n",
                     std::strerror(rc), rc);
        std::exit(1);
    }
}

// RAII eBPF object + mmap session (SPEC v4 §0.2 & §5: strict Fail-Fast on every call).
class BpfSession {
public:
    BpfSession() = default;
    ~BpfSession() { close(); }

    BpfSession(const BpfSession&) = delete;
    BpfSession& operator=(const BpfSession&) = delete;

    void open_and_attach(const std::string& obj_path) {
        obj_ = bpf_object__open_file(obj_path.c_str(), nullptr);
        if (!obj_) {
            std::perror(("FATAL: bpf_object__open_file(" + obj_path + ") failed").c_str());
            std::exit(1);
        }

        if (bpf_object__load(obj_) != 0) {
            std::perror(("FATAL: bpf_object__load(" + obj_path + ") failed").c_str());
            std::exit(1);
        }

        struct bpf_program* prog = nullptr;
        bpf_object__for_each_program(prog, obj_) {
            struct bpf_link* link = bpf_program__attach(prog);
            if (!link) {
                const char* pname = bpf_program__name(prog);
                std::perror((std::string("FATAL: bpf_program__attach(") +
                             (pname ? pname : "unknown") + ") failed")
                                .c_str());
                std::exit(1);
            }
            links_.push_back(link);
        }
        if (links_.size() != 5) {
            std::fprintf(stderr, "FATAL: expected 5 attached eBPF tracepoints, got %zu\n", links_.size());
            std::exit(1);
        }

        struct bpf_map* irq_map_obj = bpf_object__find_map_by_name(obj_, "irq_stats_map");
        struct bpf_map* fg_map_obj = bpf_object__find_map_by_name(obj_, "fg_state_map");
        struct bpf_map* dur_map_obj = bpf_object__find_map_by_name(obj_, "irq_dur_ring_map");
        if (!irq_map_obj || !fg_map_obj || !dur_map_obj) {
            std::fprintf(stderr,
                         "FATAL: required eBPF maps (irq_stats_map, fg_state_map, irq_dur_ring_map) not found\n");
            std::exit(1);
        }

        int irq_fd = bpf_map__fd(irq_map_obj);
        int fg_fd = bpf_map__fd(fg_map_obj);
        int dur_fd = bpf_map__fd(dur_map_obj);
        if (irq_fd < 0 || fg_fd < 0 || dur_fd < 0) {
            std::fprintf(stderr, "FATAL: invalid eBPF map fd (irq=%d, fg=%d, dur=%d)\n",
                         irq_fd, fg_fd, dur_fd);
            std::exit(1);
        }

        long ps = sysconf(_SC_PAGESIZE);
        if (ps <= 0) {
            std::perror("FATAL: sysconf(_SC_PAGESIZE) failed");
            std::exit(1);
        }
        const size_t page_sz = static_cast<size_t>(ps);
        auto round_up_page = [page_sz](size_t sz) -> size_t {
            return (sz + page_sz - 1) & ~(page_sz - 1);
        };

        irq_mmap_sz_ = round_up_page(IRQ_STATS_MAX_CPUS * sizeof(struct irq_cpu_stats));
        void* irq_ptr = mmap(nullptr, irq_mmap_sz_, PROT_READ, MAP_SHARED, irq_fd, 0);
        if (irq_ptr == MAP_FAILED) {
            std::perror("FATAL: mmap(irq_stats_map) failed");
            std::exit(1);
        }
        irq_map_ = static_cast<const volatile struct irq_cpu_stats*>(irq_ptr);

        fg_mmap_sz_ = round_up_page(sizeof(struct fg_state));
        void* fg_ptr = mmap(nullptr, fg_mmap_sz_, PROT_READ | PROT_WRITE, MAP_SHARED, fg_fd, 0);
        if (fg_ptr == MAP_FAILED) {
            std::perror("FATAL: mmap(fg_state_map) failed");
            std::exit(1);
        }
        fg_map_ = static_cast<volatile struct fg_state*>(fg_ptr);

        dur_mmap_sz_ = round_up_page(IRQ_STATS_MAX_CPUS * sizeof(struct irq_dur_ring));
        void* dur_ptr = mmap(nullptr, dur_mmap_sz_, PROT_READ, MAP_SHARED, dur_fd, 0);
        if (dur_ptr == MAP_FAILED) {
            std::perror("FATAL: mmap(irq_dur_ring_map) failed");
            std::exit(1);
        }
        dur_ring_map_ = static_cast<const volatile struct irq_dur_ring*>(dur_ptr);
        active_ = true;
    }

    void close() {
        if (dur_ring_map_ != nullptr) {
            munmap(const_cast<struct irq_dur_ring*>(dur_ring_map_), dur_mmap_sz_);
            dur_ring_map_ = nullptr;
        }
        if (fg_map_ != nullptr) {
            munmap(const_cast<struct fg_state*>(fg_map_), fg_mmap_sz_);
            fg_map_ = nullptr;
        }
        if (irq_map_ != nullptr) {
            munmap(const_cast<struct irq_cpu_stats*>(irq_map_), irq_mmap_sz_);
            irq_map_ = nullptr;
        }
        for (struct bpf_link* l : links_) {
            if (l) {
                bpf_link__destroy(l);
            }
        }
        links_.clear();
        if (obj_ != nullptr) {
            bpf_object__close(obj_);
            obj_ = nullptr;
        }
        active_ = false;
    }

    bool active() const { return active_; }
    const volatile struct irq_cpu_stats* irq_map() const { return irq_map_; }
    volatile struct fg_state* fg_map() const { return fg_map_; }
    const volatile struct irq_dur_ring* dur_ring_map() const { return dur_ring_map_; }

private:
    struct bpf_object* obj_ = nullptr;
    std::vector<struct bpf_link*> links_;
    const volatile struct irq_cpu_stats* irq_map_ = nullptr;
    volatile struct fg_state* fg_map_ = nullptr;
    const volatile struct irq_dur_ring* dur_ring_map_ = nullptr;
    size_t irq_mmap_sz_ = 0;
    size_t fg_mmap_sz_ = 0;
    size_t dur_mmap_sz_ = 0;
    bool active_ = false;
};

// SPEC v4 §3.5: 2-thread ping-pong futex_wait/futex_wake benchmark pinned to CPU 0 & CPU 1
// over 50,000 rounds -> prints measured median & mean C_park in us.
int run_calibrate_cpark() {
    alarm(30);  // VM Freeze Guard

    int ncpus = exp_util::get_online_cpu_count();
    if (ncpus < 2) {
        std::fprintf(stderr, "FATAL: --calibrate-cpark requires at least 2 CPUs (found %d)\n", ncpus);
        return 1;
    }
    if (ncpus > kMainCpu) {
        exp_util::pin_and_set_policy(kMainCpu, SCHED_OTHER, 0);
    }

    constexpr size_t kWarmupRounds = 1000;
    constexpr size_t kMeasureRounds = 50000;

    alignas(64) std::atomic<uint32_t> turn{0};
    alignas(64) std::atomic<uint32_t> peer_ready{0};

    std::vector<uint64_t> rtt_ns;
    rtt_ns.reserve(kMeasureRounds);

    std::thread responder([&]() {
        exp_util::pin_and_set_policy(1, SCHED_FIFO, 10);
        peer_ready.store(1, std::memory_order_release);
        for (size_t i = 0; i < kWarmupRounds + kMeasureRounds; ++i) {
            while (turn.load(std::memory_order_acquire) != 1) {
                exp_lock::futex_wait_u32(&turn, 0);
            }
            turn.store(0, std::memory_order_release);
            exp_lock::futex_wake_u32(&turn, 1);
        }
    });

    std::thread initiator([&]() {
        exp_util::pin_and_set_policy(0, SCHED_FIFO, 10);
        while (peer_ready.load(std::memory_order_acquire) == 0) {
            exp_lock::cpu_relax();
        }
        exp_util::sleep_ns_monotonic(5000000ULL);

        for (size_t i = 0; i < kWarmupRounds + kMeasureRounds; ++i) {
            uint64_t t0 = exp_util::now_mono_ns();
            turn.store(1, std::memory_order_release);
            exp_lock::futex_wake_u32(&turn, 1);
            while (turn.load(std::memory_order_acquire) != 0) {
                exp_lock::futex_wait_u32(&turn, 1);
            }
            uint64_t t1 = exp_util::now_mono_ns();
            if (i >= kWarmupRounds) {
                rtt_ns.push_back(t1 - t0);
            }
        }
    });

    initiator.join();
    responder.join();

    uint64_t sum_ns = 0;
    for (uint64_t v : rtt_ns) {
        sum_ns += v;
    }
    std::sort(rtt_ns.begin(), rtt_ns.end());

    double rtt_med_us = static_cast<double>(exp_util::percentile_sorted(rtt_ns, 50.0)) / 1000.0;
    double rtt_mean_us = (static_cast<double>(sum_ns) / static_cast<double>(rtt_ns.size())) / 1000.0;
    double rtt_p99_us = static_cast<double>(exp_util::percentile_sorted(rtt_ns, 99.0)) / 1000.0;

    std::printf("[calibrate-cpark] rounds=%zu (CPU 0 <-> CPU 1, SCHED_FIFO 10)\n", kMeasureRounds);
    std::printf("[calibrate-cpark] futex_rtt_us: median=%.3f mean=%.3f p99=%.3f\n",
                rtt_med_us, rtt_mean_us, rtt_p99_us);
    std::printf("[calibrate-cpark] cpark_us (one-way = rtt/2): median=%.3f mean=%.3f p99=%.3f\n",
                rtt_med_us / 2.0, rtt_mean_us / 2.0, rtt_p99_us / 2.0);
    return 0;
}

// SPEC v4 §3.5 & §10:
//   Measures exact ns latency of BOTH irqware_d and irqware_c Data Plane fast-path
//   lookups over 10M iterations, plus 10K iterations of discrete (8-grid) vs continuous
//   (O(M log M), M=128) Control Plane CDF solver time (in us).

// --bench-overhead 두가지를 벤치마크함
// 1.  data Plane이 락 대기 할때마다 호출하는 budget lookup 함수의 오버헤드 측정 - 시간(1000만회 평균, ns 단위)
    // no_irq: 0.44 ns vs 0.45 ns (둘 다 시계 호출 없음)               
    // in_irq: 0.52 ns vs 18.32 ns (연속형만 경과시간 계산용 clock_gettime 1회 호출)                  
// 2. control Plane이 10ms마다 cpu4에서 타우스타를 새로 구하는 CDF 해 구하는 시간 측정 - 시간(1만회 평균, us 단위)
    // • discrete_8grid = 0.350 µs vs continuous_O_MlogM = 0.377 µs       
int run_bench_overhead(const Config& cfg) {
    alarm(60);  // VM Freeze Guard
    int ncpus = exp_util::get_online_cpu_count();
    if (ncpus > kMainCpu) {
        exp_util::pin_and_set_policy(kMainCpu, SCHED_OTHER, 0);
    }

    constexpr uint64_t kDataIters = 10000000ULL;
    constexpr uint64_t kCtrlIters = 10000ULL;
    const uint64_t cpark_ns = static_cast<uint64_t>(cfg.cpark_us) * 1000ULL;

    exp_ctrl::PolicyDoubleBuffer policy;
    policy.init_defaults(20000ULL, cpark_ns);
    {
        uint32_t next_idx = 0;
        auto& tbl = policy.inactive_slot(next_idx);
        tbl.cpark_ns = cpark_ns;
        for (int c = 0; c < 4; ++c) {
            tbl.budget_normal_disc[c] = 20000ULL;
            tbl.budget_in_irq_disc[c] = 0ULL;
            tbl.tau_base_cont[c] = 20000ULL;
            tbl.expected_irq_ns[c] = 35000ULL;
        }
        policy.publish(next_idx);
    }

    alignas(64) irq_cpu_stats mock_irq[IRQ_STATS_MAX_CPUS]{};
    const volatile irq_cpu_stats* irq_ptr = mock_irq;
    alignas(64) std::atomic<int32_t> mock_owner_cpu{0};

    uint64_t sink = 0;

    // 1) irqware_d fast-path (no IRQ)
    mock_irq[0].in_irq_mask = 0;
    uint64_t t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_discrete_spin_budget(oc, policy, irq_ptr);
    }
    uint64_t t1 = exp_util::now_mono_ns();
    const double disc_noirq_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // 2) irqware_d fast-path (in IRQ)
    mock_irq[0].in_irq_mask = IRQ_MASK_SOFTIRQ;
    mock_irq[0].softirq_start_ns = exp_util::now_mono_ns();
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_discrete_spin_budget(oc, policy, irq_ptr);
    }
    t1 = exp_util::now_mono_ns();
    const double disc_inirq_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // 3) irqware_c fast-path (no IRQ — skips now_ns())
    mock_irq[0].in_irq_mask = 0;
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_continuous_spin_budget(oc, policy, irq_ptr);
    }
    t1 = exp_util::now_mono_ns();
    const double cont_noirq_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // 4) irqware_c fast-path (in IRQ — includes vDSO now_ns() + residual deduction)
    mock_irq[0].in_irq_mask = IRQ_MASK_SOFTIRQ;
    mock_irq[0].softirq_start_ns = exp_util::now_mono_ns();
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_continuous_spin_budget(oc, policy, irq_ptr);
    }
    t1 = exp_util::now_mono_ns();
    const double cont_inirq_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // 4b) irqware_p fast-path (no IRQ)
    mock_irq[0].in_irq_mask = 0;
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_pressure_spin_budget(oc, policy, irq_ptr);
    }
    t1 = exp_util::now_mono_ns();
    const double press_noirq_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // 4c) irqware_p high-P fast-park (in IRQ, skips now_ns()!)
    {
        uint32_t next_idx = 0;
        auto& tbl = policy.inactive_slot(next_idx);
        tbl = policy.load_active();
        tbl.budget_in_irq_fast_p[0] = 0ULL;
        policy.publish(next_idx);
    }
    mock_irq[0].in_irq_mask = IRQ_MASK_SOFTIRQ;
    mock_irq[0].softirq_start_ns = exp_util::now_mono_ns();
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_pressure_spin_budget(oc, policy, irq_ptr);
    }
    t1 = exp_util::now_mono_ns();
    const double press_inirq_fast_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // 4d) irqware_p mixed-envelope 4-bin age lookup (in IRQ, 1 vDSO now_ns())
    {
        uint32_t next_idx = 0;
        auto& tbl = policy.inactive_slot(next_idx);
        tbl = policy.load_active();
        tbl.budget_in_irq_fast_p[0] = UINT64_MAX;
        policy.publish(next_idx);
    }
    mock_irq[0].softirq_start_ns = exp_util::now_mono_ns();
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kDataIters; ++i) {
        int32_t oc = mock_owner_cpu.load(std::memory_order_relaxed);
        sink += exp_ctrl::get_pressure_spin_budget(oc, policy, irq_ptr);
    }
    t1 = exp_util::now_mono_ns();
    const double press_inirq_mixed_ns = static_cast<double>(t1 - t0) / static_cast<double>(kDataIters);

    // Synthetic realistic 128-sample bimodal wall_hold_ns dataset (80% ~20us CS + 20% ~220us IRQ)
    constexpr size_t M = exp_util::SampleRing::kCapacity;
    uint64_t base_samples[M];
    uint64_t scratch[M];
    uint32_t mock_durs[IRQ_DUR_RING_SIZE];
    uint64_t rng = 0x9e3779b97f4a7c15ULL;
    for (size_t i = 0; i < M; ++i) {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        if ((i % 5) == 0) {
            base_samples[i] = 180000ULL + (rng % 80000ULL);
        } else {
            base_samples[i] = 18000ULL + (rng % 4000ULL);
        }
    }
    for (size_t i = 0; i < IRQ_DUR_RING_SIZE; ++i) {
        mock_durs[i] = ((i & 3u) == 0u) ? 55u : 6u;  // 75% 6us short + 25% 55us heavy
    }

    // 5) Control Plane Discrete 8-grid solver (10K iterations, M=128)
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kCtrlIters; ++i) {
        std::memcpy(scratch, base_samples, sizeof(base_samples));
        sink += exp_ctrl::compute_discrete_tau_ns(scratch, M, cpark_ns);
    }
    t1 = exp_util::now_mono_ns();
    const double ctrl_disc_us = (static_cast<double>(t1 - t0) / static_cast<double>(kCtrlIters)) / 1000.0;

    // 6) Control Plane Exact Continuous O(M log M) solver (10K iterations, M=128)
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kCtrlIters; ++i) {
        std::memcpy(scratch, base_samples, sizeof(base_samples));
        sink += exp_ctrl::compute_exact_continuous_tau_ns(scratch, M, cpark_ns);
    }
    t1 = exp_util::now_mono_ns();
    const double ctrl_cont_us = (static_cast<double>(t1 - t0) / static_cast<double>(kCtrlIters)) / 1000.0;

    // 7) Control Plane Pressure solver (Continuous CDF + 64-slot 4-bin age builder)
    uint64_t mock_bins[exp_ctrl::kAgeBins];
    t0 = exp_util::now_mono_ns();
    for (uint64_t i = 0; i < kCtrlIters; ++i) {
        std::memcpy(scratch, base_samples, sizeof(base_samples));
        uint64_t tau0 = exp_ctrl::compute_exact_continuous_tau_ns(scratch, M, cpark_ns);
        exp_ctrl::compute_pressure_age_bins(mock_durs, IRQ_DUR_RING_SIZE, tau0, cpark_ns, 30.0, mock_bins);
        sink += mock_bins[1];
    }
    t1 = exp_util::now_mono_ns();
    const double ctrl_press_us = (static_cast<double>(t1 - t0) / static_cast<double>(kCtrlIters)) / 1000.0;

    asm volatile("" : "+r"(sink) : : "memory");

    std::printf("[bench-overhead] data_iters=%llu ctrl_iters=%llu M=%zu cpark_us=%d\n",
                static_cast<unsigned long long>(kDataIters),
                static_cast<unsigned long long>(kCtrlIters),
                M, cfg.cpark_us);
    std::printf("  dataplane_ns: irqware_d(no_irq)=%.2f  irqware_d(in_irq)=%.2f\n",
                disc_noirq_ns, disc_inirq_ns);
    std::printf("  dataplane_ns: irqware_c(no_irq)=%.2f  irqware_c(in_irq)=%.2f\n",
                cont_noirq_ns, cont_inirq_ns);
    std::printf("  dataplane_ns: irqware_p(no_irq)=%.2f  irqware_p(highP_fast)=%.2f  irqware_p(mixed_age)=%.2f\n",
                press_noirq_ns, press_inirq_fast_ns, press_inirq_mixed_ns);
    std::printf("  ctrlplane_us: discrete_8grid=%.3f  continuous_O_MlogM=%.3f  pressure_cdf_age64=%.3f\n",
                ctrl_disc_us, ctrl_cont_us, ctrl_press_us);

    if (!cfg.out_dir.empty()) {
        ensure_dir_exists(cfg.out_dir);
        std::string path = cfg.out_dir + "/overhead.csv";
        std::ofstream ofs(path, std::ios::trunc);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            return 1;
        }
        ofs << "metric,irqware_d,irqware_c,irqware_p,unit\n"
            << std::fixed << std::setprecision(3)
            << "dataplane_no_irq," << disc_noirq_ns << "," << cont_noirq_ns << "," << press_noirq_ns << ",ns\n"
            << "dataplane_in_irq," << disc_inirq_ns << "," << cont_inirq_ns << "," << press_inirq_fast_ns << ",ns\n"
            << "dataplane_in_irq_mixed," << disc_inirq_ns << "," << cont_inirq_ns << "," << press_inirq_mixed_ns << ",ns\n"
            << "ctrlplane_cdf_solver," << ctrl_disc_us << "," << ctrl_cont_us << "," << ctrl_press_us << ",us\n";
    }
    return 0;
}

template <typename LockT>
void run_benchmark(const Config& cfg, double iters_per_us, BpfSession& bpf) {
    const uint64_t cs_iters =
        static_cast<uint64_t>(std::llround(iters_per_us * static_cast<double>(cfg.cs_us)));
    const uint64_t non_cs_iters =
        static_cast<uint64_t>(std::llround(iters_per_us * static_cast<double>(cfg.non_cs_us)));
    const bool use_fifo99 = (cfg.mode == "fifo99" && cfg.fifo_burst_us > 0);
    const uint64_t fifo_burst_iters =
        use_fifo99
            ? static_cast<uint64_t>(std::llround(iters_per_us * static_cast<double>(cfg.fifo_burst_us)))
            : 0;

    // Pre-compute per-core sample capacity (SPEC v4 §0.4: zero malloc inside measurement loop).
    const double approx_cycle_us = std::max(1.0, static_cast<double>(cfg.cs_us + cfg.non_cs_us));
    const size_t est_iters_per_core = static_cast<size_t>(
        (static_cast<double>(cfg.duration_sec) * 1e6 / approx_cycle_us) * 1.5 + 65536.0);
    const size_t reserve_cap = std::min(est_iters_per_core, kMaxSamplesPerCore);

    exp_ctrl::PolicyDoubleBuffer policy;
    policy.init_defaults(static_cast<uint64_t>(std::max(1, cfg.cs_us)) * 1000ULL,
                         static_cast<uint64_t>(cfg.cpark_us) * 1000ULL);

    exp_lock::LockContext lock_ctx{};
    lock_ctx.irq_map = bpf.irq_map();
    lock_ctx.fg_map = bpf.fg_map();
    lock_ctx.policy = &policy;

    // Clean FlexGuard eBPF map state before launching workers.
    if (bpf.active() && bpf.fg_map() != nullptr) {
        volatile struct fg_state* fg = bpf.fg_map();
        for (int i = 0; i < FG_NUM_WORKERS; ++i) {
            fg->workers[i].tid = 0;
            fg->workers[i].in_cs = 0;
            fg->workers[i].is_preempted = 0;
        }
        fg->num_preempted_cs = 0;
        fg->total_preempt_events = 0;
    }

    LockT lock(lock_ctx);
    alignas(64) uint64_t shared_counter = 0;
    alignas(64) uint64_t shared_buf[exp_util::kWorkBufElems] = {};
    for (size_t i = 0; i < exp_util::kWorkBufElems; ++i) {
        shared_buf[i] = 0x55aa55aa12345678ULL ^ (static_cast<uint64_t>(i) * 0x9e3779b97f4a7c15ULL);
    }

    exp_util::SampleRing sample_rings[kNumLockWorkers];

    alignas(64) std::atomic<uint32_t> ready_count{0};
    alignas(64) std::atomic<uint32_t> start_futex{0};
    // SPEC v4 §3.2: 0 = warmup, 1 = measure, 2 = stop.
    alignas(64) std::atomic<int> phase{(cfg.warmup_ms > 0) ? 0 : 1};
    alignas(64) std::atomic<bool> stop_flag{false};

    LockWorkerResult lock_res[kNumLockWorkers];
    BgWorkerResult bg_res[kNumBgWorkers];
    InterfererResult fifo_res;

    // 1) Launch Background Workers B1..B3 on CPU 1..3 (SCHED_IDLE 0).
    std::vector<std::thread> bg_threads;
    bg_threads.reserve(kNumBgWorkers);
    for (int i = 0; i < kNumBgWorkers; ++i) {
        int cpu = i + 1;
        bg_res[i].core = cpu;
        bg_threads.emplace_back([&, i, cpu]() {
            exp_util::pin_and_set_policy(cpu, SCHED_IDLE, 0);

            constexpr size_t kBgElems = 512;
            constexpr size_t kBgMask = kBgElems - 1;
            alignas(64) uint64_t bg_buf[kBgElems] = {};
            for (size_t k = 0; k < kBgElems; ++k) {
                bg_buf[k] = 0xa5a5a5a5deadbeefULL ^ (static_cast<uint64_t>(k) * 0x9e3779b97f4a7c15ULL);
            }

            uint64_t measure_cpu_start = exp_util::now_thread_cpu_ns();
            uint64_t last_warmup_cpu = measure_cpu_start;
            bool in_measure = false;

            ready_count.fetch_add(1, std::memory_order_release);
            while (start_futex.load(std::memory_order_acquire) == 0) {
                exp_lock::futex_wait_u32(&start_futex, 0);
            }

            uint64_t ops = 0;
            uint64_t acc = 0x13579bdf2468ace0ULL ^ static_cast<uint64_t>(cpu);
            size_t pos = 0;
            while (true) {
                int p = phase.load(std::memory_order_relaxed);
                if (p >= 2) {
                    break;
                }
                if (p == 1 && !in_measure) {
                    in_measure = true;
                    measure_cpu_start = exp_util::now_thread_cpu_ns();
                }
                for (int step = 0; step < 500; ++step) {
                    acc ^= acc << 13;
                    acc ^= acc >> 7;
                    acc ^= acc << 17;
                    size_t idx = (pos++) & kBgMask;
                    bg_buf[idx] ^= acc;
                    acc += bg_buf[idx];
                }
                asm volatile("" : "+r"(acc) : : "memory");
                if (in_measure) {
                    ++ops;
                } else {
                    last_warmup_cpu = exp_util::now_thread_cpu_ns();
                }
            }

            uint64_t cpu_end = exp_util::now_thread_cpu_ns();
            uint64_t cpu_base = in_measure ? measure_cpu_start : last_warmup_cpu;
            bg_res[i].ops = ops;
            bg_res[i].thread_cpu_ns = (cpu_end >= cpu_base) ? (cpu_end - cpu_base) : 0;
        });
    }

    // 2) Launch Lock Workers L0..L3 on CPU 0..3 (SCHED_FIFO 10).
    std::vector<std::thread> lock_threads;
    lock_threads.reserve(kNumLockWorkers);
    for (int c = 0; c < kNumLockWorkers; ++c) {
        lock_res[c].core = c;
        lock_threads.emplace_back([&, c]() {
            exp_util::pin_current_thread_to_cpu(c);

            // Pre-allocate and pre-fault all pages BEFORE entering SCHED_FIFO measurement.
            lock_res[c].samples.resize(reserve_cap);
            lock_res[c].samples.clear();

            alignas(64) uint64_t local_buf[exp_util::kWorkBufElems] = {};
            for (size_t k = 0; k < exp_util::kWorkBufElems; ++k) {
                local_buf[k] = 0x33cc33cc87654321ULL ^
                               (static_cast<uint64_t>(k + static_cast<size_t>(c)) * 0x9e3779b97f4a7c15ULL);
            }

            // SPEC v4 §5: Register exact kernel thread ID via syscall(SYS_gettid) for FlexGuard.
            if (bpf.active() && bpf.fg_map() != nullptr) {
                uint32_t tid = static_cast<uint32_t>(exp_util::get_linux_tid());
                __atomic_store_n(&bpf.fg_map()->workers[c].in_cs, 0u, __ATOMIC_RELAXED);
                __atomic_store_n(&bpf.fg_map()->workers[c].is_preempted, 0u, __ATOMIC_RELAXED);
                __atomic_store_n(&bpf.fg_map()->workers[c].tid, tid, __ATOMIC_RELEASE);
            }

            exp_util::set_current_thread_policy(SCHED_FIFO, 10);

            ready_count.fetch_add(1, std::memory_order_release);
            while (start_futex.load(std::memory_order_acquire) == 0) {
                exp_lock::futex_wait_u32(&start_futex, 0);
            }

            struct rusage ru_start {};
            uint64_t cpu_start = 0;
            bool in_measure = false;

            uint64_t total_ops = 0;
            uint64_t measure_ops = 0;
            uint64_t sum_stolen = 0;
            uint64_t cs_seed = 0x1111222233334444ULL ^ static_cast<uint64_t>(c);
            uint64_t non_cs_seed = 0x9999888877776666ULL ^ static_cast<uint64_t>(c);
            auto& local_samples = lock_res[c].samples;

            while (true) {
                int p = phase.load(std::memory_order_relaxed);
                if (p >= 2) {
                    break;
                }
                if (p == 1 && !in_measure) {
                    in_measure = true;
                    ru_start = exp_util::get_thread_rusage();
                    cpu_start = exp_util::now_thread_cpu_ns();
                }

                uint64_t t_wait_start = exp_util::now_mono_ns();
                lock.lock(c);
                lock.on_enter_cs(c);
                uint64_t t_wall_start = exp_util::now_mono_ns();
                uint64_t t_cpu_start = exp_util::now_thread_cpu_ns();

                // Critical Section: increment shared_counter + exact fixed-iteration CPU loop.
                shared_counter += 1;
                cs_seed = exp_util::run_compute_iters(cs_iters, shared_buf, exp_util::kWorkBufMask, cs_seed);

                uint64_t t_wall_end = exp_util::now_mono_ns();
                uint64_t t_cpu_end = exp_util::now_thread_cpu_ns();
                lock.on_exit_cs(c);
                lock.unlock();

                uint64_t wait_ns = (t_wall_start >= t_wait_start) ? (t_wall_start - t_wait_start) : 0;
                uint64_t wall_hold_ns = (t_wall_end >= t_wall_start) ? (t_wall_end - t_wall_start) : 0;
                uint64_t cpu_hold_ns = (t_cpu_end >= t_cpu_start) ? (t_cpu_end - t_cpu_start) : 0;
                uint64_t stolen_ns = (wall_hold_ns > cpu_hold_ns) ? (wall_hold_ns - cpu_hold_ns) : 0;

                // SPEC v4 §3.3: push wall_hold_ns on EVERY iteration (1/1, 128 slots).
                sample_rings[c].push(wall_hold_ns);
                ++total_ops;

                if (in_measure) {
                    sum_stolen += stolen_ns;
                    if (local_samples.size() < local_samples.capacity()) {
                        local_samples.push_back(EventSample{
                            t_wall_end, wait_ns, wall_hold_ns, cpu_hold_ns, stolen_ns});
                    }
                    ++measure_ops;
                }

                non_cs_seed = exp_util::run_compute_iters(
                    non_cs_iters, local_buf, exp_util::kWorkBufMask, non_cs_seed);
            }

            if (bpf.active() && bpf.fg_map() != nullptr) {
                __atomic_store_n(&bpf.fg_map()->workers[c].in_cs, 0u, __ATOMIC_RELEASE);
                __atomic_store_n(&bpf.fg_map()->workers[c].tid, 0u, __ATOMIC_RELEASE);
            }

            uint64_t cpu_end = in_measure ? exp_util::now_thread_cpu_ns() : 0;
            struct rusage ru_end = in_measure ? exp_util::get_thread_rusage() : ru_start;

            asm volatile("" : "+r"(cs_seed), "+r"(non_cs_seed) : : "memory");
            lock_res[c].total_ops = total_ops;
            lock_res[c].ops = measure_ops;
            lock_res[c].sum_stolen_ns = sum_stolen;
            lock_res[c].thread_cpu_ns = (in_measure && cpu_end >= cpu_start) ? (cpu_end - cpu_start) : 0;
            lock_res[c].vol_csw = in_measure ? (ru_end.ru_nvcsw - ru_start.ru_nvcsw) : 0;
            lock_res[c].invol_csw = in_measure ? (ru_end.ru_nivcsw - ru_start.ru_nivcsw) : 0;
        });
    }

    // 3) Optional Mode A Interferer on CPU 0 (SCHED_FIFO 99).
    std::thread fifo_thread;
    if (use_fifo99) {
        fifo_thread = std::thread([&]() {
            exp_util::pin_and_set_policy(0, SCHED_FIFO, 99);

            alignas(64) uint64_t int_buf[exp_util::kWorkBufElems] = {};
            for (size_t k = 0; k < exp_util::kWorkBufElems; ++k) {
                int_buf[k] = 0x7777666655554444ULL ^ (static_cast<uint64_t>(k) * 0x9e3779b97f4a7c15ULL);
            }

            const uint64_t sleep_ns =
                static_cast<uint64_t>(cfg.fifo_period_us - cfg.fifo_burst_us) * 1000ULL;

            ready_count.fetch_add(1, std::memory_order_release);
            while (start_futex.load(std::memory_order_acquire) == 0) {
                exp_lock::futex_wait_u32(&start_futex, 0);
            }

            uint64_t seed = 0xabcdef0123456789ULL;
            uint64_t bursts = 0;
            uint64_t burst_cpu_ns = 0;
            while (phase.load(std::memory_order_relaxed) < 2) {
                exp_util::sleep_ns_monotonic(sleep_ns, &stop_flag);
                int p = phase.load(std::memory_order_relaxed);
                if (p >= 2) {
                    break;
                }
                uint64_t b0 = exp_util::now_thread_cpu_ns();
                seed = exp_util::run_compute_iters(fifo_burst_iters, int_buf, exp_util::kWorkBufMask, seed);
                uint64_t b1 = exp_util::now_thread_cpu_ns();
                if (p == 1) {
                    burst_cpu_ns += (b1 >= b0) ? (b1 - b0) : 0;
                    ++bursts;
                }
            }
            asm volatile("" : "+r"(seed) : : "memory");
            fifo_res.bursts = bursts;
            fifo_res.burst_cpu_ns = burst_cpu_ns;
        });
    }

    // Control Plane on CPU 4 (pre-reserved trace buffer, zero runtime malloc).
    exp_ctrl::PolicyMode pol_mode = exp_ctrl::PolicyMode::kNone;
    if (cfg.lock_name == "irqware_d") {
        pol_mode = exp_ctrl::PolicyMode::kDiscrete;
    } else if (cfg.lock_name == "irqware_c") {
        pol_mode = exp_ctrl::PolicyMode::kContinuous;
    } else if (cfg.lock_name == "irqware_p") {
        pol_mode = exp_ctrl::PolicyMode::kPressure;
    }
    const size_t max_trace_rows = static_cast<size_t>(cfg.duration_sec) * 120ULL + 128ULL;
    exp_ctrl::ControlPlane ctrl_plane(
        policy, bpf.irq_map(), sample_rings,
        static_cast<uint64_t>(cfg.cpark_us) * 1000ULL, pol_mode, max_trace_rows,
        bpf.dur_ring_map(), cfg.pressure_kappa, cfg.pressure_pcrit);

    const uint32_t expected_ready =
        static_cast<uint32_t>(kNumBgWorkers + kNumLockWorkers + (use_fifo99 ? 1 : 0));
    while (ready_count.load(std::memory_order_acquire) < expected_ready) {
        exp_util::sleep_ns_monotonic(1000000ULL);
    }
    exp_util::sleep_ns_monotonic(10000000ULL);

    // Release all workers.
    const uint64_t t_release = exp_util::now_mono_ns();
    ctrl_plane.reset_prev_snapshots();
    start_futex.store(1, std::memory_order_release);
    exp_lock::futex_wake_u32(&start_futex, INT_MAX);

    // Warmup phase on CPU 4 (running 10 ms Control Plane ticks if enabled).
    const uint64_t warmup_end_ns = t_release + static_cast<uint64_t>(cfg.warmup_ms) * 1000000ULL;
    if (cfg.warmup_ms > 0) {
        if (pol_mode != exp_ctrl::PolicyMode::kNone) {
            uint64_t next_tick = t_release + kControlPeriodNs;
            while (next_tick < warmup_end_ns) {
                sleep_until_mono_ns(next_tick);
                ctrl_plane.tick(false, 0);
                next_tick += kControlPeriodNs;
            }
            sleep_until_mono_ns(warmup_end_ns);
            ctrl_plane.tick(false, 0);
        } else {
            sleep_until_mono_ns(warmup_end_ns);
        }
    }

    // Capture eBPF start snapshots strictly at warmup -> measure transition (SPEC v4 §3.2).
    irq_cpu_stats cpu0_irq_start{};
    uint64_t fg_preempt_start = 0;
    if (bpf.active()) {
        cpu0_irq_start = exp_ctrl::ControlPlane::read_stats_snapshot(bpf.irq_map()[0]);
        fg_preempt_start = bpf.fg_map()->total_preempt_events;
    }

    const uint64_t t_bench_start = exp_util::now_mono_ns();
    phase.store(1, std::memory_order_release);

    // Measurement window on CPU 4 (10 ms Control Plane ticks for irqware_d / irqware_c).
    const uint64_t measure_end_ns =
        t_bench_start + static_cast<uint64_t>(cfg.duration_sec) * 1000000000ULL;
    if (pol_mode != exp_ctrl::PolicyMode::kNone) {
        uint64_t next_tick = t_bench_start + kControlPeriodNs;
        while (next_tick < measure_end_ns) {
            sleep_until_mono_ns(next_tick);
            uint64_t now = exp_util::now_mono_ns();
            uint64_t ms = (now >= t_bench_start) ? ((now - t_bench_start) / 1000000ULL) : 0ULL;
            ctrl_plane.tick(true, ms);
            next_tick += kControlPeriodNs;
        }
        sleep_until_mono_ns(measure_end_ns);
        uint64_t now = exp_util::now_mono_ns();
        uint64_t ms = (now >= t_bench_start) ? ((now - t_bench_start) / 1000000ULL) : 0ULL;
        ctrl_plane.tick(true, ms);
    } else {
        sleep_until_mono_ns(measure_end_ns);
    }

    // Capture eBPF end snapshots strictly at measure -> stop transition.
    irq_cpu_stats cpu0_irq_end{};
    uint64_t fg_preempt_end = 0;
    if (bpf.active()) {
        cpu0_irq_end = exp_ctrl::ControlPlane::read_stats_snapshot(bpf.irq_map()[0]);
        fg_preempt_end = bpf.fg_map()->total_preempt_events;
    }

    stop_flag.store(true, std::memory_order_release);
    phase.store(2, std::memory_order_release);
    const uint64_t t_bench_end = exp_util::now_mono_ns();

    // Join in strict descending priority order: FIFO 99 -> FIFO 10 -> IDLE 0.
    if (use_fifo99) {
        fifo_thread.join();
    }
    for (auto& t : lock_threads) {
        t.join();
    }
    for (auto& t : bg_threads) {
        t.join();
    }

    // SPEC v4 §0.6 & §3.2: Mandatory Correctness Invariant across warmup + measure.
    uint64_t total_all_ops = 0;
    uint64_t total_lock_ops = 0;
    for (int c = 0; c < kNumLockWorkers; ++c) {
        total_all_ops += lock_res[c].total_ops;
        total_lock_ops += lock_res[c].ops;
    }
    if (shared_counter != total_all_ops) {
        std::fprintf(stderr,
                     "FATAL: Integrity Assert FAILED! shared_counter=%llu != sum(total_worker_ops)=%llu\n",
                     static_cast<unsigned long long>(shared_counter),
                     static_cast<unsigned long long>(total_all_ops));
        std::exit(1);
    }

    // Post-processing (all workers joined -> allocation & CSV I/O permitted).
    const double elapsed_sec = static_cast<double>(t_bench_end - t_bench_start) / 1e9;
    const double elapsed_ns = static_cast<double>(t_bench_end - t_bench_start);

    std::vector<uint64_t> all_waits;
    size_t total_samples = 0;
    for (int c = 0; c < kNumLockWorkers; ++c) {
        total_samples += lock_res[c].samples.size();
    }
    all_waits.reserve(total_samples);

    double sum_lock_cpu_pct = 0.0;
    for (int c = 0; c < kNumLockWorkers; ++c) {
        auto& lr = lock_res[c];
        std::vector<uint64_t> waits;
        std::vector<uint64_t> walls;
        std::vector<uint64_t> cpus;
        std::vector<uint64_t> stolens;
        waits.reserve(lr.samples.size());
        walls.reserve(lr.samples.size());
        cpus.reserve(lr.samples.size());
        stolens.reserve(lr.samples.size());

        for (const auto& s : lr.samples) {
            waits.push_back(s.wait_ns);
            walls.push_back(s.wall_hold_ns);
            cpus.push_back(s.cpu_hold_ns);
            stolens.push_back(s.stolen_ns);
            all_waits.push_back(s.wait_ns);
        }

        std::sort(waits.begin(), waits.end());
        std::sort(walls.begin(), walls.end());
        std::sort(cpus.begin(), cpus.end());
        std::sort(stolens.begin(), stolens.end());

        lr.wait_p50_ns = exp_util::percentile_sorted(waits, 50.0);
        lr.wait_p99_ns = exp_util::percentile_sorted(waits, 99.0);
        lr.wall_hold_p50_ns = exp_util::percentile_sorted(walls, 50.0);
        lr.wall_hold_p99_ns = exp_util::percentile_sorted(walls, 99.0);
        lr.cpu_hold_p50_ns = exp_util::percentile_sorted(cpus, 50.0);
        lr.cpu_hold_p99_ns = exp_util::percentile_sorted(cpus, 99.0);
        lr.stolen_mean_ns =
            (lr.ops > 0) ? (static_cast<double>(lr.sum_stolen_ns) / static_cast<double>(lr.ops)) : 0.0;
        lr.stolen_p99_ns = exp_util::percentile_sorted(stolens, 99.0);

        sum_lock_cpu_pct += 100.0 * static_cast<double>(lr.thread_cpu_ns) / elapsed_ns;
    }

    std::sort(all_waits.begin(), all_waits.end());
    const uint64_t agg_p50_wait_ns = exp_util::percentile_sorted(all_waits, 50.0);
    const uint64_t agg_p99_wait_ns = exp_util::percentile_sorted(all_waits, 99.0);

    uint64_t total_bg_ops = 0;
    double sum_bg_cpu_pct = 0.0;
    for (int i = 0; i < kNumBgWorkers; ++i) {
        total_bg_ops += bg_res[i].ops;
        sum_bg_cpu_pct += 100.0 * static_cast<double>(bg_res[i].thread_cpu_ns) / elapsed_ns;
    }

    const double total_lock_ops_s = static_cast<double>(total_lock_ops) / elapsed_sec;
    const double total_bg_ops_s = static_cast<double>(total_bg_ops) / elapsed_sec;
    const double avg_bg_cpu_pct = sum_bg_cpu_pct / static_cast<double>(kNumBgWorkers);
    const double avg_lock_cpu_pct = sum_lock_cpu_pct / static_cast<double>(kNumLockWorkers);
    const int burst_param =
        (cfg.burst_param >= 0) ? cfg.burst_param : ((cfg.mode == "fifo99") ? cfg.fifo_burst_us : 0);

    // eBPF CPU 0 telemetry deltas over measurement window
    uint64_t cpu0_softirq_ns = 0;
    uint64_t cpu0_softirq_cnt = 0;
    double cpu0_E_D2_us2 = 0.0;
    uint64_t cpu0_sched_switch_cnt = static_cast<uint64_t>(lock_res[0].vol_csw + lock_res[0].invol_csw);
    uint64_t cpu0_ksoftirqd_cnt = 0;
    uint64_t fg_preempt_events = 0;

    if (bpf.active()) {
        cpu0_softirq_ns = (cpu0_irq_end.softirq_total_ns >= cpu0_irq_start.softirq_total_ns)
                              ? (cpu0_irq_end.softirq_total_ns - cpu0_irq_start.softirq_total_ns)
                              : 0;
        cpu0_softirq_cnt = (cpu0_irq_end.softirq_cnt >= cpu0_irq_start.softirq_cnt)
                               ? (cpu0_irq_end.softirq_cnt - cpu0_irq_start.softirq_cnt)
                               : 0;
        uint64_t delta_sq = (cpu0_irq_end.softirq_sum_sq_us >= cpu0_irq_start.softirq_sum_sq_us)
                                ? (cpu0_irq_end.softirq_sum_sq_us - cpu0_irq_start.softirq_sum_sq_us)
                                : 0;
        cpu0_E_D2_us2 = (cpu0_softirq_cnt > 0)
                            ? (static_cast<double>(delta_sq) / static_cast<double>(cpu0_softirq_cnt))
                            : 0.0;
        cpu0_sched_switch_cnt = (cpu0_irq_end.sched_switch_cnt >= cpu0_irq_start.sched_switch_cnt)
                                    ? (cpu0_irq_end.sched_switch_cnt - cpu0_irq_start.sched_switch_cnt)
                                    : 0;
        cpu0_ksoftirqd_cnt =
            (cpu0_irq_end.ksoftirqd_switch_cnt >= cpu0_irq_start.ksoftirqd_switch_cnt)
                ? (cpu0_irq_end.ksoftirqd_switch_cnt - cpu0_irq_start.ksoftirqd_switch_cnt)
                : 0;
        fg_preempt_events = (fg_preempt_end >= fg_preempt_start) ? (fg_preempt_end - fg_preempt_start) : 0;
    }

    const double ctrl_mean_us = ctrl_plane.mean_compute_us();

    // Ensure output directory exists and dump CSV 1..4 (SPEC v4 §8).
    ensure_dir_exists(cfg.out_dir);

    // CSV 1: summary.csv
    {
        std::string path = cfg.out_dir + "/summary.csv";
        bool need_hdr = file_needs_header(path);
        std::ofstream ofs(path, std::ios::app);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        if (need_hdr) {
            ofs << "tag,lock,mode,cs_us,burst_param,total_lock_ops_s,total_bg_ops_s,"
                   "avg_bg_cpu_pct,avg_lock_cpu_pct,p50_wait_ns,p99_wait_ns,"
                   "cpu0_wall_p99_ns,cpu0_cpu_p99_ns,cpu0_stolen_mean_ns,"
                   "cpu0_softirq_ns,cpu0_softirq_cnt,cpu0_E_D2_us2,"
                   "cpu0_sched_switch_cnt,cpu0_ksoftirqd_cnt,ctrl_mean_us\n";
        }
        ofs << std::fixed << std::setprecision(2)
            << cfg.tag << ","
            << cfg.lock_name << ","
            << cfg.mode << ","
            << cfg.cs_us << ","
            << burst_param << ","
            << total_lock_ops_s << ","
            << total_bg_ops_s << ","
            << avg_bg_cpu_pct << ","
            << avg_lock_cpu_pct << ","
            << agg_p50_wait_ns << ","
            << agg_p99_wait_ns << ","
            << lock_res[0].wall_hold_p99_ns << ","
            << lock_res[0].cpu_hold_p99_ns << ","
            << lock_res[0].stolen_mean_ns << ","
            << cpu0_softirq_ns << ","
            << cpu0_softirq_cnt << ","
            << cpu0_E_D2_us2 << ","
            << cpu0_sched_switch_cnt << ","
            << cpu0_ksoftirqd_cnt << ","
            << ctrl_mean_us << "\n";
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // CSV 2: per_core.csv
    {
        std::string path = cfg.out_dir + "/per_core.csv";
        bool need_hdr = file_needs_header(path);
        std::ofstream ofs(path, std::ios::app);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        if (need_hdr) {
            ofs << "tag,lock,core,lock_ops_s,bg_ops_s,lock_cpu_pct,bg_cpu_pct,"
                   "vol_csw,invol_csw,wait_p50_ns,wait_p99_ns,"
                   "wall_hold_p50_ns,wall_hold_p99_ns,cpu_hold_p50_ns,cpu_hold_p99_ns,"
                   "stolen_mean_ns,stolen_p99_ns\n";
        }
        ofs << std::fixed << std::setprecision(2);
        for (int c = 0; c < kNumLockWorkers; ++c) {
            const auto& lr = lock_res[c];
            double lock_ops_s = static_cast<double>(lr.ops) / elapsed_sec;
            double lock_cpu_pct = 100.0 * static_cast<double>(lr.thread_cpu_ns) / elapsed_ns;
            double bg_ops_s = 0.0;
            double bg_cpu_pct = 0.0;
            if (c >= 1 && c <= kNumBgWorkers) {
                const auto& br = bg_res[c - 1];
                bg_ops_s = static_cast<double>(br.ops) / elapsed_sec;
                bg_cpu_pct = 100.0 * static_cast<double>(br.thread_cpu_ns) / elapsed_ns;
            }
            ofs << cfg.tag << ","
                << cfg.lock_name << ","
                << c << ","
                << lock_ops_s << ","
                << bg_ops_s << ","
                << lock_cpu_pct << ","
                << bg_cpu_pct << ","
                << lr.vol_csw << ","
                << lr.invol_csw << ","
                << lr.wait_p50_ns << ","
                << lr.wait_p99_ns << ","
                << lr.wall_hold_p50_ns << ","
                << lr.wall_hold_p99_ns << ","
                << lr.cpu_hold_p50_ns << ","
                << lr.cpu_hold_p99_ns << ","
                << lr.stolen_mean_ns << ","
                << lr.stolen_p99_ns << "\n";
        }
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // CSV 3: <tag>_samples.csv (subsampled up to 50,000 rows/run)
    {
        std::string filename = cfg.tag.empty() ? "samples.csv" : (cfg.tag + "_samples.csv");
        std::string path = cfg.out_dir + "/" + filename;
        std::ofstream ofs(path, std::ios::trunc);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        ofs << "timestamp_ns,core,lock_wait_ns,wall_hold_ns,cpu_hold_ns,stolen_ns\n";

        const size_t stride = std::max<size_t>(
            1, (total_samples + kMaxSamplesCsvRows - 1) / kMaxSamplesCsvRows);
        size_t emitted = 0;
        size_t global_idx = 0;
        for (int c = 0; c < kNumLockWorkers; ++c) {
            for (const auto& s : lock_res[c].samples) {
                if ((global_idx++ % stride) == 0 && emitted < kMaxSamplesCsvRows) {
                    uint64_t rel_ts = (s.ts_ns >= t_bench_start) ? (s.ts_ns - t_bench_start) : 0;
                    ofs << rel_ts << ","
                        << c << ","
                        << s.wait_ns << ","
                        << s.wall_hold_ns << ","
                        << s.cpu_hold_ns << ","
                        << s.stolen_ns << "\n";
                    ++emitted;
                }
            }
        }
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // CSV 4: <tag>_ctrl_trace.csv (Control Plane 10 ms time-series, SPEC v4 §8)
    if (pol_mode != exp_ctrl::PolicyMode::kNone) {
        std::string filename = cfg.tag.empty() ? "ctrl_trace.csv" : (cfg.tag + "_ctrl_trace.csv");
        std::string path = cfg.out_dir + "/" + filename;
        std::ofstream ofs(path, std::ios::trunc);
        if (!ofs) {
            std::perror(("FATAL: failed to open " + path).c_str());
            std::exit(1);
        }
        ofs << "time_ms,lock,cpu0_irq_pressure,cpu0_mean_D_us,cpu0_E_D2_us2,"
               "tau_base_us,in_irq_budget_or_exp_us,burst_regime,ctrl_compute_ns,pressure_P,severity_S\n";
        ofs << std::fixed << std::setprecision(4);
        for (const auto& r : ctrl_plane.trace()) {
            ofs << r.time_ms << ","
                << cfg.lock_name << ","
                << r.cpu0_irq_pressure << ","
                << r.cpu0_mean_D_us << ","
                << r.cpu0_E_D2_us2 << ","
                << r.tau_base_us << ","
                << r.in_irq_budget_or_exp_us << ","
                << r.burst_regime << ","
                << r.ctrl_compute_ns << ","
                << r.pressure_P << ","
                << r.severity_S << "\n";
        }
        if (!ofs.good()) {
            std::fprintf(stderr, "FATAL: write error on %s\n", path.c_str());
            std::exit(1);
        }
    }

    // Human-readable stdout summary
    std::printf(
        "[bench] tag=%s lock=%s mode=%s cs_us=%d burst=%d cpark_us=%d warmup_ms=%d elapsed=%.3fs\n"
        "  integrity:  PASS (shared_counter=%llu == total_ops; measure_ops=%llu)\n"
        "  throughput: lock_ops/s=%.1f  bg_ops/s=%.1f  avg_bg_cpu=%.2f%%  avg_lock_cpu=%.2f%%\n"
        "  wait_ns:    p50=%llu  p99=%llu\n"
        "  cpu0_hold:  wall_p50=%.2fus wall_p99=%.2fus | cpu_p50=%.2fus cpu_p99=%.2fus | stolen_mean=%.2fus\n"
        "  cpu0_csw:   L0 vol=%ld invol=%ld",
        cfg.tag.c_str(), cfg.lock_name.c_str(), cfg.mode.c_str(), cfg.cs_us, burst_param,
        cfg.cpark_us, cfg.warmup_ms, elapsed_sec,
        static_cast<unsigned long long>(shared_counter),
        static_cast<unsigned long long>(total_lock_ops),
        total_lock_ops_s, total_bg_ops_s, avg_bg_cpu_pct, avg_lock_cpu_pct,
        static_cast<unsigned long long>(agg_p50_wait_ns),
        static_cast<unsigned long long>(agg_p99_wait_ns),
        static_cast<double>(lock_res[0].wall_hold_p50_ns) / 1000.0,
        static_cast<double>(lock_res[0].wall_hold_p99_ns) / 1000.0,
        static_cast<double>(lock_res[0].cpu_hold_p50_ns) / 1000.0,
        static_cast<double>(lock_res[0].cpu_hold_p99_ns) / 1000.0,
        lock_res[0].stolen_mean_ns / 1000.0,
        lock_res[0].vol_csw, lock_res[0].invol_csw);
    if (use_fifo99) {
        double avg_burst_us =
            (fifo_res.bursts > 0)
                ? (static_cast<double>(fifo_res.burst_cpu_ns) / static_cast<double>(fifo_res.bursts) / 1000.0)
                : 0.0;
        std::printf(" | fifo99 bursts=%llu avg_burst=%.2fus",
                    static_cast<unsigned long long>(fifo_res.bursts), avg_burst_us);
    }
    std::printf("\n");
    if (cfg.cs_us > 0) {
        const double cpu1_p50_us = static_cast<double>(lock_res[1].wall_hold_p50_ns) / 1000.0;
        const double drift_pct =
            100.0 * std::fabs(cpu1_p50_us - static_cast<double>(cfg.cs_us)) / static_cast<double>(cfg.cs_us);
        if (drift_pct > 20.0) {
            std::fprintf(stderr,
                         "[WARN] CS calibration drift on IRQ-free CPU 1: target=%dus actual_p50=%.2fus (drift=%.1f%%)\n",
                         cfg.cs_us, cpu1_p50_us, drift_pct);
        }
    }
    if (bpf.active()) {
        const double softirq_pct = 100.0 * static_cast<double>(cpu0_softirq_ns) / elapsed_ns;
        const double mean_d_us = (cpu0_softirq_cnt > 0)
                                     ? (static_cast<double>(cpu0_softirq_ns) / 1000.0 /
                                        static_cast<double>(cpu0_softirq_cnt))
                                     : 0.0;
        std::printf(
            "  ebpf_cpu0:  softirq=%.2f%% (cnt=%llu mean_D=%.2fus E_D2=%.1fus^2) "
            "sched_sw=%llu ksoftirqd=%llu fg_preempt_events=%llu ctrl_mean=%.2fus\n",
            softirq_pct,
            static_cast<unsigned long long>(cpu0_softirq_cnt),
            mean_d_us, cpu0_E_D2_us2,
            static_cast<unsigned long long>(cpu0_sched_switch_cnt),
            static_cast<unsigned long long>(cpu0_ksoftirqd_cnt),
            static_cast<unsigned long long>(fg_preempt_events),
            ctrl_mean_us);
    }
}

}  // namespace

int main(int argc, char** argv) {
    Config cfg = parse_args(argc, argv);

    if (cfg.calibrate_cpark) {
        return run_calibrate_cpark();
    }
    if (cfg.bench_overhead) {
        return run_bench_overhead(cfg);
    }

    // SPEC v4 §0.3: VM Freeze Guard — unconditionally terminate if SCHED_FIFO ever hangs.
    const unsigned int warmup_sec_ceil = static_cast<unsigned int>((cfg.warmup_ms + 999) / 1000);
    alarm(static_cast<unsigned int>(cfg.duration_sec) + warmup_sec_ceil + 15U);

    int ncpus = exp_util::get_online_cpu_count();
    if (ncpus < 5) {
        std::fprintf(stderr,
                     "FATAL: Benchmark requires at least 5 online CPUs (CPU 0..4; 6 vCPUs required for Mode B). Found %d.\n",
                     ncpus);
        return 1;
    }
    if (ncpus < 6 && cfg.mode == "veth") {
        std::fprintf(stderr, "FATAL: Mode B (veth) requires 6 vCPUs (CPU 0..5). Found %d.\n", ncpus);
        return 1;
    }

    const bool require_bpf =
        (cfg.mode == "veth" || cfg.lock_name == "flexguard" ||
         cfg.lock_name == "irqware_d" || cfg.lock_name == "irqware_c" ||
         cfg.lock_name == "irqware_p");

    BpfSession bpf;
    if (require_bpf || file_exists(cfg.bpf_obj)) {
        bpf.open_and_attach(cfg.bpf_obj);
    }

    // Pin main thread to quiet IRQ-free CPU 4 (kMainCpu) BEFORE calibration so veth SoftIRQs
    // targeting CPU 0 can NEVER contaminate CLOCK_THREAD_CPUTIME_ID calibration.
    exp_util::pin_and_set_policy(kMainCpu, SCHED_OTHER, 0);
    double iters_per_us = (cfg.iters_per_us_override > 0.0)
                              ? cfg.iters_per_us_override
                              : exp_util::calibrate_iters_per_us();
    std::printf("[calibration] CPU %d iters_per_us=%.3f (%s; cs_us=%d -> %llu iters, non_cs_us=%d -> %llu iters)\n",
                kMainCpu,
                iters_per_us,
                (cfg.iters_per_us_override > 0.0) ? "fixed" : "auto",
                cfg.cs_us,
                static_cast<unsigned long long>(std::llround(iters_per_us * cfg.cs_us)),
                cfg.non_cs_us,
                static_cast<unsigned long long>(std::llround(iters_per_us * cfg.non_cs_us)));

    if (cfg.lock_name == "ttas") {
        run_benchmark<exp_lock::TtasLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "backoff") {
        run_benchmark<exp_lock::BackoffLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "mutex") {
        run_benchmark<exp_lock::MutexLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "adaptive") {
        run_benchmark<exp_lock::AdaptiveMutexLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "flexguard") {
        run_benchmark<exp_lock::FlexGuardLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "irqware_d") {
        run_benchmark<exp_lock::IrqwareDiscreteLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "irqware_c") {
        run_benchmark<exp_lock::IrqwareContinuousLock>(cfg, iters_per_us, bpf);
    } else if (cfg.lock_name == "irqware_p") {
        run_benchmark<exp_lock::IrqwarePressureLock>(cfg, iters_per_us, bpf);
    }

    return 0;
}
