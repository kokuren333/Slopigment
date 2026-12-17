# SPDX-License-Identifier: Apache-2.0
"""Compare public declarations, the independent inventory and both transports."""
from collections import Counter
from pathlib import Path
import re

from harness import (EXPECTED, decode, cmd, create, down, packets, target, UP, tool, initialize, validate)
from input_checks import stamps, partitions
from workflow_checks import workflow_checks

ROOT = Path(__file__).resolve().parents[3]
INVENTORY = ROOT / "tools/assistant/inventory.json"
# These are input sources and declaration boundaries, independent of catalog.cpp.
TYPES = {
    "desktop.Control": ("modules/desktop/module.hpp", "enum", "gui"),
    "desktop.Key": ("modules/desktop/module.hpp", "enum", "gui"),
    "desktop.Action": ("modules/desktop/module.hpp", "enum", "host"),
    "input.PointerInput": ("modules/input/module.hpp", "struct", "packet"),
    "input.PacketStamp": ("modules/input/module.hpp", "struct", "packet"),
    "input.TrialDevice": ("modules/input/module.hpp", "struct", "settings"),
    "input.Source": ("modules/input/module.hpp", "enum", "value"),
    "input.Action": ("modules/input/module.hpp", "enum", "value"),
    "contract.Event": ("modules/contract.hpp", "enum", "value"),
    "contract.Target": ("modules/contract.hpp", "struct", "settings"),
    "contract.InkEvent": ("modules/contract.hpp", "struct", "packet"),
    "slopigment.Sample": ("canvas.hpp", "struct", "packet"),
    "slopigment.Brush": ("stroke.hpp", "struct", "settings"),
    "slopigment.PressureCurve": ("pressure.hpp", "struct", "settings"),
    "api.SessionOptions": ("modules/integration/module.hpp", "struct", "settings"),
    "api.Session": ("modules/integration/module.hpp", "methods", "session"),
    "preview.pen": ("product/gui/action_contract.hpp", "contract", "native"),
    "preview": ("product/gui/action_contract.hpp", "contract", "gui"),
    "aiworkspace.Command": ("product/aiworkspace/panel.hpp", "enum", "gui"),
    "workbench.Local": ("product/workbench/module.hpp", "enum", "gui"),
    "studio": ("product/gui/studio_actions.hpp", "contract", "gui"),
    "ux.Part": ("product/ux/module.hpp", "enum", "gui"),
    "surface.Event": ("product/shared/surface.hpp", "enum", "gui"),
    "surface.Input": ("product/shared/surface.hpp", "struct", "gui"),
    "gui.Key": ("product/gui/action_contract.hpp", "enum", "gui"),
    "gui.Keys": ("product/gui/action_contract.hpp", "struct", "gui"),
    "intent": ("AI-OPERATIONS.ja.md", "anchor", "requested_input"),
    "product": ("AI-OPERATIONS.ja.md", "anchor", "requested_operation"),
}
# Only named exceptions may be partial. Every other entry must either be
# unbound with a concrete gap, or have a live, described, exercised binding.
PARTIAL = set("""
desktop.Control.Layers desktop.Control.Assistant desktop.Control.Cancel desktop.Control.Compare
desktop.Control.Reject desktop.Control.Accept desktop.Key.Activate preview.png preview.trialSheets preview.pan
preview.wheel preview.pen preview.history preview.mouse preview.capture preview.resize
preview.pen.pointerId preview.pen.ptPixelLocation preview.pen.pointerFlags preview.pen.penMask
preview.pen.pressure input.PointerInput.source input.Action.Disconnect
slopigment.PressureCurve.points api.SessionOptions.viewport api.SessionOptions.left_handed
api.SessionOptions.brush api.SessionOptions.pressure api.Session.activate api.Session.key
api.Session.prepare api.Session.dispatch api.Session.receive intent.keys
preview.focusLost aiworkspace.Command.Stop aiworkspace.Command.Compare
aiworkspace.Command.Reject aiworkspace.Command.Accept workbench.Local.Actual
workbench.Local.ZoomOut workbench.Local.ZoomIn workbench.Local.DocumentInfo studio.navigator
ux.Part.Less ux.Part.More gui.Key.Tab gui.Key.Enter gui.Key.Escape gui.Key.Space
gui.Key.S gui.Keys.key gui.Keys.down
preview.save preview.saveAs preview.openFile gui.Key.O product.save product.reload
""".split())

