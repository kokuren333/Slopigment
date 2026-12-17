# SPDX-License-Identifier: Apache-2.0
"""Exercise the native codec through both isolated transports, without file tools."""
import base64
from pathlib import Path
import struct
import zlib

from harness import (cmd, create, decode, down, packets, region, target, validate,
                     ADD, PEN, UP, STATE, RENDER, UNDO, REDO)


def b64(data):
    return base64.b64encode(data).decode("ascii")


def payload(response, version=2):
    assert response["formatVersion"] == version and response["encoding"] == "base64"
    data = base64.b64decode(response["data"], validate=True)
    end = response["offset"] + len(data)
    assert response["next"] == (end if end < response["size"] else None)
    return data


def vectors(p):
    table = decode((Path(__file__).resolve().parents[3] / "product/slpj/format.json").read_bytes())
    legacy, exact = [bytes.fromhex(table["compatibility"][k]["hex"]) for k in ("v1", "v2")]
    hidden, last, project = 0x0102030405060708, 0x1000000000000000, 0x2011223344556677
    src = cmd("project.open", data=b64(exact))
    save = cmd("project.save")
    results = p.both([src, STATE, save, cmd("layer.select", layer=7), packets(down(64, 1), UP), RENDER, UNDO,
                      cmd("layer.select", layer=hidden), save, STATE, ADD])
    assert results[0]["target"] == target(0, hidden) and results[0]["projectId"] == project
    state = results[1]
    assert state["dpi"] == 300 and state["lastLayerId"] == last and state["projectId"] == project
    assert state["layers"][1] == dict(id=hidden, paper=False, locked=True, visible=False,
                                       name="墨", opacity=4660, tiles=1, color=False)
    assert payload(results[2]) == payload(results[8]) == exact
    assert min(results[5]["gray16"]) < 65535 and results[6]["committed"]
    assert results[9]["redoDepth"] == 1 and results[10]["target"]["layer"] == last+1

    def change(position, fmt, value, source=exact):
        buf = bytearray(source)
        struct.pack_into("<"+fmt, buf, position, value)
        struct.pack_into("<I", buf, len(buf)-4, zlib.crc32(buf[:-4]))
        return buf

    # No alias with the project ID even if that ID is the next process-local number.
    collision = change(40, "Q", 1)
    r = p.both([cmd("project.open", data=b64(collision)), save])
    assert r[0]["target"]["document"] == 2 and payload(r[1]) == collision
    empty = payload(p.both([create(), cmd("project.save", projectId=71)])[-1])
    corrupt = exact[:-1] + bytes([exact[-1] ^ 1])
    errors = [(b64(data), code) for data, code in (
        (legacy, "unsupported_project"), (corrupt, "invalid_project"), (exact[:-3], "invalid_project"),
        (exact+b"x", "invalid_project"), (change(4, "H", 7), "unsupported_project"),
        (change(8, "I", 5000, empty), "work_limit"))]
    errors.append(("AA=", "out_of_range"))
    errors += [(s, "invalid_project") for s in ("AAAAA=", "AB==", "AA=B", "AAAA====", "-/==", "    ")]
    commands = [create(), PEN, cmd("project.save", projectId=71), STATE, RENDER]
    failures = {}
    for encoded, code in errors:
        failures[len(commands)] = code
        commands.append(cmd("project.open", data=encoded, replace=True, ifTarget=target(1)))
    commands += [STATE, RENDER, cmd("project.open", savedTarget=target(1), ifTarget=target(1), replace=True),
                 RENDER, save]
    results = p.both(commands, failures)
    assert results[3:5] == results[-5:-3] and results[-2] == results[4]
    assert payload(results[-1]) == payload(results[2])


