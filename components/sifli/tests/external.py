# SPDX-License-Identifier: Apache-2.0
"""Exercise the public create-project CLI outside IDF. Requires network access for the managed example."""

import argparse
import json
import os
import re
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

PROJECTS = ['blank_c', 'blank_cpp', 'managed', 'public_api']
PUBLIC = {
    'esp_driver_gpio': ('driver/gpio.h', 'gpio_set_direction gpio_set_level gpio_get_level'),
    'esp_driver_uart': ('driver/uart.h', 'uart_read_bytes uart_write_bytes'),
    'esp_driver_spi': ('driver/spi_master.h', 'spi_device_transmit spi_bus_remove_device'),
    'esp_driver_i2c': ('driver/i2c_master.h', 'i2c_master_transmit i2c_master_receive i2c_master_transmit_receive'),
    'esp_wifi': ('esp_wifi.h', 'esp_wifi_init esp_wifi_set_config esp_wifi_scan_start esp_wifi_scan_get_ap_num'),
    'esp_netif': ('esp_netif.h', 'esp_netif_init esp_netif_get_ip_info'),
}


def public_api(project):
    """Let the target compiler check selected declarations against upstream, including typedefs."""
    component = project / 'components' / 'public_contract'
    component.mkdir(parents=True)
    (component / 'CMakeLists.txt').write_text(
        'idf_component_register(SRCS "contract.c" REQUIRES ' + ' '.join(PUBLIC) + ')\n'
    )
    (project / 'main/CMakeLists.txt').write_text(
        'idf_component_register(SRCS "public_api.c" PRIV_REQUIRES public_contract esp_adc)\n'
    )
    source = []
    upstream = Path(__file__).resolve().parents[2]
    for name, (header, functions) in PUBLIC.items():
        source.append(f'#include "{header}"')
        original = (upstream / name / 'include' / header).read_text()
        for function in functions.split():
            (declaration,) = re.findall(rf'^(?:esp_err_t|int) {function}\([^;]*\);', original, re.M)
            # A missing function must fail before our redeclaration can introduce it.
            source.append(f'_Static_assert(sizeof(&{function}) > 0, "{function}");')
            source.append(declaration)
    (component / 'contract.c').write_text('\n'.join(source) + '\n')


def check(root, env, name):
    def idf(cwd, *args):
        subprocess.run(['idf.py', *args], cwd=cwd, env=env, check=True)

    options = ['--cpp'] if name == 'blank_cpp' else []
    idf(root, 'create-project', name, *options)
    project = root / name
    main = project / 'main'
    if name == 'public_api':
        public_api(project)
    if name == 'managed':
        (main / 'idf_component.yml').write_text('dependencies:\n  espressif/json_parser: "2.1.0"\n')
        (main / 'managed.c').write_text(
            '#include "json_parser.h"\n'
            'void app_main(void) { jparse_ctx_t ctx; char msg[] = "{}";\n'
            '  if (json_parse_start(&ctx, msg, 2) == OS_SUCCESS) json_parse_end(&ctx); }\n'
        )
    idf(project, 'set-target', 'sf32lb57')
    idf(project, 'build')
    build = project / 'build'
    (manifest,) = (build / 'sifli').glob('*/platform.json')
    inputs = json.loads(manifest.read_text())
    expected = ['core', 'radio', 'net', 'adc'] if name == 'public_api' else ['core']
    assert inputs['features'] == expected, inputs['features']
    assert inputs['version'] == 1 and inputs['objects']
    assert inputs['board'] == 'sf32lb57-gyd7n6_hcpu'
    elf = build / (name + '.elf')
    symbols = subprocess.check_output(['arm-none-eabi-nm', elf], text=True)
    excluded = ['BSP_TP_PowerUp', 'httpd_start']
    if name != 'public_api':
        excluded.extend(['wifi_driver_init', 'tcpip_init'])
    for symbol in excluded:
        assert symbol not in symbols, symbol
    if name == 'managed':
        assert ' T json_parse_start' in symbols
        assert 'espressif/json_parser' in (project / 'dependencies.lock').read_text()
    else:
        timestamp = elf.stat().st_mtime_ns
        idf(project, 'build')
        assert elf.stat().st_mtime_ns == timestamp
    idf(project, 'fullclean')
    assert not manifest.exists()
    print(f'PASS external {name}', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--v2', action='store_true')
    parser.add_argument('--only', choices=PROJECTS)
    args = parser.parse_args()
    env = dict(os.environ, IDF_COMPONENT_MANAGER='1')
    for var in ('IDF_TARGET', 'IDF_BUILD_V2', 'SDKCONFIG', 'SDKCONFIG_DEFAULTS'):
        env.pop(var, None)
    if args.v2:
        env['IDF_BUILD_V2'] = 'y'
    with TemporaryDirectory() as tmp:
        for project in [args.only] if args.only else PROJECTS:
            check(Path(tmp), env, project)
