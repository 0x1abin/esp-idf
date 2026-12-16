# SF32LB57 HCPU 快速开始

[English](README_EN.md) · [发行准备、升级与验收](RELEASE.md)

本分支基于 ESP-IDF release/v6.1，目标名为 `sf32lb57`，默认使用通用 GYD7N6 最小启动配置。
应用运行在 HCPU 上。V1.1 墨水屏板需要显式引入示例 BSP。烧录前请核对板型、NOR 和引脚。

**外接 Wi-Fi 已知限制**

AIC8800D40-N 偶发关联失败（`-7`）或关联后 DHCP 等待超时。详见[单 AP 与多 AP 对照](tests/release-report-20261216.md#单-ap-与多-ap-对照)。

## 安装和构建

请使用兼容分支的 Git 检出目录，解压源码包会缺少子模块信息。首批主机为 macOS Apple Silicon 和 Linux x86_64，Windows 为实验性。安装前需准备 Git、Python 3.10 以上版本（含 venv）、主机 C 编译器和系统 CA。Linux 可先运行 `sudo apt install git python3 python3-venv build-essential ca-certificates libusb-1.0-0`，macOS 可使用 Xcode Command Line Tools 和 Python 3.13。

首次使用时克隆兼容分支。已有此分支的用户可在仓库根目录从安装步骤开始。安装器按需准备 CMake、Ninja，自动下载并校验 uv 0.11.0。
安装器为 SiFli 单独创建 Python 3.13 环境，使用 SDK 的锁文件安装 SCons 等工具。
无需激活 SiFli SDK 自己的 export 脚本。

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

也可用 `IDF_TARGET=sf32lb57 idf.py build` 或 `idf.py -DIDF_TARGET=sf32lb57 build` 配置新目录。
切换已配置的工程用 `set-target`，它会更新工程配置并清理已有构建目录。需要两个工具链时可运行
`./install.sh esp32s3,sf32lb57`。默认 ESP 工具安装不包含 SiFli。
IDF 为此目标安装 ARM GNU GCC 14.2.1 和 sftool 0.2.5，SDK 子模块固定在
`08a1178d01e1e79b8d6ca6ca655bca5f5d87d1d2`。安装器同时检查 SDK 的 Bluetooth 和 SiliconSchema 子模块及 IDF 的 mbedTLS。无需预装 uv 或手工初始化整个仓库。
调试自定义环境时可指定 `SIFLI_PYTHON` 为装有 SDK 锁定依赖的 Python 可执行文件。

### 创建工程或选择示例

在仓库外的可写目录执行 `idf.py create-project my_app`，C++ 工程用 `idf.py create-project my_app --cpp`。进入新目录后运行 `idf.py set-target sf32lb57` 和 `idf.py build`。空工程的配置摘要应只有 `core`。构建日志会显示架构、板级组件路径、SDK 目录、功能和镜像剩余容量。

| 使用场景 | 工程目录 |
| --- | --- |
| 通用封装 | [hello_world](../../examples/get-started/hello_world) |
| V1.1 上电自检 | [sf32lb57_epd](../../examples/sifli/sf32lb57_epd)，探测 FT5446 并采样 VBAT |
| V1.1 无线检查 | [sf32lb57_epd_scan](../../examples/sifli/sf32lb57_epd_scan)，仅显示扫描数量并关闭模组 |
| 自研 GYD7N6 板 | [sf32lb57_custom_board](../../examples/sifli/sf32lb57_custom_board)，复用封装启动配置 |

V1.1 自检和扫描都无需测试卡、Wi-Fi 密码或局域网服务。在对应目录使用相同的 `set-target` 和 `build` 命令。

## 备份与烧录

先确认 UART1 设备身份。以下命令中的 PORT 替换为实际设备。备份保存在工程和 build 目录之外，
请使用新文件名，检查长度恰好为 16777216 字节，并妥善保管可能含有凭据的备份。

```sh
PORT=/dev/your-board-port
BACKUP="$HOME/sf32lb57-$(date +%Y%m%d-%H%M%S).bin"
sftool -p "$PORT" -b 1000000 -c SF32LB57 -m nor read_flash "$BACKUP@0x12000000:0x1000000"
wc -c "$BACKUP"
shasum -a 256 "$BACKUP"
```

确认备份有效后运行 `idf.py -p "$PORT" flash monitor`。UART1 默认 1000000 8N1。
退出监视器按 Ctrl+]。应用每轮打印 Hello world、芯片、Flash 容量、最小剩余堆并倒计时重启。
烧录使用 SDK 生成的 `sftool_param.json`，逐项检查路径、大小和地址后调用 `write_flash --verify`。
不使用全片擦除。不要用 esptool 或 ESP 的分区表工具处理 SiFli 镜像。