def stale(p):
    save = cmd("project.save", projectId=2)
    restore = cmd("project.open", savedTarget=target(1), ifTarget=target(1), replace=True)
    prepare = cmd("proposal.prepare", region=region(0, 0, 32, 16), ifTarget=target(1))
    receive = cmd("proposal.receive", request=1, source=target(1),
                  dabs=[dict(x=8, y=9, radius=2, alpha=4321)])
    r = p.both([create(), PEN, save, prepare, cmd("proposal.dispatch", request=1, consent=True),
                STATE, cmd("project.open", savedTarget=target(1), ifTarget=target(1)),
                cmd("project.open", savedTarget=target(1), replace=True),
                cmd("project.open", savedTarget=target(), ifTarget=target(1), replace=True),
                cmd("project.open", savedTarget=target(1), ifTarget=target(), replace=True),
                cmd("project.save", projectId=4), STATE, restore, STATE, receive, cmd("pen.last"),
                cmd("layer.create", ifTarget=target(1)), cmd("project.save"), PEN, UNDO, REDO, STATE],
               {6:"replace_required", 7:"replace_required", 8:"stale_target", 9:"stale_target",
                10:"invalid_project", 14:"unknown_request", 15:"no_record", 16:"stale_target"})
    assert r[5] == r[11] and r[5]["proposal"]["request"] == 1
    assert r[13]["target"] == dict(document=3, revision=0, layer=1)
    assert r[13]["proposal"]["request"] == r[13]["undoDepth"] == r[13]["redoDepth"] == 0
    assert payload(r[2]) == payload(r[17]) and r[-1]["undoDepth"] == 1
    checks = [cmd(op, **{field: "never.slpj"}) for op in ("project.open", "project.save")
              for field in ("path", "filename", "directory", "uri")]
    p.both([create(), *checks], {i+1: "unsupported_field" for i in range(len(checks))})
    p.both([cmd("project.save"), create(), cmd("project.save"), cmd("project.save", projectId=1),
            packets(down(pressure=0)), save, cmd("project.open", savedTarget=target(), ifTarget=target(), replace=True),
            cmd("pen.cancel"), save],
           {0:"no_document", 2:"missing_field", 3:"invalid_project", 5:"busy", 6:"busy"})


def chunks(p):
    # The line spans multiple sparse tiles. A complete stream would exceed
    # the 65,536-byte JSON string limit.
    line = packets(down(1, 30, 437), dict(action="update", x=1022, y=30, pressure=827), UP)
    start = [create(1024, 64), line, cmd("project.save", projectId=71)]
    first = p.both(start)[-1]
    assert first["next"] == 49152 and len(first["data"]) == 65536
    request = lambda offset: cmd("project.save", offset=offset, ifTarget=target(1))
    commands = start + [request(n) for n in range(first["next"], first["size"], first["next"])]
    pieces = p.both(commands)[2:]
    data = b"".join(map(payload, pieces))
    assert len(data) == first["size"] and data[:4] == b"SLPJ" and pieces[-1]["next"] is None
    ops = [cmd("project.open", offset=c["offset"], data=c["data"], final=c["next"] is None) for c in pieces]
    output = p.tools()["project.open"]["outputSchema"]
    r = p.both([*ops, STATE, cmd("project.save")])
    for i, piece in enumerate(pieces):
        validate(r[i], output)
        assert r[i]["opened"] == (piece["next"] is None) and r[i]["next"] == piece["next"]
    assert r[-2]["width"] == 1024 and r[-2]["undoDepth"] == 0
    assert payload(r[-1]) == payload(first)
    again = [cmd("project.save", offset=c["offset"], ifTarget=target()) for c in pieces]
    assert b"".join(map(payload,p.both([*ops,*again])[len(ops):])) == data
    p.both([*start, cmd("project.save", offset=49152), request(7), ADD, request(49152)],
           {3:"stale_target", 4:"out_of_range", 6:"stale_target"})
    p.both([ops[1], ops[0], ops[-1], create(), ops[1], STATE],
           {0:"stale_target", 2:"stale_target", 4:"replace_required"})
    continuing = dict(ops[1]["args"], replace=True, ifTarget=target(1))
    r = p.both([create(), cmd("project.open", **ops[0]["args"], replace=True, ifTarget=target()),
                PEN, STATE, cmd("project.open", **continuing), STATE], {4:"stale_target"})
    assert r[-1] == r[3]


