# SPDX-License-Identifier: Apache-2.0
"""Build, flash, check both ends of a local SF32LB57 network run and restore the BSP."""

import argparse
import csv
import getpass
import ipaddress
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path

from check_uart import resource_samples
from hardware import BOARD
from hardware import BSP
from hardware import ROOT
from hardware import identify
from hardware import monitor
from hardware import prepare_cleanup
from lan_fixture import FixturePortError
from lan_fixture import Lab

EXAMPLES = ROOT.parents[1] / 'examples/sifli'
FIELDS = [
    'round',
    'free_sram',
    'free_psram',
    'min_sram',
    'largest',
    'main_stack',
    'stack1',
    'stack2',
    'active',
    'baseline',
    'attempts1',
    'attempts2',
    'result1',
    'result2',
]
MARKERS = [
    'LAN scan PASS',
    'LAN echo PASS',
    'LAN refusal PASS',
    'LAN DNS PASS',
    'Invalid CA rejected',
    'LAN hostname rejected',
    'LAN expired rejected',
    'LAN WebSocket PASS',
    'LAN errors PASS',
]
EXIT = {'PASS': 0, 'FAIL': 1, 'SKIP': 3, 'UNAVAILABLE': 4}


@contextmanager
def handle_termination():
    """Let a catchable termination unwind the UART monitor and its cleanup."""

    def interrupt(signum, frame):
        raise KeyboardInterrupt

    previous = signal.signal(signal.SIGTERM, interrupt)
    try:
        yield
    finally:
        signal.signal(signal.SIGTERM, previous)


@contextmanager
def awake():
    """Keep the Mac awake only while the local server and UART reader are needed."""
    tool = shutil.which('caffeinate') if sys.platform == 'darwin' else None
    if not tool:
        yield
        return
    # Idle assertion on battery, plus system sleep protection on AC. No display or settings changes.
    with subprocess.Popen([tool, '-i', '-s', '-w', str(os.getpid())], env={'PATH': os.defpath}) as guard:
        try:
            yield
        finally:
            guard.terminate()


def interface(name):
    if not name:
        route = subprocess.run(['route', '-n', 'get', 'default'], capture_output=True, text=True)
        match = re.search(r'interface: (en[0-9]+)', route.stdout)
        name = match[1] if match else 'en0'
    if not re.fullmatch('[a-zA-Z]+[0-9]+', name):
        raise ValueError('Specify a local network interface')
    info = subprocess.check_output(['ifconfig', name], text=True)
    for ip, mask in re.findall(r'inet ([0-9.]+) netmask (0x[0-9a-fA-F]+)', info):
        addr = ipaddress.IPv4Interface(f'{ip}/{ipaddress.IPv4Address(int(mask, 16))}')
        if any(addr.ip in ipaddress.ip_network(block) for block in ('10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16')):
            return addr
    raise ValueError('No private IPv4 on selected interface')


class BoardUnavailable(OSError):
    pass


def identity(args):
    from serial.tools.list_ports import comports

    if not any(
        p.device == args.port and (p.vid, p.pid, p.serial_number) == (0x1A86, 0x55D3, args.serial_number)
        for p in comports()
    ):
        raise BoardUnavailable('CH343 identity mismatch')


def credentials():
    ssid = os.environ.get('SF_LAN_SSID') or input('Test SSID: ')
    password = os.environ.get('SF_LAN_PASSWORD')
    if password is None:
        password = getpass.getpass('Test password: ')
    if not 0 < len(ssid.encode()) <= 32 or len(password.encode()) > 63 or any(ord(c) < 32 for c in ssid + password):
        raise ValueError('Invalid network credentials')
    return ssid, password


def verify_lan_build(config, settings, binary):
    """Refuse stale configuration or public fallback before touching the board."""
    defines = set(config.splitlines())
    for key in (
        'TEST_NETWORK_LAN',
        'TEST_NETWORK_TF',
        'TEST_NETWORK_ROUNDS',
        'TEST_LAN_CHANNEL',
        'TEST_LAN_IP',
        'TEST_LAN_DOMAIN',
        'TEST_LAN_DNS_PORT',
        'TEST_LAN_NTP_PORT',
        'TEST_LAN_HTTP_PORT',
        'TEST_LAN_HTTPS_PORT',
    ):
        value = settings[key]
        expected = json.dumps(value) if isinstance(value, str) else int(value)
        if f'#define CONFIG_{key} {expected}' not in defines:
            raise ValueError(f'Unexpected {key} in generated test image')
    if '#define CONFIG_TEST_NETWORK_PUBLIC 1' in defines:
        raise ValueError('Refusing public diagnostics in LAN mode')
    if Path(settings['TEST_LAN_CA']).read_bytes() not in binary:
        raise ValueError('Missing per-run LAN trust root')


