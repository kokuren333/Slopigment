# SPDX-License-Identifier: Apache-2.0
from harness import (cmd, create, target, region, packets, down, UP, PEN, STATE, ADD, UNDO, REDO,
                     RENDER, pixel)


def ctrl(name):
    return cmd("workspace.control", control=name)


def key(name, down=True):
    return cmd("workspace.key", key=name, down=down)


def workspace(p):
    workspace_state = cmd("workspace.state")
    r = p.both([create(), workspace_state, ctrl("left_hand"), ctrl("assistant"), ctrl("panels"),
                ctrl("left_hand"), ctrl("panels"), ctrl("assistant"), ctrl("left_hand"),
                ctrl("size"), ctrl("size"), ctrl("size"),
                *[ctrl("color")]*4, ctrl("eraser"), ctrl("brush"), ctrl("hand"), PEN, ctrl("picker"), PEN,
                ctrl("canvas"), key("brush"), key("eraser"), key("hand"), key("hand", False),
                key("temporary_eraser"), key("temporary_eraser", False), key("picker"), key("picker", False),
                key("escape"), key("next"), key("previous"), key("panels"), key("panels"), key("brush"),
                PEN, ctrl("undo"), ctrl("redo"), key("undo"), key("redo"), STATE,
                cmd("workspace.resize", width=10, height=20, dpi=120), ctrl("brush"),
                cmd("workspace.resize", width=1300, height=800, dpi=96), ctrl("canvas")],
               {5: "unavailable", 19: "wrong_tool", 21: "wrong_tool", 44: "unavailable"})
    assert dict(r[1], focus="left_hand") == r[8]
    assert r[1]["canvas"]["x"] != r[2]["canvas"]["x"] and r[2]["leftHanded"]
    assert len(r[3]["items"]) == 24 and r[3]["canvas"]["width"] < r[4]["canvas"]["width"]
    assert [r[i]["brush"]["radius"] for i in range(9, 12)] == [12, 18, 1]
    assert [r[i]["brush"]["density"] for i in range(12, 16)] == [75, 50, 25, 100]
    assert [r[i]["brush"]["tool"] for i in range(23, 31)] == [
        "brush", "eraser", "hand", "eraser", "eraser", "eraser", "picker", "eraser"]
    assert [r[i]["focus"] for i in (31, 32, 33)] == ["canvas", "brush", "canvas"]
    assert [r[i]["target"]["revision"] for i in range(37, 42)] == [1, 2, 3, 4, 5]
    assert r[42]["undoDepth"] == 1 and r[43]["items"][0]["bounds"]["width"] == 10
    assert r[46]["width"] == 1300
    view = cmd("view.render", width=32, height=16)
    r = p.both([create(), cmd("brush.set", radius=1), PEN, RENDER, view, cmd("view.pan", dx=3, dy=1),
                view, cmd("view.wheel", ticks=4), view, ctrl("navigator"), view, RENDER,
                cmd("view.wheel", ticks=-15), cmd("view.wheel", ticks=15), STATE])
    assert r[3] == r[4] == r[10] == r[11]
    assert r[5]["panX"] == 3 and r[5]["panY"] == 1
    assert pixel(r[6], 0, 0) == 49151 and pixel(r[6], 7, 7) == 32767
    assert r[7]["zoom"] == 200 and pixel(r[8], 11, 13) == 32767 and r[8] != r[6]
    assert r[12]["zoom"] == 25 and r[13]["zoom"] == 400 and r[14]["target"] == target(1)
    wheel = p.both([create(), cmd("view.wheel", ticks=1), cmd("view.wheel", ticks=-1), STATE])
    assert [v["zoom"] for v in wheel[1:3]] == [125, 100] and wheel[0] == wheel[3]
    r = p.both([create(), *[cmd("brush.set", radius=n) for n in [1, 2, 4, 6, 10, 18]],
                *[cmd("layer.opacity", opacity=n) for n in [16384, 32768, 49151, 65535]], STATE])
    assert [x["radius"] for x in r[1:7]] == [1, 2, 4, 6, 10, 18]
    assert r[-1]["layers"][1]["opacity"] == 65535 and r[-1]["target"] == target(4)

    panel = cmd("workspace.render", region=region(0, 0, 160, 110))
    r = p.both([create(), panel, key("next"), key("next"), key("activate"), panel, ctrl("brush"), panel,
                key("previous"), key("previous"), key("previous"), key("activate"), workspace_state,
                cmd("workspace.resize", width=8192, height=8192), panel, STATE],
               {11: "unavailable", 14: "work_limit"})
    assert r[4]["brush"]["tool"] == "eraser" and r[1] != r[5] and r[1] == r[7]
    assert len(r[1]["rgb24"]) == 160*110 and 0x65e4f5 in r[1]["rgb24"]
    assert r[10] == r[12] and r[10]["focus"] == "layers" and r[0] == r[15]


def pressure(command, **kw):
    return cmd("pressure.control", command=command, **kw)


def line(raw):
    return cmd("pressure.line", samples=[{"x": 3+i*6, "y": 8, "pressure": raw} for i in range(7)])


