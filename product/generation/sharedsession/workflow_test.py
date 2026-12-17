# SPDX-License-Identifier: Apache-2.0
"""Use the real Studio session and stdio MCP together. Only the test host
receives synthetic human gestures. Neither assistant mode gets a file path.
"""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from e2e import (ASSISTANT, ENV, NAMES, STUDIO, decode, encode, initialize, make_png,
                 pixels, process, receive, region, rpc, run, send)
from harness import Product, STATE, cmd, target
from project_checks import b64, payload


def standalone(folder, data):
    # Check a real file written by Studio through the memory-only CLI/MCP
    # bridge. Reassemble every chunk, including the retained alpha on layer 1.
    p = Product(ASSISTANT, folder)
    chunk = 49152
    offsets = range(0, len(data), chunk)
    opens = [cmd("project.open", data=b64(data[n:n+chunk]), offset=n, final=n+chunk >= len(data))
             for n in offsets]
    saves = [cmd("project.save", offset=n, ifTarget=target()) for n in offsets]
    results = p.both([*opens, STATE, cmd("brush.stabilization", value=25),
                      cmd("document.render", region=region(850,545,851,546)), *saves])
    state, brush, mark = results[len(opens):len(opens)+3]
    assert state["brush"]["stabilization"] == 0 and brush["stabilization"] == 25
    assert len(state["layers"]) == 4 and all(layer["color"] for layer in state["layers"][1:])
    assert mark["rgba16"] == [65535,0,0,65535]
    assert b"".join(payload(r, 3) for r in results[-len(saves):]) == data


