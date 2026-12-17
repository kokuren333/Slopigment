# SPDX-License-Identifier: Apache-2.0
"""Black-box routing checks, independent of the GUI tables and inventory."""
from harness import (cmd, create, down, packets, region, target, ADD, PEN, STATE, RENDER, UNDO, REDO)
from workflow_checks import ctrl, key, pressure


def check_bindings(items):
    rows = {r["id"]: r for r in items}
    assert len(rows) == len(items)

    def expect(source, operation, path="", value=None, access="bound"):
        row = rows.get(source)
        assert row and row["access"] == access, source
        assert row["bindings"] == [dict(source=source, operation=operation, path=path,
                                        value=value, effect="control")], source

    for name in ("preview.save", "preview.saveAs", "gui.Key.S"):
        expect(name, "project.save", access="partial")
    for name in ("preview.openFile", "gui.Key.O"):
        expect(name, "project.open", access="partial")
    expect("preview.png", "document.export", access="partial")
    expect("studio.stabilization", "brush.stabilization", "value")
    for action in "Menu Start Copy Stop Review Reject Accept".split():
        row = rows["preview.share" + action]
        assert row["access"] == "gui_only" and not row["bindings"]
    for action in ("Undo", "Redo"):
        expect("preview."+action.lower(), "history."+action.lower())
        expect("gui.Key."+("Z" if action == "Undo" else "Y"), "history."+action.lower())
    for name in "Next Previous Activate Escape Panels Brush Eraser Hand Picker TemporaryEraser Undo Redo".split():
        value = "temporary_eraser" if name == "TemporaryEraser" else name.lower()
        expect("desktop.Key."+name, "workspace.key", "key", value, "partial" if name == "Activate" else "bound")
    for name in "Canvas Brush Eraser Hand Picker Size Undo Redo Panels Color Navigator LeftHand Assistant".split():
        value = "left_hand" if name == "LeftHand" else name.lower()
        expect("desktop.Control."+name, "workspace.control", "control", value,
               "partial" if name == "Assistant" else "bound")
    for pct, opacity in [(25,16384),(50,32768),(75,49151),(100,65535)]:
        expect("preview.opacity"+str(pct), "layer.opacity", "opacity", opacity)
    for part, op in [("Eye", "visible"), ("Lock", "lock")]:
        for prefix in ("workbench.Local.", "ux.Part."):
            expect(prefix+part, "layer."+op, "layer")
    for name, ticks in [("ZoomOut",-1), ("ZoomIn",1)]:
        expect("workbench.Local."+name, "view.wheel", "ticks", ticks, "partial")
    panel = "aiworkspace.Command."
    creation = "Paint Retouch Background Canvas Document Composite Attach Remove1 Remove2 Remove3".split()
    image = {panel+name for name in (
        "Generate DocumentArea PlacementArea Transparent ImageStop ImageOriginal ImageComposite ImageReject ImageAccept"
    ).split()}
    commands = {i for i in rows if i.startswith(panel)}
    assert len(commands) == 42 and {panel+name for name in creation} <= commands
    commands -= {panel+name for name in creation}
    assert len(commands - image) == 23 and len(commands) == 32 and image <= commands
    for name in ("Stop", "Compare", "Reject", "Accept"):
        op = "proposal."+("cancel" if name == "Stop" else name.lower())
        expect(panel+name, op, "request", access="partial")
    for name in ("Text Consult Correct TextOnly Layer Center Model Effort Check Send Points Edit SelectArea "
                 "Generate DocumentArea PlacementArea Transparent ImageStop ImageReject ImageAccept").split():
        row = rows.get(panel+name)
        assert row and row["access"] == "unsupported" and not row["bindings"]
    for name in "Back Close Earlier Later Comment CancelArea ImageOriginal ImageComposite".split() + creation:
        row = rows.get(panel+name)
        assert row and row["access"] == "gui_only" and not row["bindings"]


def mutations(p):
    table, = p.both([cmd("catalog.coverage", kind="gui")])
    items = table["items"]
    check_bindings(items)
    # Valid operation names and valid schema values can still point to the
    # wrong action. Deliberately damage the observed contract in memory.
    changes = [
            ("preview.undo", {"operation": "history.redo"}),
            ("preview.save", {"operation": "document.export"}),
            ("preview.openFile", {"operation": "project.save"}),
            ("preview.png", {"operation": "project.save"}),
            ("studio.stabilization", {"operation": "brush.set"}),
            ("studio.stabilization", {"path": "radius"}),
            ("preview.shareAccept", "unsupported"),
            ("desktop.Key.Hand", {"value": "picker"}),
            ("workbench.Local.ZoomOut", {"value": 1}),
            ("preview.opacity50", {"value": 49151}),
            ("ux.Part.Eye", {"path": "visible"}),
            ("aiworkspace.Command.Accept", {"operation": "proposal.reject"}),
            ("aiworkspace.Command.Send", "gui_only"),
            ("aiworkspace.Command.Edit", "drop"),
            ("aiworkspace.Command.ImageAccept", "gui_only"),
            ("aiworkspace.Command.ImageOriginal", "unsupported"),
            ("aiworkspace.Command.Generate", "drop"),
            ("aiworkspace.Command.TextOnly", "duplicate"),
            ("aiworkspace.Command.Attach", "drop"),
            ("aiworkspace.Command.Composite", "bound")]
    assert len(changes) >= 20
    for source, change in changes:
        row = next(r for r in items if r["id"] == source)
        altered = [r for r in items if r is not row]
        if isinstance(change, dict):
            altered.append(dict(row, bindings=[dict(row["bindings"][0], **change)]))
        elif change == "duplicate":
            altered.extend([row, row])
        elif change != "drop":
            altered.append(dict(row, access=change))
        try:
            check_bindings(altered)
        except AssertionError:
            continue
        raise AssertionError(("accepted altered route", source, change))
    return len(changes)