# Preserve the previous 93 GUI sources, even when more bindings are added.
OLD_PREVIEW = {"preview." + name for name in """
size2 size4 size8 size12 size20 size36 undo redo png layerNew layerSelect visibility lock
opacity25 opacity50 opacity75 opacity100 trialStart trialMeasure trialSheets trialReset
trialDefault trialAccept trialCancel toolBrush toolEraser temporaryHand panels pixelPanels
pan wheel picker pen history mouse cancel capture resize fullLayer center topic1 topic2 topic3
model draft confirm poll openFile saveCopy export writePsd reloadModels applyInk close
""".split()}


def code(path):
    raw = (ROOT / path).read_text(encoding="utf-8-sig")
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", raw, flags=re.S)


def declaration(s, name, kind):
    prefix = {"enum": r"enum(?:\s+class)?", "struct": "struct", "methods": "class"}[kind]
    start = re.search(r"\b" + prefix + r"\s+" + name + r"\b[^;{]*\{", s)
    assert start is not None, ("declaration missing", name)
    pos, depth = start.end(), 1
    for end in range(pos, len(s)):
        depth += (s[end] == "{") - (s[end] == "}")
        if depth == 0:
            return s[pos:end]
    raise AssertionError(("unbalanced declaration", name))


# Review each public overload by its full normalized declaration. The two
# constructors have distinct entry points and independent inventory rows.
CONSTRUCTORS = (
    "Session(std::uint64_t id, int width, int height, SessionOptions options = {});",
    "Session(std::uint64_t fresh_id, core::RasterSnapshot&& raster, SessionOptions options = {});",
)
SHARING = {"preview.share" + name for name in "Menu Start Copy Stop Review Reject Accept".split()}
MCP = {"preview.mcpMenu", "preview.mcpView", "preview.mcpPropose"}
CREATION = {"aiworkspace.Command."+name for name in
            "Paint Retouch Background Canvas Document Composite Attach Remove1 Remove2 Remove3".split()}


def extract(s, group, scan):
    name = group.rsplit(".", 1)[-1]
    block = declaration(s, name, scan)
    if scan == "enum":
        values = [v.split("=")[0].strip() for v in block.split(",") if v.strip()]
        assert all(re.fullmatch(r"\w+", v) for v in values)
        if group == "desktop.Control":
            assert values[-1] == "Count"
            values.pop()
        assert len(values) == len(set(values))
        return set(values)
    if group == "api.Session" and scan == "methods":
        assert len(re.findall(r"\bpublic\s*:", block)) == 1, "review Session access sections"
        public = block.split("public:", 1)[1].split("private:", 1)[0]
        assert not re.search(r"\bSessionRaster\b", public), "reserved overload inventory name"
        # Fail closed also for a missing constructor, changed qualifiers,
        # inline bodies and nested/default expressions the scanner cannot parse.
        assert len(re.findall(r"\bSession\s*\(", public)) == len(CONSTRUCTORS), "review Session overloads"
        signatures = re.findall(r"(?:^|(?<=;))\s*(Session\s*\([^;()]*\)\s*;)", public)
        # Ignore whitespace between tokens, never merge a type and name.
        normalize = lambda text: re.findall(r"::|&&|\w+|[^\s]", text)
        assert list(map(normalize, signatures)) == list(map(normalize, CONSTRUCTORS)), "review new overloads"
        block = block.replace(signatures[1], signatures[1].replace("Session", "SessionRaster", 1), 1)
    # There are no macros generating fields in these types. Remove balanced
    # initializer/function bodies, then split each declaration (including x,y).
    while "{" in block:
        shorter = re.sub(r"\{[^{}]*\}", "", block)
        assert shorter != block, (name, block)
        block = shorter
    if scan == "methods":
        public = block.split("public:", 1)[1].split("private:", 1)[0]
        names = re.findall(r"\b([a-zA-Z_]\w*)\s*\(", public)
        assert len(names) == len(set(names)), "review new overloads"
        return set(names)
    while re.search(r"<[^<>]*>", block):
        block = re.sub(r"<[^<>]*>", "", block)
    fields = set()
    for decl in block.split(";"):
        if "(" in decl or not decl.strip():
            continue
        for component in decl.split(","):
            match = re.search(r"\b([a-zA-Z_]\w*)\s*(?:\[[^]]*\])?$", component.split("=")[0].strip())
            assert match, ("unparsed member", name, component)
            assert match[1] not in fields
            fields.add(match[1])
    return fields


