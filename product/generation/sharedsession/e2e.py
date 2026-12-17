# SPDX-License-Identifier: Apache-2.0
"""A live, foreground Studio test host and the shipped stdio executable.
All artwork is generated here or supplied by the embedded synthetic examples.
"""
import base64
import binascii
from contextlib import contextmanager
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools/assistant/tests"))
from harness import EXPECTED, cmd, decode, encode, initialize, lines, region, rpc, tool, validate

STUDIO, ASSISTANT = sys.argv[1:]
ENV = {k: os.environ[k] for k in ("XDG_RUNTIME_DIR", "TMPDIR", "TEMP", "TMP")}
NAMES = {"live.state", "live.render", "live.propose", "live.cancel"}
URI = "slopigment://studio/local-sharing"


@contextmanager
def process(*args, cwd=None):
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, env=ENV, cwd=cwd) as child:
        try:
            yield child
        finally:
            child.stdin.close()
            rc = child.wait(timeout=8)
            diagnostics = child.stderr.read()
            assert rc == 0 and not diagnostics, (rc, diagnostics[:500])
            assert not child.stdout.read(), "unsolicited output"


def send(child, data):
    child.stdin.write(data + b"\n")
    child.stdin.flush()


def receive(child):
    line = child.stdout.readline()
    assert line.endswith(b"\n"), "short stdio frame"
    return decode(line)


def run(*args, records=None, code=0, env=ENV):
    result = subprocess.run([ASSISTANT, *args], input=lines(records or []), env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=12)
    assert result.returncode == code, (result.returncode, result.stdout[:500], result.stderr[:300])
    assert not result.stderr
    if records is None:
        return decode(result.stdout)
    replies = [decode(row) for row in result.stdout.splitlines()]
    assert len(replies) == len(records)
    return replies


def make_png(w, h, data, kind=6):
    def chunk(tag, b):
        return struct.pack(">I", len(b)) + tag + b + struct.pack(">I", binascii.crc32(tag+b))

    assert len(data) == 4*w*h
    header = struct.pack(">IIBBBBB", w, h, 8, kind, 0, 0, 0)
    rows = b"".join(b"\0"+data[y*4*w:(y+1)*4*w] for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
           + chunk(b"IDAT", zlib.compress(rows, level=0)) + chunk(b"IEND", b""))
    return base64.b64encode(png).decode()


def pixels(result):
    """Decode without the product reader, including all four channels."""
    assert result["encoding"] == "base64" and result["mimeType"] == "image/png"
    png = base64.b64decode(result["png"], validate=True)
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    at = 8
    parts = {}
    while at < len(png):
        n, tag = struct.unpack_from(">I4s", png, at)
        body = png[at+8:at+8+n]
        crc, = struct.unpack_from(">I", png, at+8+n)
        assert binascii.crc32(tag+body) == crc
        parts[tag] = parts.get(tag, b"") + body
        at += 12+n
    assert list(parts) == [b"IHDR", b"sRGB", b"IDAT", b"IEND"] and not parts[b"IEND"]
    w, h, depth, kind, compression, filt, interlace = struct.unpack(">IIBBBBB", parts[b"IHDR"])
    assert (w, h, depth, kind, compression, filt, interlace) == (result["width"], result["height"], 8, 6, 0, 0, 0)
    stream = zlib.decompressobj()
    rows = stream.decompress(parts[b"IDAT"]) + stream.flush()
    assert stream.eof and not stream.unused_data and not stream.unconsumed_tail
    step = 1+4*w
    assert len(rows) == step*h and rows[::step] == bytes(h)
    return b"".join(rows[i+1:i+step] for i in range(0, len(rows), step))


