# GYD7N6 自研板模板 / Custom board

| Supported Targets | SF32LB57 |
| --- | --- |

本例演示如何在工程里定义板型。默认只打印板名和插槽声明，所有外设供电保持关闭。使用 [中文快速开始](../../../components/sifli/README.md) 或 [English guide](../../../components/sifli/README_EN.md) 安装工具并备份 NOR。

This project overrides the built-in board component. It reuses the GYD7N6 memory and UART1 setup and prints the board name and slot availability. It does not power any external devices.

```sh
idf.py set-target sf32lb57
idf.py build
idf.py -p "$PORT" flash monitor
```

预期输出 / Expected output

```text
Board: My GYD7N6, Wi-Fi slot: absent, SD slot: absent
```

## 接入自己的 PCB

1. 将 [components/sifli_board](components/sifli_board) 复制到工程的 `components/` 下。修改 [board.c](components/sifli_board/board.c) 中的名称。在 `reserved` 中用 `1ULL << n` 表示不能交给应用驱动的 PAn。按封装和原理图检查引脚。
2. 若供电和复用需要初始化，在 `sifli_board_init()` 设置安全初始状态。`wifi` 和 `sd` 只声明实际焊接的插槽，`pins` 包含总线、检测和供电等所有动态占用的引脚，不能和 `reserved` 重复。未使用的插槽保留 `NULL`。
3. 参考 [V1.1 描述](../sf32lb57_epd/components/sifli_board/src/board.c) 实现 `supply`、`bus_connect` 及无线断电确认 `off` 或卡检测 `present`。板载功能与应用共享管脚时，先释放前一个驱动，再启动后一个。直接使用 HAL 的代码需自行调用 `sifli_pins_claim()` 和 `sifli_pins_release()`。
4. 如需更改复用或无线接线，复制[封装启动目录](../../../components/sifli/components/sifli_board/board) 到本组件。按 SDK 规则将两个目录分别命名为 `<board>` 和 `<board>_hcpu`，更新 Kconfig 中隐藏的 `SIFLI_BOARD` 及板内标识。无线配置放在 `<board>_hcpu/radio.conf`。保持本发行版的 NOR 边界。请勿将 V1.1 供电引脚直接套用到其他 PCB。

## Porting checklist

Copy the component into your project and edit `board.c`. Reserve fixed pins, list each switchable bus and its control pins in one slot, and keep those pins out of `reserved`. Leave absent slots null. Set safe initial levels in `sifli_board_init()`. Supply the power and bus callbacks plus either radio-off confirmation or card detection. Release shared pins before switching devices.

For a new pinmux or radio configuration, copy the package startup directories into the component, rename the pair and set the hidden `SIFLI_BOARD` default accordingly. Provide the board's own `radio.conf` and validate the PDN pin against the slot mask. Preserve the NOR boundaries. The [V1.1 implementation](../sf32lb57_epd/components/sifli_board) illustrates the full layout.
