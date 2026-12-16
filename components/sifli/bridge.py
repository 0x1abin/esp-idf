# SPDX-License-Identifier: Apache-2.0
"""Build the SDK in an isolated working directory, then package IDF's ELF."""

import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BOARD = os.getenv('SF_BOARD', 'sf32lb57-gyd7n6_hcpu')
BOARDS = Path(os.getenv('SF_BOARD_ROOT', ROOT / 'components/sifli_board/board'))
SDK = ROOT / 'SiFli-SDK'


def validate_layout(table):
    """Protect both the boot metadata below HCPU and the existing EPD data above it."""
    (flash,) = (mem for mem in table if mem.get('mem') == 'flash2')
    if int(flash['base'], 0) != 0x12000000:
        raise ValueError('Unexpected NOR base')
    boundary = 0x20000
    required = {'main': (0x20000, 0x3B2000), 'nvs': (0x3D2000, 0x6000)}
    for region in flash['regions']:
        start = int(region['offset'], 0)
        size = int(region['max_size'], 0)
        if start != boundary or size <= 0 or size % 4096 or start + size > 0x1000000:
            raise ValueError(f'Unsafe NOR region: {region}')
        if start < 0x3D8000 and required.pop(region['name'], None) != (start, size):
            raise ValueError('Invalid HCPU or NVS partition')
        boundary = start + size
    if required or boundary != 0x1000000:
        raise ValueError('Incomplete NOR layout')


def images(out):
    config = json.loads((out / 'sftool_param.json').read_text())
    expected = {
        0x12000000: ('ftab/ftab.bin', 0x8000),
        0x12010000: ('bootloader/bootloader.bin', 0x10000),
        0x12020000: ('main.bin', 0x3B2000),
    }
    if config['chip'] != 'SF32LB57' or config['memory'] != 'NOR':
        raise ValueError('Wrong SiFli device')
    args = []
    for image in config['write_flash']['files']:
        address = int(image['address'], 0)
        if address not in expected:
            raise ValueError(f'Unexpected or duplicate address {address:#x}')
        name, limit = expected.pop(address)
        path = out / name
        if (
            not path.resolve().is_relative_to(out.resolve())
            or path.resolve() != (out / image['path']).resolve()
            or not 0 < path.stat().st_size <= limit
        ):
            raise ValueError(f'Unsafe image at {address:#x}')
        args.append(f'{path}@{address:#x}')
    if expected:
        raise ValueError('Incomplete SiFli image set')
    return args


def report_size(elf, table):
    from elftools.elf.elffile import ELFFile

    subprocess.run(['arm-none-eabi-size', '-A', elf], check=True)
    with elf.open('rb') as stream:
        segments = [s.header for s in ELFFile(stream).iter_segments(type='PT_LOAD')]
    # Flash includes the load images for initialized RAM. RAM usage includes
    # BSS, stack and alignment holes up to the start of the runtime heap.
    for memory in table:
        for region in memory.get('regions', []):
            tag = region['tags'][0]
            if tag not in ('HCPU_FLASH_CODE', 'HCPU_RAM_DATA', 'PSRAM_DATA'):
                continue
            base = int(memory['base'], 0) + int(region['offset'], 0)
            capacity = int(region['max_size'], 0)
            used = 0
            for segment in segments:
                if tag == 'HCPU_FLASH_CODE':
                    addr, length = segment.p_paddr, segment.p_filesz
                else:
                    addr, length = segment.p_vaddr, segment.p_memsz
                if base <= addr < base + capacity and length:
                    used = max(used, addr + length - base)
            print(f'{tag:18} {base:#010x}  {used:8} / {capacity:8} bytes, {capacity - used:8} free')


def validate_platform(work, features):
    """Only accept response files produced by this SDK bridge and configuration."""
    manifest = json.loads((work / 'platform.json').read_text())
    if (
        manifest.get('version') != 1
        or manifest.get('board') != BOARD
        or manifest.get('features') != features
        or not manifest.get('objects')
        or not Path(manifest['script']).is_file()
        or manifest['link_digest'] != (work / 'platform.sha256').read_text()
    ):
        raise ValueError('Stale SiFli SDK inputs. Run idf.py fullclean build.')
    for name in ('sdk.rsp', 'net.rsp', 'link.rsp'):
        if hashlib.sha256((work / name).read_bytes()).hexdigest() != manifest['responses'].get(name):
            raise ValueError(f'Inconsistent SiFli {name}. Run idf.py fullclean build.')


