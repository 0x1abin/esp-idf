# SF32LB57GYD7N6 墨水屏 V1.1 板级测试

| Supported Targets | SF32LB57 |
| --- | --- |

本工程包含覆盖通用板的 [sifli_board](components/sifli_board) 组件。只在使用这块板时引入它。
默认测试给 FT5446 上电复位，通过 I²C2 探测 0x38，释放总线并关闭触摸供电，再读取 ADC1 通道 11 的 VBAT 原始值。
正常日志包含 `FT5446 probe PASS` 和 `VBAT raw`，后者没有换算电池电压。不会刷新墨水屏。

完成自检后可运行[独立扫描示例](../sf32lb57_epd_scan)，无需凭据、TF 卡或测试服务。

For V1.1 boards, the default build probes the FT5446 at 0x38, releases touch power and prints a raw VBAT sample. It does not refresh the display. Leave the PWM fixture disabled. Follow the [English quick start](../../../components/sifli/README_EN.md) before flashing.

## 构建

按[快速开始](../../../components/sifli/README.md)安装工具并备份 NOR。在本目录执行以下命令。

```sh
idf.py set-target sf32lb57
idf.py menuconfig
idf.py build
idf.py -p "$PORT" flash monitor
```

先确认 PORT 所指的是本板 UART1。板型应为 `sf32lb57-epd-gyd7n6_hcpu`，默认串口 1000000 8N1。
只编译时无需串口或外部设备。原有完整墨水屏固件可能覆盖 IDF 分配的 NVS。

## V1.1 接线和冲突

| 功能 | 资源 | 注意事项 |
| --- | --- | --- |
| FT5446 | PA03 SDA、PA04 SCL、PA01 复位、PA02 中断、PA05 供电 | 其他工程通过 `epd_touch_power` 或 `CONFIG_EPD_ENABLE_TOUCH` 启用。I²C 驱动不会自动开电 |
| 按键 | PA34 | 外部偏置，上升沿，三个按键共用 |
| Wi-Fi | AIC8800D40-N，SDMMC1 PA12–PA17，PA08 供电、PA09 PDN | 模组由 Wi-Fi 生命周期管理，禁止通过其他驱动控制 |
| TF | SDMMC2 PA45–PA50，PA51 低电平检测，PA52 供电 | 专用 FAT32 测试卡，禁用自动格式化 |
| SPI 回环 | SPI1，PA46 CS、PA47 SCLK、PA48 MOSI、PA49 MISO | 先拔 TF 卡，再在独立治具短接 PA48 和 PA49 |
| 可选 PWM | ATIM1 CH1，PA47 | 拔卡并断开 SPI 治具，仅连接高阻测量仪器 |
| 屏幕 | PA24–PA33、PA37–PA44 | 保持空闲，不接回环和 PWM |

**不要在这块板上运行原版 ledc_basic**。它会使用触摸中断 PA02。测量时在本工程 menuconfig
打开 `CONFIG_EPD_PWM_FIXTURE`，预期 PA47 输出 1 kHz，占空比 25% 和 75% 各五秒。以仪器读数为准。
UART 回显和 GPIO 通用示例也需要先核对配置，避开已接设备及控制台。

## 在其他工程中使用

```sh
BSP="$IDF_PATH/examples/sifli/sf32lb57_epd/components/sifli_board"
cd "$IDF_PATH/tools/test_apps/system/sf32lb57_compat"
idf.py set-target sf32lb57
idf.py -DEXTRA_COMPONENT_DIRS="$BSP" menuconfig
idf.py build
```

综合工程需要 `CONFIG_EPD_ENABLE_TOUCH=y`。只有确认接上回环治具后才启用 `CONFIG_TEST_SPI_LOOPBACK`。
按键提示出现后按下任一按键。未连接治具时打印 SPI SKIP，不算整体验收通过。切换到 ESP32-S3 时
使用 `idf.py set-target esp32s3`，在 menuconfig 按实际接线修改测试引脚，不引入本 BSP。

原版 `wifi/scan`、`wifi/getting_started/station`、`storage/sd_card/sdmmc` 以及协议示例也可用同一
`-DEXTRA_COMPONENT_DIRS` 参数。原版 SD 示例会写入固定文件名，仅使用无重要数据的专用卡。
[网络与文件并发测试](../sf32lb57_network) 会直接引入本 BSP。
