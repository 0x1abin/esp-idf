# SPDX-License-Identifier: Apache-2.0
"""Release invariants that can run without Git credentials, the SiFli SDK or a serial port."""

import hashlib
import json
import os
import re
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import MagicMock
from unittest.mock import patch

from check_uart import evaluate

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import bridge  # noqa: E402
import install  # noqa: E402


class ReleaseTests(unittest.TestCase):
    def test_default_install_excludes_sifli(self):
        tools = ROOT.parents[1] / 'tools'
        with patch.object(sys, 'path', [str(tools), *sys.path]):
            import idf_tools

        with patch.object(idf_tools, 'g', tools_json=str(tools / 'tools.json')):
            definitions = idf_tools.load_tools_info()
            optional = {'arm-none-eabi-gcc', 'sftool', 'sifli-uv'}
            for target in ('all', 'esp32s3'):
                targets = idf_tools.parse_targets_arg(target)
                self.assertNotIn('sf32lb57', targets)
                selected = idf_tools.expand_tools_arg(['all'], definitions, targets)
                self.assertFalse(optional.intersection(selected))
            explicit = idf_tools.expand_tools_arg(['all'], definitions, ['sf32lb57'])
            self.assertTrue(optional.issubset(explicit))

    def test_monitor_uses_application_elf_and_idf_baud_precedence(self):
        idf = ROOT.parents[1]
        with patch.object(sys, 'path', [str(idf / 'tools'), *sys.path]):
            from idf_py_actions import serial_ext

        with TemporaryDirectory() as tmp, patch.dict(os.environ, {'IDF_PATH': str(idf)}, clear=True):
            build = Path(tmp)
            for name in ('app.elf', 'main.elf', 'sdkconfig'):
                (build / name).touch()
            desc = dict(
                target='sf32lb57',
                app_elf='app.elf',
                monitor_baud='1000000',
                monitor_toolprefix='arm-none-eabi-',
                config_file=str(build / 'sdkconfig'),
            )
            (build / 'project_description.json').write_text(json.dumps(desc))
            monitor = serial_ext.action_extensions({}, tmp)['actions']['monitor']['callback']
            args = serial_ext.PropertyDict(project_dir=tmp, build_dir=tmp, port='test', baud='460800', no_hints=True)
            ctx = MagicMock()
            for env, global_baud, local, expected in (
                ({}, False, None, '1000000'),
                ({}, True, None, '460800'),
                ({'MONITORBAUD': '115200'}, True, None, '115200'),
                ({'MONITORBAUD': '115200', 'IDF_MONITOR_BAUD': '57600'}, True, None, '57600'),
                ({'IDF_MONITOR_BAUD': '57600'}, True, '230400', '230400'),
            ):
                ctx._parameter_source = {'baud': serial_ext.ParameterSource.COMMANDLINE if global_baud else None}
                with patch.dict(os.environ, env), patch.object(serial_ext, 'RunTool') as run:
                    monitor('monitor', ctx, args, '', local, False, False, False, '', False, False)
                cmd = run.call_args.args[1]
                self.assertEqual(cmd[cmd.index('-b') + 1], expected)
                self.assertIn('--no-reset', cmd)
                self.assertEqual([arg for arg in cmd if arg.endswith('.elf')], [str(build / 'app.elf')])

    def test_capabilities(self):
        soc = ROOT.parent / 'soc/sf32lb57/include/soc'
        header = dict(re.findall(r'^#define (SOC_\w+)\s+(\d+)$', (soc / 'soc_caps.h').read_text(), re.M))
        options = (soc / 'Kconfig.soc_caps.in').read_text()
        config = {
            key: {'y': '1', 'n': '0'}.get(value, value)
            for key, value in re.findall(r'config (SOC_\w+)\s+(?:bool|int)\s+default (\w+)', options)
        }
        self.assertEqual(header, config)
        self.assertEqual(header['SOC_CPU_CORES_NUM'], '1')
        self.assertNotIn('SOC_WIFI_SUPPORTED', header)

    def test_uv_is_target_scoped_and_pinned(self):
        metadata = json.loads((ROOT.parents[1] / 'tools/tools.json').read_text())
        (tool,) = [tool for tool in metadata['tools'] if tool['name'] == 'sifli-uv']
        self.assertEqual(tool['supported_targets'], ['sf32lb57'])
        self.assertEqual(tool['install'], 'on_request')
        (version,) = [v for v in tool['versions'] if v['status'] == 'recommended']
        for platform in ('macos-arm64', 'linux-amd64'):
            self.assertIn('/' + version['name'] + '/', version[platform]['url'])
            self.assertRegex(version[platform]['sha256'], r'^[0-9a-f]{64}$')
            self.assertGreater(version[platform]['size'], 0)

    def test_wrong_gitlink(self):
        with patch.object(install, 'pinned', return_value='0' * 40):
            with self.assertRaisesRegex(SystemExit, 'matching release tag'):
                install.check_module(*install.MODULES[0])

    def test_wrong_checkout_leaves_local_changes_alone(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'sdk/.git').mkdir(parents=True)
            with (
                patch.object(install, 'pinned', return_value='1' * 40),
                patch.object(install.subprocess, 'check_output', return_value='0' * 40),
                patch.object(install.subprocess, 'run') as checkout,
            ):
                with self.assertRaisesRegex(SystemExit, 'submodule update --init --checkout'):
                    install.check_module(root, 'sdk', 'Kconfig')
                checkout.assert_not_called()

    def test_lock_sync_uses_managed_uv(self):
        with patch.object(install, 'check_module', return_value=True), patch.object(install.subprocess, 'run') as run:
            install.install(Path('tools'), 'managed/uv')
        args = run.call_args
        self.assertEqual(args.args[0], ['managed/uv', 'sync', '--frozen', '--no-install-project', '--python', '3.13'])
        self.assertIn(install.REVISION[:8], args.kwargs['env']['UV_PROJECT_ENVIRONMENT'])

    def test_bridge_rejects_changed_link_inputs(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            script = root / 'link.ld'
            script.touch()
            (root / 'platform.sha256').write_text('digest')
            responses = {}
            for name in ('link.rsp', 'net.rsp', 'sdk.rsp'):
                (root / name).write_bytes(b'flags')
                responses[name] = hashlib.sha256(b'flags').hexdigest()
            manifest = dict(
                version=1,
                features=['core'],
                board=bridge.BOARD,
                script=str(script),
                objects=['input.o'],
                link_digest='digest',
                responses=responses,
            )
            (root / 'platform.json').write_text(json.dumps(manifest))
            bridge.validate_platform(root, ['core'])
            with self.assertRaisesRegex(ValueError, 'Stale'):
                bridge.validate_platform(root, ['core', 'net'])
            (root / 'link.rsp').write_bytes(b'changed')
            with self.assertRaisesRegex(ValueError, 'link.rsp'):
                bridge.validate_platform(root, ['core'])

    def test_scan_requires_results_and_shutdown(self):
        for message, status in [
            ('Wi-Fi scan complete: 1 APs, radio stopped', 'PASS'),
            ('Wi-Fi scan complete: 0 APs, radio stopped', 'FAIL'),
            ('Wi-Fi scan complete: 7 APs', 'FAIL'),
        ]:
            self.assertEqual(evaluate('sf32lb57_epd_scan', message)['status'], status)
