# SPDX-License-Identifier: Apache-2.0
"""Negative cases for the transcript checker. These are synthetic fixtures."""

import unittest

from check_uart import check
from check_uart import evaluate


class TranscriptTests(unittest.TestCase):
    def test_loopback_requires_both_protocols_and_shutdown(self):
        log = (
            'Local HTTP PASS 10 x 3 redirects\nLocal same-port TLS PASS\nLocal custom retry PASS\n'
            'Local WebSocket PASS\nHTTP server stop PASS'
        )
        self.assertTrue(check('sf32lb57_http', log))
        for text in log.splitlines():
            self.assertFalse(check('sf32lb57_http', log.replace(text, '')))

    def test_scan_requires_records(self):
        self.assertFalse(check('scan', 'Total APs scanned = 0, actual AP number ap_info holds = 0'))
        self.assertTrue(check('scan', 'Total APs scanned = 1, actual AP number ap_info holds = 1\nRSSI -56\nChannel 6'))

    def test_station_requires_recovery_and_no_password(self):
        first = 'got ip:192.0.2.3\nretry to connect to the AP\n'
        self.assertFalse(check('station', first))
        self.assertFalse(check('station', first + 'got ip:0.0.0.0'))
        self.assertTrue(check('station', first + 'got ip:192.0.2.4'))
        self.assertFalse(check('station', first + 'got ip:192.0.2.4\npassword:[test]'))

    def test_network_requires_negative_tls_test_and_cycles(self):
        cycles = ''.join(f'Cycle {n} free SRAM 4096 PSRAM 8192\n' for n in range(1, 4))
        cycles = 'Testing 3 cycles with HTTPS\n' + cycles
        end = 'Network + TF PASS'
        self.assertFalse(check('sf32lb57_network', cycles + end))
        self.assertFalse(check('sf32lb57_network', 'Invalid CA rejected\n' + end))
        self.assertFalse(check('sf32lb57_network', 'Invalid CA rejected\n' + cycles + end))
        current = cycles.replace('with HTTPS\n', 'with HTTPS\nInvalid CA rejected\n') + end
        self.assertTrue(check('sf32lb57_network', current))
        self.assertFalse(check('sf32lb57_network', 'Testing 3 cycles with HTTPS\n' + current))

    def test_local_run_requires_all_cycles_without_claiming_tls(self):
        samples = ''.join(f'Cycle {i} free SRAM 8192 PSRAM 32768\n' for i in range(1, 101))
        log = 'Testing 100 cycles with STA only\n' + samples + 'STA + TF PASS'
        self.assertTrue(check('sf32lb57_network', log))
        self.assertFalse(check('sf32lb57_network', log.replace('Cycle 97', 'Cycle 96')))
        self.assertFalse(check('sf32lb57_network', log.replace('STA + TF PASS', 'Network + TF PASS')))
        self.assertFalse(check('sf32lb57_network', log.replace('100 free SRAM 8192', '100 free SRAM 2048')))

    def test_runtime_stress_requires_all_samples(self):
        log = ''.join(f'stress: round {r} packets {r * 256} free SRAM 1234\n' for r in [1, *range(10, 101, 10)])
        self.assertFalse(check('sf32lb57_compat', log + 'Runtime stress PASS'))
        log = 'NVS encryption rejected\n' + log
        self.assertFalse(check('sf32lb57_compat', log))
        self.assertTrue(check('sf32lb57_compat', log + 'Runtime stress PASS'))
        self.assertFalse(check('sf32lb57_compat', log.replace('25600', '25599') + 'Runtime stress PASS'))
        self.assertFalse(
            check('sf32lb57_compat', log.replace('25600 free SRAM 1234', '25600 free SRAM 100') + 'Runtime stress PASS')
        )

    def test_resources_require_complete_series_and_no_leaks(self):
        log = 'Testing 3 cycles with HTTPS\nInvalid CA rejected\n'
        for n in (1, 2, 3):
            log += f'Cycle {n} free SRAM 20000 PSRAM 30000\n'
            log += f'Resources {n} min 3000 largest 4000 stacks 1500 2000 2500 sockets 0/0\n'
        log += 'HTTPS failed cycles 0\nNetwork + TF PASS\n'
        result = evaluate('sf32lb57_network', log + 'password:private-value\n')
        self.assertEqual(result['status'], 'PASS')
        self.assertEqual(result['minimum_stack_free'], [1500, 2000, 2500])
        self.assertNotIn('private-value', str(result))
        for key, value in [
            ('0/0', '1/0'),
            ('2000 2500', '8 2500'),
            ('Resources 2', 'Resources 3'),
            ('failed cycles 0', 'failed cycles 1'),
            ('largest 4000', 'largest 0'),
        ]:
            self.assertFalse(check('sf32lb57_network', log.replace(key, value, 1)))

    def test_unfixtured_spi_is_skip(self):
        log = 'Runtime PASS\nI2C PASS\nSPI SKIP (no fixture configured)\nGPIO PASS\n'
        self.assertEqual(evaluate('sf32lb57_compat', log)['status'], 'SKIP')
        self.assertEqual(evaluate('sf32lb57_compat', log + 'FAIL line 11')['status'], 'FAIL')

    def test_runtime_requires_nonzero_measurement(self):
        self.assertFalse(check('real_time_stats', '| spin0 | 0 | 0%\nReal time stats obtained'))
        self.assertTrue(check('real_time_stats', '| spin0 | 2000 | 20%\nReal time stats obtained'))

    def test_gptimer_requires_every_alarm(self):
        log = 'Timer stopped, count=1000000\nTimer count value=100\n'
        log += 'Timer reloaded, count=1000001\n' * 4
        log += ''.join(f'Timer alarmed, count={n * 1000000}\n' for n in range(1, 5))
        log += 'Delete timer'
        self.assertTrue(check('gptimer', log))
        self.assertFalse(check('gptimer', log.replace('4000000', '3000000')))
        self.assertFalse(check('gptimer', log.replace('Timer reloaded, count=1000001\n', '', 1)))
        self.assertFalse(check('gptimer', log + '\nthread:main     abort!'))

    def test_http_includes_redirects_and_chunked_body(self):
        log = 'HTTP GET Status = 200\nHTTP POST Status = 200\nFinish http example'
        self.assertFalse(check('esp_http_client', log))
        methods = ['GET'] * 4 + ['POST'] * 5 + ['PUT', 'PATCH', 'DELETE', 'HEAD'] * 2
        methods += ['Relative path redirect', 'Absolute path redirect', 'Absolute path redirect (manual)']
        methods += ['Stream reader', 'redirect to HTTPS', 'chunk encoding']
        log = ''.join(f'HTTP {m} Status = 200\\n' for m in methods)
        log += 'HTTPS Status = 200\\nHTTPS request with invalid url =>\\nError perform http request ERROR\\n'
        log += 'HTTP native request =>\\nChunked encoding test passed\\nAsync chunked encoding test passed\\n'
        success = log + 'Finish http example'
        self.assertFalse(check('esp_http_client', success.replace('GET Status = 200', 'GET request failed', 1)))
        self.assertFalse(check('esp_http_client', success.replace('Error perform http request', 'unexpected success')))
        self.assertTrue(check('esp_http_client', success))
        self.assertFalse(check('esp_http_client', success.replace('HEAD Status = 200', 'HEAD request failed', 1)))
        self.assertFalse(check('esp_http_client', success.replace('to HTTPS Status = 200', 'to HTTPS Status = 403')))
        refused = success.replace('to HTTPS Status = 200', 'to HTTPS Status = 403')
        self.assertEqual(evaluate('esp_http_client', refused)['status'], 'EXTERNAL')
        self.assertEqual(evaluate('esp_http_client', refused.replace('HEAD', 'bad'))['status'], 'FAIL')
        self.assertEqual(evaluate('esp_http_client', refused + 'thread:main abort!')['status'], 'FAIL')
        self.assertFalse(check('esp_http_client', log + '\nHTTP chunk encoding Status = 403'))
