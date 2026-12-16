# SF32LB57 板内 HTTP 与 WebSocket 回归

本工程在同一块板的 lwIP 回环接口上运行 IDF 服务器和客户端，使用 `127.0.0.1:18080`。
无需 Wi-Fi 凭据、外部服务器或 TF 卡。服务器仅在测试期间运行。默认通用配置可构建，参考板自动化测试需显式引入 BSP。

```sh
BSP="$IDF_PATH/examples/sifli/sf32lb57_epd/components/sifli_board"
idf.py -DEXTRA_COMPONENT_DIRS="$BSP" set-target sf32lb57
idf.py -DEXTRA_COMPONENT_DIRS="$BSP" build
python "$IDF_PATH/components/sifli/tests/hardware.py" --port "$PORT" --serial-number "$SERIAL" build
```

1. 建立一个保持连接的 GET，再连续创建十个客户端，前五次保留先前连接，后五次先前连接已关闭。每次检查三次 302、最终的 200 和完整响应体。
2. 在同一端口从 HTTP 切换到 HTTPS。分别测试保活连接和已关闭的连接，验证相对 URL 复用 Socket、明文服务器无法通过 TLS 建连。这里预期出现 TLS 建连失败日志。
3. 使用自定义传输模拟异步连接，验证两次重试和协议切换都保留应用传入的句柄。
4. 用 RFC 6455 握手测试向量校验 101 和接受密钥。发送带掩码的文本帧，要求服务器回送相同的未掩码文本。
5. 关闭连接并停止服务器，释放事件循环和网络接口。串口须依次输出 `Local HTTP PASS`、`Local same-port TLS PASS`、`Local custom retry PASS`、`Local WebSocket PASS` 和 `HTTP server stop PASS`。

真机串口验收使用默认配置。构建矩阵另行编译禁用 WebSocket 的版本，核对回环接口与 Socket 容量。
真实跨协议重定向、DNS、证书、无线断线恢复另见 [网络与 TF 卡测试](../../../../examples/sifli/sf32lb57_network/README.md)。
