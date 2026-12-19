#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""JSONL stdin bridge; the worker's JSONL stdout is passed through unchanged."""
import json
import math
import re
import subprocess
import sys

MAX_LINE = 512 * 1024


def integer(value, low, high):
    if type(value) is not int or not low <= value <= high:
        raise ValueError(f"expected integer in [{low}, {high}]")
    return value


def number(value, low, high):
    if type(value) not in (int, float) or not low <= value <= high:
        raise ValueError(f"expected number in [{low}, {high}]")
    return value


def encode(obj):
    if not isinstance(obj, dict):
        raise ValueError("request must be an object")
    if "cancel_stroke_id" in obj:
        if len(obj) != 1:
            raise ValueError("Cancel must be a standalone request")
        return f"c {integer(obj['cancel_stroke_id'], 0, 2**53 - 1)}\n".encode()
    identity = integer(obj["stroke_id"], 0, 2**53 - 1)
    if obj.get("mode") != "gray":
        raise ValueError("only gray mode is implemented")
    points, brush = obj["points"], obj["brush"]
    if not isinstance(points, list) or not 1 <= len(points) <= 4096:
        raise ValueError("expected 1..4096 points")
    if not isinstance(brush, dict) or not all(isinstance(p, dict) for p in points):
        raise ValueError("brush and points must be objects")
    radius = max(1, math.floor(number(brush["radius"], 0.5, 64) + 0.5))
    opacity = number(brush["opacity"], 0, 1)
    color = brush["color"]
    if not isinstance(color, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", color):
        raise ValueError("brush color must be #RRGGBB")
    red, green, blue = (int(color[i:i + 2], 16) for i in (1, 3, 5))
    # Gray16 renderer is black ink over white, not color compositing.
    ink = 1 - (0.2126 * red + 0.7152 * green + 0.0722 * blue) / 255
    timed = "t_ms" in points[0]
    last = 0
    tokens = ["s", identity, radius, len(points)]
    for i, p in enumerate(points):
        if ("t_ms" in p) != timed:
            raise ValueError("provide t_ms for all or no points")
        t = integer(p["t_ms"], last, 120_000) if timed else i * 12
        pressure = integer(p["pressure"], 0, 1024)
        tokens.extend((integer(p["x"], 0, 639), integer(p["y"], 0, 359),
                       round(65535 * pressure / 1024 * opacity * ink), t))
        last = t
    return (" ".join(map(str, tokens)) + "\n").encode()


def main():
    if len(sys.argv) != 2:
        print("usage: live_adapter.py /path/to/slopigment_live_worker", file=sys.stderr)
        return 2
    with subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE) as worker:
        while line := sys.stdin.buffer.readline(MAX_LINE + 1):
            if len(line) > MAX_LINE:
                while line and not line.endswith(b"\n"):
                    line = sys.stdin.buffer.readline(MAX_LINE + 1)
                print("adapter: JSONL request too long", file=sys.stderr)
                continue
            if not line.strip():
                continue
            try:
                raw = encode(json.loads(line))
            except (ValueError, TypeError, KeyError, RecursionError) as exc:
                print(f"adapter: invalid request ({type(exc).__name__})", file=sys.stderr)
                continue
            try:
                worker.stdin.write(raw)
                worker.stdin.flush()
            except BrokenPipeError:
                return worker.wait() or 1
        worker.stdin.close()
        return worker.wait()


if __name__ == "__main__":
    raise SystemExit(main())
