# SPDX-License-Identifier: Apache-2.0
"""Check the UART transcript of a flashed example, without accessing a device."""

import argparse
import re
from ipaddress import IPv4Address
from pathlib import Path

FATAL = re.compile(
    r'hard fault|assertion failed|thread:\S+ +abort!|stack overflow|FAIL line \d+|ESP_ERROR_CHECK failed',
    re.I,
)


def check_network(log):
    runs = list(re.finditer(r'Testing (\d+) cycles with (HTTPS|STA only)', log))
    if len(runs) != 1:
        return False
    run = runs[0]
    count = int(run[1])
    if not 3 <= count <= 500:
        return False
    https = run[2] == 'HTTPS'
    if re.findall(r'(Network|STA) \+ TF PASS', log) != ['Network' if https else 'STA']:
        return False
    # A stale marker from an earlier boot cannot satisfy this run.
    first = log.find('Cycle 1 free SRAM')
    if not run.end() < first <= log.rfind('free SRAM') < log.index('+ TF PASS'):
        return False
    if https and not run.end() < log.find('Invalid CA rejected') < first:
        return False
    samples = [tuple(map(int, match)) for match in re.findall(r'Cycle (\d+) free SRAM (\d+) PSRAM (\d+)', log)]
    if [n for n, _, _ in samples] != list(range(1, count + 1)):
        return False
    _, sram, psram = samples[0]
    return all(a and b and a + 4096 >= sram and b + 4096 >= psram for _, a, b in samples)


def check(app, log):
    if FATAL.search(log):
        return False
    if app == 'hello_world':
        return re.search(
            r'Hello world!.*sf32lb57 chip with 1 CPU core.*16MB .*flash.*'
            r'Restarting in 0 seconds.*Restarting now\..*Hello world!',
            log,
            re.S,
        )
    if app == 'nvs_rw_value_cxx':
        values = [int(v) for v in re.findall(r'Restart counter = (\d+)', log)]
        return len(values) >= 2 and all(b == a + 1 for a, b in zip(values, values[1:]))
    if app == 'user_event_loops':
        return all(
            re.search(r'handling .* from ' + name + ', iteration', log)
            for name in ['loop_with_task', 'loop_without_task']
        )
    if app == 'real_time_stats':
        samples = re.findall(r'\| spin\d+ \| (\d+) \| (\d+)%', log)
        return 'Real time stats obtained' in log and any(int(us) and 0 < int(pct) <= 100 for us, pct in samples)
    if app == 'scan':
        return re.search(r'Total APs scanned = [1-9]\d*,.*RSSI\s+-?\d+.*Channel\s+[1-9]', log, re.S)
    if app == 'station':
        # Require a recovery, not just the initial lease. Do not print AP identifiers.
        if re.search(r'password[:=]', log, re.I):
            return False
        parts = log.split('retry to connect to the AP')
        if len(parts) < 2:
            return False
        try:
            return all(
                any(not IPv4Address(ip).is_unspecified for ip in re.findall(r'got ip:\s*([\d.]+)', part))
                for part in (parts[0], parts[-1])
            )
        except ValueError:
            return False
    if app == 'gptimer':

        def counts(action):
            return [int(n) for n in re.findall(rf'Timer {action}, count=(\d+)', log)]

        # A delayed ISR can add a few ticks. Verify the full 1 MHz sequence.
        return (
            'Missed one count event' not in log
            and 'Timer count value=100' in log
            and 'Delete timer' in log
            and all(
                expected <= sample < expected + 10000
                for sample, expected in zip(
                    counts('stopped') + counts('reloaded') + counts('alarmed'),
                    [1000000] * 6 + [2000000, 3000000, 4000000],
                )
            )
            and [len(counts(action)) for action in ('stopped', 'reloaded', 'alarmed')] == [1, 4, 4]
        )
    if app == 'generic_gpio':
        return len(set(re.findall(r'GPIO\[(\d+)\] intr, val: [01]', log))) >= 2
    if app == 'uart_echo':
        return 'Recv str: SF32LB57-ECHO' in log
    if app == 'oneshot_read':
        return all(
            any(0 <= int(raw) <= 4095 for raw in re.findall(rf'ADC1 Channel\[{ch}\] Raw Data: (\d+)', log))
            for ch in (2, 3)
        )
    if app == 'sdmmc':
        return re.search(
            r'Filesystem mounted.*File written.*Renaming file.*Read from file: .Hello.*'
            r'File written.*Read from file: .Nihao.*Card unmounted',
            log,
            re.S,
        )
    if app == 'http_request':
        return re.search(r'DNS lookup succeeded.*socket send success.*HTTP/1\.[01] 2\d\d.*done reading', log, re.S)
    if app == 'https_request':
        return re.search(r'Connection established.*bytes written.*Reading HTTP response.*HTTP/1\.[01] 2\d\d', log, re.S)
    if app == 'esp_http_client':
        required = (
            'GET',
            'POST',
            'Relative path redirect',
            'Absolute path redirect',
            'chunk encoding',
            'redirect to HTTPS',
        )
        return (
            'Finish http example' in log
            and len(re.findall(r'HTTP HEAD Status = 2\d\d', log)) == 2
            and all(re.search(rf'HTTP {action} Status = 2\d\d', log) for action in required)
            and re.search(r'HTTPS Status = 2\d\d', log)
        )
    if app == 'sf32lb57_epd':
        return 'FT5446 probe PASS' in log and re.search(r'VBAT raw \d+', log)
    if app == 'sf32lb57_network':
        return check_network(log)
    if app == 'sf32lb57_compat' and 'Runtime stress PASS' in log:
        samples = re.findall(r'stress: round (\d+) packets (\d+) free SRAM (\d+)', log)
        if [int(n) for n, _, _ in samples] != [1, *range(10, 101, 10)]:
            return False
        baseline = int(samples[0][2])
        return log.rfind('stress: round') < log.index('Runtime stress PASS') and all(
            int(packets) == int(n) * 256 and int(free) > 0 and int(free) + 1024 >= baseline
            for n, packets, free in samples
        )
    return app == 'sf32lb57_compat' and all(
        marker in log for marker in ['Runtime PASS', 'I2C PASS', 'SPI PASS', 'GPIO PASS', 'Compatibility PASS']
    )


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        'app',
        choices=[
            'hello_world',
            'nvs_rw_value_cxx',
            'user_event_loops',
            'real_time_stats',
            'generic_gpio',
            'uart_echo',
            'gptimer',
            'oneshot_read',
            'sdmmc',
            'scan',
            'station',
            'http_request',
            'https_request',
            'esp_http_client',
            'sf32lb57_compat',
            'sf32lb57_epd',
            'sf32lb57_network',
        ],
    )
    parser.add_argument('transcript', type=Path)
    args = parser.parse_args()
    if not check(args.app, args.transcript.read_text(errors='replace')):
        raise SystemExit('Required UART markers missing or invalid')
    print('PASS', args.app)
