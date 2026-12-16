# SF32LB57 for ESP-IDF v6.1

[中文](README.md) · [Release status and upgrading](RELEASE.md)

This independently maintained compatibility distribution targets the Cortex-M33 HCPU of the SF32LB57GYD7N6 with 16 MiB NOR, 16 MiB PSRAM and UART1. Board selection belongs in the application. The first host targets are Apple Silicon macOS and x86_64 Linux. Windows is experimental.

**External Wi-Fi limitations**

The AIC8800D40-N can fail to associate (`-7`) or time out waiting for DHCP after association. See the [test summary](RELEASE.md#wi-fi).

## Install and build

Clone the compatibility branch or start at the install step from an existing checkout. An archive without Git metadata cannot supply the pinned submodules. Install Git, host Python 3.10 or later with venv, system CA certificates and a host compiler. On macOS use Xcode Command Line Tools and Python 3.13. On Ubuntu install `git python3 python3-venv build-essential ca-certificates libusb-1.0-0`.

```sh
git clone --branch codex/sf32lb57 --single-branch https://github.com/0x1abin/esp-idf.git
cd esp-idf
./install.sh sf32lb57
source ./export.sh
idf.py --list-targets
cd examples/get-started/hello_world
idf.py set-target sf32lb57
idf.py menuconfig
idf.py build
idf.py size
```

The installer downloads the pinned SDK, its Bluetooth and SiliconSchema dependencies, mbedTLS, GNU Arm GCC 14.2.1, sftool 0.2.5 and verified uv 0.11.0. It provisions missing CMake and Ninja tools and creates a separate Python 3.13 environment for the SDK lockfile. Only source IDF's `export.sh`. Use `./install.sh esp32s3,sf32lb57` for both targets. The ordinary ESP installation leaves SiFli optional.

Create a new project from any writable directory outside IDF with `idf.py create-project my_app` or `idf.py create-project my_app --cpp`. Enter the project, select `sf32lb57` and build. Both templates select only the `core` SDK profile. Build output identifies the architecture, board component, startup directory, selected features and free application space.

## Choose a board in the project

| Project | First check |
| --- | --- |
| [Unmodified hello_world](../../examples/get-started/hello_world) | Generic startup, chip and flash information, countdown and restart |
| [V1.1 board](../../examples/sifli/sf32lb57_epd) | Probe the FT5446 touch controller and sample raw VBAT |
| [V1.1 scan](../../examples/sifli/sf32lb57_epd_scan) | Count visible access points and turn off the radio |
| [Custom GYD7N6](../../examples/sifli/sf32lb57_custom_board) | Replace the board descriptor in your project |

The two V1.1 projects need no credentials, server or TF card. Run the same `set-target` and `build` commands in either directory. To use that board in another project, add the following before including IDF's `project.cmake`.

```cmake
list(APPEND EXTRA_COMPONENT_DIRS
    "$ENV{IDF_PATH}/examples/sifli/sf32lb57_epd/components/sifli_board")
```

For an existing example, pass `-DEXTRA_COMPONENT_DIRS="$IDF_PATH/examples/sifli/sf32lb57_epd/components/sifli_board"` to `idf.py` before `build`. Clear the cached path when switching back. Do not run the upstream LEDC example on V1.1. GPIO2 is the touch interrupt. TF, SPI loopback and the PA47 PWM fixture must be tested separately.

## Back up before flashing

Identify the actual UART1 device and use a new backup filename outside the project. Keep the backup private. The monitor uses 1000000 baud, 8N1.

```sh
PORT=/dev/your-board-port
BACKUP="$HOME/sf32lb57-$(date +%Y%m%d-%H%M%S).bin"
sftool -p "$PORT" -b 1000000 -c SF32LB57 -m nor read_flash "$BACKUP@0x12000000:0x1000000"
wc -c "$BACKUP"
```

Confirm exactly 16,777,216 bytes before running `idf.py -p "$PORT" flash monitor`. Exit with Ctrl+]. Flashing writes and verifies FTAB at `0x12000000`, the bootloader at `0x12010000` and the application at `0x12020000`. The application limit is `0x3B2000` bytes. NVS occupies 24 KiB at `0x123D2000`. Data starting at `0x123D8000` is reserved. Older full EPD images can overwrite NVS. Preserve any data before migrating.

