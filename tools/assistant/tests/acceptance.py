# SPDX-License-Identifier: Apache-2.0
"""CTest entry point. -I -B -S keeps the test independent of user Python settings."""
from pathlib import Path
import sys
import tempfile
import re

sys.path.insert(0, str(Path(__file__).resolve().parent))
from harness import (Product, EXPECTED, PROTOCOL, URI, validate, decode, encode, lines, decode_png,
                     cmd, create, target, region, pixel, rpc, tool, initialize, packets, down, move,
                     ADD, PEN, UP, STATE, RENDER, UNDO, REDO)


def executable(p):
    help_text = p.run("--help")
    assert help_text == p.run()
    assert "始め方" in help_text and "--jsonl" in help_text and "--mcp" in help_text
    assert "外部 AI" in help_text and URI in help_text and "筆圧" in help_text
    ids = re.findall(r"^  ([a-z]+\.[a-z]+)  ", help_text, re.M)
    assert len(ids) == len(EXPECTED) and set(ids) == EXPECTED
    cap = p.one("--capabilities")
    assert p.one("capabilities", "--json") == cap
    assert cap["offline"] and not cap["hardwareTested"]
    assert {op["id"] for op in cap["operations"]} == EXPECTED
    assert all(op["implemented"] is True for op in cap["operations"])
    assert p.one("guide")["text"] in help_text.replace("\r\n", "\n")
    assert "pen.samples" in {op["id"] for op in p.one("search", "筆圧")["operations"]}
    assert p.one("search", "PEN.SAMPlES")["total"] == 1
    assert p.one("search", "stamp")["total"] >= 1
    assert p.one("search", "架空の未実装操作")["total"] == 0
    desc = p.one("describe", "layer.opacity")
    assert desc["id"] == "layer.opacity" and desc["version"] == 1
    assert desc["inputSchema"]["properties"]["opacity"]["maximum"] == 65535
    offset, found = 0, []
    while offset is not None:
        page = p.one("call", "catalog.search", encode(dict(limit=3, offset=offset)).decode())
        found.extend(x["id"] for x in page["operations"])
        assert page["next"] is None or page["next"] > offset
        offset = page["next"]
    assert set(found) == EXPECTED and len(found) == len(EXPECTED)
    assert p.one("catalog.search", '{"group":"layer"}')["total"] == 5
    assert decode(p.run("call", "document.state", code=1))["error"]["code"] == "no_document"
    assert decode(p.run("unknown.operation", code=1))["error"]["code"] == "unknown_operation"
    assert decode(p.run("describe", "unknown.operation", code=1))["error"]["code"] == "unknown_operation"
    assert decode(p.run("call", "document.create", "{", code=2))["error"]["code"] == "invalid_json"
    assert decode(p.run("call", "document.create", "{}", "ignored", code=2))["error"]["code"] == "usage"