def census():
    # Public command names include three range markers. Detect even a new
    # out-of-range ID that a traversal of [FileMenu, CommandEnd) would miss.
    public = extract(code("product/gui/action_contract.hpp"), "gui.Command", "enum")
    expected = set("""
    FileMenu EditMenu LayerMenu ViewMenu AiMenu HelpMenu Size2 Size4 Size8 Size12 Size20 Size36
    Practice FreeText Undo Redo Save Export Quit PixelUI NewLayer Visibility Lock Opacity25
    Opacity50 Opacity75 Opacity100 Previous Next Back Settings Models Efforts Full Center
    Composition Lines Values ApplySettings Field Line ApplyText SendNow Discard SaveClose
    WritePsd Replace ResetTrial DefaultTrial ApplyTrial ReloadModels OpenFile SaveCopy ApplyInk
    SaveAs WritePng ImportFile SwitchDocument
    ShareMenu ShareStart ShareCopy ShareStop ShareReview ShareReject ShareAccept
    McpMenu McpView McpPropose
    CommandEnd AssistantBase PanelBase Row
    """.split())
    assert public == expected, ("gui.Command", public ^ expected)
    groups = decode(INVENTORY.read_bytes())["groups"]
    assert {g["group"] for g in groups} == TYPES.keys() and len(groups) == len(TYPES)
    source_rows = {}
    for group in groups:
        prefix = group["group"]
        path, scan, kind = TYPES[prefix]
        assert (group["file"], group["scan"], group["kind"]) == (path, scan, kind)
        source = code(path) if scan != "contract" else None
        symbols = set()
        for row in group["items"]:
            ident = prefix + "." + row["symbol"]
            assert ident not in source_rows and row["label"]
            symbols.add(row["symbol"])
            if scan == "anchor":
                assert row["anchor"] and row["anchor"] in source, ("source anchor lost", ident)
            source_rows[ident] = (kind, path, row)
        if scan not in ("anchor", "contract"):
            actual = extract(source, prefix, scan)
            assert actual == symbols, (prefix, "UNINVENTORIED", sorted(actual-symbols),
                                       "removed or renamed", sorted(symbols-actual))
    # Synthetic public declarations exercise the census without requiring any
    # particular implementation, spacing or comments in product code.
    for group, s, future in [
        ("desktop.Control", "enum class Control { Canvas, NewCommand, Count };", "NewCommand"),
        ("aiworkspace.Command", "enum class Command : Id { Text = 1, NewButton };", "NewButton"),
        ("workbench.Local", "enum Local : Id { Fold = 300, Extra };", "Extra"),
        ("input.PointerInput", "struct PointerInput { int x{}, y{}, tilt{}; };", "tilt"),
        ("input.PacketStamp", "struct PacketStamp { unsigned sequence{}, future{}; };", "future"),
        ("api.Session", "class Session { public: " + " ".join(CONSTRUCTORS) + " void new_method(); };", "new_method")]:
        discovered = extract(s, group, TYPES[group][1])
        assert future in discovered and group+"."+future not in source_rows
    reviewed = " ".join(CONSTRUCTORS)
    assert extract("class Session { public: " + reviewed + " };", "api.Session", "methods") == {
        "Session", "SessionRaster"}
    assert source_rows["api.Session.Session"][2].get("gap") is None
    raster = source_rows["api.Session.SessionRaster"][2]
    assert raster.get("gap") is None and CONSTRUCTORS[1].startswith(raster["anchor"])
    for fragment in (reviewed + " Session(int);", reviewed.replace("&&", "&"),
                     "Session(int);", *CONSTRUCTORS, reviewed + " Session(int) {}",
                     reviewed + " Session(int = int(0));", "explicit " + reviewed,
                     reviewed + " private: int n; public: Session(float);",
                     reviewed.replace("int width", "long width"), reviewed.replace("int width", "intwidth"),
                     reviewed + " void resize(); void resize(int);",
                     reviewed + " void SessionRaster();"):
        try:
            extract("class Session { public: " + fragment + " };", "api.Session", "methods")
        except AssertionError:
            continue
        raise AssertionError(("unreviewed overload passed", fragment))
    return source_rows


