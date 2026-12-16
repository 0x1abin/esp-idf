# SPDX-License-Identifier: Apache-2.0
"""Host-side tests for partition and image validation. No SDK or serial port needed."""

import json
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bridge


class ImageTests(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name).resolve()
        self.out = self.work / ('build_' + bridge.BOARD)
        self.files = [
            {'address': '0x12000000', 'path': 'ftab/ftab.bin'},
            {'address': '0x12010000', 'path': 'bootloader/bootloader.bin'},
            {'address': '0x12020000', 'path': 'main.bin'},
        ]
        for image in self.files:
            path = self.out / image['path']
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b'x')
        self.manifest = self.out / 'sftool_param.json'
        self.save()

    def save(self):
        self.manifest.write_text(
            json.dumps({'chip': 'SF32LB57', 'memory': 'NOR', 'write_flash': {'files': self.files, 'verify': True}})
        )

    def test_flash(self):
        with (
            patch.object(sys, 'argv', ['bridge', str(self.work), 'gcc', 'flash']),
            patch.dict('os.environ', ESPPORT='test-port', ESPBAUD='1000000'),
            patch('subprocess.run') as run,
        ):
            bridge.main()
        args = run.call_args.args[0]
        self.assertEqual(
            args[:11],
            ['sftool', '-p', 'test-port', '-b', '1000000', '-c', 'SF32LB57', '-m', 'nor', 'write_flash', '--verify'],
        )
        self.assertEqual(args[11:], [str(self.out / f['path']) + '@' + f['address'] for f in self.files])

    def test_layout(self):
        table = json.loads((bridge.BOARDS / bridge.BOARD / 'ptab.json').read_text())
        bridge.validate_layout(table)
        for invalid in ['0x3d1000', '0x3d2001', '0x3d3000']:
            table[1]['regions'][1]['offset'] = invalid
            with self.assertRaises(ValueError):
                bridge.validate_layout(table)

    def test_bsp_preserves_application_and_nvs(self):
        epd = bridge.ROOT.parents[1] / 'examples/sifli/sf32lb57_epd/components/sifli_board/board'
        (epd_table,) = epd.glob('*_hcpu/ptab.json')
        bridge.validate_layout(json.loads(epd_table.read_text()))

    def test_image_boundaries(self):
        for row, limit in zip(self.files, (0x8000, 0x10000, 0x3B2000)):
            path = self.out / row['path']
            with path.open('wb') as image:
                image.truncate(limit)
            self.assertEqual(len(bridge.images(self.out)), 3)
            for length in (0, limit + 1):
                with path.open('wb') as image:
                    image.truncate(length)
                with self.assertRaises(ValueError):
                    bridge.images(self.out)
            path.write_bytes(b'x')

    def test_unexpected_image(self):
        for change in [{'address': '0x123d2000'}, {'address': '0x12000000'}, {'path': '../wrong.bin'}]:
            self.files[-1] = dict(path='main.bin', address='0x12020000') | change
            self.save()
            with self.assertRaises(ValueError):
                bridge.images(self.out)
        self.files.pop()
        self.save()
        with self.assertRaises(ValueError):
            bridge.images(self.out)


if __name__ == '__main__':
    unittest.main()
