# ESP32 DNS Filter

使用 ESP32 或 ESP32-S3 创建 Wi-Fi 热点，通过上游 Wi-Fi 和 IPv4 NAPT 共享网络。设备为热点客户端提供本地 DNS、域名过滤、缓存和拦截记录。管理页内嵌在固件中，无需单独上传网页。

## 快速开始

1. 用 USB 连接开发板，按下表选择 PlatformIO 环境。首次编译需要联网获取依赖。
2. 运行对应的上传命令，或将 `dist/` 下对应板型的完整镜像写到 `0x0`。完整镜像覆盖分区表和配置存储区域，升级前请备份设置。
3. 首次使用时连接热点 `ESP32-DNS-Filter`，默认密码为 `q1w2e311`。浏览器访问 [http://9.9.9.9/](http://9.9.9.9/)。
4. 在「本机热点与访问 PIN」中修改默认密码并设置管理 PIN。默认没有 PIN，能访问管理页的客户端可以修改配置。保存热点设置会重启设备。
5. 添加上游 Wi-Fi，启用「上游联网」，刷新状态确认已连接。客户端应通过 DHCP 自动获取 DNS。

| 开发板 | Flash | PlatformIO 环境 |
| --- | --- | --- |
| ESP32 Dev Module | 4 MB | `esp32-wifi` |
| Waveshare ESP32-S3 | 8 MB | `esp32s3-waveshare-wifi` |

## 双核 CPU 使用率

管理页顶部每 5 秒刷新一次。Core 0 和 Core 1 各自按 0% 到 100% 显示，包含该核心上的系统任务和应用任务。固件按约 5 秒内 FreeRTOS 空闲任务的运行时间估算平均使用率，首次采样完成前显示「—」。短时峰值会被平均，主循环延迟时采样窗口会相应延长。

## 构建与上传

使用 PlatformIO Core 或 VS Code 的 PlatformIO 扩展。项目同时使用 Arduino 与 ESP-IDF，以启用 NAPT 和 lwIP 转发钩子。

```sh
# 编译两种发布固件
pio run -e esp32-wifi -e esp32s3-waveshare-wifi

# 按板型选择其中一条上传命令
pio run -e esp32-wifi -t upload
pio run -e esp32s3-waveshare-wifi -t upload

# 查看串口
pio device monitor -b 115200
```

`merge_firmware.py` 根据 `include/firmware_version.h` 命名完整镜像。PlatformIO 的 `firmware.bin` 仅包含应用，不能作为完整镜像写入 `0x0`。保留原分区表与 NVS 键以兼容已有设置。若 NVS 未被擦除，设备会继续使用已保存的热点、PIN 和域名规则。

## 过滤行为

- 新设备默认启用域名列表过滤，两个列表均为空。每行填写一个域名。规则匹配域名及其子域名，较具体的规则优先，同等长度时允许优先。
- 允许列表为空时，只拒绝匹配拒绝列表的域名。允许列表非空时，未命中的域名也会被拒绝。拒绝的 A 查询返回 `0.0.0.0`。
- 本机通过 UDP 53 接收查询。外部 TCP 和 UDP 53 转发始终被阻止，不做透明重定向。指定外部 DNS 的客户端可能超时。AAAA 查询始终返回 NOERROR 空应答。
- 可选的 IP 拦截会解析被拒绝的域名，阻止已识别的目标 IPv4 地址。共享 IP 可能导致误拦截。DNS 过滤不能保证阻止加密 DNS、VPN 或所有直连 IP。
- Core 0 运行 Wi-Fi 驱动，Core 1 运行 DNS 任务。支持 12 个并发客户端查询、2 个后台 IP 查询及 24 条 IPv4 正向缓存。缓存有效期取最短记录 TTL，最多 300 秒。

## 目录与测试

| 路径 | 内容 |
| --- | --- |
| `src/main.cpp` | 热点启动、任务、管理 API 和访问 PIN |
| `include/dns_engine.h` | DNS 报文、异步查询、规则和 TTL 缓存 |
| `include/mod_dns.h` | UDP 套接字、拦截日志及 IP 表 |
| `include/dns_forward.h`、`include/lwip_hooks.h` | IPv4 转发策略 |
| `include/mod_wifi_bridge.h`、`include/mod_thermal.h` | 上游网络、NAPT、持久化和温控 |
| `include/dns_page.h` | 管理页 HTML、CSS 和 JavaScript |

在 Visual Studio 开发者命令提示符中可运行以下测试，无需开发板。

```bat
cl /EHsc /std:c++14 /utf-8 /Fo%TEMP%\dns_test.obj /Fe%TEMP%\dns_test.exe tests\dns_engine_test.cpp
%TEMP%\dns_test.exe
```

测试覆盖 DNS 请求、缓存、超时、域名规则、IP 字节序及转发端口判定。实际热点、DHCP、网络转发和长时间稳定性仍需在设备上验证。

## 分区表逐行说明

Windows 上的 ESP-IDF 分区工具可能按系统代码页读取 CSV，所以 `min_spiffs.csv` 中使用 ASCII 注释。对应的中文说明如下。

| 分区 | 起始地址 | 用途 |
| --- | --- | --- |
| nvs | `0x9000` | 20 KiB 非易失存储，保存网络、管理 PIN 和过滤规则 |
| otadata | `0xE000` | 保存引导程序选择应用槽所需的元数据 |
| app0 | `0x10000` | 完整镜像中的应用程序从这里开始 |
| app1 | `0x1F0000` | 保留第二个应用槽以兼容已有布局，当前固件没有在线升级功能 |
| spiffs | `0x3D0000` | 保留旧文件系统空间，管理页已编译到应用内 |
| coredump | `0x3F0000` | 为崩溃转储预留 64 KiB |

手工维护的配置见 `sdkconfig.defaults`。四个板型环境的 `sdkconfig.esp32*` 文件由 ESP-IDF 生成，重新配置时可能重写。

## 许可与来源

项目沿用 [GPL-3.0-or-later](LICENSE)。源自 tesla-open-can-mod，Wi-Fi 桥接和温控模块源自 pudge9527/tesla-fsd-wifi-controller。
