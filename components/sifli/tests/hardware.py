# SPDX-License-Identifier: Apache-2.0
"""Flash prebuilt V1.1 test images and verify the UART in memory. Requires an exported IDF shell."""

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
from tempfile import TemporaryDirectory

from check_uart import EXIT_CODES
from check_uart import FATAL
from check_uart import check
from check_uart import evaluate

ROOT = Path(__file__).resolve().parents[1]
BOARD = 'sf32lb57-epd-gyd7n6_hcpu'
BSP = ROOT.parents[1] / 'examples/sifli/sf32lb57_epd/components/sifli_board/board'
NAMES = {'wifi_station': 'station', 'sd_card': 'sdmmc', 'esp_http_client_example': 'esp_http_client'}
TIMEOUT = {
    'hello_world': 30,
    'nvs_rw_value_cxx': 30,
    'user_event_loops': 10,
    'real_time_stats': 10,
    'gptimer': 18,
    'sf32lb57_epd': 6,
    'sf32lb57_http': 60,
    'sf32lb57_compat': 90,
    'sdmmc': 20,
    'scan': 30,
    'sf32lb57_epd_scan': 30,
    'station': 90,
    'http_request': 60,
    'https_request': 90,
    'esp_http_client': 150,
    'sf32lb57_network': 300,
}


def identify(build, dedicated_tf):
    project = json.loads((build / 'project_description.json').read_text())
    name = project['project_name']
    app = NAMES.get(name, name)
    cfg = (build / 'config/sdkconfig.h').read_text()
    if app not in TIMEOUT or project['target'] != 'sf32lb57' or '#define CONFIG_SIFLI_EPD_V11 1' not in cfg:
        raise ValueError('Expected an SF32LB57 V1.1 test project')
    if app in ('sdmmc', 'sf32lb57_network') and not dedicated_tf:
        raise ValueError('A dedicated test TF card is required')
    for key in ('EXAMPLE_FORMAT_IF_MOUNT_FAILED', 'EPD_PWM_FIXTURE', 'TEST_SPI_LOOPBACK'):
        if f'#define CONFIG_{key} 1' in cfg:
            raise ValueError(f'Unsafe option for unfixtured testing: {key}')
    if app == 'sf32lb57_compat':
        for key, value in [('BUTTON', 34), ('SDA', 3), ('SCL', 4)]:
            if f'#define CONFIG_TEST_{key} {value}\n' not in cfg:
                raise ValueError(f'Expected the V1.1 {key} pin')
    if app == 'sf32lb57_network' and '#define CONFIG_TEST_NETWORK_TF 1' not in cfg:
        raise ValueError('Enable TEST_NETWORK_TF to run the network + TF test')
    (manifest,) = (build / 'sifli').glob(f'*/build_{BOARD}/sftool_param.json')
    binary = manifest.parent / 'main.bin'
    if binary.read_bytes() != (build / project['app_bin']).read_bytes():
        raise ValueError('SDK image and IDF application differ')
    return app, manifest.parents[1]


def prepare_cleanup(work, previous, destination):
    """Pad a fresh BSP app to the sector boundary of the largest test image."""
    source = work / ('build_' + BOARD)
    images = [directory / ('build_' + BOARD) / 'main.bin' for directory in [work, *previous]]
    lengths = [f.stat().st_size for f in images]
    if not min(lengths) or max(lengths) > 0x3B2000:
        raise ValueError('Invalid HCPU image size')
    length = (max(lengths) + 4095) & ~4095
    target = destination / source.name
    for name in ('sftool_param.json', 'bootloader/bootloader.bin', 'ftab/ftab.bin'):
        (target / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / name, target / name)
    (target / 'main.bin').write_bytes(images[0].read_bytes().ljust(length, b'\xff'))
    return length