def calibration(p):
    start = pressure("start", device={"token": 47, "method": 9})
    accept = pressure("accept")
    stroke = packets(down(pressure=400), UP)
    preview = cmd("pressure.preview")
    r = p.both([create(), start, PEN, line(0), line(None), line(1024), accept, pressure("reset"),
                line(100), line(120), line(400), line(700), preview, RENDER, accept,
                stroke, RENDER, UNDO, pressure("start"), pressure("default"), pressure("cancel"), STATE,
                pressure("start", device={"token": 47, "method": 10}), pressure("fixed"), accept,
                stroke, start, pressure("cancel"), stroke, pressure("start"), pressure("default"), accept,
                stroke, preview], {2: "calibrating", 6: "no_candidate", 33: "not_calibrating"})
    assert r[1]["active"] and r[1]["device"] == {"token": 47, "method": 9}
    # A reported zero establishes that this device does have an axis.
    assert [r[i]["status"] for i in (3, 4, 5)] == ["zero_only", "missing", "endpoints_only"]
    assert p.both([create(), start, line(None)])[-1]["status"] == "unreported"
    assert r[8]["lines"] == r[9]["lines"] == 1 and r[9]["status"] == "low_range"
    assert r[11]["candidate"] == {"points": [100, 400, 700], "fixed": False}
    assert r[11]["status"] == "ready" and r[11]["current"]["points"] == [205, 512, 922]
    assert max(r[12]["adjusted"]) > max(r[12]["raw"]) > 0 and min(r[13]["gray16"]) == 65535
    assert r[14]["current"] == r[21]["pressure"]["current"] == r[11]["candidate"]
    assert pixel(r[16], 4, 6) == 32767 and r[15]["events"][0]["calibrated"] == 32768
    assert r[22]["current"]["points"] == [205, 512, 922] and r[24]["current"]["fixed"]
    assert [r[i]["events"][0]["calibrated"] for i in [25, 28, 32]] == [65535, 32768, 25600]
    excessive = cmd("pressure.line", samples=[dict(x=(i%2)*255, y=2, pressure=400) for i in range(40)])
    r = p.both([create(), start, line(100), STATE, preview, excessive, STATE, preview, line(400)],
               {5: "work_limit"})
    assert r[3:5] == r[6:8] and r[8]["lines"] == 2


def local_review(p):
    prepare = cmd("proposal.prepare", region=region(0, 0, 32, 16), ifTarget=target())
    dispatch = cmd("proposal.dispatch", request=1, consent=True)
    dab = {"x": 20, "y": 8, "radius": 2, "alpha": 32000}
    receive = cmd("proposal.receive", request=1, source=target(), dabs=[dab])
    compare = cmd("proposal.compare", request=1)
    accept = cmd("proposal.accept", request=1, ifTarget=target())
    reject = cmd("proposal.reject", request=1)
    cancel = cmd("proposal.cancel", request=1)

    r = p.both([create(), prepare, cmd("proposal.dispatch", request=1, consent=False),
                cmd("proposal.dispatch", request=2, consent=True), dispatch, dispatch, receive, receive,
                accept, compare, RENDER, accept, RENDER, STATE, accept, UNDO, RENDER, REDO, RENDER, STATE],
               {2: "consent_required", 3: "unknown_request", 5: "invalid_state", 7: "invalid_proposal",
                8: "review_required", 14: "stale_target"})
    assert r[1]["source"] == target() and not any(r[4]["alpha16"])
    assert r[9]["current"] and r[9]["original"] == r[10] == r[16]
    assert r[9]["proposed"] == r[12] == r[18] != r[10] and pixel(r[12], 20, 8) == 33535
    assert r[13]["target"] == target(1) and r[13]["undoDepth"] == 1
    assert [x["id"] for x in r[13]["layers"]] == [0, 1, 2]
    assert [x["id"] for x in r[19]["layers"]] == [0, 1, 3]
    assert r[19]["target"] == target(3) and r[19]["proposal"]["phase"] == "applied"

    # A synthetic reply can arrive during a dry contact. It cannot move ink or bypass review.
    start = packets(down(pressure=None))
    r = p.both([create(), prepare, dispatch, start, STATE, receive, STATE, compare, accept, cmd("pen.cancel"),
                compare, start, cmd("pen.cancel"), accept, compare, PEN, compare,
                cmd("proposal.accept", request=1, ifTarget=target(1)), reject, STATE, RENDER, UNDO, RENDER],
               {7: "busy", 8: "busy", 13: "review_required", 17: "stale_target"})
    assert r[4]["drawing"] and r[6]["drawing"] and r[6]["pointer"] == r[4]["pointer"]
    assert {**r[4], "proposal": r[6]["proposal"]} == r[6]
    assert r[10]["current"] and r[14]["current"] and not r[16]["current"]
    assert r[19]["undoDepth"] == 1 and len(r[19]["layers"]) == 2
    assert r[20] == r[16]["original"] and r[22] == r[10]["original"]
    r = p.both([create(), prepare, dispatch, cancel, receive, compare, accept, STATE, RENDER],
               {4: "unknown_request", 5: "unknown_request", 6: "unknown_request"})
    assert r[7]["proposal"]["phase"] == "cancelled" and r[7]["target"] == target()
    assert min(r[8]["gray16"]) == 65535

    r = p.both([create(), PEN, ADD, cmd("proposal.prepare", region=region(14, 4, 28, 14), ifTarget=target(2, 2)),
                dispatch, receive, cmd("proposal.receive", request=1, source=target(2, 2), dabs=[dict(dab, x=15)]),
                cmd("proposal.receive", request=1, source=target(2, 2), dabs=[dab]), compare, reject, STATE],
               {5: "invalid_proposal", 6: "invalid_proposal"})
    assert len(r[4]["alpha16"]) == 140 and not any(r[4]["alpha16"])
    assert r[8]["proposed"]["region"] == region(14, 4, 28, 14)
    assert r[10]["target"] == target(2, 2) and r[10]["undoDepth"] == 1


def workflow_checks(p):
    workspace(p)
    calibration(p)
    local_review(p)
