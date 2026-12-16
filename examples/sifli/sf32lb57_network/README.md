# SF32LB57 局域网与 TF 卡回归

| Supported Targets | SF32LB57 |
| --- | --- |

本工程显式引入 [V1.1 BSP](../sf32lb57_epd/components/sifli_board)，在 AIC8800D40-N、真实 Wi-Fi 和 FAT32 专用卡上测试。网络验收只依赖同一子网内的 Mac。原版协议示例保持源码不变，用于编译回归。

## 一键执行

1. 按[移植指南](../../../components/sifli/README.md)安装并导出 IDF 环境，备份 NOR。保留 TF 卡，拔掉 SPI 回环治具，关闭占用串口的监视器。不要启动 PA47 PWM。
2. Mac 与板接入同一 IPv4 子网，关闭 AP 客户端隔离。确认允许测试机接收入站连接。用 `python -m serial.tools.list_ports -v` 核对 UART1 对应的 CH343 端口及 USB 序列号。
3. 在仓库根目录执行以下命令。脚本会询问测试 SSID 和口令。自动化可通过受保护的环境变量 `SF_LAN_SSID`、`SF_LAN_PASSWORD` 注入，避免把凭据写入命令行、源码和报告。

```sh
python components/sifli/tests/lan_test.py \
    --port "$ESPPORT" --serial-number "$SERIAL" --dedicated-tf \
    --rounds 100 --report-dir "$REPORT_DIR"
```

`REPORT_DIR` 指向新的报告目录。首轮建议使用 `--rounds 3` 短测，短测仍执行全部 10 组 HTTP 用例。脚本默认 100 轮，允许 3 到 500 轮。它会编译两个临时工程、烧录并校验测试固件，核对串口和服务器记录，然后重新写入无凭据 BSP 自检固件并检查 FT5446 和电池采样。

同一 SSID 有多个接入点时，可用 `--channel` 指定测试信道。默认值 0 由驱动自动选择。每轮取得 IPv4 后，对照连接事件和 `esp_wifi_sta_get_ap_info()` 返回的 SSID、BSSID、信道及认证方式。指定非零信道时还会检查是否匹配该信道。此选项只影响临时测试固件。同一信道有多个接入点时仍可能切换。

脚本检查串口、VID、PID 和 USB 序列号。第一轮在写 TF 卡前检查同子网和双向回显。文件测试每轮独占创建 `/sdcard/IDFTEST`、写入 16 KiB、重命名、卸载、重挂载、比对内容并删除临时文件。若目录已存在会中止，禁止自动格式化。在 macOS 上，脚本运行期间会用 `caffeinate -i -s` 临时防止空闲休眠，并在外接电源时阻止系统休眠，退出时释放。请保持 Mac 接电、电脑开盖、开发板供电和串口连接直至脚本报告清理结果。

## Mac 服务

使用 IDF Python 环境的 `cryptography` 和标准库。默认识别 Mac 的物理网络接口，可传 `--interface en0` 明确指定。仅在所选私网 IPv4 上绑定，服务只处理该子网的请求。端口占用会中止预检，不会关闭其他进程。

| 功能 | 默认端口 | 说明 |
| --- | --- | --- |
| DNS | UDP 53 | 无权限时改用 15053，可用 `--dns-port` 指定 |
| SNTP | UDP 123 | 无权限时改用 15123，可用 `--ntp-port` 指定 |
| HTTP、WebSocket | TCP 18080 | `--http-port` |
| HTTPS | TCP 18443 | `--https-port` |
| TCP、UDP 回显 | TCP 19001、UDP 19002 | 验证数据与接收超时 |
| 拒绝连接 | TCP 19003 | 检查该端口空闲后释放。收到 RST 或明确拒绝才通过，超时为失败 |

默认域名为 `sf32lb57.test`，可传 `--domain name.test`。私有 DNS 只给测试名及三个证书用子域返回本机地址，其他名称返回 NXDOMAIN，无上游转发。每轮 DHCP 后将 DNS 槽指向测试机。仅该工程在 LAN 模式链接两个包装函数，将 DNS 和校时请求发往协商端口，拒绝非测试机的 DNS 目标及解析结果。Mac 系统 DNS 和普通固件不变。

CA 和叶证书按次生成，板上只嵌入测试 CA 的公开证书。服务端以 SNI 选择正常、过期或非信任链证书，另一子域使用不匹配的主机名。仅在对应的 mbedTLS 验证标志出现时才通过负向用例。临时目录随脚本正常退出清除。监控期间收到 Ctrl+C 或 SIGTERM 时，脚本会保留已采集的结果并尝试恢复 BSP。请等待 `Restoring BSP` 完成。若断电或被强制终止，可能残留临时文件和含凭据固件。请核对板卡，恢复连接后用相同配置和新报告目录重新运行，检查 `cleanup` 结果，并清除该次中断对应的临时目录。