def monitor(app, port, config='', report=None, observe=None):
    import serial

    # CH343 control lines must be deasserted before opening the console.
    uart = serial.Serial(None, 1000000, timeout=0.2, exclusive=True)
    uart.port = port
    uart.dtr = uart.rts = False
    log = ''

    def finish(invalid=None):
        result = evaluate(app, log)
        if invalid:
            result.update(status='FAIL', reason=invalid)
        if report is not None:
            report.update(result)
        return result['status'] == 'PASS'

    forced = prompted = False
    start = time.monotonic()
    deadline = start + TIMEOUT[app]
    if app == 'sf32lb57_network':
        match = re.search(r'#define CONFIG_TEST_NETWORK_ROUNDS (\d+)', config)
        if not match or not 3 <= int(match[1]) <= 500:
            raise ValueError('Invalid network test round count')
        rounds = int(match[1])
        mode = 'STA only' if '#define CONFIG_TEST_NETWORK_LOCAL_ONLY 1' in config else 'HTTPS'
        deadline += (190 if mode == 'STA only' else 325) * rounds
    last_rx = start
    rebooted = False
    uart.open()
    with uart:
        while time.monotonic() < deadline:
            chunk = uart.read(4096).decode(errors='replace').replace('\r', '')
            recent = log[-100:] + chunk
            log += chunk
            if chunk and observe is not None:
                observe(chunk)
            # A short, one-shot app can finish between sftool closing the
            # port and the host opening it. Never reboot during storage I/O.
            if app in ('sf32lb57_epd', 'sf32lb57_epd_scan', 'scan') and not log and not rebooted:
                if time.monotonic() - start > 2:
                    uart.write(b'\r\nreboot\r\n')
                    rebooted = True
            if not chunk:
                if time.monotonic() - last_rx > 165:
                    return finish('UART silent')
                continue
            last_rx = time.monotonic()
            if FATAL.search(recent):
                return finish('firmware error')
            if app == 'station' and 'got ip:' in log and not forced:
                # Trigger a real disassociation without taking down the AP.
                time.sleep(1)
                # Pace the shell input. The RT-Thread console can drop a burst at 1 Mbaud.
                for byte in b'\rwifi disc\r':
                    uart.write(bytes([byte]))
                    time.sleep(0.02)
                forced = True
            if app == 'sf32lb57_network':
                if '+ TF PASS' not in recent:
                    continue
                if f'Testing {rounds} cycles with {mode}' not in log:
                    return finish('network test mode or count mismatch')
                if '#define CONFIG_TEST_NETWORK_HTTP_PROBE 1' in config:
                    if 'HEAD status=200 TLS=1 bytes=0' not in log or not re.search(
                        r'Redirect status=200 TLS=1 bytes=[1-9]', log
                    ):
                        return finish('HTTP probe missing')
                return finish()
            if app == 'sf32lb57_compat':
                if '#define CONFIG_TEST_RUNTIME_STRESS 1' in config:
                    if 'Runtime stress PASS' in log:
                        return finish()
                    continue
                if not prompted and 'Press button on GPIO 34' in log:
                    print('Press PA34 now', flush=True)
                    prompted = True
                if all(m in log for m in ('Runtime PASS', 'I2C PASS', 'SPI SKIP', 'GPIO PASS')):
                    return finish()
            elif app == 'esp_http_client' and 'Finish http example' in log:
                return finish()
            elif check(app, log):
                return finish()
    return finish('timeout')


def main():
    from serial.tools.list_ports import comports

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    parser.add_argument('--serial-number', required=True, help='Expected CH343 USB serial number')
    parser.add_argument('--dedicated-tf', action='store_true', help='Allow test files on a dedicated FAT32 card')
    parser.add_argument('--report', type=Path, help='Create a new JSON Lines file without raw UART data')
    parser.add_argument(
        '--scrub-from',
        action='append',
        type=Path,
        default=[],
        metavar='BUILD',
        help='Only flash a clean sf32lb57_epd image padded to cover the named past test builds. Repeat as needed.',
    )
    parser.add_argument('builds', nargs='+', type=Path)
    args = parser.parse_args()
    cases = [identify(path, args.dedicated_tf) for path in args.builds]
    with TemporaryDirectory() as temp:
        if args.scrub_from:
            if len(cases) != 1 or cases[0][0] != 'sf32lb57_epd':
                parser.error('--scrub-from requires one clean sf32lb57_epd build')
            # Only inspect the named older images. Never run them or access the card.
            previous = [identify(path, True)[1] for path in args.scrub_from]
            length = prepare_cleanup(cases[0][1], previous, Path(temp))
            print(f'Cleaning {length} bytes in the HCPU partition', flush=True)
            cases = [('sf32lb57_epd', Path(temp))]
        run(args, cases, comports)


def run(args, cases, comports):
    env = dict(os.environ, SF_BOARD=BOARD, SF_BOARD_ROOT=str(BSP), ESPPORT=args.port, ESPBAUD='1000000')
    if args.report:
        args.report.touch(exist_ok=False)
    statuses = set()
    for build, (app, work) in zip(args.builds, cases):
        if not any(
            p.device == args.port and (p.vid, p.pid, p.serial_number) == (0x1A86, 0x55D3, args.serial_number)
            for p in comports()
        ):
            raise SystemExit('CH343 port identity mismatch')
        print('Flashing', app, flush=True)
        result = {'app': app}
        phase = 'flash'
        try:
            subprocess.run([sys.executable, ROOT / 'bridge.py', work, 'gcc', 'flash'], env=env, check=True, timeout=120)
            phase = 'monitor'
            monitor(app, args.port, (build / 'config/sdkconfig.h').read_text(), result)
        except (subprocess.SubprocessError, OSError, ValueError) as exc:
            result.update(status='FAIL', reason=f'{phase}: {type(exc).__name__}')
        status = result['status']
        print(status, app, flush=True)
        if args.report:
            with args.report.open('a') as stream:
                print(json.dumps(result), file=stream)
        statuses.add(status)
        if status == 'FAIL':
            break
    for status in ('FAIL', 'EXTERNAL', 'SKIP'):
        if status in statuses:
            raise SystemExit(EXIT_CODES[status])


if __name__ == '__main__':
    main()