def schema_path(schema, path):
    for name in path.split(".") if path else []:
        schema = schema["properties"][name.removesuffix("[]")]
        if name.endswith("[]"):
            assert schema["type"] == "array"
            schema = schema["items"]
    return schema


def actual_values(args, path):
    nodes = [args]
    for name in path.split(".") if path else []:
        prop = name.removesuffix("[]")
        nodes = [v[prop] for v in nodes if prop in v]
        if name.endswith("[]"):
            nodes = [item for node in nodes for item in node]
    return nodes


def check_reverse_mapping(p, source_rows, tools, rows):
    # Catch schema-only changes as well as additions on the C++ side. A
    # permissive new JSON property could otherwise validate and be discarded.
    for group, op, path in [
        ("input.PointerInput", "pen.samples", "samples[]"),
        ("input.PacketStamp", "pen.samples", "samples[].stamp"),
        ("contract.InkEvent", "pen.ink", "samples[]"),
        ("slopigment.Sample", "pen.ink", "samples[].sample"),
        ("input.TrialDevice", "pressure.control", "device"),
        ("contract.Target", "pen.samples", "ifTarget"),
    ]:
        obj = schema_path(tools[op]["inputSchema"], path)
        actual = {key.split(".")[-1] for key in source_rows if key.startswith(group+".")}
        assert obj["additionalProperties"] is False
        exposed = set(obj["properties"])
        unavailable = {key.split(".")[-1] for key in rows
                       if key.startswith(group+".") and rows[key]["status"] == "unbound"}
        assert exposed == actual - unavailable, (op, path, "unaccounted JSON fields",
                                                exposed - actual, "missing", actual - unavailable - exposed)

    refused = []
    for group, op, path in [
        ("desktop.Control", "workspace.control", "control"),
        ("desktop.Key", "workspace.key", "key"),
        ("input.Source", "pen.samples", "samples[].source"),
        ("input.Action", "pen.samples", "samples[].action"),
        ("contract.Event", "pen.ink", "samples[].event"),
    ]:
        allowed = schema_path(tools[op]["inputSchema"], path)["enum"]
        mapping = {b["value"] for key, row in rows.items() if key.startswith(group+".")
                   for b in row["bindings"] if b["operation"] == op and b["path"] == path}
        assert len(allowed) == len(mapping) and set(allowed) == mapping, (group, allowed, mapping)
        # Probe the actual tool for fields whose GUI spellings are deliberately
        # absent. A source symbol being refused as a *tool name* alone is weak.
        if group.startswith("desktop."):
            for key, row in rows.items():
                if not key.startswith(group+"."):
                    continue
                name = re.sub(r"(?<!^)(?=[A-Z])", "_", key.split(".")[-1]).lower()
                if name not in allowed:
                    refused.append(cmd(op, **{path: name}))
    assert refused
    r = p.both([create(), *refused, cmd("document.state")],
               {i+1: "unsupported_value" for i in range(len(refused))})
    assert r[0] == r[-1]