## Architecture

Applications keep `app_main()` and their IDF component dependencies. GPIO, SPI and I²C use SiFli HAL or RT-Thread device APIs. The [scan example](../../examples/sifli/sf32lb57_epd_scan) shows how to reuse the V1.1 board component without storing credentials.

1. CMake v1 and v2 resolve the project, extra directories, managed dependencies and available IDF components. [Shared dependency rules](platform.cmake) omit optional SDK features from implicit roots. Declare `REQUIRES` or `PRIV_REQUIRES` for Wi-Fi, networking, storage and ADC. Use `sifli_sdk` explicitly for native code.
2. The selected `sifli_board` supplies external device slots and callbacks. A descriptor-only board can reuse package startup. The generic configuration leaves the external rails untouched. Wi-Fi Remote uses a CUSTOM AIC8800D40-N backend. `SOC_WIFI_SUPPORTED` stays unset.
3. [SCons bridge v1](project/sdk_v1.py) exports objects, archives, library and linker inputs, compiler responses and hashes into `build/sifli/<key>/platform.json` and its companion files. [The wrapper](bridge.py) checks the version, profile, board and digests. IDF links the application ELF once. The SDK builds the bootloader and packages images and the flash manifest. Board and feature combinations use separate directories. `fullclean` removes them.
4. RT-Thread starts the IDF main task and runs C++ constructors. All FreeRTOS-compatible calls use this one scheduler. Wi-Fi uses one SDK lwIP stack, the existing STA netif and its DHCP client. Wait for `IP_EVENT_STA_GOT_IP` before using sockets. Provide a valid clock and trusted CA for HTTPS.

## Source compatibility

| Area | Implemented | Limits |
| --- | --- | --- |
| System and FreeRTOS | Tasks, queues, notifications, synchronization, software timers, ISR subset, runtime counters, logging, C++ | One core, byte stack sizes, 1 kHz ticks, software watchdog |
| Memory and NVS | SRAM, PSRAM, aligned DMA buffers, heap statistics, IDF NVS storage and C++ wrappers | Fixed layout, no NVS encryption |
| Drivers | GPIO, UART2/3, SPI master, I²C master, GPTimer, esp_timer, ADC oneshot, PWM | SPI without DMA, 7-bit I²C, GPTIM1 reserved for esp_timer |
| Storage | DFS, FatFs, POSIX files, SDMMC2 and card operations | Single card at `/sdcard`, no automatic formatting |
| Networking | Scan and STA, IPv4, DHCP, DNS, SNTP, TCP/UDP, select | No SoftAP or combined socket/file select |
| IDF protocols | Event loops, ring buffers, TLS and HTTP clients, HTTP server and WebSocket | No HTTPS server. Clients verify the host and chain |

ESP registers, architecture-specific assembly, precompiled ESP objects and dual-core assumptions require changes. OTA, BLE, MQTT, deep sleep and display integration remain outside this release.

## Troubleshooting

- Download issues. Check GitHub, PyPI, the IDF download host, proxy and available disk space. Retry `./install.sh sf32lb57`. See [release notes](RELEASE.md) for an alternate IDF endpoint.
- Mismatched SDK. Save local submodule changes and follow the exact Git command printed by the installer. Avoid `git submodule update --remote`.
- Unexpected components. Check dependencies and the selected BSP path, then run `idf.py fullclean build`. Clear an old `EXTRA_COMPONENT_DIRS` cache entry with `idf.py -DEXTRA_COMPONENT_DIRS= reconfigure`.
- A missing `radio.conf` warning means the selected BSP lacks radio configuration. A generic Wi-Fi project links but `esp_wifi_init()` returns `ESP_ERR_INVALID_STATE` before power-up. Supply the correct slot and callbacks for the board.
- For default fast scans with an SSID and a passphrase of at least eight bytes, AIC selects the AP. The adapter checks the negotiated WPA2/WPA3 Personal status and BSSID before publishing the connection. Explicit BSSID, channel, RSSI or authentication requirements use the filtered scan path. The application controls retries in both cases.
- No UART output. Check device identity, permissions, UART1 wiring and baud rate. Close other serial monitors.