def color_vectors(p):
    table = decode((Path(__file__).resolve().parents[3] / "product/slpj/format.json").read_bytes())
    exact = bytes.fromhex(table["compatibility"]["v3"]["hex"])
    start, save = cmd("project.open", data=b64(exact)), cmd("project.save")
    read = cmd("document.render", region=region(64, 0, 65, 2))
    cap = p.tools()
    steps = [start, STATE, read, save, cmd("view.render", width=65, height=2),
             cmd("color.pick", x=64, y=1), cmd("document.export", region=region(64, 0, 65, 2)),
             ADD, save]
    r = p.both(steps)
    for result, step in zip(r, steps):
        validate(result, cap[step["op"]]["outputSchema"])
    assert r[0]["target"] == target(0, 7) and r[1]["dpi"] == 600
    paper, ink, color, empty = r[1]["layers"]
    assert paper["paper"] and not ink["color"] and ink["locked"] and ink["tiles"] == 1
    assert color["color"] and color["id"] == 7 and color["visible"] and color["tiles"] == 1
    assert empty["color"] and empty["locked"] and empty["tiles"] == 0 and not empty["visible"]
    assert color["name"] == empty["name"] == "彩" and r[1]["lastLayerId"] == 1 << 60
    assert r[2]["rgba16"] == [65529, 65530, 65531, 65535, 32769, 0, 65535, 65535]
    assert r[4]["rgba16"][-4:] == r[2]["rgba16"][-4:]
    assert 1 < r[5]["density"] < 100 and payload(r[3], 3) == exact
    png = base64.b64decode(r[6]["data"], validate=True)
    assert struct.unpack_from(">IIBB", png, 16) == (1, 2, 16, 6)
    assert r[7]["target"]["layer"] == (1 << 60) + 1 and payload(r[8], 3) != exact

    # Three adjacent unsigned IDs above the signed range must stay distinct
    # in JSON, on disk and in both guards. Exhaustion must never wrap to 0.
    top = (1 << 64) - 1
    high = bytearray(exact)
    struct.pack_into("<QQ", high, 32, top-1, top-2)  # last issued and project
    struct.pack_into("<Q", high, 56, top-1)          # first layer
    struct.pack_into("<I", high, len(high)-4, zlib.crc32(high[:-4]))
    at = target(1, top)
    r = p.both([cmd("project.open", data=b64(high)), STATE, save, ADD, STATE, save,
                cmd("project.open", savedTarget=at, replace=True, ifTarget=at),
                STATE, ADD, STATE, save], {8:"invalid_state"})
    assert r[0]["projectId"] == top-2 and r[1]["layers"][1]["id"] == top-1
    assert payload(r[2], 3) == high and r[3]["target"] == at and r[4]["lastLayerId"] == top
    assert r[6]["target"] == dict(document=2, revision=0, layer=top)
    assert r[7] == r[9] and r[7]["layers"] == r[4]["layers"]
    assert payload(r[5], 3) == payload(r[10], 3)

    broken = bytearray(exact)
    broken[-5] ^= 1
    # A bad upload must leave the current edit, Undo and the previous save intact.
    r = p.both([start, save, packets(down(45, 1), UP), STATE, RENDER,
                cmd("project.open", data=b64(broken), replace=True, ifTarget=target(1, 7)),
                STATE, RENDER, UNDO, save, REDO, save], {5: "invalid_project"})
    assert r[3:5] == r[6:8] and r[3]["undoDepth"] == 1 and r[8]["redoDepth"] == 1
    assert payload(r[9], 3) == exact and payload(r[11], 3) != exact

    # A local proposal on a reopened color layer still needs review. Its
    # accepted ink is a separate layer and is the only new content saved.
    at = target(0, 7)
    accept = cmd("proposal.accept", request=1, ifTarget=at)
    r = p.both([start, cmd("proposal.prepare", region=region(0, 0, 65, 2), ifTarget=at),
                cmd("proposal.dispatch", request=1, consent=True),
                cmd("proposal.receive", request=1, source=at, dabs=[dict(x=64, y=1, radius=1, alpha=53719)]),
                accept, cmd("proposal.compare", request=1), accept, STATE, RENDER,
                UNDO, RENDER, REDO, STATE, RENDER, save,
                cmd("project.open", savedTarget=target(3, 7), replace=True, ifTarget=target(3, 7)),
                STATE, RENDER, save], {4: "review_required"})
    assert r[5]["original"] == r[10] and r[5]["proposed"] == r[8] == r[13] == r[17]
    assert r[5]["original"] != r[5]["proposed"] and r[6]["committed"]
    assert r[7]["layers"][:-1] == [paper, ink, color, empty]
    assert not r[7]["layers"][-1]["color"] and r[7]["layers"][-1]["id"] == (1 << 60) + 1
    assert r[12]["layers"] == r[16]["layers"] and r[16]["lastLayerId"] == (1 << 60) + 2
    assert r[16]["target"] == dict(document=2, revision=0, layer=7) and not r[16]["undoDepth"]
    assert payload(r[14], 3) == payload(r[18], 3) != exact

    # Legacy straight sRGB enters the color path only if it survives conversion.
    legacy = bytearray.fromhex(table["compatibility"]["v1"]["hex"])
    legacy[-12:-9] = bytes(3)
    struct.pack_into("<I", legacy, len(legacy)-4, zlib.crc32(legacy[:-4]))
    imported = p.both([cmd("project.open", data=b64(legacy)), STATE, save])
    assert imported[1]["layers"][1]["color"] and payload(imported[2], 3)[4] == 3


