# SPDX-License-Identifier: Apache-2.0
"""Exercise format registration and ink through real JSONL and stdio MCP."""
from pathlib import Path
import json

from harness import (cmd, decode, create, down, move, packets, pixel, target, validate,
                     initialize, lines, rpc, tool,
                     STATE, RENDER, UNDO, REDO, UP, CANCEL)
from input_checks import mapped
from project_checks import b64, payload

LIST = cmd("brush.presets")
PROFILE = cmd("brush.profile")
SAVE = cmd("project.save")
STOCK = ["standard", "g", "fine", "pencil", "airbrush", "flat"]


def file(name="試作筆", version=3, colors=None, **brush):
    base = dict(radius_px=5, stabilization=0, pickup=0, deposit=65535, wet=False)
    if version >= 2:
        base.update(shape="round", grain=0, pressure_width=False, pressure_opacity=True)
    if version == 3:
        base["deposition"] = "uniform"
    result = dict(version=version, name=name, brush={**base, **brush})
    if colors is not None:
        result["colors"] = colors
    return json.dumps(result, ensure_ascii=False)


def register(preset=None, **kwargs):
    if preset is None:
        preset = file(**kwargs)
    return cmd("brush.register", preset=preset)


def brush(**kwargs):
    return cmd("brush.profile", **kwargs)


def registration(p):
    listed = p.tools()
    listing = listed["brush.presets"]
    register_meta = listed["brush.register"]
    assert listing["annotations"]["readOnlyHint"]
    assert not register_meta["annotations"]["readOnlyHint"]
    custom = register(version=1)
    alias = register(version=3, name="新しい表示名", colors=["#ee4477"])
    another = register(pressure_width=True)
    outcomes = p.both([LIST, custom, LIST, alias, another, LIST, create(), PROFILE])
    stock, added, interim, duplicate, changed, final = outcomes[:6]
    entry = added["preset"]
    assert added["added"] and added["ignoredColors"] == 0 and not entry["stock"]
    assert duplicate == dict(added, added=False, ignoredColors=1)
    assert entry["id"].startswith("user-") and len(entry["id"]) <= 64 and entry["label"] == "試作筆"
    assert entry["settings"] == dict(radius=5, spacing=0, stabilization=0, pickup=0,
                                    deposit=65535, wet=False, shape="round", grain=0,
                                    pressureWidth=False, pressureOpacity=True, deposition="uniform")
    assert [v["id"] for v in stock["presets"]] == STOCK and all(v["stock"] for v in stock["presets"])
    assert interim["presets"] == [*stock["presets"], entry]
    assert {v["id"] for v in final["presets"]} == {v["id"] for v in interim["presets"]} | {changed["preset"]["id"]}
    assert outcomes[-1]["profile"] == "standard"
    validate(stock, listing["outputSchema"])
    validate(final, listing["outputSchema"])
    validate(duplicate, register_meta["outputSchema"])

    selected = brush(id=entry["id"], ifTarget=target())
    # Import, select, and override a detached working brush. A failed profile
    # change, registration, save or replacement never consumes identity/undo.
    r = p.both([create(), PROFILE, cmd("project.save",projectId=71), custom, PROFILE, selected,
                brush(radius=7, pressureOpacity=False, spacing=3, grain=23), PROFILE, LIST,
                selected, brush(profile="g"), brush(id="g"), STATE, SAVE])
    assert r[1] == r[4]
    assert r[5] == r[9] and r[6] == r[7] and r[7]["profile"] == entry["id"]
    assert r[7]["radius"] == 7 and not r[7]["pressureOpacity"] and r[7]["grain"] == 23
    assert r[8] == interim and r[10] == r[11]
    assert r[0]["target"] == r[12]["target"] == target() and not r[12]["undoDepth"]
    assert payload(r[2]) == payload(r[-1])
    validate(r[6], listed["brush.profile"]["outputSchema"])
    assert p.both([alias])[-1]["preset"]["id"] == entry["id"]
    assert p.both([register("\ufeff" + file())])[-1]["preset"] == entry
    first = p.both([cmd("project.open", data=r[-1]["data"]), selected, LIST, PROFILE], {1:"unknown_preset"})
    assert first[2] == stock and first[3]["profile"] == "standard"


