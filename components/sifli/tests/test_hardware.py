# SPDX-License-Identifier: Apache-2.0
"""Preflight and UART control tests. No connection to a physical board."""

import json
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import MagicMock
from unittest.mock import patch

from hardware import BOARD
from hardware import identify
from hardware import monitor
from hardware import prepare_cleanup


class HardwareTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.build = Path(temp.name)
        self.project = self.build / 'project_description.json'
        self.project.write_text(json.dumps(dict(target='sf32lb57', project_name='sd_card', app_bin='app.bin')))
        self.cfg = self.build / 'config/sdkconfig.h'
        self.cfg.parent.mkdir()
        self.cfg.write_text('#define CONFIG_SIFLI_EPD_V11 1\n')
        self.work = self.build / 'sifli/board'
        out = self.work / ('build_' + BOARD)
        out.mkdir(parents=True)
        (out / 'sftool_param.json').touch()
        (out / 'main.bin').write_bytes(b'app')
        (self.build / 'app.bin').write_bytes(b'app')

    def test_scrub_is_bounded_and_does_not_reuse_test_data(self):
        newer = self.work / ('build_' + BOARD)
        for name in ('ftab/ftab.bin', 'bootloader/bootloader.bin'):
            (newer / name).parent.mkdir()
            (newer / name).write_bytes(b'boot')
        older = self.build / 'previous' / newer.name
        older.mkdir(parents=True)
        past = older / 'main.bin'
        past.write_bytes(b'x' * 4097)
        target = self.build / 'temp'
        self.assertEqual(prepare_cleanup(self.work, [older.parent], target), 8192)
        self.assertEqual((target / newer.name / 'main.bin').read_bytes(), b'app' + b'\xff' * 8189)
        self.assertEqual((newer / 'main.bin').read_bytes(), b'app')
        self.assertEqual(past.stat().st_size, 4097)
        for length in (0, 0x3B2001):
            with past.open('wb') as stream:
                stream.truncate(length)
            with self.assertRaises(ValueError):
                prepare_cleanup(self.work, [older.parent], target)

    def test_tf_requires_opt_in(self):
        with self.assertRaises(ValueError):
            identify(self.build, False)
        self.assertEqual(identify(self.build, True), ('sdmmc', self.work))

    def test_reject_unsafe_config_or_stale_image(self):
        for option in ('EXAMPLE_FORMAT_IF_MOUNT_FAILED', 'EPD_PWM_FIXTURE', 'TEST_SPI_LOOPBACK'):
            self.cfg.write_text(f'#define CONFIG_SIFLI_EPD_V11 1\n#define CONFIG_{option} 1\n')
            with self.assertRaises(ValueError):
                identify(self.build, True)
        self.cfg.write_text('#define CONFIG_SIFLI_EPD_V11 1\n')
        (self.build / 'app.bin').write_bytes(b'stale')
        with self.assertRaises(ValueError):
            identify(self.build, True)

    def test_station_disconnect_only_once(self):
        port = MagicMock()
        port.read.side_effect = [b'got ip:192.0.2.1\n', b'retry to connect to the AP\n', b'got ip:192.0.2.2\n']
        serial = MagicMock()
        serial.Serial.return_value = port
        with patch.dict('sys.modules', {'serial': serial}), patch('hardware.time.sleep'):
            self.assertTrue(monitor('station', 'test'))
        self.assertEqual(b''.join(c.args[0] for c in port.write.call_args_list), b'\rwifi disc\r')
        self.assertFalse(port.rts)
        self.assertFalse(port.dtr)

    def test_network_manifest_matches_mode_and_count(self):
        log = 'Testing 3 cycles with STA only\n'
        log += ''.join(f'Cycle {n} free SRAM 10000 PSRAM 20000\n' for n in range(1, 4))
        local = '#define CONFIG_TEST_NETWORK_LOCAL_ONLY 1\n'
        for mode, count, expected in [(local, 3, True), (local, 100, False), ('', 3, False)]:
            config = f'#define CONFIG_TEST_NETWORK_ROUNDS {count}\n' + mode
            serial = MagicMock()
            serial.Serial.return_value.read.side_effect = [log.encode(), b'STA + TF PA', b'SS']
            with patch.dict('sys.modules', {'serial': serial}):
                self.assertEqual(monitor('sf32lb57_network', 'test', config), expected)
            serial.Serial.return_value.write.assert_not_called()

    def test_https_probe_needs_real_redirect_and_nonempty_response(self):
        config = '#define CONFIG_TEST_NETWORK_ROUNDS 3\n#define CONFIG_TEST_NETWORK_HTTP_PROBE 1\n'
        log = 'Testing 3 cycles with HTTPS\nInvalid CA rejected\nHEAD status=200 TLS=1 bytes=0\n'
        log += ''.join(f'Cycle {n} free SRAM 10000 PSRAM 20000\n' for n in range(1, 4))
        for count in (0, 100):
            serial = MagicMock()
            serial.Serial.return_value.read.side_effect = [
                log.encode(),
                f'Redirect status=200 TLS=1 bytes={count}\nNetwork + TF PASS'.encode(),
            ]
            with patch.dict('sys.modules', {'serial': serial}):
                self.assertEqual(monitor('sf32lb57_network', 'test', config), count > 0)

    def test_runtime_assertion_stops_without_waiting_for_reboot(self):
        serial = MagicMock()
        serial.Serial.return_value.read.side_effect = [b'FAI', b'L line 125: check failed\n']
        with patch.dict('sys.modules', {'serial': serial}):
            self.assertFalse(monitor('sf32lb57_compat', 'test', '#define CONFIG_TEST_RUNTIME_STRESS 1\n'))
        serial.Serial.return_value.write.assert_not_called()
