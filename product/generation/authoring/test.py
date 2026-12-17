# SPDX-License-Identifier: Apache-2.0
"""Stage only the test peer, the test Studio and the built local assistant."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

host, assistant = map(Path, sys.argv[1:])
with tempfile.TemporaryDirectory(dir=Path.cwd()) as folder:
    root = Path(folder).resolve()
    package = root / "試験 Studio"
    package.mkdir()
    exe = shutil.copy2(host, package / host.name)
    shutil.copy2(host, package / ("codex" + host.suffix))
    shutil.copy2(assistant, package / assistant.name)
    env = {k: os.environ[k] for k in ("SystemRoot", "windir") if k in os.environ}
    for name in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "CODEX_HOME",
                 "TMP", "TEMP", "TMPDIR", "XDG_RUNTIME_DIR"):
        env[name] = str(root)
    env.update(PATH=str(package), LANG="C.UTF-8")
    subprocess.run([exe, "--creative"], env=env, cwd=root, check=True, timeout=80)
    assert not list(root.glob(".slopigment-*"))
    assert not list(root.glob("slopigment-*"))
    assert not (root / "config.toml").exists()
    assert not (root / "fixture-failed").exists()
