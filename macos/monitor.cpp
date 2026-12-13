// Native Apple Silicon observer. The process counters are in host Mach ticks
// even when the target is translated. Never use the translated clock ratio.
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <libproc.h>
#include <mach/mach_time.h>
#include <string_view>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;

struct Sample {
    Clock::time_point at;
    proc_taskallinfo info;
};

Sample sample(int pid) {
    Sample result{};
    if (proc_pidinfo(pid, PROC_PIDTASKALLINFO, 0, &result.info, sizeof(result.info)) !=
        sizeof(result.info)) {
        std::fprintf(stderr, "No counters for PID %d. Check process lifetime and access.\n", pid);
        std::exit(1);
    }
    result.at = Clock::now();
    return result;
}

double cpu_seconds(const Sample& a, const Sample& b) {
    const auto& prev = a.info.ptinfo;
    const auto& next = b.info.ptinfo;
    if (prev.pti_total_user > next.pti_total_user || prev.pti_total_system > next.pti_total_system)
        return -1;
    const auto ticks = (next.pti_total_user - prev.pti_total_user) +
                       (next.pti_total_system - prev.pti_total_system);
    mach_timebase_info_data_t tb{};
    if (mach_timebase_info(&tb) != KERN_SUCCESS || !tb.denom) return -1;
    return static_cast<double>(ticks) * tb.numer / tb.denom / 1e9;
}

double process_seconds() {
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0) std::exit(1);
    return usage.ru_utime.tv_sec + usage.ru_stime.tv_sec +
           (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
}

int self_test() {
    const auto start = sample(getpid());
    const double before = process_seconds();
    while (Clock::now() - start.at < std::chrono::milliseconds(80)) {
    }
    const double elapsed = process_seconds() - before;
    const auto stop = sample(getpid());
    const auto cpu = cpu_seconds(start, stop);
    std::printf("observed=%.6f getrusage=%.6f\n", cpu, elapsed);
    return elapsed > 0 && cpu > elapsed * 0.9 && cpu < elapsed * 1.1 ? 0 : 1;
}

int positive(std::string_view input) {
    int value = 0;
    const auto end = input.data() + input.size();
    const auto result = std::from_chars(input.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && value > 0 ? value : 0;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--self-test") return self_test();
    const int pid = argc == 3 ? positive(argv[1]) : 0;
    const int seconds = argc == 3 ? positive(argv[2]) : 0;
    if (!pid || !seconds) {
        std::fputs("usage: hoi4_monitor PID SECONDS\n", stderr);
        return 2;
    }
    auto prev = sample(pid);
    const auto identity = prev.info.pbsd;
    if (identity.pbi_uid != getuid() ||
        (std::strncmp(identity.pbi_comm, "hoi4", sizeof(identity.pbi_comm)) &&
         std::strncmp(identity.pbi_comm, "hoi4_air_bench", sizeof(identity.pbi_comm)))) {
        std::fputs("Expected your HOI4 game or offline benchmark.\n", stderr);
        return 2;
    }
    const auto start = prev.at;
    std::puts("unix_ms,elapsed_s,cpu_percent,rss_bytes,threads,running");
    while (prev.at - start < std::chrono::seconds(seconds)) {
        std::this_thread::sleep_until(prev.at + std::chrono::seconds(1));
        const auto current = sample(pid);
        const auto& owner = current.info.pbsd;
        const double cpu = cpu_seconds(prev, current);
        if (identity.pbi_start_tvsec != owner.pbi_start_tvsec ||
            identity.pbi_start_tvusec != owner.pbi_start_tvusec || cpu < 0) {
            std::fputs("Process or counters changed. Discard incomplete run.\n", stderr);
            return 1;
        }
        const double interval = std::chrono::duration<double>(current.at - prev.at).count();
        const double elapsed = std::chrono::duration<double>(current.at - start).count();
        const auto unix_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();
        const auto& info = current.info.ptinfo;
        std::printf("%lld,%.6f,%.2f,%llu,%d,%d\n", static_cast<long long>(unix_ms), elapsed,
                    100 * cpu / interval, static_cast<unsigned long long>(info.pti_resident_size),
                    info.pti_threadnum, info.pti_numrunning);
        std::fflush(stdout);
        prev = current;
    }
}
