# SPDX-License-Identifier: Apache-2.0
"""Prepare the SDK and locked SCons environment for an explicit sf32lb57 installation."""

import os
import platform
import shutil
import socket
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
IDF = ROOT.parents[1]
SDK = ROOT / 'SiFli-SDK'
REVISION = '08a1178d01e1e79b8d6ca6ca655bca5f5d87d1d2'
MODULES = (
    (IDF, 'components/sifli/SiFli-SDK', 'tools/locks/default/uv.lock'),
    (SDK, 'middleware/bluetooth', 'Kconfig'),
    (SDK, 'tools/SiliconSchema', '.git'),
    (IDF, 'components/mbedtls/mbedtls', 'tf-psa-crypto/CMakeLists.txt'),
)


def pinned(parent, path):
    entry = subprocess.check_output(['git', 'ls-tree', 'HEAD', '--', path], cwd=parent, text=True).split()
    if entry[:2] != ['160000', 'commit']:
        sys.exit(f'Missing gitlink for {path}. Clone the compatibility release with Git.')
    return entry[2]


def check_module(parent, path, marker):
    expected = pinned(parent, path)
    directory = parent / path
    if directory == SDK and expected != REVISION:
        sys.exit('SiFli SDK gitlink differs from the supported release. Check out a matching release tag.')
    if not (directory / '.git').exists():
        return False
    revision = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=directory, text=True).strip()
    if revision != expected or not (directory / marker).exists():
        sys.exit(
            f'{path}: expected {expected}, found {revision}. Save local edits, then run '
            f'git -C "{parent}" submodule update --init --checkout -- {path}.'
        )
    return True


def preflight(tools):
    host = (platform.system(), platform.machine().lower())
    if host not in {('Darwin', 'arm64'), ('Linux', 'x86_64')}:
        if host not in {('Darwin', 'x86_64'), ('Linux', 'aarch64'), ('Windows', 'amd64'), ('Windows', 'x86')}:
            sys.exit(f'No SF32LB57 toolchain for {host}. Use macOS arm64 or Linux x86_64.')
        print(f'Experimental SF32LB57 host: {host}', file=sys.stderr)
    if not shutil.which('git') or not (IDF / '.git').exists():
        sys.exit('Install Git and clone the compatibility release. A GitHub source ZIP omits submodules.')
    tools.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryFile(dir=tools):
        pass
    missing = False
    for parent, path, marker in MODULES:
        if parent == SDK and not (SDK / '.git').exists():
            continue
        if not check_module(parent, path, marker):
            missing = True
    if missing:
        # Mirrors or a proxy can still work without local DNS.
        for name in ('github.com', 'pypi.org', 'files.pythonhosted.org'):
            try:
                socket.getaddrinfo(name, 443)
            except socket.gaierror:
                print(f'Cannot resolve {name}. Check network, HTTPS proxy or offline cache.', file=sys.stderr)


def install(tools, uv):
    for parent, path, marker in MODULES:
        if check_module(parent, path, marker):
            continue
        subprocess.run(
            ['git', 'submodule', 'update', '--init', '--checkout', '--depth', '1', '--', path],
            cwd=parent,
            check=True,
        )
        if not check_module(parent, path, marker):
            sys.exit(f'Unable to initialize {path}. Check submodule URLs and retry.')
    env = dict(os.environ, UV_PROJECT_ENVIRONMENT=str(tools / f'sifli-{REVISION[:8]}'))
    subprocess.run(
        [uv, 'sync', '--frozen', '--no-install-project', '--python', '3.13'],
        cwd=SDK / 'tools/locks/default',
        env=env,
        check=True,
    )


if __name__ == '__main__':
    try:
        if sys.argv[1] == '--check':
            preflight(Path(sys.argv[2]).expanduser().resolve())
        else:
            install(Path(sys.argv[1]).expanduser().resolve(), sys.argv[2])
    except subprocess.CalledProcessError as exc:
        step = 'SDK Git checkout' if exc.cmd[0] == 'git' else 'Python 3.13 / uv sync'
        sys.exit(f'{step} failed. Check network, proxy and disk space, then rerun install.sh sf32lb57.')
    except OSError as exc:
        sys.exit(f'SiFli setup failed: {exc}. Check Git, IDF_TOOLS_PATH and write access.')
