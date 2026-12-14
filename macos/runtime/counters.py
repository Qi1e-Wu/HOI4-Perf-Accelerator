"""Read CPU and physical footprint counters for an isolated macOS trial."""

import ctypes as ct
from dataclasses import dataclass
import os
import platform


class _Usage(ct.Structure):
    # rusage_info_v0 (sys/resource.h). Kernel accounting for a translated child
    # is in the host clock domain. Query from a native interpreter.
    _fields_ = [("uuid", ct.c_ubyte * 16)] + [
        (key, ct.c_uint64)
        for key in (
            "user",
            "system",
            "pkg_wakes",
            "interrupts",
            "pageins",
            "wired",
            "resident",
            "footprint",
            "start",
            "exit",
        )
    ]


class _Timebase(ct.Structure):
    _fields_ = [("numer", ct.c_uint32), ("denom", ct.c_uint32)]


@dataclass(frozen=True)
class Sample:
    start: int
    cpu_ns: int
    footprint: int


class Process:
    def __init__(self):
        if platform.system() != "Darwin" or platform.machine() != "arm64":
            raise ValueError("use native ARM64 Python for --counters")
        self.lib = ct.CDLL("/usr/lib/libSystem.B.dylib", use_errno=True)
        self.lib.proc_pid_rusage.argtypes = [ct.c_int, ct.c_int, ct.POINTER(_Usage)]
        self.lib.proc_pid_rusage.restype = ct.c_int
        self.lib.mach_timebase_info.argtypes = [ct.POINTER(_Timebase)]
        self.lib.mach_timebase_info.restype = ct.c_int
        self.tb = _Timebase()
        if self.lib.mach_timebase_info(ct.byref(self.tb)) or not self.tb.numer or not self.tb.denom:
            raise OSError("unavailable host timebase")

    def read(self, pid):
        usage = _Usage()
        if self.lib.proc_pid_rusage(pid, 0, ct.byref(usage)) != 0:
            err = ct.get_errno()
            raise OSError(err, os.strerror(err))
        if not usage.start or usage.exit or not usage.footprint:
            raise ValueError("invalid task lifetime or footprint")
        ns = (usage.user + usage.system) * self.tb.numer // self.tb.denom
        return Sample(usage.start, ns, usage.footprint)


def summarize(samples):
    if len(samples) < 2:
        raise ValueError("need at least two samples")
    deltas = []
    for prev, current in zip(samples, samples[1:]):
        if prev.start != current.start or current.cpu_ns <= prev.cpu_ns:
            raise ValueError("process or counter changed during the trial")
        deltas.append((current.cpu_ns - prev.cpu_ns) / 1e6)
    return {
        "daily_cpu_ms": deltas,
        "sampled_footprint_bytes": [s.footprint for s in samples],
    }
