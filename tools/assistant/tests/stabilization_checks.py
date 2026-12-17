# SPDX-License-Identifier: Apache-2.0
"""Exercise the real stdio products, including interrupted stroke replay."""
from pathlib import Path

from harness import (CANCEL, REDO, RENDER, STATE, UNDO, UP, cmd, create, decode,
                     down, initialize, move, packets, pixel, target, tool, validate)
from input_checks import LAST, SMALL, STOP, mapped, stamped

ID = "brush.stabilization"


def strength(value, **extra):
    return cmd(ID, value=value, **extra)


def contract(p):
    catalogue = Path(__file__).resolve().parents[3] / "product/panels/brush/operations.json"
    panel = decode(catalogue.read_bytes())
    item, = [row for row in panel["operations"] if row["id"] == ID]
    integration = item["integration"]
    assert all(integration[k] is True for k in ("cli", "mcpList", "mcpCall"))
    assert integration["access"] == "bound" and integration["operation"] == ID
    assert integration["guiSource"] == "studio.stabilization"
    assert integration["argument"] == "value" and integration["ifTarget"] == "expected"
    spec = p.one("describe", ID)
    mcp = p.tools()[ID]
    assert spec["version"] == panel["version"] == 1
    assert spec["bindings"] == [dict(source=integration["guiSource"], path="value",
                                     value=None, effect="control")]
    schema = spec["inputSchema"]
    assert schema == mcp["inputSchema"] and not schema["additionalProperties"]
    assert schema["required"] == item["required"] == ["value"]
    assert set(schema["properties"]) == {"value", "ifTarget"}
    rule = panel["types"][item["args"]]["value"]
    assert rule == dict(type="integer", minimum=0, maximum=100, unit="%")
    for key in ("type", "minimum", "maximum"):
        assert schema["properties"]["value"][key] == rule[key]
        assert mcp["outputSchema"]["properties"]["stabilization"][key] == rule[key]
    errors = [(cmd(ID), "missing_field"), (strength(True), "invalid_type"),
              (strength("60"), "invalid_type"), (strength(None), "invalid_type"),
              (strength(-1), "out_of_range"), (strength(101), "out_of_range"),
              (strength(1, path="unused"), "unsupported_field"),
              (strength(1, ifTarget=target(1)), "stale_target"),
              (strength(1, ifTarget=target(layer=2)), "stale_target"),
              (strength(1, ifTarget=dict(target(), document=2)), "stale_target")]
    source = integration["guiSource"]
    assert p.jsonl([cmd(source, value=99)], code=1)[0]["error"]["code"] == "unknown_operation"
    assert p.mcp(initialize()+[tool(1, source, value=99)])[-1]["error"]["code"] == -32602
    bad = {i: code for i, (_, code) in enumerate(errors, 2)}
    r = p.both([strength(32), create(), *[c for c, _ in errors], STATE, strength(100, ifTarget=target()),
                STATE, cmd("workspace.state"), strength(0), STATE], {0: "no_document", **bad})
    assert r[1] == r[-6] == r[-1] and r[1]["brush"]["stabilization"] == item["initial"] == 0
    assert r[-5] == r[-4]["brush"] == r[-3]["brush"] == dict(r[-2], stabilization=100)
    assert r[-4] == dict(r[1], brush=r[-5])
    validate(r[-5], spec["outputSchema"])