| NOR 映射地址 | 用途 | IDF 烧录行为 |
| --- | --- | --- |
| 0x12000000–0x12007FFF | FTAB | 写入 |
| 0x12008000–0x1200FFFF | 板级保留区 | 保留 |
| 0x12010000–0x1201FFFF | Bootloader | 写入 |
| 0x12020000–0x123D1FFF | HCPU，最多 0x3B2000 字节 | 写入 |
| 0x123D2000–0x123D7FFF | nvs，6 个 4 KiB 扇区 | 应用通过 NVS 访问 |
| 0x123D8000–0x12FFFFFF | 资源、ACPU、蓝牙、波形、文件系统和 DFU | 保留 |

**原 EPD 固件的代码区与新 NVS 有重叠。** 切回完整 EPD 固件可能覆盖 NVS。
从 EPD 首次迁移过来时这里也可能残留旧数据。先备份，确认可丢弃后才可针对 nvs 分区调用
`nvs_flash_erase()`。保存的备份只用于同一板型和同一设备。

## 通用配置和板级配置

`sf32lb57` 只表示芯片目标。默认的 [sifli_board](components/sifli_board) 使用
`sf32lb57-gyd7n6_hcpu`，包括 Cortex-M33、16 MiB NOR、16 MiB PSRAM 和 UART1。
已实现的封装是 GYD7N6。通用板没有触摸、无线和 TF 卡的供电回调。
[EPD V1.1 例程](../../examples/sifli/sf32lb57_epd) 用工程内的同名组件覆盖默认板。

在其他工程中复用 V1.1 时，在引入 `project.cmake` 前追加板级组件目录。

```cmake
list(APPEND EXTRA_COMPONENT_DIRS
    "$ENV{IDF_PATH}/examples/sifli/sf32lb57_epd/components/sifli_board")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(my_application)
```

也可以保持原版示例不变。以扫描为例，先配置目标，再加入板级组件。

```sh
cd "$IDF_PATH/examples/wifi/scan"
BSP="$IDF_PATH/examples/sifli/sf32lb57_epd/components/sifli_board"
idf.py set-target sf32lb57
idf.py -DEXTRA_COMPONENT_DIRS="$BSP" build
grep CONFIG_SIFLI_BOARD sdkconfig
```

应看到 `sf32lb57-epd-gyd7n6_hcpu`。命令行指定的目录会缓存到当前构建目录。切回通用配置可执行
`idf.py -DEXTRA_COMPONENT_DIRS= reconfigure build`，工程自己设置该变量时要同时调整工程。
`set-target` 或 `fullclean` 后请重新传入命令行选项。板型或组件组合改变时，SDK 产物分目录保存。
对于带真实接线的工程，烧录前应核对配置和板型。

## 构建和移植

应用保留 `app_main()` 和 IDF 组件依赖。CMake 负责应用编译与最终链接，SCons 提供 SiFli SDK 和启动镜像。
运行时由 RT-Thread 调度，FreeRTOS 兼容层转接任务与同步接口。GPIO、SPI、I²C 等驱动使用 SiFli HAL 或
RT-Thread 设备接口。外设接线和电源由应用的 `sifli_board` 提供。可从[免凭据扫描示例](../../examples/sifli/sf32lb57_epd_scan)查看如何复用 V1.1 BSP。

1. IDF CMake v1/v2 解析工程、额外目录、托管组件和内置组件。SF32LB57 的内置组件集合由
   [platform.cmake](platform.cmake) 提供。两套构建系统共用基础组件列表和隐式依赖筛选规则。
   筛选只作用于 IDF 内置组件，工程同名组件、`EXTRA_COMPONENT_DIRS` 和显式依赖保留原有优先级。
   工程应在 `idf_component_register` 中声明
   `REQUIRES` 或 `PRIV_REQUIRES`，尤其是 `esp_wifi`、`esp_netif`、`fatfs`、`esp_adc` 和网络协议组件。
   缺少移植的组件会在配置或编译时报告。使用 SiFli 原生头文件需声明 `sifli_sdk`，
   建议将原生 HAL 与 IDF 接口放在不同的翻译单元，避免宏重名或同时操作同一设备。
