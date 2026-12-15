# SPDX-License-Identifier: Apache-2.0
"""Exercise production portable C paths with a host compiler, never an attached board."""

import os
import subprocess
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
COMPONENTS = HERE.parent / 'components'


class RuntimeTests(unittest.TestCase):
    def compile_and_run(self, pdn):
        with TemporaryDirectory() as temp:
            work = Path(temp)
            for name in ('esp_attr', 'esp_bit_defs', 'esp_system', 'esp_compiler', 'sdkconfig', 'rthw'):
                (work / (name + '.h')).touch()
            (work / 'esp_err.h').write_text(
                'typedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_ERR_INVALID_STATE 1\n'
                '#define ESP_ERR_INVALID_ARG 2\n'
            )
            exe = work / 'test'
            subprocess.run(
                [
                    os.getenv('HOST_CC', 'cc'),
                    '-std=c11',
                    '-O2',
                    '-Wall',
                    '-Werror',
                    '-DBSP_USING_SDMMC1',
                    f'-DAIC8800_RTOS_WIRELESS_PWR_GPIO={pdn}',
                    '-I',
                    work,
                    '-I',
                    HERE / 'host',
                    '-I',
                    COMPONENTS / 'freertos/include',
                    '-I',
                    COMPONENTS / 'heap/include',
                    '-I',
                    COMPONENTS / 'esp_hw_support/include',
                    COMPONENTS / 'freertos/ipc.c',
                    COMPONENTS / 'freertos/stream.c',
                    COMPONENTS / 'freertos/events.c',
                    COMPONENTS / 'esp_system/pins.c',
                    HERE / 'host/compat.c',
                    '-o',
                    exe,
                ],
                check=True,
            )
            subprocess.run([exe], check=True, timeout=5)

    def test_no_wiring(self):
        self.compile_and_run(-1)

    def test_bsp_wiring(self):
        self.compile_and_run(9)


if __name__ == '__main__':
    unittest.main()