def exercise(host, files):
    def gui(action):
        send(host, action.encode("ascii"))
        s = receive(host)
        assert not s["providerCalls"]
        return s

    initial = gui("status")
    assert initial["layers"] == 1 and not initial["dirty"] and not initial["sharing"]
    assert not initial["stabilization"] and not initial["undo"]
    shared = gui("allow")
    assert shared["sharing"]
    selected = ("--session", shared.pop("id"))
    with process(ASSISTANT, *selected, "--mcp") as mcp:
        init, ready = initialize()
        send(mcp, encode(init))
        assert receive(mcp)["result"]["serverInfo"]["name"] == "slopigment_studio"
        send(mcp, encode(ready))
        serial = 0

        def request(method, params):
            nonlocal serial
            serial += 1
            send(mcp, encode(rpc(method, serial, params)))
            result = receive(mcp)
            assert result["id"] == serial
            return result

        def live(name, error=None, **args):
            result = request("tools/call", dict(name=name, arguments=args))["result"]
            msg = decode(result["content"][0]["text"])
            if error:
                assert result["isError"] and msg["error"]["code"] == error, msg
                return
            assert not result["isError"] and msg == result["structuredContent"], msg
            return msg

        def crop(x, y):
            key = live("live.state")["target"]
            return pixels(live("live.render", ifTarget=key, region=region(x,y,x+1,y+1)))

        tools = request("tools/list", {})["result"]["tools"]
        assert {t["name"] for t in tools} == NAMES and len(tools) == 4
        assert live("live.state") == run(*selected, "live.state")["result"]
        assert gui("ink")["undo"] == 1 and crop(820,510) == bytes([127,127,127,255])
        target_before = live("live.state")["target"]
        wet = gui("color-down")
        assert wet["drawing"] and wet["undo"] == 1 and wet["revision"] == target_before["revision"]
        live("live.state", "busy")
        live("live.render", "busy", ifTarget=target_before, region=region(846,546,847,547))
        colored = gui("color-up")
        assert not colored["drawing"] and colored["undo"] == 2 and colored["stabilization"] == 100
        assert crop(820,510) == bytes([188,188,188,255])
        assert crop(850,545) == bytes([255,0,0,255])
        area = region(959,539,961,540)
        patch = make_png(2, 1, bytes([11,188,79,255, 0,0,0,0]))
        before = live("live.state")["target"]
        # A pending proposal must not survive an intervening accepted edit.
        proposal = dict(ifTarget=before, region=area, png=patch)
        assert live("live.propose", **proposal)["status"] == "pending"
        assert live("live.state")["pending"]
        assert gui("preview")["undo"] == 2
        live("live.state", "busy")
        placed = gui("place")
        assert placed["layers"] == 2 and placed["pixel"] == [228,108,48,255]
        current = live("live.state")
        assert current["pending"] is None and current["undoDepth"] == 3
        live("live.propose", "stale_target", **proposal)
        proposal["ifTarget"] = current["target"]
        live("live.propose", "unsupported_field", **proposal, path="unused")
        assert live("live.propose", **proposal)["status"] == "pending"
        for op in ("live.accept", "project.open", "brush.stabilization", "preview.shareAccept"):
            assert request("tools/call", dict(name=op, arguments={}))["error"]["code"] == -32602
        assert live("live.state")["pending"]
        review = gui("review")
        assert review["undo"] == 3 and review["before"] == 0xe46c30 and review["after"] == 0x0bbc4f
        assert review["pixel"] == placed["pixel"]
        live("live.state", "busy")
        accepted = gui("accept")
        assert accepted["undo"] == 4 and accepted["layers"] == 3
        assert accepted["pixel"] == [11,188,79,255] and crop(959,539) == bytes(accepted["pixel"])
        assert crop(960,539) == bytes([32,108,192,255])
        assert gui("undo")["pixel"] == placed["pixel"]
        assert gui("redo")["pixel"] == accepted["pixel"]
        saved = gui("files")
        assert not saved["dirty"] and saved["sharing"] and saved["undo"] == 4
        data = (files / "sheet.slpj").read_bytes()
        assert data[:4] == b"SLPJ" and selected[1].encode() not in data
        assert "合成見本".encode() not in data
        (files / "broken.slpj").write_bytes(data[:-1])
        proposal["ifTarget"] = live("live.state")["target"]
        waiting = live("live.propose", **proposal)["proposal"]
        for command in ("broken", "keep"):
            assert gui(command) == saved
            assert live("live.state")["pending"] == waiting
        loaded = gui("reload")
        assert not loaded["sharing"] and loaded["document"] != saved["document"]
        assert loaded["layers"] == 3 and loaded["pixel"] == saved["pixel"]
        assert loaded["stabilization"] == 100 and not loaded["undo"] and not loaded["dirty"]
        live("live.state", "session_unavailable")
        new = gui("allow")
        assert new["id"] != selected[1]
        live("live.state", "session_unavailable")
        fresh = ("--session", new["id"])
        snapshot = run(*fresh, "live.state")["result"]
        assert snapshot["pending"] is None and snapshot["target"]["document"] == loaded["document"]
        assert snapshot["target"]["scope"] != proposal["ifTarget"]["scope"]
        stale = run(*fresh, "--jsonl", records=[cmd("live.propose", **proposal)], code=1)
        assert stale[0]["error"]["code"] == "stale_target"
        # After reopening there is no prompt, edit or history. A pending
        # local proposal alone still requires a decision before replacement.
        proposal["ifTarget"] = snapshot["target"]
        waiting = run(*fresh, "--jsonl", records=[cmd("live.propose", **proposal)])[0]["result"]["proposal"]
        assert run(*fresh, "live.state")["result"]["pending"] == waiting
        assert gui("keep") == dict(loaded, sharing=True)
        assert run(*fresh, "live.state")["result"]["pending"] == waiting
        assert gui("revoke") == loaded
        assert run(*fresh, "live.state", code=1)["error"]["code"] == "session_unavailable"
        assert gui("preview")["undo"] == 0 and gui("discard") == loaded
        edited = gui("edit-copy")
        assert edited["undo"] == 1 and not edited["dirty"] and not edited["sharing"]
        assert (files / "sheet.slpj").read_bytes() == data != (files / "edited.slpj").read_bytes()
        return data


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=ENV["XDG_RUNTIME_DIR"]) as temp:
        root = Path(temp)
        files, runtime, isolated = (root / name for name in ("files", "runtime", "isolated"))
        for directory in (files, runtime, isolated):
            directory.mkdir(mode=0o700)
        ENV.update(dict.fromkeys(ENV, str(runtime)))
        with process(STUDIO, "--workflow", cwd=files) as host:
            project = exercise(host, files)
            send(host, b"quit")
        assert not list(runtime.iterdir())
        assert {p.name for p in files.iterdir()} == {
            "sheet.slpj", "edited.slpj", "broken.slpj", "sheet.psd", "sheet.png"}
        standalone(isolated, project)
    print("Studio pen, color, F8, opt-in MCP, export, editable reopen and grant expiry passed")
