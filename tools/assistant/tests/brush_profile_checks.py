# SPDX-License-Identifier: Apache-2.0
"""Verify stock brush data, edit boundaries and actual stroke pixels through stdio."""
import base64
from pathlib import Path

from harness import (cmd, create, decode, down, move, packets, pixel, region, target,
                     validate, CANCEL, REDO, RENDER, STATE, UNDO, UP)

STOCK = {
    "standard": (6, 0, "round", 0, False),
    "g": (6, 18, "ink", 0, True),
    "fine": (2, 12, "ink", 0, True),
    "pencil": (4, 0, "round", 85, False),
    "airbrush": (18, 0, "soft", 0, False),
    "flat": (12, 0, "flat", 0, False),
}


def profile(**config):
    return cmd("brush.profile", **config)


def mapped(*raw):
    events = []
    for entry in raw:
        action = entry["action"]
        event = dict(event={"down": "begin", "update": "move", "up": "end"}[action], pointer=1)
        if action != "up":
            event["sample"] = dict(x=entry["x"], y=entry["y"],
                                   pressure=(entry["pressure"] * 65535 + 512) // 1024, contact=True)
        events.append(event)
    return cmd("pen.ink", samples=events)


def defaults_and_guards(p):
    metadata = p.one("describe", "brush.profile")
    assert metadata["permission"] == "settings"
    assert metadata["inputSchema"]["properties"]["profile"]["enum"] == list(STOCK)
    results = p.both([create(), STATE, cmd("color.density", density=40),
                      *[profile(profile=name, ifTarget=target()) for name in STOCK],
                      profile(radius=4, spacing=2, stabilization=25, shape="ink",
                              pressureWidth=True, pressureOpacity=False, grain=27),
                      cmd("brush.set", radius=3), profile(), STATE])
    assert set(results[1]["brush"]) == {"radius", "spacing", "stabilization", "density", "tool"}
    for state, (name, values) in zip(results[3:9], STOCK.items()):
        r, stabilization, shape, grain, width = values
        validate(state, metadata["outputSchema"])
        assert state == dict(profile=name, radius=r, spacing=0, stabilization=stabilization,
                             shape=shape, grain=grain, pressureWidth=width, pressureOpacity=True,
                             density=40, tool="brush", effectiveSpacing=1 if width else max(1, r // 4))
    override, resized, current, final = results[-4:]
    assert override["profile"] == "flat" and override["shape"] == "ink" and override["grain"] == 27
    assert override["pressureWidth"] and not override["pressureOpacity"]
    assert override["spacing"] == 2 and override["effectiveSpacing"] == 1
    assert current == dict(override, radius=3, spacing=0)
    assert resized == final["brush"] == dict(radius=3, spacing=0, stabilization=25, density=40, tool="brush")
    for prop in ("target", "layers", "undoDepth", "redoDepth", "projectId"):
        assert final[prop] == results[1][prop]

    malformed = [
        (profile(profile="unlisted"), "unsupported_value"),
        (profile(shape="image"), "unsupported_value"),
        (profile(pressureWidth=1), "invalid_type"),
        (profile(pressureOpacity=None), "invalid_type"),
        (profile(grain=101), "out_of_range"),
        (profile(stabilization=-1), "out_of_range"),
        (profile(radius=0), "out_of_range"),
        (profile(radius=2, spacing=3), "out_of_range"),
        (profile(profile="g", ifTarget=target(1)), "stale_target"),
        (profile(profile="pencil", filename="paper.slpreset"), "unsupported_field"),
    ]
    steps = [create(), profile(profile="flat", spacing=7)]
    fails = {}
    for bad, code in malformed:
        fails[len(steps)] = code
        steps.append(bad)
    fails[len(steps)] = "out_of_range"
    steps += [profile(radius=6), profile(), packets(down(2, 7, 0)), profile(profile="airbrush"), STATE,
              packets(CANCEL), profile(), cmd("pressure.control", command="start"), profile(grain=12),
              cmd("pressure.control", command="cancel"), profile(), STATE]
    fails[len(malformed) + 5] = "busy"
    fails[len(malformed) + 10] = "calibrating"
    outcomes = p.both(steps, fails)
    assert outcomes[1] == outcomes[-11] == outcomes[-6] == outcomes[-2]
    assert outcomes[-8]["drawing"] and outcomes[-8]["target"] == target()
    assert outcomes[-1]["target"] == target() and outcomes[-1]["undoDepth"] == 0


def actual_pixels(p):
    script = (down(18, 30, 160), move(29, 31, 512), move(45, 26, 960), UP)
    signatures = set()
    for name in STOCK:
        opening = [create(64, 56), profile(profile=name, stabilization=0)]
        results = p.both([*opening, packets(*script), RENDER, UNDO, RENDER, REDO, RENDER, STATE])
        rendered = results[3]
        assert results[2]["committed"] and results[-1]["undoDepth"] == 1
        assert min(rendered["gray16"]) < 65535 and all(x == 65535 for x in results[5]["gray16"])
        assert rendered == results[7]
        normalized = p.both([*opening, mapped(*script), RENDER])[-1]
        assert normalized == rendered
        signatures.add(tuple(rendered["gray16"]))
    assert len(signatures) == len(STOCK)

    ink = (down(20, 20, 256), UP)
    control = profile(profile="standard", radius=8, pressureOpacity=False)
    wide = p.both([create(42, 42), control, packets(*ink), RENDER])[-1]
    thin = p.both([create(42, 42), control, profile(pressureWidth=True), packets(*ink), RENDER])[-1]
    pale = p.both([create(42, 42), control, profile(pressureOpacity=True), packets(*ink), RENDER])[-1]
    assert pixel(wide, 20, 20) == pixel(thin, 20, 20) == 0
    assert pixel(wide, 20, 26) == 0 and pixel(thin, 20, 26) == 65535
    assert pixel(pale, 20, 20) == 49151
    before_erase = [create(42, 42), profile(profile="standard", radius=8), packets(down(20, 20, 1024), UP),
                    cmd("workspace.control", control="eraser")]
    erased = []
    for nib, grain in (("round", 0), ("flat", 100)):
        result = p.both([*before_erase, profile(shape=nib, radius=5, grain=grain, pressureOpacity=False),
                         packets(*ink), RENDER, UNDO, RENDER])
        assert result[4]["tool"] == "eraser" and result[5]["committed"]
        assert pixel(result[6], 20, 20) == 65535 and pixel(result[8], 20, 20) == 0
        erased.append(result[6])
    assert erased[0] == erased[1]  # The selected tip cannot make erasing patterned.

    large = p.both([create(450, 16), profile(profile="g", radius=1024, spacing=1024),
                    STATE, packets(down(5, 6), move(300, 6), UP), STATE], {3: "work_limit"})
    assert large[1]["spacing"] == 1024 and large[1]["effectiveSpacing"] == 1 and large[2] == large[4]


def reopened_color_layer(p):
    spec = Path(__file__).resolve().parents[3] / "product/slpj/format.json"
    data = bytes.fromhex(decode(spec.read_bytes())["compatibility"]["v3"]["hex"])
    original = cmd("project.open", data=base64.b64encode(data).decode("ascii"))
    render = cmd("document.render", region=region(0, 0, 65, 2))
    paint = [down(10, 1, 512), move(25, 1, 800), UP]
    setup = [original, profile(profile="airbrush", radius=3), render]
    result = p.both([*setup, packets(*paint), render, UNDO, render, REDO, render, STATE])
    assert result[0]["target"] == target(0, 7)
    assert result[3]["committed"] and result[-1]["layers"][2]["color"]
    assert result[2] == result[6] and result[4] == result[8] and result[2] != result[4]
    assert result[4] == p.both([*setup, mapped(*paint), render])[-1]


def brush_profile_checks(p):
    defaults_and_guards(p)
    actual_pixels(p)
    reopened_color_layer(p)