def docs():
    assert run("live.state", code=1)["error"]["code"] == "unknown_operation"
    operations = run("capabilities")["result"]["operations"]
    assert len(operations) == len(EXPECTED) and {x["id"] for x in operations} == EXPECTED
    assert not NAMES.intersection(EXPECTED)
    for bad in ("", "../", "a"*31, "b"*33, "z"*32, "/"+"0"*31, "A"*32):
        assert run("--session", bad, "live.state", code=2)["error"]["code"] == "invalid_session"
    spec = run("--live-tools")
    assert spec == decode(Path(__file__).with_name("tools.json").read_bytes())
    assert spec["mode"] == "studio" and spec["offline"] and not spec["autoAccept"] and not spec["providers"]
    assert spec["guide"] == URI
    assert {entry["name"] for entry in spec["tools"]} == NAMES and len(spec["tools"]) == 4
    for item in spec["tools"]:
        assert item["annotations"]["readOnlyHint"] == (item["name"] in ("live.state", "live.render"))
        assert not item["annotations"]["openWorldHint"]
        assert item["inputSchema"]["additionalProperties"] is False
        assert item["outputSchema"]["additionalProperties"] is False
        assert not item["_meta"]["automaticRetry"] and item["_meta"]["precondition"]
        assert {"busy", "session_unavailable"} <= set(item["_meta"]["errors"])
        example = item["_meta"]["example"]
        assert example["op"] == item["name"] and example["version"] == 1
        validate(example["args"], item["inputSchema"])
    return spec


