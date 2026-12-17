# SPDX-License-Identifier: Apache-2.0
from itertools import combinations
from harness import (cmd, create, packets, down, move, UP, CANCEL, PEN, ADD, STATE, UNDO, REDO,
                     RENDER, pixel, target)

SMALL = cmd("brush.set", radius=1, spacing=1)
LAST = cmd("pen.last")
STOP = cmd("pen.cancel")


def stamped(action, sequence, connection=7, contact_id=3, pointer=4294967295, **extra):
    return dict(action=action, pointer=pointer, stamp=dict(connection=connection, contact=contact_id,
                                                         sequence=sequence), source="pen", **extra)


def ink(kind, x=None, pressure=32768, pointer=0, contact=True):
    event = {"event": kind, "pointer": pointer}
    if x is not None:
        event["sample"] = dict(x=x, y=6, pressure=pressure, contact=contact)
    return event


def mapped(*samples):
    return cmd("pen.ink", samples=samples)


def stamps(p):
    start = stamped("down", 1, x=3, y=6, pressure=400, in_range=True, contact=True, pressure_expected=True)
    mid = stamped("update", 2, x=10, y=6, pressure=0)
    finish = stamped("up", 3)
    cut = dict(source="pen", action="disconnect", stamp={"connection": 7})
    wrong = dict(source="pen", action="disconnect", stamp={"connection": 6})
    stale = packets(stamped("down", 7, x=2, y=3, pressure=800))
    high = 2**64-1
    args = dict(connection=high, contact_id=high, pointer=0)
    good = packets(stamped("down", high-1, x=7, y=6, pressure=1024, **args), stamped("up", high, **args))
    r = p.both([create(132, 15), SMALL, PEN, RENDER, packets(start), STATE,
                packets(mid, mid), RENDER, packets(mid), packets(wrong), packets(cut), RENDER, STATE,
                stale, packets(finish), PEN, good, LAST, STATE, UNDO, RENDER, REDO, RENDER],
               {6: "packet_rejected", 9: "packet_rejected", 13: "packet_rejected",
                14: "packet_rejected", 15: "packet_rejected"})
    assert r[5]["pointer"] == 4294967295 and r[5]["drawing"]
    assert r[6]["path"] == "args.samples[1]"
    assert pixel(r[7], 3, 6) < pixel(r[3], 3, 6)
    assert r[8]["events"][0]["status"] == "zero"
    assert r[10]["events"][0]["status"] == "disconnected"
    assert r[10]["events"][0]["event"] == "cancel"
    assert r[3] == r[11] == r[20] and r[3] != r[22]
    assert r[12]["target"] == target(1) and r[18]["target"] == target(2)
    assert r[17]["batch"]["args"]["samples"] == list(good["args"]["samples"])

    # A discarded suffix cannot modify the filter's monotonic sequence or paint the prefix.
    move_point = stamped("update", 2, x=125, y=6, pressure=1000)
    r = p.both([create(132, 15), SMALL, packets(start), RENDER,
                packets(move_point, stamped("cancel", 2)), RENDER,
                packets(stamped("up", 4, contact_id=2)), packets(move_point, finish), RENDER, UNDO, RENDER],
               {4: "packet_rejected", 6: "packet_rejected"})
    assert r[3] == r[5] and pixel(r[3], 83, 6) == 65535 and pixel(r[8], 83, 6) < 65535
    assert min(r[10]["gray16"]) == 65535
    dry = dict(start, pressure=None)
    r = p.both([create(), packets(dry), STATE, packets(cut), STATE, UNDO],
               {5: "empty_history"})
    assert r[2]["drawing"] and r[2]["pointer"] == 4294967295
    assert r[3]["events"][0]["pointer"] == 4294967295 and not r[4]["drawing"]
    assert r[0] == r[4]


def partitions(p):
    sequence = [down(2, 6, None), move(4), move(10, 6, 0), move(16), move(20, 6, None),
                move(28), UP]
    expected = p.both([create(), SMALL, packets(*sequence), LAST, RENDER, STATE, UNDO, RENDER, REDO, RENDER])
    events = expected[2]["events"]
    assert [e["status"] for e in events] == ["missing", "accepted", "zero", "accepted",
                                             "missing", "accepted", "released"]
    assert [e["event"] for e in events] == ["begin", *["move"]*5, "end"]
    assert pixel(expected[4], 10, 6) == pixel(expected[4], 21, 6) == 65535
    assert pixel(expected[4], 16, 6) == 32767
    assert expected[4] == expected[9] and min(expected[7]["gray16"]) == 65535
    replay = p.both([create(), SMALL, expected[3]["batch"], RENDER, STATE])
    assert replay[3:] == expected[4:6]
    # Every possible partition of the same raw input, including after zero and absent pressure.
    for n in range(len(sequence)):
        for cuts in combinations(range(1, len(sequence)), n):
            batches = [packets(*sequence[i:j]) for i, j in zip((0, *cuts), (*cuts, len(sequence)))]
            r = p.both([create(), SMALL, *batches, RENDER, STATE])
            assert r[-2:] == expected[4:6], cuts
            assert [e for result in r[2:-2] for e in result["events"]] == events
            assert all(step["drawing"] and not step["committed"] for step in r[2:-3])
    joined = p.both([create(), SMALL, packets(down(), move(28), UP), RENDER])
    assert pixel(joined[-1], 10, 6) == pixel(joined[-1], 21, 6) == 32767

    # All normalized event fields and a final contact sample, including erasing.
    begin = ink("begin", 4)
    middle = ink("move", 12)
    end = ink("end", 28)
    r = p.both([create(), SMALL, mapped(begin, middle, end), RENDER, LAST,
                cmd("workspace.control", control="eraser"), mapped(begin, middle, ink("cancel")), RENDER,
                mapped(ink("begin", 4, 65535), ink("end")), RENDER, UNDO, RENDER,
                cmd("workspace.control", control="brush"), cmd("color.density", density=25),
                mapped(ink("begin", 4, 65535), ink("move", 18, 0), ink("end", 22, 0, contact=False)), STATE])
    assert r[3] == joined[-1] == r[7] == r[11]
    assert pixel(r[9], 4, 6) == 65535 and pixel(r[9], 13, 6) == 32767
    assert r[14]["events"][0]["sample"]["pressure"] == 16383 and r[15]["undoDepth"] == 2
    assert p.both([create(), SMALL, r[4]["batch"], RENDER])[-1] == r[3]