2. 平台从最终解析的 `sifli_board` 取板级目录，按依赖选择
   [profiles](profiles) 中的 core、radio、net、httpd、tf 和 adc 配置。SCons 在
   `build/sifli/<配置摘要>/` 生成 SDK 对象、参数和链接脚本。CMake 链接应用 ELF 一次，
   SDK 生成引导镜像、FTAB 和 `build_<板型>/sftool_param.json`。顶层保留应用 ELF 和 bin。
   [SDK 桥接接口 v1](project/sdk_v1.py) 将对象、库、链接脚本和参数摘要写入 `platform.json`。
   [bridge.py](bridge.py) 在链接前核对接口版本、板名、功能和响应文件散列。依赖内容变化时更新
   `platform.sha256`，空构建保留原 ELF。切换组件或配置会隔离构建目录，`idf.py fullclean` 清理所有组合。
3. 只改变外围设备时可复制[自研板模板](../../examples/sifli/sf32lb57_custom_board)，沿用通用封装启动目录。
   如需定制引脚复用或 SDK 配置，复制通用组件到工程的 `components/sifli_board`，在 Kconfig 中设置唯一
   `SIFLI_BOARD`，按 SDK 规则提供 `board/<板名>/hcpu` 与 `board/<板名>_hcpu`。
   保留物理分区边界，修改引脚复用、`sifli_board()`、`sifli_board_init()` 和可选的
   `radio.conf`。每个插槽应列出实际占用的所有引脚和电源回调。没有接线时保留空插槽。
   驱动通过 `sifli_pins_claim` 和 `sifli_pins_release` 仲裁资源，直接调用 HAL 会绕过这些检查。

## 外接网络

芯片未声明 `SOC_WIFI_SUPPORTED`。使用 `esp_wifi` 时默认选择
`ESP_WIFI_REMOTE_ENABLED`、`ESP_WIFI_REMOTE_LIBRARY_CUSTOM` 和 `SIFLI_WIFI_MODULE_AIC8800D40N`。
这里实现了 Wi-Fi Remote 的常用 STA 接口子集，直接对接 SDK 的 AIC8800D40-N 和 RT-Thread WLAN。
没有 ESP-Hosted 从机，也无需指定 ESP 从芯片。无线驱动适配在 [project/aic](project/aic)，
SDIO 接线、供电和 PDN 由 BSP 提供。使用 `SIFLI_WIFI_MODULE_NONE` 可排除无线固件，
对应 API 返回 `ESP_ERR_NOT_SUPPORTED`。

缺少板级描述或 PDN 时，带默认驱动的工程仍可编译，`esp_wifi_init()` 提示引入 BSP 并返回
`ESP_ERR_INVALID_STATE`。调用方使用 `ESP_ERROR_CHECK` 会因此中止。正常流程为创建默认事件循环和 STA，
初始化 Wi-Fi，配置 SSID 等参数，再调用 `esp_wifi_start()` 上电枚举。
应用在 `WIFI_EVENT_STA_START` 调用 `esp_wifi_connect()`，等 `IP_EVENT_STA_GOT_IP` 后使用网络。
`WIFI_EVENT_STA_CONNECTED` 只表示已关联。断开后由应用控制重试，停止时关闭驱动和模组电源。
错误或超时需要处理返回值，收发仍在进行时停止操作可能返回 `ESP_ERR_INVALID_STATE`。

只设置 SSID 和至少 8 字节的口令并使用默认快速扫描时，`esp_wifi_connect()` 让 AIC 按 SSID 选择接入点。
应用无需先调用扫描接口。适配层在发布连接事件前读取 WPA 的 `STATUS`，核验连接完成、有效 BSSID 和
WPA2/WPA3 个人认证，并用实际工作信道填充关联记录。状态无法核实时会断开并报告连接失败。

