# SPDX-License-Identifier: Apache-2.0
"""Run from an exported IDF shell. Uses temporary copies and never opens a serial port."""

import argparse
import json
import os
import shutil
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

IDF = Path(__file__).resolve().parents[3]
APPS = [
    'examples/get-started/hello_world',
    'examples/storage/nvs/nvs_rw_value_cxx',
    'examples/system/esp_event/user_event_loops',
    'tools/test_apps/system/sf32lb57_compat',
]


BSP = IDF / 'examples/sifli/sf32lb57_epd/components/sifli_board'
EXTENDED = [
    'tools/test_apps/system/sf32lb57_http',
    'examples/sifli/sf32lb57_epd',
    'examples/sifli/sf32lb57_epd_scan',
    'examples/sifli/sf32lb57_custom_board',
    'examples/sifli/sf32lb57_network',
    'examples/system/freertos/real_time_stats',
    'examples/peripherals/gpio/generic_gpio',
    'examples/peripherals/uart/uart_echo',
    'examples/peripherals/timer_group/gptimer',
    'examples/peripherals/adc/oneshot_read',
    'examples/peripherals/ledc/ledc_basic',
    'examples/storage/sd_card/sdmmc',
    'examples/wifi/scan',
    'examples/wifi/getting_started/station',
    'examples/protocols/http_request',
    'examples/protocols/https_request',
    'examples/protocols/esp_http_client',
]


