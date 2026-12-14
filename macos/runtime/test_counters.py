import os
import platform
import time
import unittest

import compare
from counters import Process, Sample, summarize
from test_compare import session


class Counters(unittest.TestCase):
    @unittest.skipUnless(
        platform.system() == "Darwin" and platform.machine() == "arm64", "Apple Silicon counters"
    )
    def test_host_ticks(self):
        proc = Process()
        a = proc.read(os.getpid())
        start = time.process_time_ns()
        while time.process_time_ns() - start < 60_000_000:
            pass
        b = proc.read(os.getpid())
        elapsed = time.process_time_ns() - start
        self.assertAlmostEqual((b.cpu_ns - a.cpu_ns) / elapsed, 1.0, delta=0.1)
        self.assertGreater(min(a.footprint, b.footprint), 0)

    def test_counter_regression(self):
        start = Sample(7, 1000, 123)
        for samples in [
            [start],
            [start, start],
            [start, Sample(8, 3000, 123)],
            [start, Sample(7, 500, 123)],
        ]:
            with self.assertRaises(ValueError):
                summarize(samples)

    def test_separate_compute_and_elapsed_time(self):
        a = session(1, False, 1000)
        b = session(2, False, 1100)
        b["requested_threads"] = 5
        start = Sample(7, 100, 120 * 2**20)
        a.update(summarize([start, Sample(7, 4_000_000_100, 115 * 2**20)]))
        with self.assertRaises(ValueError):
            compare.compare([a], [b], "threads")
        b.update(summarize([start, Sample(7, 3_000_000_100, 126 * 2**20)]))
        result = compare.compare([a], [b], "threads")
        self.assertEqual(result["cpu_time_saved_percent"], 25)
        self.assertEqual(result["time_saved_percent"], -10)
        self.assertEqual(result["control"]["runs"][0]["mean_active_cores"], 4)
        self.assertEqual(result["candidate"]["max_sampled_footprint_mib"], 126)
        for key, value in [
            ("daily_cpu_ms", []),
            ("daily_cpu_ms", [float("inf")]),
            ("sampled_footprint_bytes", [1]),
            ("sampled_footprint_bytes", [0, 1]),
        ]:
            with self.assertRaises(ValueError):
                compare.compare([a], [dict(b, **{key: value})], "threads")


if __name__ == "__main__":
    unittest.main()