def workflow(host, spec):
    runtime = Path(ENV["XDG_RUNTIME_DIR"])
    def gui(action):
        send(host, action.encode())
        state = receive(host)
        assert state["providerCalls"] == 0
        return state

    initial = gui("status")
    assert not initial["dirty"] and initial["layers"] == 1 and not initial["revision"]
    assert run("--session", "0"*32, "live.state", code=1)["error"]["code"] == "session_unavailable"
    assert not list(runtime.iterdir())
    ident = gui("allow").pop("id")
    assert re.fullmatch(r"[0-9a-f]{32}", ident)
    selected = ("--session", ident)
    if os.name == "posix":
        directory, = runtime.iterdir()
        assert directory.name == ".slopigment-"+ident
        assert stat.S_ISDIR(directory.lstat().st_mode) and stat.S_IMODE(directory.stat().st_mode) == 0o700
        listener, = directory.iterdir()
        assert stat.S_ISFIFO(listener.lstat().st_mode) and stat.S_IMODE(listener.stat().st_mode) == 0o600
        assert listener.stat().st_uid == directory.stat().st_uid == os.geteuid()
        # The enclosing CTest directory stays private throughout this test.
        for entry, mode in ((runtime, 0o755), (directory, 0o750), (listener, 0o640)):
            original = stat.S_IMODE(entry.stat().st_mode)
            try:
                entry.chmod(mode)
                assert run(*selected, "live.state", code=1)["error"]["code"] == "session_unavailable"
            finally:
                entry.chmod(original)
        with tempfile.TemporaryDirectory(dir=runtime) as temp:
            root = Path(temp)
            other = dict(ENV, XDG_RUNTIME_DIR=temp)
            # A different private root or a symlink cannot redirect the proxy.
            (root / directory.name).symlink_to(directory, target_is_directory=True)
            assert run(*selected, "live.state", code=1, env=other)["error"]["code"] == "session_unavailable"
            (root / directory.name).unlink()
            (root / directory.name).mkdir(mode=0o700)
            assert run(*selected, "live.state", code=1, env=other)["error"]["code"] == "session_unavailable"
            assert not list((root / directory.name).iterdir())
            (root / directory.name / "listen").symlink_to(listener)
            assert run(*selected, "live.state", code=1, env=other)["error"]["code"] == "session_unavailable"

    assert run(*selected, "capabilities") == spec
    cli = run(*selected, "call", "live.state")["result"]
    # Execute the launch examples as written in the user guide.
    manual = Path(__file__).with_name("STATUS.ja.md").read_text(encoding="utf-8")
    state_example, = re.findall(r"```json\n(.*?)\n```", manual, re.S)
    rpc_example, = re.findall(r"```jsonl\n(.*?)\n```", manual, re.S)
    assert run(*selected, "--jsonl", records=[decode(state_example)])[0]["result"] == cli
    wire = []
    with process(ASSISTANT, *selected, "--stdio") as stdio:
        for row in rpc_example.splitlines():
            send(stdio, row.encode())
            if "id" in decode(row):
                wire.append(receive(stdio))
    assert [row["id"] for row in wire] == [1, 2, 3]
    assert wire[1]["result"]["tools"] == spec["tools"] and wire[2]["result"]["structuredContent"] == cli
    assert cli["width"] == 1920 and cli["height"] == 1080 and cli["layerCount"] == 1
    assert cli["visible"] == region(0, 0, 1920, 1080)
    target = cli["target"]
    assert (target["document"], target["layer"], target["revision"]) == (1, 1, 0)
    assert ident not in str(cli) and cli["pending"] is None and cli["editable"]
    table = {entry["name"]: entry for entry in spec["tools"]}
    examples = {}
    for name, entry in table.items():
        assert run(*selected, "describe", name) == entry
        example = run(*selected, "example", name)
        assert example == entry["_meta"]["example"]
        if name != "live.state":
            example["args"]["ifTarget"] = target
        examples[name] = example
    state, crop, candidate, cancel = (examples[k] for k in ("live.state", "live.render", "live.propose", "live.cancel"))
    direct = run(*selected, "call", "live.render", encode(crop["args"]).decode())["result"]
    assert direct["target"] == target and pixels(direct) == b"\xff"*16
    batch = run(*selected, "--jsonl", records=[state, crop, candidate, state, cancel, state])
    assert all(row["ok"] for row in batch)
    for row in batch:
        validate(row["result"], table[row["op"]]["outputSchema"])
    assert batch[0]["result"] == batch[5]["result"] == cli
    assert pixels(batch[1]["result"]) == b"\xff"*16
    assert batch[2]["result"]["proposal"] == batch[3]["result"]["pending"] == 1
    assert batch[4]["result"]["status"] == "cancelled" and gui("status") == initial

    refused = [cmd(name) for name in ("live.accept", "live.connect", "proposal.accept", "proposal.dispatch",
               "project.open", "project.save", "brush.stabilization", "studio.stabilization",
               "workspace.key", "pen.samples", "document.create", "preview.shareStart", "preview.shareAccept")]
    bad = run(*selected, "--jsonl", code=1, records=[*refused, dict(state, version=2),
              dict(state, session=ident), b'{"op":"live.state","op":"live.state"}',
              b"!"*(spec["limits"]["frameBytes"]+1), state])
    assert [r["error"]["code"] for r in bad[:-1]] == (["unknown_operation"]*len(refused)
            + ["out_of_range", "unsupported_field", "invalid_json", "input_limit"])
    assert bad[-1]["result"] == cli
    assert gui("status") == initial

    legacy = run(*selected, "--mcp", records=[initialize("2024-11-05")[0],
                 rpc("tools/list", 1), tool(2, "live.state")])
    assert legacy[0]["result"]["protocolVersion"] == "2024-11-05"
    assert all("outputSchema" not in t for t in legacy[1]["result"]["tools"])
    assert "structuredContent" not in legacy[2]["result"]
    assert decode(legacy[2]["result"]["content"][0]["text"]) == cli

    with process(ASSISTANT, *selected, "--mcp") as mcp:
        counter = 0

        def request(method, params=None):
            nonlocal counter
            counter += 1
            send(mcp, encode(rpc(method, counter, params)))
            reply = receive(mcp)
            assert reply["jsonrpc"] == "2.0" and reply["id"] == counter
            return reply

        def call(name, error=None, **args):
            reply = request("tools/call", {"name": name, "arguments": args})["result"]
            text = decode(reply["content"][0]["text"])
            if error:
                assert reply["isError"] and "structuredContent" not in reply and not text["ok"], text
                assert text["error"]["code"] == error and text["error"]["recovery"], text
                assert "catalog.describe" not in text["error"]["recovery"]
                return
            assert not reply["isError"] and text == reply["structuredContent"], str(reply)[:300]
            validate(args, table[name]["inputSchema"])
            validate(text, table[name]["outputSchema"])
            if name == "live.render":
                assert reply["content"][1] == dict(type="image", mimeType="image/png", data=text["png"])
            return text

        assert request("tools/list")["error"]["code"] == -32002
        init, ready = initialize()
        send(mcp, encode(init))
        hello = receive(mcp)["result"]
        assert hello["serverInfo"]["name"] == "slopigment_studio" and ident not in str(hello)
        send(mcp, encode(ready))
        assert request("tools/list")["result"]["tools"] == spec["tools"]
        assert request("resources/list")["result"]["resources"][0]["uri"] == URI
        guide = request("resources/read", dict(uri=URI))["result"]["contents"][0]["text"]
        assert all(name in guide for name in NAMES) and "--session ID --mcp" in guide
        assert request("resources/read", dict(uri="file:///never"))["error"]["code"] == -32002
        for item in refused:
            assert request("tools/call", dict(name=item["op"]))["error"]["code"] == -32602
        send(mcp, encode(tool(None, "live.propose", **candidate["args"])))
        assert call("live.state") == cli  # notifications cannot submit anything
        assert pixels(call("live.render", **crop["args"])) == b"\xff"*16
        area = crop["args"]["region"]
        png = candidate["args"]["png"]
        payload = dict(region=area, ifTarget=target, png=png)
        for field in ("provider", "command", "autoAccept", "path", "url", "session"):
            call("live.propose", "unsupported_field", **payload, **{field: "disabled"})
        call("live.render", "missing_field", region=area)
        call("live.render", "missing_field", ifTarget=target)
        call("live.state", "unsupported_field", path="unused")
        for wrong in (dict(document=2), dict(layer=2), dict(revision=1), dict(scope="9"*32)):
            call("live.propose", "stale_target", **dict(payload, ifTarget=dict(target, **wrong)))
        for r in (region(-1, 0, 2, 1), region(0, 0, 257, 1), region(0, 0, 1, 257), region(3, 2, 3, 3)):
            call("live.render", "out_of_range", ifTarget=target, region=r)
        call("live.render", "outside_view", ifTarget=target, region=region(1919, 0, 1921, 1))
        call("live.render", "invalid_type", ifTarget=target, region=dict(area, top=True))
        data = base64.b64decode(png)
        for value in ("A===", "abcd", png[:-4], make_png(2, 2, bytes(16), 2), make_png(1, 4, bytes(16)),
                      base64.b64encode(bytes(spec["limits"]["pngBytes"]+1)).decode(),
                      base64.b64encode(data+b"tail").decode(), base64.b64encode(data[:39]+bytes([data[39]^1])+data[40:]).decode()):
            call("live.propose", "invalid_png", **dict(payload, png=value))
        call("live.propose", "empty_image", **dict(payload, png=make_png(2, 2, bytes(16))))
        assert gui("status") == initial
        for action in ("dry", "down", "open-menu"):
            held = gui(action)
            assert held["drawing"] == (action == "down")
            call("live.render", "busy", **crop["args"])
            call("live.propose", "busy", **payload)
            assert gui("escape") == initial

        number = call("live.propose", **payload)["proposal"]
        assert call("live.state")["pending"] == number
        assert gui("status") == initial
        call("live.propose", "pending_proposal", **payload)
        call("live.cancel", "stale_proposal", ifTarget=target, proposal=number-1)
        assert call("live.cancel", ifTarget=target, proposal=number)["status"] == "cancelled"
        assert call("live.state") == cli and gui("status") == initial
        call("live.propose", **payload)
        assert call("live.state")["pending"]
        assert gui("review")["review"]
        assert gui("reject") == initial

        # Greater than the standalone JSON parser's string and line limits.
        raw = bytes((51, 140, 216, 255))*65536
        big = dict(region=region(0, 0, 256, 256), ifTarget=target)
        assert pixels(call("live.render", **big)) == b"\xff"*len(raw)
        image = make_png(256, 256, raw)
        assert len(image) > 262144
        number = call("live.propose", png=image, **big)["proposal"]
        assert call("live.cancel", ifTarget=target, proposal=number)["status"] == "cancelled"
        assert gui("status") == initial

        # Studio makes a real mark. The same MCP server observes that mark,
        # loses the older proposal and cannot replay the original target.
        call("live.propose", **payload)
        assert call("live.state")["pending"]
        ink = gui("stroke")
        assert ink["revision"] == ink["undo"] == 1 and ink["dirty"]
        call("live.propose", "stale_target", **payload)
        current = call("live.state")
        assert current["pending"] is None and current["undoDepth"] == 1
        current_target = current["target"]
        assert current_target == dict(target, revision=1)
        mark = pixels(call("live.render", ifTarget=current_target, region=area))
        assert mark[:4] == bytes((0, 0, 0, 255))
        payload["ifTarget"] = current_target
        number = call("live.propose", **payload)["proposal"]
        assert call("live.state")["pending"] == number
        assert gui("status") == ink
        seen = gui("review")
        assert seen["before"] == 0 and seen["after"] == 0xe85020 and seen["undo"] == 1
        call("live.cancel", "busy", ifTarget=current_target, proposal=number)
        accepted = gui("accept")
        assert accepted["undo"] == accepted["revision"] == accepted["layers"] == 2
        assert accepted["layer"] == 1 and accepted["pixel"] == [232, 80, 32, 255]
        call("live.render", "stale_target", ifTarget=current_target, region=area)

        def read():
            s = call("live.state")
            assert s["pending"] is None
            return pixels(call("live.render", ifTarget=s["target"], region=area))

        after = read()
        assert after[:4] == bytes(accepted["pixel"]) and after[4:8] == mark[4:8] and after[8:12] != mark[8:12]
        assert gui("undo")["undo"] == 1 and read() == mark
        assert gui("redo")["undo"] == 2 and read() == after
        gui("hide")
        assert read() == mark  # hidden upper layer must never be shared
        gui("hide")
        assert read() == after
        gui("lock")
        locked = call("live.state")
        assert not locked["editable"]
        call("live.propose", "invalid_state", **dict(payload, ifTarget=locked["target"]))
        gui("lock")
        gui("zoom")
        latest = call("live.state")
        assert latest["visible"]["left"] > 0 and latest["visible"]["top"] > 0
        offscreen = dict(region=region(0, 0, 2, 2), ifTarget=latest["target"])
        call("live.render", "outside_view", **offscreen)
        call("live.propose", "outside_view", **offscreen, png=png)
        visible = latest["visible"]
        x, y = visible["right"], visible["bottom"]
        assert pixels(call("live.render", ifTarget=latest["target"], region=region(x-1,y-1,x,y))) == b"\xff"*4
        call("live.render", "outside_view", ifTarget=latest["target"], region=region(x-1,y-1,x+1,y))
        call("live.propose", **dict(payload, ifTarget=latest["target"]))
        assert call("live.state")["pending"]
        old = gui("revoke")
        call("live.state", "session_unavailable")
        new = gui("allow")
        assert new.pop("id") != ident and old == new
        call("live.state", "session_unavailable")
        assert gui("revoke") == old

    assert run(*selected, "live.state", code=1)["error"]["code"] == "session_unavailable"
    assert not list(runtime.iterdir())


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=ENV["XDG_RUNTIME_DIR"]) as private:
        ENV.update(dict.fromkeys(ENV, private))
        spec = docs()
        with process(STUDIO, "--studio") as host:
            workflow(host, spec)
            send(host, b"quit")
    print("Studio and separate CLI/MCP: four live tools, synthetic PNG, human review, history, isolation and revoke passed")
