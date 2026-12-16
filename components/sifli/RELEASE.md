# SF32LB57 发行准备 / Release preparation

**候选版本 `v6.1-sifli.1`，尚未发布。** 本分支独立维护。当前交付内容为 Git 源码、固定子模块指针、安装元数据和测试脚本。尚未创建公开标签或二进制发行包。

**Proposed version `v6.1-sifli.1`, unpublished.** The distribution is maintained independently of upstream ESP-IDF. The release vehicle is a Git checkout with pinned dependencies. Public tag creation and distribution are separate operations.

[中文快速开始与兼容矩阵](README.md) · [English quick start and compatibility](README_EN.md) · [验收记录 / Test report](tests/release-report-20261216.md)

## 版本清单 / Version map

| 项目 / Item | 版本 / Pin |
| --- | --- |
| ESP-IDF release/v6.1 （IDF_VERSION 6.1.1） | `f055aa2808c74600d73215977dc53365f2b4010d` |
| SiFli-SDK | `08a1178d01e1e79b8d6ca6ca655bca5f5d87d1d2` |
| SDK middleware/bluetooth | `dba20b30011b49c374882f48be030e047e9c65c3` |
| SDK tools/SiliconSchema | `304658c6edd5497211b7d152932327ce6e4450ff` |
| IDF mbedTLS | `ce3f3485a121c100f58f36d700cb35b060f6e866` |
| ARM GCC / sftool / uv | 14.2.1 / 0.2.5 / 0.11.0 |
| SDK Python | 3.13, `tools/locks/default/uv.lock` |
| SCons → IDF | `platform.json` v1 |

## 主要变化 / Changes

- 仅新增 `sf32lb57` 芯片目标，通用 GYD7N6 不驱动外围设备。V1.1 通过应用组件选板，提供独立自检和免凭据扫描。自研板可以只替换设备描述。
- CMake v1/v2 共享可选组件规则。空模板只启用 `core`。构建会显示配置来源、功能集和剩余空间，链接前检查桥接摘要。
- 两个目标主机为 macOS arm64 和 Linux x86_64。Windows 属于实验性支持。仅覆盖 GYD7N6 HCPU。ESP 专属二进制库、双核假设和寄存器访问需要单独移植。

Applications select one chip and provide a project-local board. V1.1 has separate smoke and scan examples. C and C++ templates select only the core profile. Both CMake versions validate the bridge and preserve explicit dependencies. The first host targets are macOS arm64 and Linux x86_64. Windows is experimental. Only the GYD7N6 HCPU is covered. ESP-specific objects, registers and dual-core code need porting.

## 安装与升级 / Install and upgrade

源码开发分支为 `0x1abin/esp-idf` 的 `codex/sf32lb57`。已有此分支的用户可从安装步骤开始。升级前保存工程配置、子模块改动和设备完整 NOR 备份。切换分支后重新运行安装脚本，另开终端加载环境。确认原工程中板级组件来源，执行 `idf.py fullclean`，再选目标并构建。切回旧版完整墨水屏固件可能覆盖新增 NVS。

Use the development branch below. For an existing checkout of this branch, start with the installer. Preserve configuration, submodule edits and a full device backup before upgrading. Reinstall from the new checkout, export in a fresh shell, check the board override, run `idf.py fullclean` and select the target again. Older full EPD firmware can overwrite NVS.

```sh
git clone --branch codex/sf32lb57 --single-branch https://github.com/0x1abin/esp-idf.git
cd esp-idf
./install.sh sf32lb57
source ./export.sh
cd examples/get-started/hello_world
idf.py set-target sf32lb57
idf.py build
```

如乐鑫主下载站返回 503，可在单次安装中使用下列地址。它只改变下载前缀，不关闭 TLS 或校验。GitHub 和 PyPI 仍需可达。

If the primary IDF endpoint is unavailable, try the alternate IDF host for one installation. GitHub and PyPI must also be reachable. Keep TLS and checksum verification enabled.

```sh
IDF_MIRROR_PREFIX_MAP='https://dl.espressif.com/,https://dl.espressif.cn/' ./install.sh sf32lb57
```

## Wi-Fi

**暂缓排查。** 外接 AIC8800D40-N 偶发返回 `-7`，也观察到关联成功后 DHCP 停留在 `SELECTING`。两类问题的根因仍未确认。见[单 AP 与多 AP 对照](tests/release-report-20261216.md#单-ap-与多-ap-对照)。

Investigation is on hold. The external AIC8800D40-N occasionally returns `-7` during association. A separate timeout occurred after association while DHCP was in `SELECTING`. The single-AP preflight recovered after a radio restart. The subsequent 10 single-AP cycles and the latest 20 multi-AP cycles passed on the first attempt. The root causes remain open.

## 发行前检查 / Release gates

[CI](../../.github/workflows/sf32lb57.yml) 在提交与 PR 上运行安装、主机测试、外部工程、托管组件、两套构建及 ESP32-S3 切换。CI 无需串口、私钥或网络密码。按[真机步骤](README.md)单独检查板卡身份、备份和测试卡，并保存脱敏结果。正式发布前还需在实际候选仓库无凭据克隆并完成双主机验证。

CI covers installation, host tests, out-of-tree templates, managed dependencies, both CMake versions and ESP32-S3 switching. Record board runs separately. Before publication, repeat a credential-free clone of the actual release repository on both host architectures.

| 依赖 / Dependency | 已检查内容与后续工作 / Evidence and follow-up |
| --- | --- |
| ESP-IDF、SiFli SDK、RT-Thread | 仓库根目录、`SiFli-SDK/LICENSE` 和 `SiFli-SDK/rtos/rtthread/LICENSE` 标有 Apache-2.0。保留各文件声明，单独复核嵌套依赖、参考板移植来源及第三方目录。Retain notices and check per-file terms. |
| mbedTLS、Bluetooth、SiliconSchema | Git 指针固定。发布前核对各自提交的授权、声明、补丁及实际链接范围。Review the exact revisions and linked artifacts. |
| AIC8800D40-N | `customer/peripherals/wifi/aic8800d40-n` 中包含 `libaic8800_driver.a`、`libaic_mbedtls.a` 和 `platform/fmac/fw/`。该目录未找到独立的授权文件，`lib/include/drv_api/inc/wifi_api.h` 带有 AICSemi 的 All Rights Reserved 声明。发布包含这些内容的固件前必须确认使用和再分发条件。Confirm terms for the archives and module firmware before distributing linked images. |
| 安装工具 / Tools | [tools.json](../../tools/tools.json) 记录 uv 为 MIT OR Apache-2.0、sftool 为 Apache-2.0、ARM GCC 为 GPL-3.0-with-GCC-exception。当前从上游按哈希下载。另行打包时需按实际工具包复核许可、声明和源码提供要求。Verify notices and source obligations before bundling tools. |

该清单记录仓库与元数据中的标识。公开可下载不能证明二进制再分发许可。发布前需逐项确认。The inventory is provisional. Public download access alone does not establish redistribution rights.
