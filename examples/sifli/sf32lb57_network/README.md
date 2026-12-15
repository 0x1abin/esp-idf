# SF32LB57 外接网络和 TF 卡并发测试

| Supported Targets | SF32LB57 |
| --- | --- |

工程显式引入 [V1.1 板级组件](../sf32lb57_epd/components/sifli_board)，使用 IDF 应用接口。
所需硬件为 V1.1 参考板、板载 AIC8800D40-N 和专用 FAT32 测试卡。拔掉 SPI 回环治具。
默认模式需要 DNS、UDP 123 和 HTTPS，校时使用 `pool.ntp.org`，可用第二个时钟源时也尝试 `1.pool.ntp.org`。
信任根来自 IDF 的 https_request 示例。外部服务不可用或证书链变更都可能导致失败。

## 运行

先按[快速开始](../../../components/sifli/README.md)安装并备份 NOR。进入本目录运行。

```sh
idf.py set-target sf32lb57
idf.py menuconfig
idf.py build
idf.py -p "$PORT" flash monitor
```

在 **EPD network and TF card test** 中输入测试 SSID 和口令，确认使用专用卡后开启
`CONFIG_TEST_NETWORK_TF`。默认不开启，不写卡也不报告通过。不要提交 sdkconfig、固件和含凭据的日志。
默认执行三轮，可用 `CONFIG_TEST_NETWORK_ROUNDS` 调整。每轮重新初始化 AIC 模组，检查 STA 获取的 IPv4 非零，
并验证文件在卸载、重新挂载后仍能读回。

| 模式 | 配置 | 通过条件 |
| --- | --- | --- |
| 局域网长测 | `CONFIG_TEST_NETWORK_LOCAL_ONLY=y`，建议 `CONFIG_TEST_NETWORK_ROUNDS=100` | 只依赖 AP 和 DHCP，不访问公网。每轮执行 Wi-Fi 与 TF 测试，最后打印 `STA + TF PASS` |
| HTTPS 并发 | 默认模式 | 执行下述全部步骤，外部服务为 `www.howsmyssl.com` |
| 额外 HTTP 探测 | 在 HTTPS 模式下启用 `CONFIG_TEST_NETWORK_HTTP_PROBE` | 首轮还要求 HTTPS HEAD 返回 200 且无响应体，并从站点 HTTP 入口收到 301，核对 Location 后发起 HTTPS GET，要求返回 200 和非空响应体 |

### HTTPS 模式步骤

1. 启动模组，关联 STA，等待 IPv4。关联失败或 IPv4 等待超时最多重试两次。等待 60 秒仍无结果时先停止模组并等待停止事件，再重新上电，避免与在途连接重叠。首轮完成 SNTP 校时后用错误的 CA 连接 HTTPS，必须得到证书不受信任的校验标记。普通超时不算通过。
2. 挂载 `/sdcard` 并确认重叠引脚上的 SPI 总线申请被拒绝。启动两路 HTTPS GET，要求两个请求的状态均为 200。
   仅在 GET 发出前遇到 TCP 建连失败或超时时，最多重试两次，依次等待 1 秒和 2 秒。TLS 握手、证书校验和响应错误均不重试。两个工作任务分别使用 12 KiB 栈，主任务使用 10 KiB。
3. 在专用卡新建 `IDFTEST` 目录，写入 16 KiB，重命名为 `CHECK.BIN`。卸载再挂载，检查目录、大小和全部内容，删除测试文件和空目录。
   已有同名目录时停止，避免覆盖。若异常中断，请检查卡上残留的测试目录后再运行。不会自动格式化。
4. 断开连接，等待断线和停止事件，释放驱动，打印剩余 SRAM 和 PSRAM。后续轮次相对第一轮任一内存池减少超过 4096 字节即报错。
   每轮的 `Resources` 行依次记录轮号、启动以来最低 SRAM、回收后的最大连续块、主任务和两个 HTTPS 任务的栈余量（字节），以及活动 Socket 数和初始基线。HTTPS 模式下任一栈余量低于 1024 字节或 Socket 未回到基线均报错。
   最大连续块在回收后采样，无法代表握手峰值。短期阈值无法排除微小的持续泄漏。
5. 双路 GET 有失败时逐轮记录并继续采样，结束时汇总并判为失败。存储、校时、负向证书校验或驱动生命周期异常会立即中止。全部轮次通过并释放默认网卡和事件循环后才打印 `Network + TF PASS`。可用
   `python "$IDF_PATH/components/sifli/tests/check_uart.py" sf32lb57_network uart.log` 检查单次启动的日志。

此工程的自动构建不会打开串口、连接网络或接触 TF 卡。
