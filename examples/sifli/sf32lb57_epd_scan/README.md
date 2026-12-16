# V1.1 无凭据扫描 / Credential-free scan

| Supported Targets | SF32LB57 |
| --- | --- |

适用于带 AIC8800D40-N 的 GYD7N6 墨水屏 V1.1。工程通过 `EXTRA_COMPONENT_DIRS` 引用[示例 BSP](../sf32lb57_epd/components/sifli_board)。不需要密码、TF 卡或网络服务。先按[快速开始](../../../components/sifli/README.md)备份 NOR，确认 UART1 的设备名并设置 `PORT`。

This example uses the V1.1 board's AIC8800D40-N. It scans without joining an AP, frees the scan results and powers the module down. It prints only a count. No TF card, Wi-Fi credentials or server are needed. Follow the [backup instructions](../../../components/sifli/README_EN.md) before flashing.

```sh
idf.py set-target sf32lb57
idf.py build
idf.py -p "$PORT" flash monitor
```

看到 `Wi-Fi scan complete: N APs, radio stopped` 表示流程结束。自动验收要求发现至少一个 AP。若数量为零，请检查天线和附近可见的接入点。此程序不验证联网或 DHCP。按 Ctrl+] 退出监视器。

The hardware test requires at least one visible AP and the final `radio stopped` marker. A zero count warrants checking the antenna and nearby APs. This test does not exercise DHCP. Exit the monitor with Ctrl+].
