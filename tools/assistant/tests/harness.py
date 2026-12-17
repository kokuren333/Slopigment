# SPDX-License-Identifier: Apache-2.0
"""Only the test host uses Python. All interaction with the product crosses stdio."""
import base64
import binascii
import os
from pathlib import Path
import json
import shutil
import struct
import subprocess
import zlib

EXPECTED = set("""
catalog.capabilities catalog.search catalog.describe catalog.example catalog.guide catalog.coverage
document.create document.state document.render document.export project.save project.open
layer.create layer.select layer.visible layer.lock layer.opacity history.undo history.redo
brush.set brush.profile brush.presets brush.register brush.stabilization color.density color.pick pen.samples pen.ink pen.cancel pen.last
pressure.control pressure.line pressure.preview workspace.state workspace.render workspace.control
workspace.key workspace.resize view.pan view.wheel view.render
proposal.prepare proposal.dispatch proposal.receive proposal.compare proposal.accept
proposal.reject proposal.cancel
""".split())
PROTOCOL = "2025-06-18"
URI = "slopigment://assistant/getting-started"


def encode(doc):
    return json.dumps(doc, ensure_ascii=False, separators=(",", ":")).encode()


def lines(records):
    return b"".join((r if isinstance(r, bytes) else encode(r)) + b"\n" for r in records)


def unique(pairs):
    obj = dict(pairs)
    assert len(obj) == len(pairs), "duplicate key in server reply"
    return obj


def decode(data):
    return json.loads(data, object_pairs_hook=unique)


def cmd(op, **args):
    return {"op": op, "args": args}


def rpc(method, number, params=None):
    obj = {"jsonrpc": "2.0", "method": method}
    if number is not None:
        obj["id"] = number
    if params is not None:
        obj["params"] = params
    return obj


def initialize(version=PROTOCOL):
    return [rpc("initialize", "start", {"protocolVersion": version, "capabilities": {},
                                       "clientInfo": {"name": "synthetic", "version": "1"}}),
            rpc("notifications/initialized", None)]


def tool(number, name, **args):
    return rpc("tools/call", number, {"name": name, "arguments": args})


def target(revision=0, layer=1):
    return {"document": 1, "revision": revision, "layer": layer}


def region(left, top, right, bottom):
    return dict(left=left, top=top, right=right, bottom=bottom)


def create(w=32, h=16):
    return cmd("document.create", width=w, height=h)


def packets(*samples, **args):
    return cmd("pen.samples", samples=samples, **args)


def down(x=4, y=6, pressure=512, **extra):
    return dict(action="down", x=x, y=y, pressure=pressure, **extra)


def move(x=12, y=6, pressure=512, **extra):
    return dict(action="update", x=x, y=y, pressure=pressure, **extra)


UP = {"action": "up"}
CANCEL = {"action": "cancel"}
RENDER = cmd("document.render")
STATE = cmd("document.state")
UNDO = cmd("history.undo")
REDO = cmd("history.redo")
ADD = cmd("layer.create")
PEN = packets(down(), move(), UP)


def pixel(render, x, y):
    return render["gray16"][y * render["width"] + x]