def check(project, v2, switch, stress=False, sta_only=False, *, websocket=True):
    env = os.environ.copy()
    for key in ('IDF_TARGET', 'IDF_BUILD_V2'):
        env.pop(key, None)
    if v2:
        env['IDF_BUILD_V2'] = 'y'

    def idf(*args):
        subprocess.run(['idf.py', *args], cwd=project, env=env, check=True)

    if project.name == 'sf32lb57_compat':
        idf(f'-DEXTRA_COMPONENT_DIRS={BSP}', 'set-target', 'sf32lb57')
    else:
        idf('set-target', 'sf32lb57')
    use_board = project.name in ('sdmmc', 'scan', 'https_request', 'esp_http_client', 'sf32lb57_compat')
    if use_board:
        idf(f'-DEXTRA_COMPONENT_DIRS={BSP}', 'build')
    else:
        idf('build')
    build = project / 'build'
    config = (build / 'config/sdkconfig.h').read_text()
    assert '#define CONFIG_IDF_TARGET_ARCH_ARM 1' in config
    assert '#define CONFIG_IDF_TARGET_SF32LB57 1' in config
    (elf,) = build.glob('*.elf')
    desc = json.loads((build / 'project_description.json').read_text())
    assert desc['app_elf'] == elf.name and str(desc['monitor_baud']) == '1000000'
    (image,) = (build / 'sifli').glob('*/build_*/main.bin')
    assert desc['app_bin'] == elf.with_suffix('.bin').name
    assert (build / desc['app_bin']).read_bytes() == image.read_bytes()
    symbols = subprocess.check_output(['arm-none-eabi-nm', elf], text=True)
    for symbol in ('app_main', 'rtthread_startup', 'main', 'Reset_Handler', '__Vectors'):
        assert ' ' + symbol + '\n' in symbols, symbol
    assert '12020000 R __Vectors' in symbols
    assert elf.with_suffix('.bin').stat().st_size <= 0x3B2000
    epd = use_board or project.name in ('sf32lb57_epd', 'sf32lb57_epd_scan', 'sf32lb57_network')
    assert ('CONFIG_SIFLI_EPD_V11 1' in config) == epd
    for flag in ('SOC_WIFI_SUPPORTED', 'ESP_HOST_WIFI_ENABLED', 'ESP_WIFI_ENABLED'):
        assert f'CONFIG_{flag} 1' not in config
    if project.name in (
        'scan',
        'station',
        'http_request',
        'https_request',
        'esp_http_client',
        'sf32lb57_network',
        'sf32lb57_epd_scan',
    ):
        assert 'CONFIG_SIFLI_WIFI_MODULE_AIC8800D40N 1' in config
        assert 'CONFIG_ESP_WIFI_REMOTE_LIBRARY_CUSTOM 1' in config
        assert ' T esp_wifi_remote_init' in symbols
        assert ' T rt_wlan_set_mode' in symbols
        assert ' T wifi_driver_init' in symbols
        assert ' T __wrap_dhcp_start' in symbols
        assert 'CONFIG_EXAMPLE_CONNECT_IPV6 1' not in config
        (rtconfig,) = (build / 'sifli').glob('*/build_*/rtconfig.h')
        assert f'AIC8800_RTOS_WIRELESS_PWR_GPIO {9 if epd else -1}\n' in rtconfig.read_text()
    if project.name in ('http_request', 'https_request', 'esp_http_client', 'sf32lb57_http', 'sf32lb57_network'):
        server = project.name == 'sf32lb57_http'
        sockets = 12 if server else 8
        net = (image.parents[1] / 'net.rsp').read_text().splitlines()
        rt = (image.parent / 'rtconfig.h').read_text().splitlines()
        assert f'#define RT_MEMP_NUM_NETCONN {sockets}' in rt
        assert f'-DCONFIG_LWIP_MAX_SOCKETS={sockets}' in net
        assert ('#define RT_LWIP_NETIF_LOOPBACK 1' in rt) == server
        assert ('-DCONFIG_LWIP_NETIF_LOOPBACK=1' in net) == server
        assert 'CONFIG_LWIP_MAX_SOCKETS' not in config and 'CONFIG_LWIP_NETIF_LOOPBACK' not in config
    if project.name in ('http_request', 'https_request', 'esp_http_client'):
        assert 'CONFIG_EXAMPLE_WIFI_SCAN_RSSI_THRESHOLD' not in config
    if project.name == 'esp_http_client':
        assert (' T __wrap_lwip_select' in symbols) == stress
    if project.name == 'sf32lb57_network':
        lan = not stress and not sta_only
        assert ('CONFIG_TEST_NETWORK_HTTP_PROBE 1' in config) == stress
        assert ('CONFIG_TEST_NETWORK_PUBLIC 1' in config) == stress
        assert ('CONFIG_TEST_NETWORK_LOCAL_ONLY 1' in config) == sta_only
        assert ('CONFIG_TEST_NETWORK_LAN 1' in config) == lan
        assert (' T lan_worker' in symbols) == lan
        assert (' T __wrap_udp_sendto' in symbols) == lan
        if lan:
            assert '_binary_lan_root_pem_start' in symbols
            image = elf.with_suffix('.bin').read_bytes()
            assert b'pool.ntp.org' not in image and b'howsmyssl.com' not in image
        required = ['opendir', '__wrap_mmcsd_change']
        if not sta_only:
            required.extend(['mbedtls_threading_set_alt', 'esp_http_client_perform'])
        for symbol in required:
            assert f' T {symbol}\n' in symbols, symbol
    if project.name == 'sf32lb57_http':
        assert ('CONFIG_HTTPD_WS_SUPPORT 1' in config) == websocket
        assert (' T httpd_ws_send_frame' in symbols) == websocket
        assert 'CONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT 1' in config
        assert 'wifi_driver_init' not in symbols
        for symbol in ('httpd_start', 'netif_loop_output', 'esp_http_client_perform'):
            assert f' T {symbol}\n' in symbols, symbol
    if project.name == 'sf32lb57_custom_board':
        assert 'CONFIG_SIFLI_CUSTOM_BOARD 1' in config
    if project.name in ('hello_world', 'sf32lb57_custom_board', 'sf32lb57_epd'):
        assert 'wifi_driver_init' not in symbols and 'tcpip_init' not in symbols
    if project.name == 'hello_world':
        assert 'BSP_TP_PowerUp' not in symbols
    if project.name == 'sf32lb57_compat':
        assert ('CONFIG_TEST_RUNTIME_STRESS 1' in config) == stress
        assert 'CONFIG_EPD_ENABLE_TOUCH 1' in config
        assert ' T GPTIM1_IRQHandler' in symbols
        assert 'init_esp_timer_init_os' in symbols
        assert '_GLOBAL__sub_I_app_main' in symbols
        timestamp = elf.stat().st_mtime_ns
        idf('build')
        assert elf.stat().st_mtime_ns == timestamp, 'No-op build relinked ELF'
        if switch:
            idf('set-target', 'esp32s3')
            idf('build')
            assert not (build / 'sifli').exists()
            assert 'CONFIG_IDF_TARGET_ESP32S3=y' in (project / 'sdkconfig').read_text()
            assert ('CONFIG_TEST_RUNTIME_STRESS=y' in (project / 'sdkconfig').read_text()) == stress
    if project.name == 'hello_world':
        idf('size')
    idf('fullclean')
    assert not (build / 'sifli').exists()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--v2', action='store_true')
    parser.add_argument('--esp32s3', action='store_true', help='also switch the compatibility project to ESP32-S3')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--sta-only', action='store_true', help='build the STA + TF variant of sf32lb57_network')
    modes.add_argument('--stress', action='store_true', help='build the runtime stress and network probe variants')
    parser.add_argument(
        '--extended', action='store_true', help='include external Wi-Fi, storage and peripheral examples'
    )
    parser.add_argument('--only', nargs='+', choices=[Path(path).name for path in APPS + EXTENDED])
    options = parser.parse_args()
    with TemporaryDirectory() as temp:
        for path in APPS + (EXTENDED if options.extended or options.only else []):
            if options.only and Path(path).name not in options.only:
                continue
            copy = Path(temp) / Path(path).name
            shutil.copytree(
                IDF / path,
                copy,
                ignore=shutil.ignore_patterns(
                    'build', 'sdkconfig', 'sdkconfig.old', 'managed_components', 'dependencies.lock'
                ),
            )
            if copy.name == 'sf32lb57_epd':
                with (copy / 'sdkconfig.defaults').open('a') as defaults:
                    defaults.write('\nCONFIG_EPD_PWM_FIXTURE=y\n')
            if copy.name == 'esp_http_client' and options.stress:
                with (copy / 'sdkconfig.defaults').open('a') as defaults:
                    defaults.write('\nCONFIG_SIFLI_LWIP_CONNECT_TRACE=y\n')
            if copy.name == 'sf32lb57_network':
                with (copy / 'sdkconfig.defaults').open('a') as defaults:
                    defaults.write('\nCONFIG_TEST_NETWORK_TF=y\nCONFIG_TEST_NETWORK_SSID="test-fixture"\n')
                    if options.stress:
                        defaults.write(
                            'CONFIG_TEST_NETWORK_PUBLIC=y\nCONFIG_TEST_NETWORK_HTTP_PROBE=y\nCONFIG_TEST_NETWORK_ROUNDS=10\n'
                        )
                    elif options.sta_only:
                        defaults.write('CONFIG_TEST_NETWORK_LOCAL_ONLY=y\n')
                    else:
                        from lan_fixture import certificates

                        certificates(Path(temp), 'sf32lb57.test')
                        defaults.write(f'CONFIG_TEST_LAN_CA="{temp}/lan_root.pem"\n')
                        defaults.write('CONFIG_TEST_LAN_IP="192.0.2.1"\n')
            if copy.name == 'sf32lb57_compat':
                with (copy / 'sdkconfig.defaults.sf32lb57').open('a') as defaults:
                    defaults.write('\nCONFIG_EPD_ENABLE_TOUCH=y\n')
                    if not options.stress:
                        defaults.write('CONFIG_TEST_SPI_LOOPBACK=y\n')
                if options.stress:
                    with (copy / 'sdkconfig.defaults').open('a') as defaults:
                        defaults.write('\nCONFIG_TEST_RUNTIME_STRESS=y\n')
            check(copy, options.v2, options.esp32s3, options.stress, options.sta_only)
            if copy.name == 'sf32lb57_http':
                # The server control socket needs loopback even without WebSocket routes.
                defaults = copy / 'sdkconfig.defaults'
                defaults.write_text(
                    defaults.read_text().replace('CONFIG_HTTPD_WS_SUPPORT=y', 'CONFIG_HTTPD_WS_SUPPORT=n')
                )
                check(copy, options.v2, False, websocket=False)
            print(f'PASS {path}', flush=True)
