import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import measure


class MeasureTest(unittest.TestCase):
    def test_log(self):
        start, end = "1936.01.01.01", "1936.01.05.01"
        rows = [
            f"[23:59:57][{start}]: event",
            f"[23:59:58][{start}]: event",
            f"[00:00:03][{end}]: event",
        ]
        self.assertEqual(measure.log_window(rows, start, end), 6)
        for invalid in (
            rows[:2],
            rows[1:] + rows,
            [rows[0], "[no_game_date]", rows[-1]],
            [rows[1], rows[0], rows[-1]],
        ):
            with self.assertRaises(ValueError):
                measure.log_window(invalid, start, end)

    def test_days(self):
        header = "day,wall_ms,hourly_work_ms\n"
        for invalid in ("", "2,1,1", "1,nan,2", "1,1,-1", "1,1,1\n1,1,1"):
            with self.assertRaises(ValueError):
                measure.daily(io.StringIO(header + invalid))
        with tempfile.TemporaryDirectory() as folder:
            a, b = (Path(folder) / name for name in ("a.csv", "b.csv"))
            a.write_text(header + "".join(f"{i},{i},0\n" for i in range(1, 21)))
            b.write_text(header + "1,1,0\n")
            with self.assertRaises(ValueError):
                measure.baseline([a, b])
            report = measure.baseline([a])
            self.assertEqual(
                report["runs"][0]["wall"], dict(total_ms=210, median_ms=10.5, p95_ms=19, max_ms=20)
            )
            self.assertEqual(report["runs"][0]["hourly_work"]["total_ms"], 0)

    def test_profile(self):
        data = {
            "duration_in_ms": 50,
            "duration": 100,
            "thread": {"duration": 90, "child": {"duration": 40}},
        }
        self.assertEqual(measure.profile(data)[1], dict(path=["thread", "child"], inclusive_ms=20))

    def test_air(self):
        header = "scenario,step,method,round,us\n"
        rows = "".join(
            f"A,4,{method},{i},{value}\n"
            for i in range(18)
            for method, value in [("mask64", 10), ("adaptive", 10), ("snapshot", 5)]
        )
        result = measure.air(io.StringIO(header + rows))
        self.assertEqual(result[0]["speedup"]["snapshot"], 2)
        phase = "".join(f"A,4,phase,{i},2\n" for i in range(18))
        result = measure.air(io.StringIO(header + rows + phase))
        self.assertEqual(result[0]["speedup"]["phase"], 5)
        with self.assertRaises(ValueError):
            measure.air(io.StringIO(header + rows + phase + rows.replace("A,4,", "B,4,")))
        with self.assertRaises(ValueError):
            measure.air(io.StringIO(header + rows + rows))
        with self.assertRaises(ValueError):
            measure.air(io.StringIO(header + rows.splitlines(keepends=True)[0]))


if __name__ == "__main__":
    unittest.main()
