# SPDX-License-Identifier: Apache-2.0
"""Stage the offline peers in a private build directory. Never search the real PATH."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

host, proxy = map(Path, sys.argv[1:])
with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
    root = Path(tmp).resolve()
    package = root / "試験 Studio"
    package.mkdir()
    studio = shutil.copy2(host, package / host.name)
    shutil.copy2(host, package / ("codex" + host.suffix))
    shutil.copy2(proxy, package / proxy.name)
    env = {k: os.environ[k] for k in ("SystemRoot", "windir") if k in os.environ}
    for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "CODEX_HOME",
                "TMP", "TEMP", "TMPDIR", "XDG_RUNTIME_DIR"):
        env[key] = str(root)
    env["PATH"] = str(package)
    env["LANG"] = "C.UTF-8"
    subprocess.run([studio, "--test"], env=env, cwd=root, timeout=110, check=True)
    assert not any(p.name.startswith(("slopigment-", "Slopigment-", ".slopigment-"))
                   or p.suffix in (".png", ".toml") for p in root.iterdir())