def rejection_and_capacity(p):
    valid = register()
    oversize = '{"name":"' + 'あ'*5500 + '"}'  # Character count fits, bytes do not.
    exact_json_limit = file().encode().ljust(16*1024).decode()
    base_packet = file(name="extras")
    mistakes = [
        (cmd("brush.register"), "missing_field"),
        (cmd("brush.register", preset=None), "invalid_type"),
        (cmd("brush.register", path="synth.slpreset"), "unsupported_field"),
        (register("synth.slpreset"), "invalid_preset"),
        (register('{"version":3,"version":2}'), "invalid_preset"),
        (register(base_packet.replace('"radius_px": 5','"radius_px": 5, "radius_px": 3')), "invalid_preset"),
        (register('{"version":4,"name":"future","colors":["#123456"]}'), "invalid_preset"),
        (register('{"version":1,"name":"palette","colors":["#123456"]}'), "missing_brush"),
        (register(oversize), "out_of_range"),
        (register(exact_json_limit+' '), "out_of_range"),
        (register(file(wet=True,deposition="buildup")), "invalid_preset"),
        (register(file(radius_px=33)), "invalid_preset"),
        (register(file(name="Line\nBreak")), "invalid_preset"),
        (register(file(name="bad\u202e")), "invalid_preset"),
        (register(file(shape="file:///not-a-path")), "invalid_preset"),
        (brush(wet=True, deposition="buildup"), "invalid_state"),
        (brush(id="standard", profile="g"), "unsupported_field"),
        (brush(id="absent"), "unknown_preset"),
        (brush(id="pencil", radius=4, spacing=5), "out_of_range"),
        (brush(pickup=65536), "out_of_range"),
        (brush(wet=1), "invalid_type"),
        (brush(deposition="glaze"), "unsupported_value"),
        (brush(deposit=-1), "out_of_range"),
        (brush(id="g", ifTarget=target(layer=2)), "stale_target"),
        (cmd("brush.register", preset=base_packet, ifTarget=target(3)), "stale_target"),
    ]
    actions = [create(), register(exact_json_limit), LIST, PROFILE, *[c for c, _ in mistakes], LIST, PROFILE, STATE]
    r = p.both(actions, {i+4: code for i, (_, code) in enumerate(mistakes)})
    assert r[2] == r[-3] and r[3] == r[-2] and r[0] == r[-1]

    entry = r[1]["preset"]
    prefix = [create(), valid, brush(id=entry["id"]), LIST, RENDER, packets(down(pressure=0))]
    actions = [*prefix, register(grain=99), brush(id="g"), packets(CANCEL), LIST, PROFILE, RENDER,
               cmd("pressure.control", command="start"), register(grain=99),
               cmd("pressure.control", command="cancel"), LIST, PROFILE, STATE]
    r = p.both(actions, {6:"busy",7:"busy",13:"calibrating"})
    assert r[3] == r[9] == r[-3] and r[2] == r[10] == r[-2]
    assert r[4] == r[11] and r[-1]["target"] == target() and not r[-1]["undoDepth"]

    many = [register(grain=i) for i in range(12)]
    r = p.both([*many, LIST, register(grain=21), register(grain=1,name="alias"), LIST], {13:"registry_full"})
    assert len({v["preset"]["id"] for v in r[:12]}) == 12
    assert r[12] == r[-1] and len(r[-1]["presets"]) == 18
    assert r[-2] == dict(r[1], added=False)