def color_stream(p):
    # Independent encoder for all 65,536 alpha values with non-neutral color.
    def crc(record):
        return record + struct.pack("<I", zlib.crc32(record))
    data = bytearray(struct.pack("<4sHBBIIIIQQQHHI", b"SLPJ", 3, 3, 1, 256, 256, 72,
                                 1, 1, 5, 71, 64, 0, 16))
    data += struct.pack("<QHHII", 1, 5, 65535, 0, 16)
    for y in range(4):
        for x in range(4):
            tile = bytearray(struct.pack("<HHI", x, y, 64*64*8))
            for v in range(64):
                for u in range(64):
                    n = 256*(64*y+v) + 64*x+u
                    channels = (n, n//2, n//3, n)
                    tile += struct.pack("<HHHH", *channels)
            data += crc(tile)
    data = crc(data)
    step = 49152
    offsets = range(0, len(data), step)
    commands = [cmd("project.open", data=b64(data[i:i+step]), offset=i,
                    final=i+step >= len(data)) for i in offsets]
    commands += [cmd("project.save", ifTarget=target(), offset=i) for i in offsets]
    result = p.both(commands)
    assert result[len(offsets)-1]["opened"] and len(offsets)>10
    assert b"".join(payload(v, 3) for v in result[len(offsets):]) == data

    # The proposal is a preview. Consent covers only the chosen alpha region.
    ops = commands[:len(offsets)]
    scope = region(5, 128, 13, 136)
    r = p.both([*ops, cmd("proposal.prepare", region=scope, ifTarget=target()),
                cmd("proposal.dispatch", request=1, consent=False),
                cmd("proposal.dispatch", request=1, consent=True),
                cmd("proposal.receive", request=1, source=target(),
                    dabs=[dict(x=8, y=131, radius=2, alpha=45001)]),
                cmd("proposal.compare", request=1), cmd("project.save"), STATE,
                cmd("proposal.reject", request=1), cmd("project.save")],
               {len(ops)+1: "consent_required"})[len(ops):]
    assert r[2]["alpha16"] == [y*256+x for y in range(128, 136) for x in range(5, 13)]
    assert r[4]["original"]["rgba16"] != r[4]["proposed"]["rgba16"]
    assert r[6]["target"] == target() and not r[6]["undoDepth"]
    assert payload(r[5], 3) == payload(r[8], 3) == data[:step]


def project_checks(p):
    vectors(p)
    stale(p)
    chunks(p)
    color_vectors(p)
    color_stream(p)
