# SPDX-License-Identifier: Apache-2.0
"""Host-only LAN protocol, measurement and cleanup checks."""

import errno
import ipaddress
import json
import signal
import socket
import struct
import tempfile
import time
import unittest
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import MagicMock
from unittest.mock import patch

import lan_test
from lan_fixture import Lab
from lan_fixture import dns_reply
from lan_fixture import ntp_reply


class ProtocolTests(unittest.TestCase):
    def test_local_dns(self):
        def query(name):
            question = b''.join(bytes([len(part)]) + part for part in name.split(b'.'))
            return dns_reply(b'\x12\x34\x01\0\0\1' + bytes(6) + question + b'\0\0\1\0\1', 'sf32lb57.test', '192.0.2.1')

        for prefix in (b'', b'other.', b'expired.', b'untrusted.'):
            reply, key = query(prefix + b'SF32LB57.test')
            self.assertEqual(key, 'dns')
            self.assertEqual(reply[:2], b'\x12\x34')
            self.assertEqual(reply[-4:], socket.inet_aton('192.0.2.1'))
        for domain in (b'missing.sf32lb57.test', b'outside.invalid'):
            reply, key = query(domain)
            self.assertEqual(reply[3] & 15, 3)
            self.assertEqual(reply[6:8], bytes(2))
        self.assertEqual(dns_reply(b'\0' * 14, 'a.test', '192.0.2.1'), (None, None))

    def test_sntp(self):
        packet = b'\x23' + bytes(39) + b'12345678'
        reply = ntp_reply(packet)
        self.assertEqual(len(reply), 48)
        self.assertEqual(reply[24:32], packet[40:])
        self.assertEqual(reply[0] & 7, 4)
        self.assertGreater(struct.unpack('!I', reply[40:44])[0], 2208988800)
        self.assertIsNone(ntp_reply(reply))
        self.assertIsNone(ntp_reply(packet[:-1]))

    def test_conflict_releases_already_started_services(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch('lan_fixture.TCP') as tcp,
            patch('lan_fixture.threading.Thread'),
        ):
            listener = MagicMock()
            conflict = OSError(errno.EADDRINUSE, 'occupied')
            tcp.side_effect = [listener, conflict]
            with self.assertRaises(OSError) as error, Lab(ipaddress.ip_interface('192.0.2.1/24'), Path(tmp)):
                self.fail('A port conflict must cancel startup')
            self.assertEqual(error.exception.errno, errno.EADDRINUSE)
            self.assertIn('https port 18443', str(error.exception))
            listener.shutdown.assert_called_once()
            listener.server_close.assert_called_once()

    def test_udp_fallback_only_on_permission_error(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            patch('lan_fixture.TCP'),
            patch('lan_fixture.UDP') as udp,
            patch('lan_fixture.threading.Thread'),
            patch('lan_fixture.socket.socket'),
        ):
            udp.side_effect = [PermissionError(), MagicMock(), PermissionError(), MagicMock(), MagicMock()]
            with Lab(ipaddress.ip_interface('192.0.2.1/24'), Path(tmp)) as lab:
                self.assertEqual(lab.ports['dns'], 15053)
                self.assertEqual(lab.ports['sntp'], 15123)

    def test_server_rejects_missing_duplicate_and_no_reuse(self):
        with tempfile.TemporaryDirectory() as tmp:
            lab = Lab(ipaddress.ip_interface('192.0.2.1/24'), Path(tmp), rounds=3)
            self.assertEqual([x.name for x in Path(tmp).iterdir()], ['lan_root.pem'])
            lab.counts.update({'GET /rest': 10, 'GET /done': 30, 'GET /stress/1/1': 2})
            missing = lab.missing()
            self.assertIn('GET /stress/1/1', missing)
            self.assertIn('GET /stress/3/2', missing)
            self.assertIn('reuse', missing)
            self.assertNotIn('GET /rest', missing)
            self.assertNotIn('GET /done', missing)