def main():
    work, compiler, mode = sys.argv[1:4]
    work = Path(work).resolve()
    out = work / ('build_' + BOARD)
    if (
        not BOARD.endswith('_hcpu')
        or Path(BOARD).name != BOARD
        or not (BOARDS / BOARD[:-5] / 'hcpu/rtconfig.py').is_file()
    ):
        sys.exit(f'Invalid SiFli board {BOARD} in {BOARDS}')
    table = json.loads((BOARDS / BOARD / 'ptab.json').read_text())
    validate_layout(table)
    if mode == 'size':
        report_size(Path(sys.argv[4]), table)
        return
    if mode == 'flash':
        port = os.getenv('ESPPORT')
        if not port:
            sys.exit('Specify the board UART using idf.py -p PORT flash')
        subprocess.run(
            [
                'sftool',
                '-p',
                port,
                '-b',
                os.getenv('ESPBAUD', '1000000'),
                '-c',
                'SF32LB57',
                '-m',
                'nor',
                'write_flash',
                '--verify',
                *images(out),
            ],
            check=True,
        )
        return
    python = Path(
        os.getenv(
            'SIFLI_PYTHON',
            Path(os.getenv('IDF_TOOLS_PATH', Path.home() / '.espressif'))
            / 'sifli-08a1178d'
            / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python'),
        )
    )
    if not python.is_file() or not (SDK / 'middleware/bluetooth/Kconfig').exists():
        sys.exit('SiFli SDK missing. Run install.sh sf32lb57 and export.sh first.')
    # SCons uses Glob on the copied sources. Never compile stale files after
    # a driver is removed, even if an older build used the same board profile.
    for old in (work / 'aic').glob('src/*.c'):
        if not (ROOT / 'project' / old.relative_to(work)).is_file():
            old.unlink()
    shutil.copytree(ROOT / 'project', work, dirs_exist_ok=True)
    shutil.copytree(BOARDS / BOARD, work / BOARD, dirs_exist_ok=True)
    features = os.getenv('SF_FEATURES', 'core').split('-')
    config = ''.join((ROOT / 'profiles' / (name + '.conf')).read_text() + '\n' for name in features)
    for name in features:
        extra = BOARDS / BOARD / (name + '.conf')
        if extra.is_file():
            config += extra.read_text() + '\n'
    override = work / BOARD / 'proj.conf'
    if not override.exists() or override.read_text() != config:
        override.write_text(config)
    gcc = Path(compiler).parent
    env = dict(
        os.environ,
        SF_BOARD=BOARD,
        SF_FEATURES='-'.join(features),
        SIFLI_SDK=str(SDK),
        SIFLI_SDK_BOARD_SEARCH_PATH=str(BOARDS),
        RTT_EXEC_PATH=str(gcc),
        RTT_CC='gcc',
        PYTHONPATH=str(SDK / 'tools/build'),
        PATH=os.pathsep.join([str(python.parent), str(gcc), os.environ['PATH']]),
    )
    cmd = [str(python), '-m', 'SCons', '-Q', '-j8', '--board=' + BOARD]
    if mode == 'platform':
        cmd.append('platform')
    else:
        elf = Path(sys.argv[4])
        shutil.copy2(elf, out / 'main.elf')
    # SDK PrepareEnv copies headers even during image packaging. Keep Ninja's
    # dependency timestamps stable when the generated contents are identical.
    headers = {p: (p.read_bytes(), p.stat()) for p in out.glob('*.h')}
    subprocess.run(cmd, cwd=work, env=env, check=True)
    for path, (data, stat) in headers.items():
        if path.exists() and path.read_bytes() == data:
            os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    if mode == 'platform':
        validate_platform(work, features)
    if mode == 'package':
        images(out)
        size = (out / 'main.bin').stat().st_size
        print(f'SiFli HCPU image: {size:,} / {0x3B2000:,} bytes ({0x3B2000 - size:,} free)')
        shutil.copy2(out / 'main.bin', elf.with_suffix('.bin'))


if __name__ == '__main__':
    main()