def build(directory, project, settings):
    path = directory / project
    shutil.copytree(
        EXAMPLES / project,
        path,
        ignore=shutil.ignore_patterns('build', 'sdkconfig', 'sdkconfig.old', 'managed_components', 'dependencies.lock'),
    )
    with (path / 'sdkconfig.defaults').open('a') as config:
        print(file=config)
        for k, v in settings.items():
            value = json.dumps(v, ensure_ascii=False) if isinstance(v, str) else 'y' if v is True else str(v)
            print(f'CONFIG_{k}={value}', file=config)
    env = dict(os.environ, IDF_COMPONENT_MANAGER='0')
    for key in ('IDF_TARGET', 'SF_LAN_SSID', 'SF_LAN_PASSWORD', 'SDKCONFIG_DEFAULTS', 'SDKCONFIG'):
        env.pop(key, None)
    with (directory / 'build.log').open('a') as log:
        subprocess.run(
            ['idf.py', '-DIDF_TARGET=sf32lb57', 'build'],
            cwd=path,
            check=True,
            env=env,
            stdout=log,
            stderr=subprocess.STDOUT,
            timeout=600,
        )
    app, work = identify(path / 'build', True)
    if app != project:
        raise ValueError('Wrong project')
    config = (path / 'build/config/sdkconfig.h').read_text()
    if project == 'sf32lb57_network':
        verify_lan_build(config, settings, (work / ('build_' + BOARD) / 'main.bin').read_bytes())
    return work, config


def flash(args, work):
    identity(args)
    env = dict(os.environ, SF_BOARD=BOARD, SF_BOARD_ROOT=str(BSP), ESPPORT=args.port, ESPBAUD='1000000')
    for key in ('SF_LAN_SSID', 'SF_LAN_PASSWORD'):
        env.pop(key, None)
    subprocess.run(
        [sys.executable, ROOT / 'bridge.py', work, 'gcc', 'flash'],
        env=env,
        check=True,
        timeout=120,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.STDOUT,
    )