def cli(p):
    prep = [create(41, 16), ADD, cmd("brush.set", radius=1), RENDER]
    paint = packets(down(3, 3, 512), move(19, 3, 512), UP, ifTarget=target(1, 2))
    r = p.both(prep + [paint, STATE, RENDER, UNDO, STATE, RENDER, REDO, RENDER,
                       cmd("document.export"), cmd("document.render", region=region(3, 3, 9, 5)),
                       cmd("color.pick", x=10, y=3), cmd("layer.visible", visible=False),
                       RENDER, UNDO, cmd("layer.visible", visible=True), cmd("layer.opacity", opacity=32768),
                       RENDER, cmd("layer.lock", locked=True), paint, PEN, UNDO, STATE,
                       cmd("layer.lock", locked=False), cmd("layer.select", layer=1), STATE, UNDO,
                       RENDER, REDO, RENDER, cmd("document.export", region=region(4, 2, 7, 5))],
               {17: "invalid_state", 22: "stale_target", 23: "invalid_state", 24: "invalid_state"})
    assert r[0]["target"] == target() and r[1]["target"] == target(1, 2)
    assert r[1]["undoDepth"] == 0 and r[4]["committed"] and r[4]["undoDepth"] == 1
    assert r[5]["target"] == target(2, 2) and r[5]["undoLayer"] == 2
    assert [l["tiles"] for l in r[5]["layers"]] == [0, 0, 1]
    assert set(r[3]["gray16"]) == {65535} and r[3] == r[9] == r[16] == r[30]
    assert r[6] == r[11] and [pixel(r[6], x, 3) for x in range(3, 20)] == [32767] * 17
    assert r[8]["target"] == target(3, 2) and r[8]["redoDepth"] == 1
    assert r[8]["layers"][-1]["tiles"] == 0
    assert r[10]["target"] == target(4, 2)
    assert decode_png(r[12]) == bytes((g+128)//257 for g in r[6]["gray16"])
    assert r[13]["gray16"] == [pixel(r[6], x, y) for y in (3, 4) for x in range(3, 9)]
    assert r[14] == {"gray": 32767, "density": 50}
    assert pixel(r[20], 9, 3) == 49151 and r[25]["undoDepth"] == 1 and r[25]["layers"][-1]["locked"]
    assert r[28]["target"]["layer"] == 1 and r[28]["undoLayer"] == 2
    assert r[20] == r[32] and r[29]["target"]["layer"] == r[31]["target"]["layer"] == 1
    assert decode_png(r[33]) == bytes((pixel(r[32], x, y)+128)//257 for y in range(2, 5) for x in range(4, 7))

    # Revision checks are complete, even when two documents have equal dimensions.
    r = p.both([create(), create(), UNDO, REDO, cmd("layer.select", layer=0), cmd("layer.select", layer=9),
                cmd("layer.create", ifTarget=target(1)),
                cmd("layer.create", ifTarget=target(layer=2)),
                cmd("layer.create", ifTarget=dict(target(), document=2)), STATE,
                PEN, UNDO, cmd("layer.opacity", opacity=0), PEN, REDO, STATE,
                cmd("layer.opacity", opacity=65535), PEN, STATE],
               {1: "document_exists", 2: "empty_history", 3: "empty_history", 4: "out_of_range",
                5: "invalid_state", 6: "stale_target", 7: "stale_target", 8: "stale_target",
                13: "invalid_state", 14: "empty_history"})
    assert r[0] == r[9] and r[15]["redoDepth"] == 0 and r[18]["undoDepth"] == 1

    # PNG across >1 stored DEFLATE block and the final partial block.
    export, = p.jsonl([create(400, 180), PEN, cmd("document.export")])[-1:]
    png = decode_png(export["result"])
    assert len(png) == 72000 and png[-1] == 255 and png[6*400+4] == 127


def mcp(p):
    records = [rpc("tools/list", 1), *initialize(), rpc("ping", "ping"),
               rpc("resources/list", 3), rpc("resources/read", 4, {"uri": URI}),
               rpc("resources/read", 5, {"uri": "file:///not-a-resource"}),
               rpc("resources/templates/list", 6), rpc("tools/list", 7, {"cursor": "missing"}),
               rpc("unknown/request", 8), tool(9, "not.registered"),
               rpc("tools/call", 10, {"name": "document.create", "arguments": []}),
               tool(None, "document.create", width=8, height=8),
               tool(11, "document.state"), tool(12, "document.create", width=8, height=8),
               tool(None, "layer.create"), rpc("notifications/cancelled", None, {"requestId": 12}),
               tool("状態", "document.state"), rpc("initialize", 14), rpc("ping", 0)]
    results = p.mcp(records)
    assert [x["id"] for x in results] == [1, "start", "ping", 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, "状態", 14, 0]
    by_id = {r["id"]: r for r in results}
    hello = by_id["start"]["result"]
    assert hello["protocolVersion"] == PROTOCOL
    assert set(hello["capabilities"]) == {"tools", "resources"}
    assert by_id["ping"]["result"] == by_id[0]["result"] == {}
    assert by_id[3]["result"]["resources"][0]["uri"] == URI
    resource, = by_id[4]["result"]["contents"]
    assert resource["mimeType"] == "text/markdown" and resource["uri"] == URI
    assert resource["text"] == p.one("guide")["text"]
    steps = [decode(x) for x in resource["text"].split("~~~jsonl\n")[1].split("~~~")[0].splitlines()]
    assert min(p.both(steps)[-1]["gray16"]) < 65535
    assert by_id[6]["result"] == {"resourceTemplates": []}
    for i, code in {1: -32002, 5: -32002, 7: -32602, 8: -32601, 9: -32602,
                    10: -32602, 14: -32600}.items():
        assert by_id[i]["error"]["code"] == code, i
    assert by_id[11]["result"]["isError"] and not by_id[12]["result"]["isError"]
    assert by_id["状態"]["result"]["structuredContent"]["target"] == target()
    old = p.mcp(initialize("2024-11-05") + [rpc("tools/list", 1), tool(2, "catalog.guide")])
    assert old[0]["result"]["protocolVersion"] == "2024-11-05"
    assert all("outputSchema" not in t for t in old[1]["result"]["tools"])
    assert "structuredContent" not in old[2]["result"]
    assert decode(old[2]["result"]["content"][0]["text"])["text"] == resource["text"]
    assert p.mcp(initialize("unknown"))[0]["result"]["protocolVersion"] == "2025-11-25"
    assert p.run("--mcp", data=lines([rpc("notifications/initialized", None)])) == ""


def examples(p):
    tools = p.tools()
    descriptors = {op: p.one("describe", op) for op in sorted(EXPECTED)}
    for op, d in descriptors.items():
        validate(d, tools["catalog.describe"]["outputSchema"])
        assert d["id"] == op and d["purpose"] == tools[op]["description"]
        assert d["inputSchema"] == tools[op]["inputSchema"]
        assert d["outputSchema"] == tools[op]["outputSchema"]
        assert d["readOnly"] == tools[op]["annotations"]["readOnlyHint"]
        assert d["inputSchema"]["additionalProperties"] is False
        assert d["devices"] and d["errors"] and d["requires"] and d["history"]
        assert d["permission"] and d["retry"] and d["conflict"] and d["recovery"]
        help_text = p.run("--help", op)
        assert help_text.startswith(op+" v1") and d["purpose"] in help_text
        for key, field in (("入力", "inputSchema"), ("返値", "outputSchema"), ("接続", "bindings")):
            assert decode(help_text.split("\n"+key+"　")[1].split("\n")[0]) == d[field]
        recipe = p.run("example", op)
        assert recipe in help_text
        steps = [decode(row) for row in recipe.splitlines()]
        assert steps == d["example"] == p.one("examples", op)["steps"]
        assert steps[-1]["op"] == op
        replies = p.both(steps)
        quick = [decode(row) for row in p.run("run-example", op).splitlines()]
        assert all(frame["ok"] for frame in quick)
        assert [frame["result"] for frame in quick] == replies
        for step, reply in zip(steps, replies):
            t = tools[step["op"]]
            validate(step["args"], t["inputSchema"], step["op"]+".args")
            validate(reply, t["outputSchema"], step["op"]+".result")
    assert {c["op"] for c in p.successes} == EXPECTED
    # None of the advertised operations tolerates an undeclared argument.
    rejected = [cmd(op, unsupported=True) for op in sorted(EXPECTED)]
    errors = p.both(rejected, {i: "unsupported_field" for i in range(len(rejected))})
    assert all(error["path"] == "args.unsupported" for error in errors)
    print("All", len(EXPECTED), "example recipes executed through real CLI and real MCP")


def bounds(p):
    max_line = 262144
    valid = encode(cmd("catalog.guide"))
    malformed = [
        b"{", b"[0,]", b"{}\x00", b'{"v":"\xff"}', b'{"op":"\\ud800"}',
        b'{"op":"document.create","\\u006fp":"catalog.guide"}', b'{"x":1e+}',
        b"["*32 + b"0" + b"]"*32, b"[" + b"0,"*32768 + b"0]",
        b'"'+b'a'*65537+b'"', b"1"*65, valid.ljust(max_line+1), b"q"*(max_line*2)]
    r = p.jsonl([*malformed, valid.ljust(max_line), create(), STATE], code=1)
    assert [x["error"]["code"] for x in r[:-3]] == ["invalid_json"]*7 + ["input_limit"]*6
    assert r[-3]["ok"] and r[-2]["result"] == r[-1]["result"]
    assert decode(p.run("--jsonl", data=valid))["ok"]
    invalid_envelopes = [[], {}, {"jsonrpc": "2.0", "method": "ping", "id": True},
                         rpc("ping", 1.2), rpc("ping", 23, [])]
    r = p.mcp(initialize() + malformed + invalid_envelopes + [rpc("ping", "alive")])
    assert len(r) == len(malformed)+len(invalid_envelopes)+2
    assert all(x["error"]["code"] == -32700 and x["id"] is None for x in r[1:len(malformed)+1])
    assert [x["error"]["code"] for x in r[-6:-1]] == [-32600]*4 + [-32602]
    assert r[-1] == {"jsonrpc": "2.0", "id": "alive", "result": {}}

    bad = [
        (create(0, 1), "out_of_range"), (create(4097, 8), "out_of_range"),
        (create(4096, 4096), "work_limit"), (create(True, 8), "invalid_type"),
        (create(3.5, 2), "invalid_type"), (cmd("document.create", width=6), "missing_field"),
        (cmd("document.create", path="forbidden", width=3, height=3), "unsupported_field")]
    r = p.both([x[0] for x in bad]+[create(4096, 1024)], {i: e for i, (_, e) in enumerate(bad)})
    assert r[-1]["width"] == 4096
    bad = [
        (cmd("brush.set", radius=4, spacing=5), "out_of_range"),
        (cmd("layer.lock", locked=0), "invalid_type"),
        (cmd("document.export", path="forbidden.png"), "unsupported_field"),
        (cmd("document.export", filename="../forbidden.png"), "unsupported_field"),
        (cmd("document.render", region=region(2, 2, 2, 5)), "out_of_range"),
        (cmd("document.render", region=region(2, 2, 70, 5)), "out_of_range"),
        (cmd("layer.opacity", opacity=65536), "out_of_range"),
        (cmd("layer.select", layer=2**64), "out_of_range"),
        (packets(*[down()]*1025), "out_of_range"),
        (packets(), "out_of_range"),
        (packets(down(), move(pressure=1025), UP), "out_of_range"),
        (packets(down(pointer=2**32), UP), "out_of_range"),
        (cmd("catalog.coverage", limit=0), "out_of_range"),
        (cmd("catalog.search", offset=-1), "out_of_range"),
        (cmd("workspace.resize", width=8193, height=50), "out_of_range"),
        (cmd("document.create", command="unknown"), "unsupported_field")]
    r = p.both([create()] + [x[0] for x in bad] + [STATE], {i+1: e for i, (_, e) in enumerate(bad)})
    assert r[0] == r[-1]
    r = p.jsonl([{"op": "document.create", "version": 2, "args": create()["args"]},
                 {"op": "document.create", "args": create()["args"], "append": []},
                 {"op": "unknown"}, {"op": []}, STATE], code=1)
    assert [x["error"]["code"] for x in r] == ["out_of_range", "unsupported_field",
                                                "unknown_operation", "invalid_type", "no_document"]
    r = p.both([create(4096, 1024), RENDER, ADD, ADD, ADD, ADD, STATE, cmd("brush.set", radius=1024, spacing=1),
                packets(down(), move(3000), UP), STATE],
               {1: "work_limit", 5: "layer_limit", 8: "work_limit"})
    assert r[6]["target"] == r[9]["target"] == target(3, 4) and r[9]["undoDepth"] == 0
    assert all(l["tiles"] == 0 for l in r[9]["layers"])
    r = p.both([create(2, 2)] + [ADD]*32 + [STATE], {32: "layer_limit"})
    assert len(r[-1]["layers"]) == 33
    r = p.both([create(), *([PEN] * 67), STATE, *([UNDO] * 65), STATE], {133: "empty_history"})
    assert r[68]["undoDepth"] == r[-1]["redoDepth"] == 64
    assert r[-1]["target"] == target(131)


def docs(p):
    # Extract only JSON data. Never pass the document's shell snippets to a shell.
    base = Path(__file__).resolve().parents[1]
    guide = (base / "README.ja.md").read_text(encoding="utf-8")
    report = (base / "COVERAGE.ja.md").read_text(encoding="utf-8")
    steps = [decode(s) for s in guide.split("<<'JSONL'\n")[1].split("\nJSONL")[0].splitlines()]
    replies = p.both(steps)
    assert [r["gray16"] for r in replies if "gray16" in r] == [[32767], [65535], [32767]]
    assert decode_png(replies[-1])[6*32+10] == 127
    requests = [decode(s) for s in guide.split("<<'MCP'\n")[1].split("\nMCP")[0].splitlines()]
    frames = p.mcp(requests)
    assert [r["id"] for r in frames] == list(range(1, 8))
    assert frames[-1]["result"]["structuredContent"]["target"] == target(1)
    assert frames[2]["result"]["contents"][0]["uri"] == URI
    assert {t["name"] for t in frames[3]["result"]["tools"]} == EXPECTED
    cases = [cmd(op, **decode(args)) for op, args in
             re.findall(r"""^"\$app" call (catalog\.\w+) '([^']+)'""", guide+"\n"+report, re.M)]
    assert cases and all(r["total"] > 0 for r in p.both(cases))
    actual = p.one("capabilities")
    assert f"操作 ID は {len(actual['operations'])} 件" in report
    for kind, counts in actual["coverage"].items():
        numbers = [counts[name] for name in ("total","bound","partial","unbound")]
        assert "| `"+kind+"` | "+" | ".join(map(str, numbers))+" |" in report, kind

    def recipes(text):
        return [[decode(line) for line in block.splitlines()] for block in
                re.findall(r"^~~~jsonl\n(.*?)^~~~$", text, re.M | re.S)]

    profiles, correction = recipes(guide)
    profile_results = p.both(profiles)
    assert profile_results[2]["profile"] == "pencil" and profile_results[2]["grain"] == 65
    assert profile_results[3]["committed"] and profile_results[3]["undoDepth"] == 1
    assert profile_results[5]["committed"] and profile_results[5]["undoDepth"] == 2
    assert profile_results[6]["profile"] == "g" and not profile_results[6]["pressureOpacity"]
    assert min(profile_results[-1]["gray16"]) < 65535
    line = p.both(correction)
    assert line[2]["stabilization"] == 100 and line[3]["drawing"] and not line[3]["committed"]
    assert line[4]["committed"] and line[-1]["target"] == target(1) and line[-1]["undoDepth"] == 1
    assert line[4]["events"][-1]["tail"] == dict(x=6, y=4, pressure=38399, contact=True)

    # These examples come from the same versioned operations as CLI help
    # and the MCP resource. Execute them with no checkout beside the binary.
    embedded = recipes(p.one("guide")["text"])
    assert embedded == [p.one("examples", name)["steps"] for name in ("document.render","layer.visible","project.open")]
    assert min(p.both(embedded[0])[-1]["gray16"]) < 65535
    hidden = p.both([*embedded[1], STATE, RENDER])
    assert hidden[-2]["target"] == target(5,2) and hidden[-2]["undoLayer"] == 1
    assert not hidden[-2]["layers"][1]["visible"] and min(hidden[-1]["gray16"]) == 65535
    operations = (base.parents[1] / "AI-OPERATIONS.ja.md").read_text(encoding="utf-8")
    inputs = (base.parents[1] / "INPUT-COVERAGE.ja.md").read_text(encoding="utf-8")
    layer, project = recipes(operations)
    assert project == embedded[2]
    native = p.both([*project, STATE, cmd("project.save")])
    assert native[4]["data"] == native[8]["data"] == native[-1]["data"]
    assert native[5]["target"] == dict(document=2, revision=0, layer=2)
    assert native[6]["committed"] and native[7]["committed"] and native[7]["redoDepth"] == 1
    assert native[9]["target"] == dict(document=3, revision=0, layer=2)
    assert native[-2]["target"] == native[9]["target"] and native[-2]["projectId"] == 71
    assert not native[-2]["layers"][1]["visible"] and native[-2]["layers"][1]["tiles"]
    assert not native[-2]["undoDepth"] and not native[-2]["redoDepth"]
    keys, = recipes(inputs)
    r = p.both(layer)
    assert [s["target"] for s in r[3:]] == [target(n,2) for n in (5,6,7,7)]
    assert r[-1]["layers"][1]["opacity"] == 32768 and r[-1]["undoLayer"] == 1
    r = p.both(keys)
    assert [s["brush"]["tool"] for s in r[1:5]] == ["eraser","hand","eraser","brush"]
    assert r[6]["drawing"] and r[6]["pointer"] == 7 and r[6]["layers"][1]["tiles"] > 0
    assert r[0] == r[-1] and r[7]["damage"]
    for access in ("bound","partial","gui_only","unsupported","reserved"):
        page, = p.both([cmd("catalog.coverage", kind="gui", access=access)])
        assert f"| `{access}` | {page['total']} |" in operations


def export(p):
    # One byte below/on/above the stored-block boundary, then the maximum page.
    # Each PNG scanline includes one filter byte.
    for width, height in ((1,1), (216,302), (256,255), (255,256), (4096,1024)):
        r = p.both([create(width, height), packets(down(width-1, height-1, 1024), UP),
                    cmd("document.export")])
        png = decode_png(r[-1])
        assert len(png) == width * height and png[-1] == 0
        if width > 1:
            assert png[0] == 255


if __name__ == "__main__":
    suite, binary, build = sys.argv[1:]
    suites = {"executable": executable, "cli": cli, "mcp": mcp, "examples": examples,
              "bounds": bounds, "docs": docs, "export": export}
    if suite == "project":
        from project_checks import project_checks
        suites[suite] = project_checks
    if suite == "input":
        from input_checks import input_checks
        suites[suite] = input_checks
    if suite == "stabilization":
        from stabilization_checks import stabilization_checks
        suites[suite] = stabilization_checks
    if suite == "brush_profile":
        from brush_profile_checks import brush_profile_checks
        suites[suite] = brush_profile_checks
    if suite == "brush_registry":
        from brush_registry_checks import brush_registry_checks
        suites[suite] = brush_registry_checks
    if suite == "workflow":
        from workflow_checks import workflow_checks
        suites[suite] = workflow_checks
    if suite == "routes":
        from route_checks import route_checks
        suites[suite] = route_checks
    if suite == "inventory":
        from source_audit import audit
        suites[suite] = audit
    with tempfile.TemporaryDirectory(prefix=suite+"-", dir=build) as directory:
        suites[suite](Product(binary, directory))
    print("assistant_" + suite, "OK")