def rows(p):
    for op, prop, old, new in [("visible","visible",True,False), ("lock","locked",False,True),
                               ("opacity","opacity",65535,0)]:
        def edit(layer, value=new, **args):
            return cmd("layer."+op, layer=layer, **{prop:value}, **args)

        errors = [(edit(v), "invalid_type") for v in [None, "1", True]]
        errors += [(edit(v), "out_of_range") for v in [0, -1, 2**64]]
        errors += [(edit(v), "invalid_state") for v in [3, 2**32+1, 2**64-1]]
        errors += [(edit(1, ifTarget=t), "stale_target") for t in [target(3,1), target(2,2)]]
        r = p.both([create(), PEN, ADD, UNDO, STATE, *[c for c,e in errors], edit(1,old), STATE, REDO],
                   {i+5:e for i,(_,e) in enumerate(errors)})
        assert r[4] == r[-2] and r[4]["target"] == target(3,2)
        assert not r[-3]["committed"] and r[-3]["damage"] is None and r[-3]["redoDepth"] == 1
        assert r[-1]["target"] == target(4,2)
        r = p.both([create(), PEN, ADD, RENDER, edit(1,ifTarget=target(2,2)), STATE, RENDER,
                    key("undo"), ctrl("undo"), UNDO, STATE, edit(1,old), key("undo"), edit(1),
                    REDO, STATE], {7:"unavailable", 8:"unavailable", 9:"invalid_state", 14:"empty_history"})
        assert r[4]["committed"] and r[4]["target"] == target(5,2)
        assert r[4]["damage"] == (None if op == "lock" else region(0,0,32,16))
        assert r[5] == r[10] and r[5]["undoLayer"] == 1 and r[5]["undoDepth"] == 1
        assert r[5]["layers"][1][prop] == new and r[5]["layers"][2][prop] == old
        assert min(r[3]["gray16"]) < 65535
        if op == "lock":
            assert r[6] == r[3]
        else:
            assert min(r[6]["gray16"]) == 65535
        assert r[12]["target"] == target(9,2) and r[13]["target"] == target(12,2)
        assert r[-1]["undoDepth"] == r[-1]["redoDepth"] == 0
        # Focus skips disabled Undo in both directions. The same document
        # becomes undoable without selecting its history layer.
        r = p.both([create(), PEN, ADD, edit(1), ctrl("size"), key("next"), key("previous"),
                    edit(1,old), key("next"), key("activate"), STATE])
        assert not next(i for i in r[4]["items"] if i["control"] == "undo")["enabled"]
        assert [r[i]["focus"] for i in (4,5,6,8)] == ["size","panels","size","undo"]
        assert r[-1]["target"] == target(9,2) and r[-1]["redoDepth"] == 1
        r = p.both([create(), PEN, ADD, edit(2), key("undo"), STATE, ctrl("redo"), STATE])
        assert r[5]["target"] == target(4,2) and r[5]["redoDepth"] == 1
        assert r[7]["target"] == target(5,2) and r[7]["undoLayer"] == 1
        assert r[5]["layers"][2][prop] == r[7]["layers"][2][prop] == new
        r = p.both([create(), ADD, STATE, packets(down()), edit(1), cmd("pen.cancel"),
                    pressure("start"), edit(1), pressure("cancel"), STATE],
                   {4:"busy", 7:"calibrating"})
        assert r[2] == r[-1]


def keyboard(p):
    bad = [(key(s,False), "unsupported_value") for s in
           "next previous activate escape panels brush eraser undo redo".split()]
    bad += [(key(s,False), "unavailable") for s in ("hand","picker","temporary_eraser")]
    bad += [(key(s), "unsupported_value") for s in ("send","accept","Z","ctrl+z","compare","reject","recover")]
    bad += [(cmd("workspace.key", key="undo", **{s:True}), "unsupported_field") for s in ("ctrl","shift","repeat")]
    bad += [(cmd("catalog.coverage", access="unbound"), "unsupported_value")]
    r = p.both([create(), PEN, STATE, *[c for c,e in bad], STATE], {i+3:e for i,(_,e) in enumerate(bad)})
    assert r[2] == r[-1] and r[-1]["undoDepth"] == 1
    ws = cmd("workspace.state")
    r = p.both([create(), ctrl("assistant"), key("next"), key("activate"), key("hand"), ws,
                key("next"), key("activate"), ws, key("escape"), STATE],
               {3:"unavailable", 4:"unavailable", 7:"unavailable"})
    assert r[2] == r[5] and r[2]["focus"] == "prompt"
    assert r[6] == r[8] and r[6]["focus"] == "results"
    assert r[9]["focus"] == "canvas" and r[0] == r[10]
    r = p.both([create(), key("eraser"), key("hand"), key("hand"), key("picker",False), ws,
                key("hand",False), key("brush"), key("temporary_eraser"), packets(down()),
                key("undo"), key("temporary_eraser",False), cmd("pen.cancel"),
                ws, key("temporary_eraser",False), STATE],
               {3:"unavailable", 4:"unavailable", 10:"busy", 11:"busy", 14:"unavailable"})
    assert r[2] == r[5] and r[5]["brush"]["tool"] == "hand"
    assert r[6]["brush"]["tool"] == r[8]["brush"]["tool"] == "eraser"
    # pen.cancel releases a temporary tool as part of losing capture.
    assert r[13]["brush"]["tool"] == "brush" and r[0] == r[15]


def route_checks(p):
    refused = mutations(p)
    rows(p)
    keyboard(p)
    print(f"{refused} altered contracts refused. Layer identity, history, key edges and focus checked on CLI and MCP.")