class Samples:
    def __init__(self):
        self.log = ''
        self.partial = ''
        self.join_received = []

    def observe(self, chunk):
        self.log += chunk
        *lines, self.partial = (self.partial + chunk).split('\n')
        for line in lines:
            msg = re.search(
                r'(?:LAN (?:scan|echo|DNS|WebSocket|errors|hostname|expired|HTTP \d+|clock|refusal) '
                r'(?:PASS|rejected|delta -?\d+ ms)'
                r'|LAN WPA phase -?\d+ reason -?\d+'
                r'|AIC STA join status -?\d+'
                r'|STA (?:join failed round (?P<cycle>\d+) attempt (?P<attempt>\d+) state \d+'
                r'|disconnected \(reason \d+\)'
                r'|(?:repeated disconnect|IPv4 timeout), restarting radio)'
                r'|LAN cleanup \d+ before \d+ tasks \d+ after \d+ tasks \d+ wait \d+'
                r'|LAN connect /stress/\d+/[12] attempt \d+ cause -?\d+ code -?\d+ flags -?\d+ errno -?\d+'
                r'|LAN GET \d+ [12] attempts \d+ result -?\d+'
                r'|LAN refusal rc -?\d+ errno \d+ ms \d+|LAN DHCP \d+|LAN FAIL line \d+'
                r'|(?:lan|main)\.c:\d+ [a-z_]+:|Resources [\d ]+min \d+ largest \d+ stacks [\d ]+sockets \d+/\d+'
                r'|netdiag timeout fd=\d+ syn_sent=\d+ state=\d+ rtx=\d+ unacked=\d+ unsent=\d+ rto=\d+ active=\d+)',
                line,
            )
            if msg:
                # A failed STA join may precede SNTP. Use host receive time
                # for correlation with AP logs, never the raw UART line.
                if msg['cycle'] is not None:
                    utc = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())
                    self.join_received.append([int(msg['cycle']), int(msg['attempt']), utc])
                print(msg[0], flush=True)
            elif 'ESP_ERROR_CHECK failed' in line or ' abort!' in line:
                print('Board assertion', flush=True)

    def assess(self, result, rounds):
        log = self.log
        missing = [m for m in MARKERS if log.count(m) != 1]
        if re.findall(r'LAN HTTP (\d+) PASS', log) != list(map(str, range(1, 11))):
            missing.append('HTTP')
        ids = list(range(1, rounds + 1))
        leases = list(map(int, re.findall(r'LAN DHCP (\d+)', log)))
        result['missing_leases'] = sorted(set(ids) - set(leases))
        if leases != ids:
            missing.append('DHCP')
        clocks = list(map(int, re.findall(r'LAN clock delta (-?\d+) ms', log)))
        if len(clocks) != 1 or abs(clocks[0]) > 2000:
            missing.append('clock')
        else:
            result['clock_delta_ms'] = clocks[0]
        result['cleanup_samples'] = [
            list(map(int, sample))
            for sample in re.findall(
                r'LAN cleanup (\d+) before (\d+) tasks (\d+) after (\d+) tasks (\d+) wait (\d+)', log
            )
        ]
        jobs = {}
        for r, w, n, rc in re.findall(r'LAN GET (\d+) (\d+) attempts (\d+) result (-?\d+)', log):
            key = (int(r), int(w))
            if key in jobs or int(rc) or not 1 <= int(n) <= 3:
                missing.append('GET')
            jobs[key] = (int(n), int(rc))
        expected = {(r, w) for r in ids for w in (1, 2)}
        result['missing_workers'] = sorted(expected - set(jobs))
        if set(jobs) != expected:
            missing.append('workers')
        result['failed_gets'] = sum(rc != 0 for n, rc in jobs.values())
        result['requests'] = len(jobs)
        result['first_success'] = sum(n == 1 and rc == 0 for n, rc in jobs.values())
        if jobs:
            result['first_success_pct'] = round(100 * result['first_success'] / len(jobs), 2)
        result['tcp_retries'] = sum(n - 1 for n, rc in jobs.values())
        result['wpa_diagnostics'] = [
            list(map(int, pair)) for pair in re.findall(r'LAN WPA phase (-?\d+) reason (-?\d+)', log)
        ]
        result['wpa_steps'] = [
            list(map(int, step))
            for step in re.findall(r'LAN WPA step (\d+) (\d+) (\d+) (\d+) (-?\d+) (-?\d+) (-?\d+)\r?\n', log)
        ]
        result['ipv4_samples'] = [
            list(map(int, sample))
            for sample in re.findall(r'LAN IPv4 sample (\d+) (\d+) ([01]) (-?[01]) (-?[01]) (-?\d+) (-?\d+)\r?\n', log)
        ]
        result['aic_join_status'] = list(map(int, re.findall(r'AIC STA join status (-?\d+)', log)))
        result['join_failures'] = [
            list(map(int, sample))
            for sample in re.findall(r'STA join failed round (\d+) attempt (\d+) state (\d+)', log)
        ]
        result['join_received_utc'] = self.join_received
        result['disconnect_restarts'] = log.count('STA repeated disconnect, restarting radio')
        result['connect_errors'] = [
            list(map(int, item))
            for item in re.findall(
                r'LAN connect /stress/(\d+)/([12]) attempt (\d+) cause (-?\d+) '
                r'code (-?\d+) flags (-?\d+) errno (-?\d+)',
                log,
            )
        ]
        result['syn_timeouts'] = log.count('syn_sent=1')
        result['lan_missing'] = missing
        lines = re.findall(r'LAN FAIL line (\d+)|(?:lan|main)\.c:(\d+) [a-z_]+:', log)
        lines = [a or b for a, b in lines]
        if lines:
            result['failure_line'] = int(lines[0])

        samples = resource_samples(log)
        free = {int(n): (int(s), int(p)) for n, s, p in re.findall(r'Cycle (\d+) free SRAM (\d+) PSRAM (\d+)', log)}
        result['missing_samples'] = sorted(set(ids) - {row[0] for row in samples})
        if [row[0] for row in samples] != ids or any(row[1] < 24576 for row in samples):
            missing.append('SRAM / samples')
        if missing or lines:
            result['status'] = 'FAIL'
        rows = []
        for r, *values in samples:
            a, b = (jobs.get((r, w), ('', '')) for w in (1, 2))
            rows.append([r, *free.get(r, ('', '')), *values, a[0], b[0], a[1], b[1]])
        return rows