def gates(p):
    r = p.both([create(), LAST, STOP, packets(down(pressure=0)), STATE, UNDO, ADD,
                cmd("document.export"), cmd("brush.set", radius=9), mapped(ink("move", 10)),
                packets(move(pointer=2)), packets(dict(UP, source="mouse")), packets(UP),
                STATE, packets(down(), move(15, in_range=False, pressure=None)), RENDER,
                packets(down(), move(19, contact=False, pressure=None)), RENDER, STATE,
                packets(down(), move(30)), RENDER, STOP, RENDER, STATE],
               {1: "no_record", 2: "not_drawing", 5: "busy", 6: "busy", 7: "busy", 8: "busy",
                9: "busy", 10: "packet_rejected", 11: "packet_rejected"})
    assert r[4]["drawing"] and not r[4]["layers"][-1]["tiles"]
    assert r[0] == r[13] and not r[12]["committed"]
    assert r[14]["events"][-1]["event"] == "cancel" and min(r[15]["gray16"]) == 65535
    assert r[16]["committed"] and r[17] == r[22] != r[20] and r[18] == r[23]

    fixed = {"action": "down", "x": 6, "y": 6, "pressure_expected": False}
    mouse = [dict(action="down", x=6, y=6, source="mouse", contact=True, pointer=0),
             dict(action="update", x=14, y=6, source="mouse", pointer=0),
             dict(action="up", source="mouse", pointer=0)]
    r = p.both([create(), SMALL, packets(fixed, UP), RENDER, UNDO, packets(*mouse),
                RENDER, UNDO, packets(down(6, 6, 1), UP), RENDER,
                packets(down(6, 6, 0), UP), STATE])
    assert r[2]["events"][0]["status"] == r[5]["events"][0]["status"] == "fixed"
    assert pixel(r[3], 6, 6) == pixel(r[6], 12, 6) == 0
    assert pixel(r[9], 6, 6) == 65535-64 and not r[10]["committed"]
    assert r[11]["undoDepth"] == 1
    # 4096th slot is reserved for termination. A bad request leaves the contact usable.
    prefix = [down(pressure=0)] + [move(pressure=0)] * 1023
    updates = [move(pressure=0)] * 1024
    r = p.jsonl([create(), packets(*prefix), packets(*updates), packets(*updates), packets(*updates),
                 packets(*updates[:-1]), packets(UP), STATE], code=1)
    assert r[4]["error"]["code"] == "work_limit"
    assert r[5]["result"]["drawing"] and r[7] == dict(r[0], op="document.state")


def rejection(p):
    errors = [
        (packets(down(contact=False)), "invalid_packet"),
        (packets(down(in_range=False)), "invalid_packet"),
        (packets(down(pressure=0, contact=False)), "packet_rejected"),
        (packets(down(pressure=None, in_range=False)), "packet_rejected"),
        (packets(down(), move(source="touch")), "unsupported_value"),
        (packets(down(), move(source="promoted_mouse")), "unsupported_value"),
        (packets(down(), move(source="mouse")), "unsupported_field"),
        (packets(down(), dict(UP, contact=True)), "invalid_packet"),
        (packets(down(), UP, down()), "invalid_packet"),
        (packets(down(), dict(CANCEL, pressure=1)), "invalid_packet"),
        (packets(down(), {"action": "disconnect"}), "missing_field"),
        (packets(down(stamp={"connection": 1})), "invalid_stamp"),
        (packets(down(stamp={"connection": 1, "contact": 1, "sequence": 0})), "invalid_stamp"),
        (packets(down(), dict(action="update", x=7)), "missing_field"),
        (packets(down(x=-1)), "out_of_range"),
        (packets(down(x=32)), "out_of_range"),
        (packets(down(), dict(action="hover")), "unsupported_value"),
        (mapped(ink("move", 4)), "packet_rejected"),
        (mapped(ink("begin", 4), ink("move", 20, pointer=2)), "packet_rejected"),
        (mapped(ink("begin", 4, contact=False)), "invalid_packet"),
        (mapped(ink("begin", 4), ink("cancel", 20)), "unsupported_field")]
    for field in ["tilt", "tiltX", "tiltY", "rotation", "buttons", "time", "timestamp", "gesture",
                  "touch", "sourceDevice", "penMask", "historyCount", "tip", "serial", "key"]:
        errors.append((packets(down(), dict(move(), **{field: 1}), UP), "unsupported_field"))
    r = p.both([create()] + [c for c, _ in errors] + [STATE, RENDER, LAST],
               {**{i+1: e for i, (_, e) in enumerate(errors)}, len(errors)+3: "no_record"})
    assert r[0] == r[-3] and min(r[-2]["gray16"]) == 65535


def input_checks(p):
    stamps(p)
    partitions(p)
    gates(p)
    rejection(p)