def audit(p):
    source_rows = census()
    cap = p.one("capabilities")
    ops = {op["id"]: op for op in cap["operations"]}
    tools = p.tools()
    help_text = p.run("--help")
    help_ids = set(re.findall(r"^  ([a-z]+\.[a-z]+)  ", help_text, re.M))
    assert set(ops) == tools.keys() == EXPECTED == help_ids
    assert len(ops) == len(cap["operations"])
    table = p.one("coverage")
    validate(table, tools["catalog.coverage"]["outputSchema"])
    rows = {r["id"]: r for r in table["items"]}
    assert len(rows) == len(table["items"]) == table["total"]
    assert rows.keys() == source_rows.keys(), ("missing census entries", rows.keys() ^ source_rows.keys())
    assert PARTIAL <= rows.keys()
    check_reverse_mapping(p, source_rows, tools, rows)
    # A GUI source is a description, never another way to invoke an operation.
    gui = {k: v for k, v in rows.items() if v["kind"] in ("gui", "native")}
    assert {k for k, v in gui.items() if v["kind"] == "native"} == {
        "preview.pen."+name for name in
        ("pointerId", "ptPixelLocation", "sourceDevice", "pointerFlags", "historyCount", "penMask", "pressure")}
    assert {k for k, v in gui.items() if v["access"] == "reserved"} == {
        "preview.applySettings", "preview.topic1", "preview.topic2", "preview.topic3"}
    for access in ("bound", "partial", "gui_only", "unsupported", "reserved"):
        hits = [r for r in gui.values() if r["access"] == access]
        page, = p.both([cmd("catalog.coverage", access=access)])
        assert hits and page["items"] == hits and page["total"] == len(hits) and page["next"] is None
        assert all(r["status"] == (access if access in ("bound","partial") else "unbound") for r in hits)
    assert all((k in gui) == ("access" in v) for k, v in rows.items())
    # Recreate both processes for each recipe. Requiring successful observations
    # for every binding prevents a stub, a declared enum or a help link sufficing.
    descriptions = {}
    for op in sorted(EXPECTED):
        descriptor = p.one("describe", op)
        descriptions[op] = descriptor
        assert descriptor["purpose"] == tools[op]["description"] == ops[op]["purpose"]
        assert descriptor["inputSchema"] == tools[op]["inputSchema"]
        assert descriptor["outputSchema"] == tools[op]["outputSchema"]
        doc = p.run("--help", op)
        assert decode(doc.split("\n接続　")[1].split("\n")[0]) == descriptor["bindings"]
        steps = descriptor["example"]
        assert steps[-1]["op"] == op and steps[-1]["version"] == 1
        results = p.both(steps)
        assert results[-1], ("empty result", op)
    # Handwritten checks exercise field values and alternative commands that
    # don't appear in a single getting-started example. They check pixel/state
    # changes, release, undo, pressure mapping and the gated proposal workflow.
    stamps(p)
    partitions(p)
    workflow_checks(p)
    full = packets(down(source="pen", pointer=1, in_range=True, contact=True, pressure_expected=True,
                        stamp=dict(connection=7, contact=2, sequence=1)),
                   dict(action="up", pointer=1, source="pen", stamp=dict(connection=7, contact=2, sequence=2)),
                   ifTarget=target())
    checkpoint = p.both([create(), full, cmd("pen.last"), cmd("document.render")])
    assert checkpoint[2]["batch"]["args"]["samples"] == list(full["args"]["samples"])
    assert p.both([create(), checkpoint[2]["batch"], cmd("document.render")])[-1] == checkpoint[-1]
    p.both([create(), packets(dict(source="mouse", action="down", x=0, y=0),
                              dict(source="mouse", action="up"))])
    p.both([create(), packets(down(), dict(action="cancel"))])
    p.both([create(), cmd("layer.lock", locked=True), cmd("layer.lock", locked=False),
            cmd("layer.visible", visible=False), cmd("layer.visible", visible=True),
            cmd("layer.select", layer=1)])
    observed = {}
    for c in p.successes:
        observed.setdefault(c["op"], []).append(c["args"])
    assert observed.keys() == EXPECTED
    advertised = {}
    for op, descriptor in descriptions.items():
        for b in descriptor["bindings"]:
            assert b["source"] in source_rows, ("binding without source", op, b)
            advertised.setdefault(b["source"], []).append(dict(b, operation=op))

    counts = {}
    for ident, (kind, path, source) in source_rows.items():
        row = rows[ident]
        assert row["kind"] == kind and row["file"] == path and row["label"] == source["label"]
        assert row["anchor"] == source.get("anchor", source["symbol"])
        assert row["gap"] == source.get("gap") and row["hardwareTested"] is False
        expected = "partial" if ident in PARTIAL else "unbound" if source.get("gap") else "bound"
        assert row["status"] == expected, ("support changed", ident, expected, row["status"])
        assert (expected != "unbound") == bool(row["bindings"]), ("missing or inflated", ident)
        assert (expected != "bound") == bool(source.get("gap")), ident
        sort_by_op = lambda b: b["operation"]
        assert sorted(row["bindings"], key=sort_by_op) == sorted(advertised.get(ident, []), key=sort_by_op)
        for b in row["bindings"]:
            op, arg, value = b["operation"], b["path"], b["value"]
            assert op in tools and op in help_ids and op in observed, ("no successful call", ident)
            schema = schema_path(tools[op]["inputSchema"], arg)
            if "enum" in schema and value is not None:
                assert value in schema["enum"], (ident, value)
            assert any(v == value or value is None for args in observed[op]
                       for v in actual_values(args, arg)), ("untested path", ident, op, arg, value)
            if kind == "packet":
                assert arg.startswith("samples[].") and arg.endswith("."+source["symbol"])
                assert op == ("pen.samples" if ident.startswith("input.") else "pen.ink")
                assert row["input"]["accepted"] and row["input"]["record"] == "last_batch"
                assert row["input"]["replay"] == "same_context"
                assert row["input"]["pixels"] == ("ink" if source["symbol"] in ("x","y","pressure") else "gate")
        if expected == "unbound":
            assert ident not in ops and ident not in tools and ident not in help_ids
            if "input" in row:
                assert row["input"] == dict(accepted=False, record="none", replay="none", pixels="none")
        if expected != "bound":
            print(expected, ident, source["label"], source["gap"])
        for name in ("all", kind):
            counts.setdefault(name, Counter(total=0, bound=0, partial=0, unbound=0))
            counts[name][expected] += 1
            counts[name]["total"] += 1

    assert counts == table["counts"] == cap["coverage"]
    # Regression floors are intentionally independent of the catalog. A removed
    # binding must not pass by simply adding an explanation to the census.
    baseline = {"gui": (51, 17, 25), "packet": (19, 1, 0), "value": (10, 1, 2),
                "host": (5, 0, 10), "session": (22, 5, 4), "settings": (9, 5, 0),
                "native": (0, 5, 2), "requested_input": (0, 1, 9), "requested_operation": (0, 2, 9)}
    old_gui = OLD_PREVIEW | {k for k in gui if k.startswith("desktop.")}
    assert len(old_gui) == 93 and old_gui <= gui.keys()
    old_counts = Counter(gui[key]["status"] for key in old_gui)
    # The earlier 87-entry contract predates the six additional file/model
    # actions in the previous pass. Neither denominator may lose a binding.
    added = {"preview."+s for s in "openFile saveCopy export writePsd reloadModels applyInk".split()}
    legacy = old_gui - added
    assert len(legacy) == 87
    assert Counter(gui[k]["status"] for k in legacy) == dict(bound=51, partial=16, unbound=20)
    assert {k for k in legacy if k.startswith("preview.") and gui[k]["status"] == "unbound"} == {
        "preview."+s for s in "pixelPanels fullLayer center topic1 topic2 topic3 model draft confirm poll close".split()}
    # Distinguish tip settings now supported by the standalone API from
    # Studio-only controls. Preserve the original 14-setting regression floor.
    tips = {"slopigment.Brush.shape", "slopigment.Brush.grain"}
    settings = {k: r for k, r in rows.items() if r["kind"] == "settings"}
    assert all(settings[k]["status"] == "bound" and settings[k]["gap"] is None
               and [(b["operation"], b["path"], b["effect"]) for b in settings[k]["bindings"]]
                   == [("brush.profile", k.rsplit(".", 1)[-1], "ink")] for k in tips)
    deposition = "slopigment.Brush.deposition"
    assert settings[deposition]["status"] == "unbound" and settings[deposition]["gap"]
    assert not settings[deposition]["bindings"]
    assert counts["settings"] == dict(total=17, bound=11, partial=5, unbound=1)
    previous_settings = Counter(r["status"] for k, r in settings.items() if k not in tips | {deposition})
    previous_groups = {"gui": old_counts, "settings": previous_settings}
    for kind, expected in baseline.items():
        group = previous_groups.get(kind, counts[kind])
        assert tuple(group[key] for key in ("bound", "partial", "unbound")) == expected, kind
    assert {k for k in added if gui[k]["status"]=="partial"} == {"preview.openFile"}
    for key, op in {"api.Session.SessionRaster":"project.open", "product.reload":"project.open",
                    "product.save":"project.save", "preview.openFile":"project.open",
                    "preview.save":"project.save", "preview.saveAs":"project.save",
                    "preview.png":"document.export"}.items():
        assert rows[key]["status"] == ("bound" if key=="api.Session.SessionRaster" else "partial")
        assert [b["operation"] for b in rows[key]["bindings"]] == [op]
    overlay = rows["api.Session.preview_ink"]
    assert overlay["status"] == "bound" and [b["operation"] for b in overlay["bindings"]] == ["proposal.compare"]
    image = {"aiworkspace.Command."+name for name in (
        "Generate DocumentArea PlacementArea Transparent ImageStop ImageOriginal ImageComposite ImageReject ImageAccept"
    ).split()}
    files = {"preview."+name for name in "save saveAs importFile switchDocument".split()}
    new = files | image | SHARING | {"studio.stabilization"}
    assert len(new) == 21 and new <= gui.keys()
    # The original 220 GUI sources now include two more partial bindings
    # (OpenFile and Ctrl+O). All previously callable actions remain audited.
    width = "workbench.Local.PressureWidth"
    assert gui[width]["access"] == "unsupported" and not gui[width]["bindings"]
    original = {k:r for k,r in gui.items() if r["kind"] == "gui" and k != width}
    connected = {k:r for k,r in original.items() if k not in CREATION}
    previous = {k:r for k,r in connected.items() if k not in MCP}
    prior = {k:r for k,r in previous.items() if k not in new}
    assert len(prior) == 220 and Counter(r["status"] for r in prior.values()) == dict(
        bound=70, partial=37, unbound=113)
    assert Counter(r["access"] for r in prior.values()) == dict(
        bound=70, partial=37, gui_only=66, unsupported=43, reserved=4)
    assert Counter(gui[k]["access"] for k in files) == dict(partial=2, gui_only=1, unsupported=1)
    assert len(image) == 9 and all(gui[k]["kind"] == "gui" and gui[k]["status"] == "unbound" and
                                   gui[k]["gap"] and not gui[k]["bindings"] for k in image)
    assert Counter(gui[k]["access"] for k in image) == dict(gui_only=2, unsupported=7)
    assert len(SHARING) == 7 and all(gui[k]["kind"] == "gui" and gui[k]["access"] == "gui_only"
                                     and not gui[k]["bindings"] for k in SHARING)
    assert gui["studio.stabilization"]["access"] == "bound"
    assert gui["studio.stabilization"]["bindings"] == [
        dict(source="studio.stabilization", operation="brush.stabilization", path="value", value=None, effect="control")]
    assert len(previous) == 241 and Counter(r["status"] for r in previous.values()) == dict(
        bound=71, partial=39, unbound=131)
    assert Counter(r["access"] for r in previous.values()) == dict(
        bound=71, partial=39, gui_only=76, unsupported=51, reserved=4)
    assert len(MCP) == 3 and all(gui[k]["kind"] == "gui" and gui[k]["access"] == "gui_only"
                                 and not gui[k]["bindings"] for k in MCP)
    assert len(connected) == 244 and Counter(r["status"] for r in connected.values()) == dict(
        bound=71, partial=39, unbound=134)
    assert Counter(r["access"] for r in connected.values()) == dict(
        bound=71, partial=39, gui_only=79, unsupported=51, reserved=4)
    assert len(CREATION) == 10 and all(gui[k]["kind"] == "gui" and gui[k]["access"] == "gui_only"
                                      and gui[k]["gap"] and not gui[k]["bindings"] for k in CREATION)
    assert len(original) == 254 and Counter(r["access"] for r in original.values()) == dict(
        bound=71, partial=39, gui_only=89, unsupported=51, reserved=4)
    assert counts["gui"] == dict(total=255, bound=71, partial=39, unbound=145)
    assert counts["all"] == dict(total=379, bound=138, partial=59, unbound=182)
    assert len(rows) == 379 and len(ops) == 46
    gaps = [k for k, r in rows.items() if r["status"] == "unbound"]
    # Even a bound source ID must use its operation and pass that schema.
    sources = list(rows)
    cli = p.jsonl([cmd(k) for k in sources], code=1)
    assert all(r["error"]["code"] == "unknown_operation" for r in cli)
    frames = p.mcp(initialize()+[tool(i, name) for i, name in enumerate(sources)])
    assert [f["id"] for f in frames] == ["start", *range(len(sources))]
    assert all(f["error"]["code"] == -32602 for f in frames[1:])
    pages = []
    offset = 0
    while offset is not None:
        page = p.one("call", "catalog.coverage", '{"status":"unbound","offset":%d,"limit":11}' % offset)
        pages += [r["id"] for r in page["items"]]
        offset = page["next"]
    assert pages == gaps
    requested = p.both([cmd("catalog.coverage", query="傾き", status="unbound"),
                        cmd("catalog.coverage", query="packetstamp")])
    assert {r["id"] for r in requested[0]["items"]} == {"intent.tiltX", "intent.tiltY"}
    assert requested[1]["total"] == 3
    print("source items", len(rows), "capabilities", len(ops), "CLI + MCP calls", len(observed),
          "help and examples", len(help_ids))
    for name, totals in sorted(counts.items()):
        print(name, dict(totals))