def settings(lab, directory, rounds, ssid, password, channel=0):
    return dict(
        TEST_NETWORK_LAN=True,
        TEST_NETWORK_TF=True,
        TEST_NETWORK_ROUNDS=rounds,
        TEST_NETWORK_SSID=ssid,
        TEST_NETWORK_PASSWORD=password,
        TEST_LAN_CHANNEL=channel,
        TEST_LAN_IP=lab.address,
        TEST_LAN_DOMAIN=lab.domain,
        TEST_LAN_CA=str(directory / 'lan_root.pem'),
        TEST_LAN_DNS_PORT=lab.ports['dns'],
        TEST_LAN_NTP_PORT=lab.ports['sntp'],
        TEST_LAN_HTTP_PORT=lab.ports['http'],
        TEST_LAN_HTTPS_PORT=lab.ports['https'],
        SIFLI_LWIP_CONNECT_TRACE=True,
    )


def run(args, directory, result):
    rows = []
    capture = Samples()
    phase = 'preflight'
    try:
        if not args.dedicated_tf:
            result.update(status='SKIP', reason='dedicated TF required')
            return rows
        identity(args)
        local = interface(args.interface)
        ssid, password = credentials()
        with (
            awake(),
            Lab(
                local,
                directory,
                args.rounds,
                args.domain,
                args.http_port,
                args.https_port,
                args.dns_port,
                args.ntp_port,
            ) as lab,
        ):
            print('LAN ports', lab.ports, flush=True)
            phase = 'build'
            clean, _ = build(directory, 'sf32lb57_epd', {})
            config = settings(lab, directory, args.rounds, ssid, password, args.channel)
            work, cfg = build(directory, 'sf32lb57_network', config)
            dest = directory / 'cleanup'
            result['scrub_bytes'] = prepare_cleanup(clean, [work], dest)
            phase = 'flash'
            identity(args)
            try:
                print('Flashing LAN test', flush=True)
                flash(args, work)
                phase = 'monitor'
                start = time.monotonic()
                wall_start = time.time()
                try:
                    monitor('sf32lb57_network', args.port, cfg, result, capture.observe)
                except KeyboardInterrupt:
                    result.update(status='FAIL', reason='monitor interrupted')
                result['duration_seconds'] = round(time.monotonic() - start, 1)
                result['wall_seconds'] = round(time.time() - wall_start, 1)
                rows = capture.assess(result, args.rounds)
                result['server_missing'] = lab.missing()
                result['server'] = dict(lab.snapshot())
                if result['server_missing']:
                    result['status'] = 'FAIL'
                if 'LAN DHCP 1\n' in capture.log and not result['server'].get('udp'):
                    result.update(status='UNAVAILABLE', reason='LAN reachability')
            finally:
                current_phase = phase
                phase = 'cleanup'
                print('Restoring BSP', flush=True)
                result['cleanup'] = 'FAIL'
                flash(args, dest)
                if not monitor('sf32lb57_epd', args.port):
                    raise RuntimeError('BSP check')
                result['cleanup'] = 'PASS'
                phase = current_phase
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError, KeyboardInterrupt, EOFError) as exc:
        result.update(status='UNAVAILABLE' if phase == 'preflight' else 'FAIL', reason=f'{phase}: {type(exc).__name__}')
        if isinstance(exc, OSError):
            result['errno'] = exc.errno
            if isinstance(exc, FixturePortError):
                result['reason'] = f'{exc.service} port {exc.port} unavailable'
            elif isinstance(exc, BoardUnavailable):
                result['reason'] = 'CH343 identity mismatch'
        if phase == 'preflight':
            print(
                str(exc) if isinstance(exc, (BoardUnavailable, FixturePortError)) else result['reason'], file=sys.stderr
            )
        elif phase == 'cleanup':
            print('Restore failed. Reconnect the same board and rerun with a new report directory.', file=sys.stderr)
    return rows


