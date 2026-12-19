# Local Gray16 live drawing adapter

Opt-in preview for the 640×360 canvas. No network listener, credentials, or
dashboard changes. The C++ worker owns one persistent clean-core document
and calls Document::ink directly. Python parses the JSON lines and passes
validated, bounded records over a local pipe. Run with Python 3.10+.

```bash
cmake -S . -B build -DSLOPIGMENT_BUILD_LIVE_ADAPTER=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build
python3 tools/live_adapter.py build/slopigment_live_worker
```

Send one newline-terminated request per stroke:

```json
{"stroke_id":1,"mode":"gray","points":[{"x":10,"y":40,"pressure":420,"t_ms":0},{"x":64,"y":40,"pressure":880,"t_ms":240},{"x":140,"y":44,"pressure":250,"t_ms":540}],"brush":{"radius":3,"color":"#1a1a1a","opacity":0.9}}
```

- `t_ms`: optional nondecreasing relative integer milliseconds; either every
  point supplies it or none do. Untimed requests use 12 ms between points.
- `pressure`: 0–1024 coverage. Radius in [0.5, 64] px is rounded to a supported
  integer. Gray mode converts #RRGGBB luminance and opacity to black-ink
  contrast on white; it is not a general grayscale color composite.
- `{"cancel_stroke_id":1}` cancels an active or pending stroke; it does not undo a
  committed stroke. New process for a new blank canvas. On EOF, queued input
  drains, the final frame is flushed, and the worker exits.
- Submissions are capped at 4,096 points and 120 s per stroke, with bounded
  pending queues. Invalid or rejected commands are reported to stderr only;
  do not assume an arbitrary queue of strokes was accepted.
- Stdout is JSONL: `{frame_seq, revision, stroke_id, drawing, regions}`. Within
  `regions`, each tile has `x,y,w,h,gray16` with row-major samples (0 black,
  65535 white). Initialize to white; **replace** the region's pixels rather
  than alpha-blending, including white pixels after cancellation. Frame
  sequence can skip when output backs up; revision stays unchanged during
  preview and Cancel. Do not deduplicate on revision. The write path retains
  the newest value for every unsent dirty tile, rather than discarding a
  whole older frame. A frame marks current visual state; metadata is not a
  per-command acknowledgement.

The dashboard must launch the worker/bridge, read stdout concurrently during
playback, and render its Gray16 tiles into a raster buffer. A fallback-only
`--source adapter` path does not connect the process or paint these pixels.

```bash
python3 tools/test_live_adapter.py build/slopigment_live_worker
ctest --test-dir build --output-on-failure
```

This validates the local adapter, not live streaming, browser latency, or
color-layer compositing.
