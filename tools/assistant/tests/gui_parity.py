# SPDX-License-Identifier: Apache-2.0
"""Compare live GUI observations against independent offline CLI and MCP calls."""
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))
from harness import (Product, cmd, create, decode, packets, down, move, region, target,
                     ADD, STATE, UP, RENDER, UNDO, REDO)
from workflow_checks import key, ctrl
from project_checks import b64, payload


def contract(p, lines):
    table, = p.both([cmd("catalog.coverage")])
    assert table == p.one("coverage")
    rows = {r["id"]: r for r in table["items"] if r["kind"] in ("gui", "native")}
    visited = set()
    for line in lines:
        source, access, op, path, encoded = line.split("\t")
        assert source not in visited, source
        visited.add(source)
        row = rows[source]
        assert row["access"] == access
        if op:
            assert access in ("bound", "partial")
            assert row["bindings"] == [dict(operation=op, source=source, path=path,
                                            value=decode(encoded), effect="control")], source
        else:
            assert not row["bindings"] and row["gap"] and row["status"] == "unbound"
    image = {"aiworkspace.Command."+name for name in (
        "Generate DocumentArea PlacementArea Transparent ImageStop ImageOriginal ImageComposite ImageReject ImageAccept"
    ).split()}
    sharing = {"preview.share" + name for name in "Menu Start Copy Stop Review Reject Accept".split()}
    files = {"preview." + name for name in "save saveAs importFile switchDocument".split()}
    mcp = {"preview.mcpMenu", "preview.mcpView", "preview.mcpPropose"}
    creation = {"aiworkspace.Command."+name for name in
                "Paint Retouch Background Canvas Document Composite Attach Remove1 Remove2 Remove3".split()}
    width = "workbench.Local.PressureWidth"
    assert width in visited and rows[width]["access"] == "unsupported"
    connected = visited - creation - {width}
    previous = connected - mcp
    added = image | sharing | files | {"studio.stabilization"}
    assert len(added) == 21 and added <= previous and len(previous - added) == 227
    assert len(previous) == 248 and mcp <= connected
    assert len(connected) == 251 and len(creation) == 10 and creation <= visited
    assert visited == rows.keys() and len(visited) == 262


def brush_samples(p, lines):
    rows = [list(map(int, row.split())) for row in lines]
    assert [row[0] for row in rows] == [2,4,8,12,20,36]
    mapping = {item["source"]: item for item in p.one("describe","brush.set")["bindings"]}
    for size, *pixels in rows:
        binding = mapping["preview.size" + str(size)]
        assert binding["path"] == "radius" and binding["value"] == size//2
        results = p.both([create(41,41),cmd("brush.set",radius=binding["value"]),
                          packets(down(20,20,1024),UP),RENDER,UNDO,RENDER,REDO,RENDER])
        assert len(pixels) == 1681 and pixels[840] < 65535
        assert results[3]["gray16"] == pixels == results[7]["gray16"], size
        assert results[5]["gray16"] == [65535]*1681


def stabilization(p, lines):
    rows = [list(map(int, line.split())) for line in lines]
    assert [row[0] for row in rows] == [0, 50, 100]
    assert len({tuple(row[1:]) for row in rows}) == 3
    stroke = [down(3, 8), *[move(5+2*i, 5 if i%2 else 10,
               0 if i==6 else 1024 if i==11 else 600) for i in range(12)], UP]
    for strength, *pixels in rows:
        start = [create(32, 16), cmd("brush.set", radius=1), cmd("brush.stabilization", value=strength)]
        whole = p.both([*start, packets(*stroke), STATE, RENDER, UNDO, RENDER, REDO, RENDER])
        split = p.both([*start, *[packets(point) for point in stroke], STATE, RENDER])
        assert whole[4:6] == split[-2:]
        assert whole[4]["brush"]["stabilization"] == strength and whole[4]["undoDepth"] == 1
        assert len(pixels) == 32*16 and pixels[5*32+27] == 0
        assert whole[5]["gray16"] == pixels == whole[-1]["gray16"], strength
        assert whole[7]["gray16"] == [65535]*(32*16)