指定 BSSID、信道、RSSI 或认证门槛、全信道扫描、安全性排序，以及开放网络仍使用定向扫描和条件筛选。
筛选路径首次选择匹配项中信号最强的接入点，重试时优先尝试同认证方式的其他 BSSID。
只有一个匹配项时仍可重试该接入点。最近两个失败的 BSSID 只存于 RAM，模组重启后可继续使用。
成功关联、重新配置或反初始化时清空记录。距离上次接入失败达到 60 秒时，下次连接按首次连接处理。
两条路径每次调用均至多发起一次底层接入，应用负责限制次数和安排重试间隔。
每次扫描先清理 RT-WLAN 缓存，再核对本次扫描完成事件。筛选时只有扫描完成且无匹配结果才报告
`WIFI_REASON_NO_AP_FOUND`，扫描接口失败或缺少完成事件时报告 `WIFI_REASON_CONNECTION_FAIL`。

网络栈使用 SDK 的单一 lwIP。SDK 根据实际依赖确定 Socket 数量和回环支持。依赖 `lwip` 的组件通过
`net.rsp` 获取 `CONFIG_LWIP_MAX_SOCKETS` 和启用时的 `CONFIG_LWIP_NETIF_LOOPBACK`，这两项不写入
全局 `sdkconfig.h`。普通客户端默认 8 个 Socket，启用 HTTP Server 后为 12 个并打开回环。
默认 STA 复用 WLAN 已注册的网卡和 DHCP 客户端。静态地址应先停用 DHCP。
TLS 客户端使用 IDF 的 mbedTLS、软件密码算法、芯片 TRNG、RT-Thread 互斥和系统时间。
TLS 1.2 和 1.3 都启用，esp-tls 处理握手后的会话票据。mbedTLS 从 1 KiB 起优先在 PSRAM 分配缓冲区，
为并发连接、线程栈和 SDMMC DMA 留出内部 SRAM。
连接 HTTPS 前用 `esp_netif_sntp` 校时并提供适用的 CA。不要关闭证书链或主机名验证。
测试凭据只在本地 menuconfig 输入。配置文件和固件都可能包含凭据，请勿提交。
平台日志会过滤原版 station 示例的口令输出，分享日志前仍需检查 SSID、地址和业务内容。
HTTP 客户端沿用上游默认 User-Agent `ESP32 HTTP Client/1.0`。需要标识设备时由应用设置 `esp_http_client_config_t.user_agent`。

## 源码兼容矩阵

| 组件 | 接口范围 | 当前限制 |
| --- | --- | --- |
| esp_system、log | app_main、C++ 构造、芯片信息、重启及原因、时间、随机数、基础 MAC、标签日志、任务看门狗 | 看门狗为软件检测，未监控空闲核心。STA MAC 来自已启动的模组 |
| freertos | 动态与静态任务、优先级、状态、运行统计、索引通知与旧值查询、静态缓冲查询、ISR 队列窥视、队列和队列集、信号量、互斥锁、事件组、Stream/Message Buffer、软件定时器、ISR 和延迟调用 | RT-Thread 单调度器，1 kHz，栈按字节，单核。线程切换计时表 96 项，4 个通知槽，WithCaps 任务仅接受内部 SRAM 兼容能力 |
| heap | SRAM、PSRAM、内部 DMA 内存、对齐分配、堆统计和最大块 | 通过 heap_caps_free 释放，普通 realloc 不跨内存池 |
| esp_driver_gpio | PA00–PA57、输入输出、开漏、上拉或下拉、中断 | 受封装、板级保留及引脚复用限制 |
| esp_driver_spi | SPI2_HOST 映射 SPI1，模式 0–3、软件 CS、命令和地址、独占、同步和队列收发 | SPI_DMA_DISABLED，整字节，数据阶段等长全双工，队列由任务处理 |
| esp_driver_i2c | I2C_NUM_0/1 映射 I²C1/2，多设备、探测、收发、组合读、恢复和复位 | 7 位，100–400 kHz，较长前缀的重复起始使用软件开漏时序 |
| esp_timer、esp_driver_gptimer | GPTIM1 微秒时基与任务回调，GPTIM2 单次、重载和动态报警中断 | GPTimer 仅向上，分频需整除，避免长时间屏蔽溢出中断 |
| esp_driver_uart | UART_NUM_1/2 映射 USART2/3，收发队列、阻塞读写、事件 | UART1 留给控制台，使用 8 数据位，无硬件流控 |
| esp_adc、esp_driver_ledc | ADC1 单次原始值与硬件校准，ATIM1 四路 PWM | ADC 12 位、0 dB，外部模拟引脚需匹配板级复用。PWM 共用一个频率 |
| esp_partition、spi_flash、nvs_flash | Flash 容量、nvs 读写擦除、原版 NVS C/C++ 核心 | 仅 nvs 数据分区。安全初始化、分区密钥生成和读取均在访问 Flash 前返回 `ESP_ERR_NOT_SUPPORTED` |
| esp_event、esp_ringbuf | IDF 原版事件循环和环形缓冲区 | 以已移植的 FreeRTOS 接口为限 |
| fatfs、sdmmc、esp_driver_sdmmc、vfs | SDK DFS + FatFs、文件描述符、stdio、目录、扇区访问 | SDMMC2 四线，单卡 /sdcard，不自动格式化，已挂载时禁止裸写 |
| esp_wifi、esp_wifi_remote | 扫描、STA、连接与断开、RSSI、MAC、启停 | RAM 配置，异步扫描只接受默认参数，未实现 SoftAP |
| esp_netif、lwip | 默认 STA、IPv4、DHCP、DNS、静态地址、TCP/UDP、select、SNTP | 单网卡，SNTP 使用 IPv4，未支持混合文件和 Socket 的 select |
| esp-tls、esp_http_client | 复用 IDF TLS 客户端、HTTP(S) 请求、响应事件、重定向、分块传输 | 客户端模式，需提供信任根与正确的时钟 |
| esp_http_server | 原版 HTTP 服务器、URI 路由、WebSocket 升级和收发 | 服务器控制通道使用 IPv4 回环，未适配 HTTPS 服务器 |