class Measurements(unittest.TestCase):
    def setUp(self):
        self.log = '\n'.join(lan_test.MARKERS) + '\nLAN clock delta -50 ms\n'
        self.log += ''.join(f'LAN HTTP {i} PASS\n' for i in range(1, 11))
        for i in range(1, 4):
            self.log += f'LAN DHCP {i}\nLAN GET {i} 1 attempts {i} result 0\nLAN GET {i} 2 attempts 1 result 0\n'
            self.log += f'Cycle {i} free SRAM 20000 PSRAM 30000\n'
            self.log += f'Resources {i} min 24576 largest 19000 stacks 1600 1700 1800 sockets 0/0\n'

    def evaluate(self, log):
        result = {'status': 'PASS'}
        sample = lan_test.Samples()
        sample.log = log
        rows = sample.assess(result, 3)
        self.assertTrue(all(len(row) == len(lan_test.FIELDS) for row in rows))
        return result

    def test_join_diagnostics_are_numeric_only(self):
        sample = lan_test.Samples()
        report = {}
        with redirect_stdout(StringIO()) as console:
            sample.observe('private-network AIC STA join sta')
            sample.observe('tus -7\nSTA join failed round 9 attempt 2 state 2\n')
            sample.observe('LAN WPA phase 4 reason -1\n')
            sample.observe('STA repeated disconnect, restarting radio\n')
        sample.assess(report, 9)
        self.assertNotIn('private-network', console.getvalue())
        self.assertIn('AIC STA join status -7', console.getvalue())
        self.assertEqual(report['aic_join_status'], [-7])
        self.assertEqual(report['wpa_diagnostics'], [[4, -1]])
        self.assertEqual(report['join_failures'], [[9, 2, 2]])
        self.assertEqual(report['disconnect_restarts'], 1)

    def test_join_failure_timestamps_follow_complete_serial_lines(self):
        sample = lan_test.Samples()
        report = {}
        with redirect_stdout(StringIO()), patch.object(lan_test.time, 'gmtime', return_value=time.gmtime(0)):
            sample.observe('private-network STA join failed round 2 attempt ')
            sample.observe('1 state 2\nSTA join failed round 2 attempt 2 state 2\n')
        sample.assess(report, 3)
        self.assertEqual(report['join_received_utc'], [[2, 1, '1970-01-01T00:00:00Z'], [2, 2, '1970-01-01T00:00:00Z']])
        self.assertNotIn('private-network', json.dumps(report))

    def test_failed_join_history_includes_only_complete_numeric_steps(self):
        sample = lan_test.Samples()
        with redirect_stdout(StringIO()) as console:
            sample.observe('private-network LAN WPA step 12 1 4 52')
            sample.observe('0 5 7 -1\r\nLAN WPA step 12 1 5 7041 7 0 -3\n')
            sample.observe('LAN WPA step 12 1 6 7042 0 1 private-network\nLAN WPA step 12 2 1 40 1 2 -')
        report = {}
        sample.assess(report, 12)
        self.assertEqual(report['wpa_steps'], [[12, 1, 4, 520, 5, 7, -1], [12, 1, 5, 7041, 7, 0, -3]])
        self.assertNotIn('private-network', json.dumps(report) + console.getvalue())

    def test_ipv4_samples_distinguish_dhcp_from_event_timeout(self):
        log = (
            'LAN IPv4 sample 11 1 1 1 0 6 4\r\n'
            'LAN IPv4 sample 11 2 1 1 1 10 0\n'
            'LAN IPv4 sample 12 1 0 -1 -1 -1 -1\n'
            'LAN IPv4 sample 12 2 0 0 0 private-network\n'
        )
        report = self.evaluate(self.log + log)
        self.assertEqual(
            report['ipv4_samples'], [[11, 1, 1, 1, 0, 6, 4], [11, 2, 1, 1, 1, 10, 0], [12, 1, 0, -1, -1, -1, -1]]
        )
        self.assertNotIn('private-network', json.dumps(report))

    def test_connect_attempt_diagnostics(self):
        failed = 'LAN connect /stress/3/1 attempt 1 cause 32769 code 0 flags 0 errno -1\n'
        result = self.evaluate(failed + self.log)
        self.assertEqual(result['connect_errors'], [[3, 1, 1, 32769, 0, 0, -1]])
        self.assertEqual(result['status'], 'PASS')
        final = self.evaluate(failed + self.log.replace('3 1 attempts 3 result 0', '3 1 attempts 3 result 28674'))
        self.assertEqual(final['status'], 'FAIL')
        self.assertEqual(final['failed_gets'], 1)

    def test_missing_worker_is_not_a_success(self):
        result = self.evaluate(self.log.replace('LAN GET 2 2', 'interrupted UART'))
        self.assertEqual(result['status'], 'FAIL')
        self.assertEqual(result['missing_workers'], [(2, 2)])
        self.assertEqual(result['requests'], 5)

    def test_deferred_release_reported(self):
        result = self.evaluate(self.log + 'LAN cleanup 2 before 134368 tasks 35 after 146916 tasks 34 wait 100\n')
        self.assertEqual(result['cleanup_samples'], [[2, 134368, 35, 146916, 34, 100]])

    def test_both_workers_and_retries(self):
        result = self.evaluate(self.log + 'password:private-value\n')
        self.assertEqual(result['status'], 'PASS')
        self.assertEqual(result['first_success'], 4)
        self.assertEqual(result['tcp_retries'], 3)
        self.assertNotIn('private-value', str(result))

    def test_negative_coverage(self):
        for key, value in [
            ('HTTP 9', 'HTTP 10'),
            ('result 0', 'result 1'),
            ('attempts 1', 'attempts 4'),
            ('LAN GET 2 2', 'LAN GET 2 1'),
            ('-50 ms', '-2001 ms'),
            ('24576', '24575'),
            ('hostname rejected', 'failed'),
            ('LAN DHCP 2', 'DHCP 2'),
            ('WebSocket PASS', ''),
        ]:
            with self.subTest(key=key):
                self.assertEqual(self.evaluate(self.log.replace(key, value, 1))['status'], 'FAIL')

    def test_reject_wrong_build_before_flash(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            lab = Lab(ipaddress.ip_interface('192.0.2.1/24'), path, rounds=3)
            settings = lan_test.settings(lab, path, 3, 'example', 'password')
            self.assertEqual(settings['TEST_LAN_CHANNEL'], 0)
            settings = lan_test.settings(lab, path, 3, 'example', 'password', channel=11)
            pem = (path / 'lan_root.pem').read_bytes()
            config = ''.join(
                f'#define CONFIG_{k} {json.dumps(v) if isinstance(v, str) else int(v)}\n' for k, v in settings.items()
            )
            lan_test.verify_lan_build(config, settings, pem)
            for bad in [
                config + '#define CONFIG_TEST_NETWORK_PUBLIC 1',
                config.replace('18080', '18180'),
                config.replace('TEST_LAN_CHANNEL 11', 'TEST_LAN_CHANNEL 0'),
                config.replace('LAN 1', 'LAN 0'),
            ]:
                with self.assertRaises(ValueError):
                    lan_test.verify_lan_build(bad, settings, pem)
            with self.assertRaises(ValueError):
                lan_test.verify_lan_build(config, settings, b'wrong trust root')

    def test_unavailable_device_avoids_credentials_and_flash(self):
        with (
            patch('lan_test.identity', side_effect=OSError('wrong board')),
            patch('lan_test.credentials') as creds,
            patch('lan_test.flash') as flash,
            patch('sys.stderr'),
        ):
            result = {}
            self.assertEqual(lan_test.run(SimpleNamespace(dedicated_tf=True), None, result), [])
            self.assertEqual(result['status'], 'UNAVAILABLE')
            creds.assert_not_called()
            flash.assert_not_called()

    def test_idle_assertion_released_on_failure(self):
        with (
            patch('lan_test.sys.platform', 'darwin'),
            patch('lan_test.shutil.which', return_value='/usr/bin/caffeinate'),
            patch('lan_test.subprocess.Popen') as popen,
        ):
            with self.assertRaises(TimeoutError), lan_test.awake():
                raise TimeoutError
            self.assertIn('-i', popen.call_args.args[0])
            self.assertIn('-s', popen.call_args.args[0])
            popen.return_value.__enter__.return_value.terminate.assert_called_once()

    def test_termination_unwinds_and_restores_handler(self):
        previous = signal.getsignal(signal.SIGTERM)
        with self.assertRaises(KeyboardInterrupt), lan_test.handle_termination():
            signal.raise_signal(signal.SIGTERM)
        self.assertEqual(signal.getsignal(signal.SIGTERM), previous)

    def test_no_tf_skip(self):
        result = {}
        self.assertEqual(lan_test.run(SimpleNamespace(dedicated_tf=False), None, result), [])
        self.assertEqual(result['status'], 'SKIP')

    def test_failed_monitor_still_restores(self):
        with (
            tempfile.TemporaryDirectory() as tmp,
            redirect_stdout(StringIO()),
            patch('lan_test.identity'),
            patch('lan_test.awake'),
            patch('lan_test.interface', return_value=ipaddress.ip_interface('192.0.2.1/24')),
            patch('lan_test.credentials', return_value=('sample', 'secret')),
            patch.object(Lab, '__enter__', lambda lab: lab),
            patch('lan_test.build', return_value=(Path(tmp), '')),
            patch('lan_test.prepare_cleanup', return_value=4096),
            patch('lan_test.flash') as flash,
            patch('lan_test.monitor', side_effect=[OSError('secret'), True]),
        ):
            result = {}
            args = SimpleNamespace(
                dedicated_tf=True,
                interface='en0',
                channel=0,
                domain='sf32lb57.test',
                http_port=18080,
                https_port=18443,
                dns_port=53,
                ntp_port=123,
                rounds=3,
                port='test',
            )
            lan_test.run(args, Path(tmp), result)
            self.assertEqual(result['cleanup'], 'PASS')
            self.assertEqual(result['status'], 'FAIL')
            self.assertNotIn('secret', str(result))
            self.assertEqual(flash.call_args.args[1], Path(tmp) / 'cleanup')
