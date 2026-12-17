# SPDX-License-Identifier: Apache-2.0
"""Stage an isolated Studio with only the offline fixture on its search path."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

host, assistant = map(Path, sys.argv[1:])
with tempfile.TemporaryDirectory(dir=Path.cwd()) as root:
    runtime = Path(root).resolve()
    package = runtime / ('日本語 Studio' if os.name == 'nt' else '日本語 "Studio" \\ $ &')
    package.mkdir()
    studio = Path(shutil.copy2(host, package / host.name))
    peer = package / ('codex' + host.suffix)
    env = {k: os.environ[k] for k in ('SystemRoot', 'windir') if k in os.environ}
    for name in ('HOME', 'USERPROFILE', 'APPDATA', 'LOCALAPPDATA', 'CODEX_HOME',
                 'TMP', 'TEMP', 'TMPDIR', 'XDG_RUNTIME_DIR'):
        env[name] = str(runtime)
    env['PATH'] = str(package)
    env['LANG'] = 'C.UTF-8'

    def run(mode):
        subprocess.run([studio, mode], env=env, cwd=runtime, check=True, timeout=75)
        assert not list(runtime.glob('.slopigment-*'))
        assert not list(runtime.glob('slopigment-*'))
        assert not (runtime / 'config.toml').exists()

    shutil.copy2(host, peer)
    run('--missing')
    if os.name != 'nt':
        link = package / assistant.name
        link.symlink_to(assistant)
        run('--missing')
        link.unlink()
    shutil.copy2(assistant, package / assistant.name)
    peer.unlink()
    run('--missing-cli')
    shutil.copy2(host, peer)
    run('--test')
    cfg = runtime / 'config.toml'
    sample = b'[mcp_servers.other]\ncommand="offline"\n[mcp_servers."second"]\nenabled=true\n'
    cfg.write_bytes(sample)
    subprocess.run([studio, '--coexist'], env=env, cwd=runtime, check=True, timeout=30)
    assert cfg.read_bytes() == sample