ESP 专属寄存器、汇编、预编译库、双核调度和硬件加密需单独移植。BLE、MQTT、OTA、I²S、USB、显示框架和深度低功耗未纳入本阶段。

## 常见问题

- 无法下载安装包时检查代理、磁盘空间、GitHub 和 PyPI 连通性后再次运行 `./install.sh sf32lb57`。若仅乐鑫下载站不可达，见[发行说明中的镜像用法](RELEASE.md)。请保留证书和哈希校验。
- SDK 提交不匹配时先保存子模块改动，按安装器提示切回当前 Git 记录的版本。不要使用 `git submodule update --remote`。
- 配置中缺少可选组件时检查当前组件的 `REQUIRES` 或 `PRIV_REQUIRES`。板型来源异常时检查工程同名组件和 `EXTRA_COMPONENT_DIRS`，重新运行 `idf.py fullclean build`。
- 缺少 `radio.conf` 的提示表示工程未提供完整的模组配置。通用固件可以链接，`esp_wifi_init()` 会返回 `ESP_ERR_INVALID_STATE`，保持模组断电。请按实际 PCB 配置，避免在自研板上直接套用 V1.1 接线。
- 无串口输出时核对 UART1、端口身份、访问权限及 1000000 8N1，关闭占用串口的程序。

## 回归

网络功能以[局域网与 TF 卡综合测试](../../examples/sifli/sf32lb57_network/README.md)为验收依据。
Mac 临时提供 DNS、SNTP、HTTP(S)、WebSocket、TCP 和 UDP 服务。Mac 与开发板需同一子网且能直接互通。
原版网络协议示例保持免改编译，公网访问只用于手工诊断，公网超时或第三方服务 403 不影响局域网判定。

