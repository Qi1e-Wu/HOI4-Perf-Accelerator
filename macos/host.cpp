#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <sys/sysctl.h>

#ifdef __x86_64__
#include "parser_simd_avx2.h"
#endif

int main() {
#if defined(__x86_64__)
    std::puts("target=x86_64");
    using namespace algo::text_simd;
    const auto level = DetectSimdLevel();
    std::printf("sdk_scan_level=%s\n", level == SimdLevel::Avx2    ? "AVX2"
                                       : level == SimdLevel::Ssse3 ? "SSSE3"
                                                                   : "scalar");
#else
    std::puts("target=arm64");
#endif
    // A missing key doesn't imply a zero core count or native execution.
    for (const char* name : {"sysctl.proc_translated", "hw.physicalcpu", "hw.logicalcpu",
                             "hw.perflevel0.physicalcpu", "hw.perflevel1.physicalcpu", "hw.memsize",
                             "hw.perflevel0.l1dcachesize", "hw.perflevel0.l2cachesize"}) {
        std::uint64_t value = 0;
        size_t size = sizeof(value);
        if (sysctlbyname(name, &value, &size, nullptr, 0) == 0)
            std::printf("%s=%llu\n", name, static_cast<unsigned long long>(value));
        else
            std::printf("%s=unknown\n", name);
    }
}