class Product:
    def __init__(self, exe, directory):
        # No source, data, accounts or guide files alongside the copy. Use a
        # second, empty directory as CWD, never the checkout or the build tree.
        self.root = Path(directory)
        self.cwd = self.root / "empty"
        self.cwd.mkdir()
        dist = self.root / "bin"
        dist.mkdir()
        self.exe = Path(shutil.copy2(exe, dist / Path(exe).name))
        self.successes = []

    def run(self, *args, data=b"", code=0):
        assert not list(self.cwd.iterdir())
        # The ordinary acceptance pass has an entirely empty environment. On
        # ptrace-restricted sanitizer runs allow only these two fixed diagnostics.
        env = {}
        if os.environ.get("ASAN_OPTIONS") == "detect_leaks=0":
            env = {"ASAN_OPTIONS": "detect_leaks=0", "UBSAN_OPTIONS": "halt_on_error=1"}
        result = subprocess.run([str(self.exe), *args], cwd=self.cwd, env=env, input=data,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20, check=False)
        assert result.returncode == code, (args, result.returncode, result.stderr[:400], result.stdout[:500])
        assert not result.stderr, result.stderr[:300]
        assert not list(self.cwd.iterdir()), "product wrote into its empty CWD"
        assert list(self.exe.parent.iterdir()) == [self.exe]
        assert set(self.root.iterdir()) == {self.cwd, self.exe.parent}
        return result.stdout.decode("utf-8", errors="strict")

    def one(self, *args):
        response = decode(self.run(*args))
        assert response["ok"] is True, response
        return response["result"]

    def jsonl(self, records, code=0):
        output = self.run("--jsonl", data=lines(records), code=code)
        frames = [decode(row) for row in output.split("\n") if row]
        assert len(frames) == len(records), (len(frames), len(records))
        return frames

    def mcp(self, records):
        output = self.run("--mcp", data=lines(records))
        assert output.endswith("\n") and "\n\n" not in output, "invalid MCP framing"
        frames = [decode(row) for row in output.rstrip("\r\n").split("\n")]
        for frame in frames:
            assert frame["jsonrpc"] == "2.0"
            assert set(frame) in ({"jsonrpc", "id", "result"}, {"jsonrpc", "id", "error"})
        return frames

    def tools(self):
        frames = self.mcp(initialize() + [rpc("tools/list", 0, {})])
        assert [x["id"] for x in frames] == ["start", 0]
        tools = frames[1]["result"]["tools"]
        table = {t["name"]: t for t in tools}
        assert len(tools) == len(table) and table.keys() == EXPECTED, table.keys() ^ EXPECTED
        return table

    def both(self, commands, failures=None):
        """Fresh processes. Require byte-independent, structured CLI/MCP parity."""
        failures = failures or {}
        cli = self.jsonl(commands, code=int(bool(failures)))
        frames = self.mcp(initialize() + [tool(i, c["op"], **c.get("args", {})) for i, c in enumerate(commands)])
        assert [r["id"] for r in frames] == ["start", *range(len(commands))]
        results = []
        for i, (c, a, b) in enumerate(zip(commands, cli, frames[1:])):
            assert "result" in b, (i, c["op"], b)
            call = b["result"]
            assert len(call["content"]) == 1 and call["content"][0]["type"] == "text"
            text = decode(call["content"][0]["text"])
            if i in failures:
                assert a["ok"] is False and a["error"]["code"] == failures[i], (i, c["op"], str(a)[:300])
                assert a["error"]["message"] and a["error"]["recovery"]
                assert call["isError"] is True and text == a and "structuredContent" not in call
                results.append(a["error"])
            else:
                assert a["ok"] is True and a["op"] == c["op"], (i, c["op"], str(a)[:300])
                assert call["isError"] is False, (i, c["op"], text)
                assert call["structuredContent"] == text == a["result"], (i, c["op"])
                results.append(a["result"])
                self.successes.append(c)
        return results


def validate(value, schema, path="result"):
    # Independent checker for the small JSON Schema vocabulary emitted here.
    if "type" not in schema:
        assert not schema, (schema, path)
        return
    kind = schema["type"]
    if isinstance(kind, list):
        assert kind[1:] == ["null"]
        if value is None:
            return
        kind = kind[0]
    if kind == "object":
        assert type(value) is dict, path
        assert set(schema.get("required", [])) <= value.keys(), path
        if "oneOf" in schema:
            branches = schema["oneOf"]
            assert all(set(b) == {"required"} for b in branches)
            assert sum(set(b["required"]) <= value.keys() for b in branches) == 1, path
            if {"gray16", "rgba16"} <= schema["properties"].keys():
                count = value["width"] * value["height"]
                if "rgba16" in value:
                    assert len(value["rgba16"]) == count*4
                else:
                    assert len(value["gray16"]) == count
        props = schema.get("properties", {})
        for k, v in value.items():
            if k in props:
                validate(v, props[k], path + "." + k)
            else:
                assert schema.get("additionalProperties", True), (path, k)
    elif kind == "array":
        assert type(value) is list and schema["minItems"] <= len(value) <= schema["maxItems"], path
        for v in value:
            validate(v, schema["items"], path + "[]")
    elif kind == "boolean":
        assert type(value) is bool, path
    elif kind == "integer":
        assert type(value) is int and schema["minimum"] <= value <= schema["maximum"], (path, value)
    elif kind == "string":
        assert type(value) is str, path
        if "enum" in schema:
            assert value in schema["enum"], (path, value)
        else:
            assert schema["minLength"] <= len(value) <= schema["maxLength"], path
    else:
        raise AssertionError((kind, path))


def decode_png(obj):
    """Separate PNG chunk, CRC, DEFLATE/Adler and scanline reader."""
    assert obj["mimeType"] == "image/png" and obj["encoding"] == "base64"
    data = base64.b64decode(obj["data"], validate=True)
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    i, chunks = 8, {}
    while i < len(data):
        length, name = struct.unpack_from(">I4s", data, i)
        start, end = i + 8, i + 8 + length
        crc, = struct.unpack_from(">I", data, end)
        assert binascii.crc32(data[i+4:end]) == crc
        assert name not in chunks
        chunks[name] = data[start:end]
        i = end + 4
    assert list(chunks) == [b"IHDR", b"IDAT", b"IEND"] and not chunks[b"IEND"]
    w, h, depth, color, compression, filt, interlace = struct.unpack(">IIBBBBB", chunks[b"IHDR"])
    assert (w, h) == (obj["width"], obj["height"])
    assert (depth, color, compression, filt, interlace) == (8, 0, 0, 0, 0)
    stream = zlib.decompressobj()
    image = stream.decompress(chunks[b"IDAT"]) + stream.flush()
    assert stream.eof and not stream.unused_data and not stream.unconsumed_tail
    assert len(image) == (w + 1) * h and not any(image[::w+1])
    return b"".join(image[i+1:i+w+1] for i in range(0, len(image), w+1))