def report(path, result, rows):
    with (path / 'cycles.csv').open('w', newline='') as f:
        out = csv.writer(f)
        out.writerow(FIELDS)
        out.writerows(rows)
    (path / 'results.jsonl').write_text(json.dumps(result) + '\n')
    with (path / 'report.md').open('w') as f:
        print('# SF32LB57 局域网真机回归\n', file=f)
        print(f'**{result["status"]}**　已记录 {len(rows)} / {result["rounds"]} 轮。', file=f)
        print('\n| 指标 | 实测 |\n| --- | --- |', file=f)
        for k, label in [
            ('reason', '原因'),
            ('cleanup', '清理及 BSP 自检'),
            ('channel', '指定信道（0 为自动选择）'),
            ('duration_seconds', '串口监测时长 (s)'),
            ('wall_seconds', '实际经过时间 (s)'),
            ('clock_delta_ms', '时钟偏差 ms'),
            ('requests', '双路 HTTPS 请求数'),
            ('first_success', '首次成功 GET 数'),
            ('first_success_pct', '首次成功率 (%)'),
            ('tcp_retries', 'HTTPS 建连重试'),
            ('connect_errors', '建连错误（轮号、任务、尝试、TLS 原因、错误码、证书标志、errno）'),
            ('failed_gets', '失败 GET 数'),
            ('sta_retries', '无线重试'),
            ('wpa_diagnostics', '接入阶段和断线原因（-1 表示无记录）'),
            ('wpa_steps', '失败接入轨迹（轮号、尝试、序号、相对毫秒、前状态、后状态、断线原因）'),
            ('aic_join_status', 'AIC 接入错误码'),
            ('join_failures', '接入失败（轮号、尝试、事件位）'),
            ('join_received_utc', '主机收到接入失败日志（轮号、尝试、UTC）'),
            ('disconnect_restarts', '连续断线后重启无线'),
            ('ipv4_restarts', 'IPv4 超时后重启无线'),
            ('cleanup_samples', '延后回收采样（轮号、前后 SRAM 和任务数、等待毫秒）'),
            ('minimum_sram', '最低 SRAM 字节'),
            ('minimum_largest_block', '回收后最大连续块的最小值 (B)'),
            ('minimum_stack_free', '主任务与工作任务栈余量'),
            ('max_extra_sockets', '回收后额外 Socket'),
            ('missing_workers', '缺失任务记录（轮号、任务号）'),
            ('lan_missing', '板端未通过项'),
            ('server_missing', '服务端记录不符项'),
        ]:
            if k in result:
                print(f'| {label} | {result[k]} |', file=f)
        if rows:
            print('\n| 内存 (B) | 首轮 | 末轮 |\n| --- | --- | --- |', file=f)
            for i, label in [(1, '空闲 SRAM'), (2, '空闲 PSRAM'), (4, '最大连续 SRAM')]:
                print(f'| {label} | {rows[0][i]} | {rows[-1][i]} |', file=f)
        if 'server' in result:
            print('\n| Mac 接收记录 | 次数 |\n| --- | --- |', file=f)
            for key, count in sorted(result['server'].items()):
                if '/stress/' not in key:
                    print(f'| {key} | {count} |', file=f)
        print('\n[逐轮记录](cycles.csv) · [自动化结果](results.jsonl)', file=f)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port', required=True)
    parser.add_argument('--serial-number', required=True)
    parser.add_argument('--interface')
    parser.add_argument('--channel', type=int, default=0, help='Limit joins to this AP channel (default: auto)')
    parser.add_argument('--dedicated-tf', action='store_true')
    parser.add_argument('--domain', default='sf32lb57.test')
    for name, port in [('http', 18080), ('https', 18443), ('dns', 53), ('ntp', 123)]:
        parser.add_argument(f'--{name}-port', type=int, default=port)
    parser.add_argument('--rounds', type=int, default=100)
    parser.add_argument('--report-dir', type=Path, required=True)
    args = parser.parse_args()
    if not 0 <= args.channel <= 196:
        parser.error('Expected an AP channel in 1..196 or 0 for automatic selection')
    if not 3 <= args.rounds <= 500 or not re.fullmatch('[a-z0-9-]{1,48}[.]test', args.domain):
        parser.error('Expected 3..500 rounds and a name under .test')
    if not all(1 <= p <= 65535 for p in (args.dns_port, args.ntp_port, args.http_port, args.https_port)):
        parser.error('Invalid server port')
    args.report_dir.mkdir(parents=True, exist_ok=True)
    if any((args.report_dir / n).exists() for n in ('cycles.csv', 'results.jsonl', 'report.md')):
        parser.error('Use a new report directory')
    result = {
        'app': 'sf32lb57_network',
        'rounds': args.rounds,
        'channel': args.channel,
        'status': 'FAIL',
        'cleanup': 'SKIP',
    }
    with handle_termination(), tempfile.TemporaryDirectory(prefix='sf32-lan-') as tmp:
        rows = run(args, Path(tmp), result)
    report(args.report_dir, result, rows)
    print(result['status'], result.get('reason', ''), flush=True)
    raise SystemExit(EXIT[result['status']])


if __name__ == '__main__':
    main()