## 判定与报告

- 首轮验证扫描、DHCP、DNS 正常解析与未知名称拒绝、SNTP、TCP 和 UDP、证书错误、WebSocket 掩码文本回显和正常关闭、HTTP 延迟与主动断开。通过 HTTP 对照 Mac 当前时间，要求偏差不超过 2 秒。
- 连续 10 组验证同一连接上的 GET、POST、PUT、PATCH、DELETE、HEAD，以及编码查询、相对和绝对跳转、手动重定向、HTTP 转 HTTPS、同步和异步分块上传、4096 字节分块流读取。服务端核对实际方法、负载、次数和连接复用。
- 每轮重新启停模组，两个 HTTPS 任务与 TF 读写并发。回显路径包含轮号和任务号，服务端要求每条路径恰好收到一次。两个任务各自保存请求结果，主任务在停机后统一输出。缺失任意一条结果均判失败，详见 `missing_workers`。仅在 GET 发送前、无 TLS 库错误及证书校验标志、且错误为本地域名解析或 TCP 连接失败或超时时额外重试最多两次。首次成功率按工作任务请求数计算，单独汇总无线重试。
- 每轮最多尝试三次 STA 接入。首次断线等待 3 秒再试。连续断线后关闭模组供电，等待 15 秒再上电。IPv4 等待 60 秒后先停机再重试。AIC 返回 -7 可能涉及扫描、认证或关联超时，不能单独据此判定口令错误。
- 仅 LAN 工程在接入时注册临时 AIC 状态回调。失败时 `wpa_steps` 保存最近 16 次迁移，每行依次是轮号、尝试号、迁移序号、从本次尝试开始经过的毫秒、原状态、新状态和断开原因。仅进入状态 0 时断开原因有效，其余填 -1。首条序号大于 1 表示更早的迁移已被覆盖。无回调时轨迹为空，`wpa_diagnostics` 记为 `[-1, -1]`。主机收到接入失败日志的 UTC 时间保存在 `join_received_utc`，便于对照 AP 日志。
- `results.jsonl` 的 `ipv4_samples` 在每次接入等待结束、停止模组之前采样。字段依次为轮号、尝试号、已收到关联事件、链路已就绪、有非零 IPv4 地址、lwIP DHCP 状态和当前请求尝试数。缺失值记为 -1。状态 6 表示等待选择服务器，10 表示租约已绑定。若应用超时但已有地址，可继续检查就绪事件分发。仅记录标志位和计数，不输出地址或接入点标识。
- 每轮释放后活动 Socket 回到基线，最低可用 SRAM 至少 24 KiB，三个任务的最小栈余量分别至少 1 KiB。相对首轮，回收后的 SRAM 和 PSRAM 各自降幅不得超过 4096 字节。最大连续块在回收后采样。
- RT-Thread 在空闲线程中回收退出任务的栈。停机 1.5 秒后首次采样，若 SRAM 或 PSRAM 相对首轮下降超过 4096 字节，则每 100 毫秒复查一次，最多追加 5 秒。首轮基线保持不变，到期仍超限则失败。`cleanup_samples` 逐项记录轮号、首次采样的 SRAM 和任务数、复查后的 SRAM 和任务数、额外等待毫秒数。
- `report.md` 为中文汇总，`cycles.csv` 保存逐轮内存和请求结果，`results.jsonl` 保存判定与服务端计数。退出码为 PASS 0、FAIL 1、SKIP 3、UNAVAILABLE 4。未指定专用卡时跳过。设备未枚举、端口不可用或未建立局域网互通时单列环境问题。固件恢复失败会覆盖成功判定。

## 手工模式

`idf.py menuconfig` 中的 **EPD network and TF card test** 提供三种互斥模式。手工构建默认不写卡，需显式启用 `CONFIG_TEST_NETWORK_TF`。

| 配置 | 适用场景 |
| --- | --- |
| `CONFIG_TEST_NETWORK_LAN` | 默认。由一键脚本生成地址、域名、端口和 CA 配置。缺少配置时停止，禁止回退公网 |
| `CONFIG_TEST_NETWORK_LOCAL_ONLY` | 仅 STA、DHCP 和 TF，结束标记为 `STA + TF PASS`，不验证 TLS |
| `CONFIG_TEST_NETWORK_PUBLIC` | 手工公网诊断，使用原有公网校时和 HTTPS 站点，允许额外打开 `CONFIG_TEST_NETWORK_HTTP_PROBE`。不参与局域网验收 |