def workflow(p, lines):
    cx, cy = map(int, lines[0].split())
    seen = {}
    for line in lines[1:]:
        tag, *numbers = line.split()
        assert tag not in seen
        seen[tag] = list(map(int, numbers))
    selection = region(*seen.pop("region"))
    alpha, preview = seen.pop("alpha"), seen.pop("preview")
    steps, failures, observations = [], {}, {}
    read = cmd("document.render", region=region(cx-8,cy-8,cx+9,cy+9))

    def observe(name, *actions):
        steps.extend(actions)
        observations[name] = len(steps)
        steps.extend([STATE, read])

    def refuse(action, error):
        failures[len(steps)] = error
        steps.append(action)

    observe("initial", create(1920,1080))
    observe("eraser", key("eraser"))
    observe("held", key("hand"))
    observe("released", key("hand",False))
    observe("stroke", key("brush"), cmd("brush.set",radius=2), packets(down(cx,cy,512),UP))
    observe("add", ADD)
    observe("hidden", cmd("layer.visible",layer=1,visible=False,ifTarget=target(2,2)))
    refuse(UNDO,"invalid_state")
    observe("hidden_undo")
    observe("locked", cmd("layer.visible",layer=1,visible=True), cmd("layer.lock",layer=1,locked=True))
    refuse(key("undo"),"unavailable")
    observe("locked_undo")
    observe("selected", cmd("layer.lock",layer=1,locked=False), cmd("layer.select",layer=1))
    for percent, opacity in [(25,16384),(50,32768),(75,49151),(100,65535)]:
        observe("opacity"+str(percent), cmd("layer.opacity",opacity=opacity))
    observe("key_undo", cmd("layer.select",layer=2), key("undo"))
    observe("shift_redo", key("redo"))
    steps.append(packets(down(cx,cy,0,pointer=11)))
    refuse(ADD,"busy")
    refuse(UNDO,"busy")
    steps.append(packets(move(cx,cy,700,pointer=11)))
    refuse(packets(dict(action="cancel",pointer=12)),"packet_rejected")
    refuse(key("eraser"),"busy")
    observe("drawing")
    observe("cancelled", cmd("pen.cancel"))
    dot = packets(down(cx,cy,1024),UP)
    observe("second", cmd("color.density",density=50), dot)
    observe("erased", key("eraser"), dot)
    observe("toolbar_undo", ctrl("undo"))
    observe("menu_redo", REDO)
    source = target(26,2)
    steps += [key("brush"), cmd("proposal.prepare",region=selection,ifTarget=source)]
    sent = len(steps)
    steps += [cmd("proposal.dispatch",request=1,consent=True),
              cmd("proposal.receive",request=1,source=source,
                  dabs=[dict(x=cx+4,y=cy,radius=2,alpha=46000)])]
    accept = cmd("proposal.accept",request=1,ifTarget=source)
    refuse(accept,"review_required")
    observe("unreviewed")
    comparison = len(steps)
    observe("reviewed", cmd("proposal.compare",request=1))
    observe("adopted", accept)
    observe("adopt_undo", UNDO)
    observe("adopt_redo", key("redo"))
    observe("tracks", cmd("brush.set",radius=32), cmd("color.density",density=1), cmd("layer.opacity",opacity=0))
    observe("pale", cmd("layer.opacity",opacity=65535), dot)
    observe("pale_undo", key("undo"))

    results = p.both(steps, failures)
    assert list(seen) == list(observations)
    assert results[sent]["alpha16"] == alpha and any(alpha)
    tools = {"brush":1, "eraser":2, "hand":3, "picker":4}
    for name, i in observations.items():
        state, render = results[i:i+2]
        t, b = state["target"], state["brush"]
        layers = state["layers"][1:]
        expected = [t["document"],t["revision"],t["layer"],state["undoDepth"],state["redoDepth"],
                    state["undoLayer"] or 0,int(state["drawing"]),tools[b["tool"]],
                    2*b["radius"],b["density"],len(layers)]
        for row in layers:
            expected += [row["id"],int(row["visible"]),int(row["locked"]),row["opacity"]]
        actual = seen[name]
        assert actual[:-289] == expected, (name,actual[:-289],expected)
        assert actual[-289:] == render["gray16"], name

    proposed = results[comparison]["proposed"]
    width, bounds = proposed["width"], proposed["region"]
    roi = [proposed["gray16"][(y-bounds["top"])*width+x-bounds["left"]]
           for y in range(cy-8,cy+9) for x in range(cx-8,cx+9)]
    assert preview == [(g+128)//257 for g in roi]
    assert roi == seen["adopted"][-289:] == seen["adopt_redo"][-289:]
    assert roi != seen["pale"][-289:] and roi == seen["pale_undo"][-289:]
    assert roi != seen["unreviewed"][-289:] == seen["reviewed"][-289:] == seen["adopt_undo"][-289:]
    assert [seen[name][-145] for name in ("stroke","hidden","opacity50","second","erased")] == [
        32767,65535,49151,16384,32767]
    print(len(observations), "states,", len(alpha), "selected-layer samples,", len(steps), "calls per transport")


def project_roundtrip(p, gui):
    source = p.both([create(65,65), packets(down(4,7,512),UP), ADD,
                     cmd("layer.visible",layer=1,visible=False), cmd("layer.lock",layer=1,locked=True),
                     cmd("project.save",projectId=71)])[-1]
    x, y, data = subprocess.check_output([gui, "--project"], input=payload(source).hex()+"\n",
                                        text=True, cwd=p.cwd, timeout=40).split()
    reopened = cmd("project.open", data=source["data"])
    r = p.both([reopened, packets(down(int(x),int(y),437),UP), UNDO, REDO, cmd("project.save")])
    assert payload(r[-1]).hex() == data
    imported = p.both([cmd("project.open",data=b64(bytes.fromhex(data))), STATE, cmd("project.save")])
    assert imported[1]["layers"][1]["locked"] and not imported[1]["layers"][1]["visible"]
    assert payload(imported[-1]).hex() == data


def color_roundtrip(p, gui):
    x, y, edited, start, png, *samples = subprocess.check_output(
        [gui, "--project-color"], text=True, cwd=p.cwd, timeout=40).split()
    source = bytes.fromhex(start)
    assert source[:8] == bytes.fromhex("534c504a03000301")
    first = cmd("project.open", data=b64(source))
    save = cmd("project.save")
    r = p.both([first, STATE, RENDER, save, packets(down(int(x), int(y), 437), UP),
                STATE, RENDER, UNDO, RENDER, save, REDO, RENDER, save, cmd("document.export")])
    assert r[0]["target"] == target(0, 2) and r[0]["projectId"] == 71
    paper, ink, color = r[1]["layers"]
    assert paper["paper"] and ink["id"] == 1 and ink["locked"] and not ink["color"]
    assert color["id"] == 2 and color["color"] and color["opacity"] == 53515 and color["visible"]
    assert r[5]["undoDepth"] == 1 and r[5]["layers"] == r[1]["layers"]
    assert r[2] == r[8] and r[6] == r[11] and r[2] != r[6]
    assert "gray16" not in r[6] and r[6]["rgba16"] == list(map(int, samples))
    assert payload(r[3], 3) == payload(r[9], 3) == source
    assert payload(r[12], 3).hex() == edited and r[13]["data"] == b64(bytes.fromhex(png))
    data = cmd("project.open", data=r[12]["data"])
    fresh = p.both([data, STATE, RENDER, save, cmd("view.render", width=41, height=33)])
    assert fresh[1] == r[1] and fresh[2] == fresh[4] == r[6] and payload(fresh[3], 3).hex() == edited


gui, binary, build = sys.argv[1:]
with tempfile.TemporaryDirectory(dir=build) as td:
    product = Product(binary, td)
    project_roundtrip(product, gui)
    color_roundtrip(product, gui)
    for mode, check in [("--routes",contract), ("--samples",brush_samples),
                        ("--stabilization",stabilization), ("--workflow",workflow)]:
        lines = subprocess.check_output([gui, mode], text=True, cwd=product.cwd, timeout=40)
        check(product, lines.splitlines())