[发行验收记录](tests/release-report-20261216.md)列出双主机安装、工程回归和局域网复测结果。[上游差异收敛复验](tests/release-report-20261216.md#上游差异收敛复验)列出保留的公共文件改动。[AIC 接入排查](tests/release-report-20261216.md#aic8800d40-n-接入排查与-20-轮复测)记录自动选网、限定信道和固定接入点的对照结果。[早期局域网记录](tests/board-report-20261216.md)保留了串口缺失两条任务记录时的原始判断。
[原版接入流程对照](tests/release-report-20261216.md#原版接入流程对照)记录按 SSID 接入、关联信息核验、故障注入和联合复测。

[2026-12-15 V1.1 真机报告](tests/board-report-20261215.md)记录了双路 HTTPS 和 TF 百轮测试、HTTP 握手超时诊断、构建矩阵及待验证项。

在导出 IDF 环境后从仓库根目录执行。主机测试需要 C 编译器，构建脚本使用临时副本，保留 Component Manager，
不访问串口。协议示例依赖共享组件，需启用组件管理器。带 `--esp32s3` 的命令需要同时安装 ESP32-S3 工具链。

```sh
python -m unittest discover -s components/sifli/tests -p 'test_*.py'
python components/sifli/tests/external.py
python components/sifli/tests/external.py --v2
python components/sifli/tests/build.py --extended --esp32s3
python components/sifli/tests/build.py --v2 --extended --esp32s3
python components/sifli/tests/build.py --stress --esp32s3 --only sf32lb57_compat sf32lb57_network
python components/sifli/tests/build.py --sta-only --only sf32lb57_network
```

`external.py` 在仓库外运行标准 CLI，检查 C/C++ 模板、注册表中的 `espressif/json_parser` 2.1.0 和公共 API 工程。
公共 API 工程让 ARM 编译器核对上游声明与适配头文件的类型，覆盖 GPIO、UART、SPI、I²C、Wi-Fi 和 netif 的 16 个常用函数。

可用 `--only scan station https_request` 缩小范围。构建矩阵检查架构、入口、镜像大小、BSP 选择、
无线符号与基础工程裁剪，同时核对 `project_description.json` 的 ELF、镜像和监控波特率。
综合工程检查增量构建和可选的 ESP32-S3 切换。HTTP 回环工程分别编译启用和关闭 WebSocket 的版本，均需启用 lwIP 回环和 12 个 Socket。
`--stress` 会在综合工程启用无人值守的运行时压测，在网络工程仅编译手工公网探测配置。默认网络构建会确认局域网证书和测试代码已链接，检查镜像不含原有的公网校时和 HTTPS 测试域名。
构建脚本使用占位 SSID。真机测试需按示例说明单独配置测试网络和专用卡。
主机 C 测试只覆盖非阻塞路径和引脚保护。它们无法验证真实中断、时钟、电源时序或射频。

| 验收工程 | 真机观察项 |
| --- | --- |
| hello_world、nvs_rw_value_cxx、user_event_loops | 单核和 16 MB，倒计时重启，连续两次重启计数递增，两个事件循环处理消息 |
| real_time_stats、sf32lb57_compat | 线程运行时间随负载变化，C++、堆、IPC、总线、中断分项通过 |
| generic_gpio、uart_echo、gptimer、oneshot_read、ledc_basic | 核对测试引脚后验证回环、中断、回显、动态报警、采样和波形。原版 LEDC 在 V1.1 上仅构建 |
| sdmmc、scan、station | 专用卡挂载和写读、真实 AP 列表、STA 取得 IPv4 及断线恢复 |
| http_request、https_request、esp_http_client | 原版编译回归。板上使用局域网综合工程验证 DNS、Socket、校时、证书以及完整 HTTP 请求序列 |
| [sf32lb57_http](../../tools/test_apps/system/sf32lb57_http) | 板内 HTTP 重定向、同端口切换协议、自定义传输与异步重试、WebSocket 握手和回显、服务器停止，全程无需 AP |
| [sf32lb57_epd_scan](../../examples/sifli/sf32lb57_epd_scan) | 发现至少一个 AP 后释放扫描记录并关闭模组 |
| [sf32lb57_epd](../../examples/sifli/sf32lb57_epd)、[sf32lb57_network](../../examples/sifli/sf32lb57_network) | 参考板接线检查、错误证书、并发 HTTPS 与文件读写、断电重连和堆变化 |

### V1.1 局域网验收

使用已导出的 IDF 环境。脚本从终端读取测试 SSID 和口令，核对 CH343 序列号，在临时目录构建两个工程。
默认执行百轮双路 HTTPS 和 TF 并发测试，完成后自动恢复无凭据的 BSP 自检镜像。测试需要专用 FAT32 卡。

```bash
python components/sifli/tests/lan_test.py --port "$ESPPORT" --serial-number "$SERIAL" \
    --dedicated-tf --rounds 100 --report-dir "$REPORT_DIR"
```

压力请求仅在 DNS 解析、连接或超时出错且没有 TLS 库错误及证书校验标志时重试，总计最多三次。不会重试证书错误。报告分开列出无线重连、AIC 返回值和 HTTPS 建连错误码。
`results.jsonl` 的 `join_received_utc` 记录轮号、尝试序号和主机收到接入失败日志的 UTC 时间，便于对照热点日志。串口缓冲和连接超时可能使时间晚于实际断开时刻。
以 `lan_test.py` 的板端和服务端联合结果为准。仅串口记录不足以验证请求次数、长连接复用和上传内容。

### V1.1 串口自动回归

先备份 NOR 并用 `python -m serial.tools.list_ports -v` 确认 CH343 序列号。下面的脚本会依次**烧录**
已构建的 V1.1 工程并校验 UART1 输出。参数是各工程独立的构建目录，均需使用示例 BSP。
只在插有专用 FAT32 测试卡时传入 `--dedicated-tf`。原版 sdmmc 示例会改写根目录中的
hello.txt、foo.txt 和 nihao.txt。测试期间不要连接 SPI 回环治具。

```bash
python components/sifli/tests/hardware.py --port "$PORT" --serial-number "$SERIAL" \
    --report results.jsonl --dedicated-tf "$HELLO_BUILD" "$GPTIMER_BUILD" "$SD_BUILD" "$EPD_BUILD"
```

每次写入前核对端口、VID、PID 和序列号。串口数据仅在内存解析，station 在首次取得 IPv4 后通过板端命令
`wifi disc` 主动断开，要求应用重连并再次取得地址。综合工程会提示按 PA34，未接治具时只跳过 SPI 回环。
只测运行时可在综合工程开启 `CONFIG_TEST_RUNTIME_STRESS`。程序在 100 轮中校验 25,600 条队列消息、
事件组同步、任务通知、定时器和回收后的堆用量。该模式在 NVS、I²C、SPI 和按键测试之前返回。
网络工程的 `CONFIG_TEST_NETWORK_LOCAL_ONLY` 用于反复验证 STA、DHCP、TF 读写与资源回收。
串口脚本按固件中的模式和轮数验收。仅 STA 与 TF 模式不验证 TLS。LAN 完整模式请使用 `lan_test.py`，同时核对 Mac 服务记录。

### 可选公网诊断

原版客户端按两轮 REST、编码查询、原生请求、HTTPS、重定向、流读取、分块收发及错误 URL 拒绝逐项计数。
遇到 TCP 超时，可启用 `CONFIG_SIFLI_LWIP_CONNECT_TRACE` 后重新编译。诊断只在可写等待超时时采样最大被监听描述符，
不会延长应用设置的等待时间。检查 `syn_sent`、重传次数 `rtx`、待确认和未发送队列、重传计时器刻度及 Socket 占用量。
如唯一异常是 httpbin 的 `/redirect-to` 返回 403，会归入外部服务限制。可在网络工程手工选择 `CONFIG_TEST_NETWORK_PUBLIC` 后启用
`CONFIG_TEST_NETWORK_HTTP_PROBE`，用目标站点自身的 HTTP 301 验证跨协议跳转与 TLS 证书校验。

`--report` 新建 JSON Lines 文件，只写状态、失败项目和数值指标。退出码为 PASS 0、FAIL 1、SKIP 3、EXTERNAL 4。
缺少 SPI 治具且其余检查通过时标为 SKIP。FAIL 会中止后续烧录，其余状态继续执行。未进入测试的参数错误或设备身份不符会直接退出。

### 清理网络测试镜像

保留各次烧录的构建目录并限制访问。等文件写入结束，使用未启用 PWM、未编入凭据的原版 V1.1 BSP 自检镜像执行以下命令。
每个可能含凭据的旧镜像都要列出，旧镜像只用于确定覆盖范围。命令会烧录并校验 BSP 自检工程。

```bash
python components/sifli/tests/hardware.py --port "$PORT" --serial-number "$SERIAL" \
    --scrub-from "$NETWORK_BUILD" --scrub-from "$CLIENT_BUILD" "$EPD_BUILD"
```

脚本在临时副本中把自检应用用 0xFF 填充到最大镜像的 4 KiB 边界，拒绝越过 HCPU 上限。该流程保留 NVS、原有资源区和本机备份。
它不会擦除未列出的更长固件尾部，也不会清理应用自行写入 NVS 或卡上的数据。完成后另行清理本机含凭据的构建目录。

可用 `python components/sifli/tests/check_uart.py hello_world /path/to/uart.log` 检查已采集的单个工程日志，
支持的工程见 `--help`。station 需在首次获取地址后断开并恢复测试 AP，日志必须再次获得有效 IPv4 且不含口令。
uart_echo 通过应用串口发送 `SF32LB57-ECHO`，还应在发送端核对回显。generic_gpio 需两路输入均触发中断。
脚本只检查串口中可见的标记，波形、实际电平、网络包和功耗仍需另行验证。
