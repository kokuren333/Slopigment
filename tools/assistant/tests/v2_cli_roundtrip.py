# SPDX-License-Identifier: Apache-2.0
"""Slopigment2's first CLI contract, using public JSONL commands only."""
import json
from pathlib import Path
import subprocess
import sys

WIDTH, HEIGHT = 100, 64


def op(name, label=None, **args):
    return (label, {"op": name, "args": args})


def stroke(points, label=None):
    samples = [
        {"action": "down" if i == 0 else "update", "x": x, "y": y, "pressure": p}
        for i, (x, y, p) in enumerate(points)
    ]
    return op("pen.samples", label, samples=samples + [{"action": "up"}])


def run(executable, commands):
    wire = b"".join(json.dumps(command).encode("ascii") + b"\n" for _, command in commands)
    process = subprocess.run(
        [executable, "--jsonl"], input=wire, capture_output=True, timeout=15
    )
    replies = [json.loads(line) for line in process.stdout.splitlines()]
    assert len(replies) == len(commands), (process.returncode, process.stderr, replies)
    result = {}
    for (label, command), reply in zip(commands, replies):
        assert reply.get("ok") is True, (command["op"], reply)
        if label is not None:
            result[label] = reply["result"]
    assert process.returncode == 0, process.stderr
    return result


def pixels(render):
    assert (render["width"], render["height"]) == (WIDTH, HEIGHT)
    assert len(render["gray16"]) == WIDTH * HEIGHT
    return render["gray16"]


def main(executable):
    pressure_trace = [
        (12, 37, 80), (22, 39, 200), (32, 42, 500), (42, 45, 900),
        (52, 47, 500), (62, 49, 200), (72, 51, 80),
    ]
    edited = run(executable, [
        op("document.create", width=WIDTH, height=HEIGHT),
        op("brush.set", radius=3, spacing=1),
        stroke([(12, 12, 1024), (27, 12, 1024)]),  # sentinel in layer 1
        op("layer.create"),
        op("layer.select", layer=2),
        stroke([(55, 13, 1024), (69, 13, 1024)]),  # unrelated pixels in layer 2
        op("document.render", "both_visible"),
        op("layer.visible", layer=1, visible=False),
        op("brush.profile", profile="g", pressureWidth=True, stabilization=0),
        op("document.state", "before"),
        op("document.render", "original"),
        stroke(pressure_trace, "stroke"),
        op("document.state", "painted"),
        op("document.render", "changed"),
        op("history.undo"),
        op("document.state", "undone"),
        op("document.render", "restored"),
        op("project.save", "project", projectId=71),
    ])
    original = pixels(edited["original"])
    both_visible = pixels(edited["both_visible"])
    assert original[13 * WIDTH + 60] < 65535  # visible layer is not blank
    assert original[12 * WIDTH + 18] == 65535
    assert both_visible[12 * WIDTH + 18] < 65535  # hidden sentinel really exists
    assert edited["before"]["target"]["layer"] == 2
    assert edited["stroke"]["committed"]
    changed = pixels(edited["changed"])
    assert changed != original, "stroke must change the document before Undo"
    assert all(changed[y*WIDTH:(y+1)*WIDTH] == original[y*WIDTH:(y+1)*WIDTH]
               for y in range(32)), "new stroke must not touch the baseline marks"
    assert edited["painted"]["undoDepth"] == edited["before"]["undoDepth"] + 1
    assert edited["undone"]["undoDepth"] == edited["before"]["undoDepth"]
    assert edited["undone"]["layers"] == edited["before"]["layers"]
    assert pixels(edited["restored"]) == original, "Undo must restore every pixel"

    saved = edited["project"]
    assert saved["offset"] == 0 and saved["next"] is None
    reopened = run(executable, [
        op("project.open", data=saved["data"]),
        op("document.state", "opened"),
        op("document.render", "hidden"),
        op("layer.visible", layer=1, visible=True),
        op("document.render", "revealed"),
    ])
    assert reopened["opened"]["layers"] == edited["before"]["layers"]
    assert reopened["opened"]["target"]["layer"] == 2
    assert pixels(reopened["hidden"]) == original, "fresh process must retain original composite"
    assert pixels(reopened["revealed"]) == both_visible, "hidden layer pixels must survive save"
    print(f"PASS: {len(original)} Gray16 pixels after one Undo and fresh-process reopen; "
          f"{sum(a != b for a, b in zip(original, changed))} changed by the G stroke; "
          "hidden layer pixels preserved")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