def interruptions(p):
    start = [create(), SMALL, strength(100)]
    raw = [down(2, 5), move(4, 7, 1024), move(6, 4, 600), UP]
    r = p.both([*start, packets(*raw), LAST, STATE, RENDER, UNDO, strength(0), STATE, REDO, RENDER])
    result, last, state, drawing = r[3:7]
    assert result["committed"] and state["target"] == target(1)
    assert last["batch"] == dict(cmd("pen.samples", samples=raw), version=1)
    assert r[-3]["redoDepth"] == 1 and r[-3]["target"] == target(2) and r[-1] == drawing
    events = result["events"]
    assert [(e["sample"]["x"], e["sample"]["y"]) for e in events[:3]] == [(2, 5), (3, 6), (4, 5)]
    assert events[-1]["tail"] == dict(x=6, y=4, pressure=events[2]["calibrated"], contact=True)
    assert pixel(drawing, 6, 4) < 65535
    validate(result, p.tools()["pen.samples"]["outputSchema"])
    assert p.both([*start, last["batch"], RENDER])[-1] == drawing
    plain = p.both([create(), SMALL, last["batch"], RENDER])
    assert plain[-1] != drawing and all("tail" not in e for e in plain[-2]["events"])
    # A valid move followed by a wrong owner must consume no position or
    # smoothing history. Keep the preceding pen.last and allow exact retry.
    split = p.both([*start, packets(*raw[:2]), LAST, strength(10),
                    packets(raw[2], move(pointer=17)), LAST, packets(raw[2]), packets(UP), STATE, RENDER],
                   {5: "busy", 6: "packet_rejected"})
    assert split[4] == split[7] and split[-2:] == [state, drawing]
    assert [e for i in (3, 8, 9) for e in split[i]["events"]] == events

    # Replaying the issued mapped events (including the old tip before up)
    # bypasses positional correction, even with a nonzero strength.
    points = []
    for event in events:
        if "tail" in event:
            points.append(dict(event="move", pointer=event["pointer"], sample=event["tail"]))
        points.append({k: event[k] for k in ("event", "pointer", "sample")})
    replay = p.both([*start, mapped(*points), RENDER])
    assert replay[-1] == drawing and all("tail" not in e for e in replay[-2]["events"])

    for stop in (STOP, packets(CANCEL)):
        r = p.both([*start, packets(down(pressure=0)), strength(0), stop, STATE,
                    packets(*raw[:-1]), stop, STATE, RENDER, packets(*raw), RENDER],
                   {4: "busy"})
        assert r[6] == r[9] and not r[6]["undoDepth"] and r[6]["brush"]["stabilization"] == 100
        assert set(r[10]["gray16"]) == {65535} and r[-1] == drawing
    for gap in (move(10, 4, 0), move(10, 4, None), move(32, 4, 900)):
        r = p.both([*start, packets(*raw[:3], gap, move(23, 4, 900), UP), RENDER])
        assert r[-2]["events"][3]["tail"] == events[-1]["tail"]
        assert r[-2]["events"][4]["sample"]["x"] == 23
        assert pixel(r[-1], 6, 4) < 65535 and pixel(r[-1], 23, 4) < 65535
        assert all(pixel(r[-1], x, 4) == 65535 for x in range(9, 21))

    # A disconnected device must cancel its uncommitted paint. Neither
    # the delayed tip nor an old sequence can leak into the next device.
    def contact(connection):
        return [stamped("down", 1, connection, x=2, y=5, pressure=512),
                stamped("update", 2, connection, x=4, y=7, pressure=1024),
                stamped("update", 3, connection, x=6, y=4, pressure=600)]

    cut = dict(source="pen", action="disconnect", stamp={"connection": 7})
    invalid = stamped("update", 4, x=12, y=4, pressure=800)
    r = p.both([*start, packets(*contact(7)), RENDER, packets(invalid, invalid), RENDER,
                packets(cut), STATE, RENDER, packets(*contact(7)),
                packets(*contact(8), stamped("up", 4, 8)), RENDER, STATE],
               {5: "packet_rejected", 10: "packet_rejected"})
    assert r[4] == r[6] and r[4] != r[9] and set(r[9]["gray16"]) == {65535}
    cancel, = r[7]["events"]
    assert cancel["status"] == "disconnected" and cancel["event"] == "cancel" and "tail" not in cancel
    assert not r[8]["drawing"] and not r[8]["undoDepth"] and r[8]["target"] == target()
    assert r[11]["events"][-1]["tail"] == events[-1]["tail"] and r[12] == drawing and r[13] == state


def lifecycle(p):
    start = [create(), SMALL, strength(72)]
    r = p.both([*start, cmd("pressure.control", command="start"), strength(0),
                cmd("pressure.control", command="cancel"), STATE, cmd("project.save", projectId=71),
                cmd("project.open", ifTarget=target(), savedTarget=target(), replace=True), STATE,
                strength(0, ifTarget=target()), STATE, cmd("project.save")],
               {4: "calibrating", 10: "stale_target"})
    assert r[6]["brush"] == r[9]["brush"] == r[2] and r[9] == r[11]
    assert r[9]["target"] == dict(target(), document=2) and r[7]["data"] == r[-1]["data"]
    fresh = p.both([cmd("project.open", data=r[-1]["data"]), STATE])
    assert fresh[1]["brush"]["stabilization"] == 0

    # Fixed mouse pressure, same path for the eraser, all one history item.
    mouse = packets(*[dict(action=a, source="mouse", x=x, y=y) for a, x, y in
                      (("down", 5, 5), ("update", 7, 8), ("update", 9, 4), ("up", 9, 4))])
    r = p.both([*start, mouse, RENDER, cmd("workspace.control", control="eraser"),
                mouse, RENDER, UNDO, RENDER])
    assert r[3]["events"] == r[6]["events"] and r[3]["events"][-1]["tail"]["pressure"] == 65535
    # A second pass with the eraser clears fully covered centres. Soft
    # edge pixels retain fractional coverage and cannot darken.
    assert r[4] == r[9] and pixel(r[4], 9, 4) == 0 and pixel(r[7], 9, 4) == 65535
    assert all(a <= b for a, b in zip(r[4]["gray16"], r[7]["gray16"]))

    # Seven 2049-square brush samples fit the work budget. The additional
    # endpoint crosses it, so the whole batch must fail before any drawing.
    line = [down(2, 6), *[move(x, 6) for x in range(4, 16, 2)], UP]
    r = p.both([create(), cmd("brush.set", radius=1024, spacing=1024), strength(100), STATE,
                packets(*line), STATE, LAST, RENDER, strength(0), packets(*line), RENDER],
               {4: "work_limit", 6: "no_record"})
    assert r[3] == r[5] and set(r[7]["gray16"]) == {65535}
    assert r[9]["committed"] and min(r[-1]["gray16"]) < 65535


def stabilization_checks(p):
    contract(p)
    interruptions(p)
    lifecycle(p)
