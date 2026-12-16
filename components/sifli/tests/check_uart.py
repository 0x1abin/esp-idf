# SPDX-License-Identifier: Apache-2.0
"""Check the UART transcript of a flashed example, without accessing a device."""

import argparse
import json
import re
from ipaddress import IPv4Address
from pathlib import Path

FATAL = re.compile(
    r'hard fault|assertion failed|thread:\S+ +abort!|stack overflow|has overflowed|'
    r'assert failed|FAIL line \d+|ESP_ERROR_CHECK failed',
    re.I,
)
EXIT_CODES = {'PASS': 0, 'FAIL': 1, 'SKIP': 3, 'EXTERNAL': 4}
RESOURCES = re.compile(r'Resources (\d+) min (\d+) largest (\d+) stacks (\d+) (\d+) (\d+) sockets (\d+)/(\d+)')


def resource_samples(log):
    return [tuple(map(int, row)) for row in RESOURCES.findall(log)]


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
    if re.search(r'HTTPS cycle \d+ failed|HTTPS failed cycles [1-9]', log):
        return False
    # Accept older transcripts without metrics. Never accept a truncated
    # metrics series or an in-use socket after the radio has stopped.
    if 'Resources ' in log or 'HTTPS failed cycles' in log:
        resources = resource_samples(log)
        if [r[0] for r in resources] != list(range(1, count + 1)):
            return False
        if re.findall(r'HTTPS failed cycles (\d+)', log) != ['0']:
            return False
        for _, minimum, largest, main, first_worker, second_worker, active, baseline in resources:
            if not minimum or not largest or active != baseline or main < 1024:
                return False
            if https and min(first_worker, second_worker) < 1024:
                return False
    _, sram, psram = samples[0]
    return all(a and b and a + 4096 >= sram and b + 4096 >= psram for _, a, b in samples)


def http_missing(log):
    # The stock example issues two REST sequences, an encoded query, a
    # native GET/POST pair and two chunked uploads. One successful request
    # must not hide an earlier timeout with the same method.
    expected = {
        'GET': 4,
        'POST': 5,
        'PUT': 2,
        'PATCH': 2,
        'DELETE': 2,
        'HEAD': 2,
        'Relative path redirect': 1,
        'Absolute path redirect': 1,
        'Absolute path redirect (manual)': 1,
        'Stream reader': 1,
        'chunk encoding': 1,
        'redirect to HTTPS': 1,
    }
    missing = []
    for action, count in expected.items():
        statuses = re.findall(rf'HTTP {re.escape(action)} Status = (\d{{3}})', log)
        if len(statuses) != count or not all(code.startswith('2') for code in statuses):
            missing.append(action)
    positive, invalid, tail = log.partition('HTTPS request with invalid url')
    if not re.search(r'HTTPS Status = 2\d\d', positive):
        missing.append('HTTPS')
    if not invalid or 'Error perform http request' not in tail.partition('HTTP native request')[0]:
        missing.append('invalid URL rejection')
    if 'Chunked encoding test passed' not in log or 'Async chunked encoding test passed' not in log:
        missing.append('chunked uploads')
    if 'Finish http example' not in log:
        missing.append('finish')
    return missing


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
    if app == 'sf32lb57_epd_scan':
        return re.search(r'Wi-Fi scan complete: [1-9]\d* APs, radio stopped', log)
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
        return not http_missing(log)
    if app == 'sf32lb57_epd':
        return 'FT5446 probe PASS' in log and re.search(r'VBAT raw \d+', log)
    if app == 'sf32lb57_http':
        return re.search(
            r'Local HTTP PASS 10 x 3 redirects.*Local same-port TLS PASS.*Local custom retry PASS.*'
            r'Local WebSocket PASS.*HTTP server stop PASS',
            log,
            re.S,
        )
    if app == 'sf32lb57_network':
        return check_network(log)
    if app == 'sf32lb57_compat' and 'Runtime stress PASS' in log:
        samples = re.findall(r'stress: round (\d+) packets (\d+) free SRAM (\d+)', log)
        if 'NVS encryption rejected' not in log or [int(n) for n, _, _ in samples] != [1, *range(10, 101, 10)]:
            return False
        baseline = int(samples[0][2])
        return log.rfind('stress: round') < log.index('Runtime stress PASS') and all(
            int(packets) == int(n) * 256 and int(free) > 0 and int(free) + 1024 >= baseline
            for n, packets, free in samples
        )
    return app == 'sf32lb57_compat' and all(
        marker in log for marker in ['Runtime PASS', 'I2C PASS', 'SPI PASS', 'GPIO PASS', 'Compatibility PASS']
    )


def evaluate(app, log):
    """Whitelist fields for reporting. Never copy logs, credentials or addresses."""
    result = {'app': app, 'status': 'PASS' if check(app, log) else 'FAIL'}
    if FATAL.search(log):
        result['fatal'] = True
    if app == 'esp_http_client':
        missing = http_missing(log)
        result['missing'] = missing
        if 'HTTP redirect to HTTPS Status = 403' in log:
            result['cross_site_http_status'] = 403
            if missing == ['redirect to HTTPS'] and not result.get('fatal'):
                result['status'] = 'EXTERNAL'
    elif app == 'sf32lb57_compat' and not result.get('fatal'):
        if all(m in log for m in ('Runtime PASS', 'I2C PASS', 'SPI SKIP', 'GPIO PASS')):
            result.update(status='SKIP', skipped=['SPI loopback'])
    elif app == 'sf32lb57_network':
        rows = resource_samples(log)
        result['cycles'] = len(re.findall(r'Cycle \d+ free SRAM', log))
        result['failed_https_cycles'] = [int(i) for i in re.findall(r'HTTPS cycle (\d+) failed', log)]
        result['tcp_retries'] = log.count('Retrying HTTPS connection')
        result['sta_retries'] = log.count('Retrying STA join')
        result['ipv4_restarts'] = log.count('STA IPv4 timeout, restarting radio')
        if rows:
            result['minimum_sram'] = min(r[1] for r in rows)
            result['minimum_largest_block'] = min(r[2] for r in rows)
            result['minimum_stack_free'] = [min(r[index] for r in rows) for index in (3, 4, 5)]
            result['max_extra_sockets'] = max(r[6] - r[7] for r in rows)
    return result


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
            'sf32lb57_epd_scan',
            'station',
            'http_request',
            'https_request',
            'esp_http_client',
            'sf32lb57_compat',
            'sf32lb57_epd',
            'sf32lb57_http',
            'sf32lb57_network',
        ],
    )
    parser.add_argument('transcript', type=Path)
    args = parser.parse_args()
    result = evaluate(args.app, args.transcript.read_text(errors='replace'))
    print(json.dumps(result))
    raise SystemExit(EXIT_CODES[result['status']])
