# SPDX-License-Identifier: Apache-2.0
"""Install the pinned platform SDK without activating a second IDF environment."""

import os
import shutil
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parent
sdk = root / 'SiFli-SDK'
if not shutil.which('uv'):
    sys.exit('Install uv for the SiFli Python 3.13 environment and retry.')
if not (sdk / 'middleware/bluetooth/Kconfig').exists() or not (sdk / 'tools/SiliconSchema/.git').exists():
    subprocess.run(
        ['git', 'submodule', 'update', '--init', '--checkout', '--recursive', 'components/sifli/SiFli-SDK'],
        cwd=root.parents[1],
        check=True,
    )
if (
    subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=sdk, text=True).strip()
    != '08a1178d01e1e79b8d6ca6ca655bca5f5d87d1d2'
):
    sys.exit('SiFli SDK revision mismatch. Check the submodule before continuing.')
if not (root.parent / 'mbedtls/mbedtls/tf-psa-crypto/CMakeLists.txt').exists():
    subprocess.run(
        ['git', 'submodule', 'update', '--init', '--checkout', 'components/mbedtls/mbedtls'],
        cwd=root.parents[1],
        check=True,
    )
tools = Path(os.getenv('IDF_TOOLS_PATH', Path.home() / '.espressif'))
subprocess.run(
    ['uv', 'sync', '--frozen', '--no-install-project', '--python', '3.13'],
    cwd=sdk / 'tools/locks/default',
    check=True,
    env=dict(os.environ, UV_PROJECT_ENVIRONMENT=str(tools / 'sifli-08a1178d')),
)
