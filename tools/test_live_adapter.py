#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
import json
from pathlib import Path
import subprocess
import sys
import time
import unittest

BRIDGE = Path(__file__).with_name("live_adapter.py")
WORKER = sys.argv.pop()
WIDTH, HEIGHT = 640, 360


def stroke(identity, coords, times=None, pressure=512):
    points = [{"x": x, "y": y, "pressure": pressure} for x, y in coords]
    if times is not None:
        for p, t in zip(points, times, strict=True):
            p["t_ms"] = t
    return {"stroke_id": identity, "mode": "gray", "points": points,
            "brush": {"radius": 5.0, "color": "#1a1a1a", "opacity": .85}}


def line(obj):
    return (json.dumps(obj) + "\n").encode()


def apply(canvas, frame):
    for reg in frame["regions"]:
        x, y, w, h, px = (reg[k] for k in ("x", "y", "w", "h", "gray16"))
        assert 0 <= x < x + w <= WIDTH and 0 <= y < y + h <= HEIGHT
        assert 1 <= w <= 32 and 1 <= h <= 32 and len(px) == w * h
        assert all(isinstance(v, int) and 0 <= v <= 65535 for v in px)
        for row in range(h):
            off = (y + row) * WIDTH + x
            canvas[off:off + w] = px[row * w:(row + 1) * w]


class AdapterTests(unittest.TestCase):
    def launch(self):
        job = subprocess.Popen([sys.executable, BRIDGE, WORKER], stdin=subprocess.PIPE,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.addCleanup(job.stdout.close)
        self.addCleanup(job.stderr.close)
        self.addCleanup(lambda: job.stdin and job.stdin.close())
        self.addCleanup(lambda: job.poll() is None and (job.kill(), job.wait()))
        return job

    def assert_frames(self, frames):
        self.assertGreater(len(frames), 0)
        seq = [frame["frame_seq"] for frame in frames]
        self.assertEqual(seq, sorted(set(seq)))
        canvas = [65535] * (WIDTH * HEIGHT)
        for f in frames:
            apply(canvas, f)
        return canvas

    def test_live_then_complete_across_tiles(self):
        job = self.launch()
        before = time.monotonic()
        job.stdin.write(line(stroke(1, [(10, 20), (40, 20), (76, 20)], [0, 160, 320])))
        job.stdin.flush()
        first = json.loads(job.stdout.readline())
        self.assertTrue(first["drawing"])
        self.assertEqual(first["revision"], 0)
        preview = self.assert_frames([first])
        self.assertLess(preview[20 * WIDTH + 10], 65535)
        self.assertEqual(preview[20 * WIDTH + 76], 65535)
        final, errors = job.communicate(timeout=5)
        self.assertGreaterEqual(time.monotonic() - before, .29)
        self.assertEqual(errors, b"")
        frames = [first, *map(json.loads, final.splitlines())]
        self.assertFalse(frames[-1]["drawing"])
        self.assertEqual(frames[-1]["revision"], 1)
        result = self.assert_frames(frames)
        self.assertLess(result[20 * WIDTH + 76], 65535)
        self.assertGreater(sum(f["drawing"] for f in frames), 1)

    def test_cancel_restores_preexisting_pixels(self):
        baseline = stroke(7, [(10, 21)])
        request = stroke(8, [(10, 20), (70, 20), (98, 20)], [0, 110, 1500])
        job = self.launch()
        job.stdin.write(line(baseline) + line(request))
        job.stdin.flush()
        head = []
        while len(head) < 8:
            frame = json.loads(job.stdout.readline())
            head.append(frame)
            if frame["stroke_id"] == 8 and any(r["x"] == 64 for r in frame["regions"]):
                break
        self.assertTrue(head[-1]["drawing"])
        self.assertTrue(any(r["x"] == 64 for r in head[-1]["regions"]))
        job.stdin.write(line({"cancel_stroke_id": 8}))
        job.stdin.flush()
        tail, errors = job.communicate(timeout=5)
        self.assertEqual(errors, b"")
        frames = head + list(map(json.loads, tail.splitlines()))
        self.assertFalse(frames[-1]["drawing"])
        self.assertEqual(frames[-1]["revision"], 1)
        baseline_only = self.launch()
        baseline_frames, stderr = baseline_only.communicate(line(baseline), timeout=5)
        self.assertEqual(stderr, b"")
        self.assertEqual(self.assert_frames(frames),
                         self.assert_frames(list(map(json.loads, baseline_frames.splitlines()))))

    def test_slow_reader_keeps_all_tiles(self):
        data = line(stroke(2, [(6, 50), (180, 50), (380, 50), (610, 50)], [0, 80, 160, 240]))
        fast = self.launch()
        expected, errors = fast.communicate(data, timeout=5)
        self.assertEqual(errors, b"")
        slow = self.launch()
        slow.stdin.write(data)
        slow.stdin.close()
        slow.stdin = None
        time.sleep(.45)  # a frame larger than a typical pipe, consumer not reading
        actual, errors = slow.communicate(timeout=5)
        self.assertEqual(errors, b"")
        self.assertEqual(self.assert_frames(list(map(json.loads, actual.splitlines()))),
                         self.assert_frames(list(map(json.loads, expected.splitlines()))))

    def test_invalid_and_legacy(self):
        invalid = stroke(1, [(11, 30), (19, 30)], [30, 5])
        invalid_mode = dict(stroke(2, [(8, 20)]), mode="color")
        legacy = stroke(3, [(10 + i, 40) for i in range(30)])
        job = self.launch()
        actual, errors = job.communicate(line(invalid) + line(invalid_mode) + line(legacy), timeout=5)
        self.assertEqual(errors.count(b"invalid request"), 2)
        frames = list(map(json.loads, actual.splitlines()))
        self.assertTrue(any(f["drawing"] for f in frames))
        self.assertEqual({f["stroke_id"] for f in frames}, {3})
        self.assertEqual(frames[-1]["revision"], 1)
        self.assertLess(self.assert_frames(frames)[40 * WIDTH + 39], 65535)


if __name__ == "__main__":
    unittest.main()