def replay_and_ink(p):
    dry = register(name="積層",deposition="buildup",grain=8)
    wet = register(name="ウェット",wet=True,pickup=37213,deposit=15024)
    registered = p.both([dry,wet])
    dry_id, wet_id = [row["preset"]["id"] for row in registered]
    trace = [(8,25),(54,25),(52,42),(28,42),(28,8)]
    raw = [down(*trace[0],280),*[move(*pt,280) for pt in trace[1:]],UP]
    line = packets(*raw)
    ink = []
    for i,(x,y) in enumerate(trace):
        ink.append(dict(event="move" if i else "begin", pointer=1,
                        sample=dict(x=x,y=y,pressure=(280*65535+512)//1024,contact=True)))
    ink.append(dict(event="end",pointer=1))
    setup = [create(64,53), dry, brush(id=dry_id)]
    cont = p.both([*setup, packets(*raw[:2]), RENDER, packets(*raw[2:]), RENDER, UNDO, RENDER, REDO, RENDER])
    assert cont[2]["deposition"] == "buildup" and not cont[2]["wet"]
    assert pixel(cont[6],28,25) < pixel(cont[4],28,25) < 65535
    assert cont[-1] == cont[6] and min(cont[8]["gray16"]) == 65535
    for vector in ([line], [mapped(*ink)]):
        r = p.both([*setup,*vector,RENDER])
        assert r[-1] == cont[6]
    flat = p.both([*setup,brush(deposition="uniform"),packets(*raw[:2]),RENDER,packets(*raw[2:]),RENDER])
    # Uniform is strongest-dab only; buildup normalizes individual dabs.
    # Compare the change within each mode rather than total darkness between them.
    assert pixel(flat[5],28,25) == pixel(flat[-1],28,25) < 65535

    baseline = [*setup,line,cmd("project.save",projectId=71)]
    r = p.both([*baseline, wet, brush(id=wet_id), brush(deposition="buildup"), PROFILE,
                STATE, SAVE, brush(id=dry_id), brush(wet=True), PROFILE, SAVE], {7:"invalid_state",12:"invalid_state"})
    assert r[6] == r[8] and r[6]["wet"] and r[6]["pickup"] == 37213 and r[6]["deposit"] == 15024
    assert r[11] == r[13] and r[11]["deposition"] == "buildup"
    assert payload(r[4]) == payload(r[10]) == payload(r[-1]) and r[9]["undoDepth"] == 1

    fixture = Path(__file__).resolve().parents[3] / "product/slpj/format.json"
    source = b64(bytes.fromhex(decode(fixture.read_bytes())["compatibility"]["v3"]["hex"]))
    r = p.both([cmd("project.open",data=source), RENDER, wet, brush(id=wet_id),
                packets(down(5,1,614), move(31,1,721), UP), RENDER, UNDO, SAVE, REDO, RENDER, STATE])
    assert r[5] == r[9] and r[5] != r[1] and "rgba16" in r[5]
    assert r[7]["data"] == source and r[-1]["undoDepth"] == 1


def not_shared(p):
    commands = [LIST, register(), brush(id="standard")]
    session = "0123456789abcdef"*2
    text = p.run("--session", session, "--jsonl", data=lines(commands), code=1)
    assert all(decode(row)["error"]["code"] == "unknown_operation" for row in text.splitlines())
    script = initialize() + [rpc("tools/list", 0, {})] + [
        tool(i, request["op"], **request["args"]) for i, request in enumerate(commands, 1)]
    text = p.run("--session", session, "--mcp", data=lines(script))
    _, listed, *rejected = map(decode, text.splitlines())
    assert {v["name"] for v in listed["result"]["tools"]}.isdisjoint(c["op"] for c in commands)
    assert [v["error"]["code"] for v in rejected] == [-32602]*len(commands)


def brush_registry_checks(p):
    registration(p)
    rejection_and_capacity(p)
    replay_and_ink(p)
    not_shared(p)
