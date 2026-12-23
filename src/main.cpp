// DNS 过滤和 Wi-Fi 桥接，遵循 GPLv3，基于 tesla-open-can-mod
#include <Arduino.h>  // Arduino 核心类型、串口和计时函数
#include <WiFi.h>  // 管理热点和上游无线连接
#include <ESPAsyncWebServer.h>  // 异步 HTTP 路由和响应接口
#include <Preferences.h>  // 读写非易失存储中的配置
#include <esp_task_wdt.h>  // 任务看门狗的初始化、注册和喂狗接口
#include <esp_netif.h>  // 管理热点网络接口和 DHCP 选项
#include <dhcpserver/dhcpserver.h>  // 声明 dhcps_offer_t 和 OFFER_DNS
#include <esp_wifi.h>  // 底层 Wi-Fi 协议、带宽和省电设置
#include <esp_timer.h>  // 使用 64 位启动计时器，避免毫秒计数约 49 天后回绕
#include <atomic>  // 让网页一次读取同一窗口的双核数据
#include <freertos/task.h>  // 查询每个核心的空闲任务运行时间
#include <new>  // 使用 nothrow 分配内存并检查失败
#include "mod_wifi_bridge.h"  // 加载上游连接、NAPT 和规则持久化逻辑
#include "dns_page.h"  // 引入编译进固件的管理页面

static volatile bool restartPending = false;  // 由网页回调置位，重启交给主循环执行
static bool dnsReady = false;  // 记录 DNS 套接字和任务是否启动成功
static char apSSID[33] = "ESP32-DNS-Filter";  // 热点名最多 32 字节，另留一个结束符
static char apPass[64] = "q1w2e311";  // 未保存密码时使用的默认值
static AsyncWebServer server(80);  // 在 80 端口提供异步 HTTP 服务
#define NV_AP_SSID   "c4"  // 兼容旧设备的热点名称键
#define NV_AP_PASS   "c5"  // 热点密码的持久化键
#define NV_PIN       "p1"  // 管理 PIN 在安全配置中的键
// 管理页身份验证
static char sessionToken[17] = {0};  // 当前会话的 16 位十六进制令牌
static char storedPin[17]    = {0};  // 保存从 NVS 读出的 PIN，空串表示未启用

static void generateToken() {  // 每次登录成功都替换先前的令牌
    uint32_t r1 = esp_random(), r2 = esp_random();  // 取两份 32 位随机数
    snprintf(sessionToken, sizeof(sessionToken), "%08X%08X", r1, r2);  // 每份补齐为八位十六进制数字后拼接
}  // 结束 generateToken 函数

// 只有验证通过的请求才能继续。
// 没有配置 PIN 时，所有可访问页面的客户端均可操作。
static bool checkToken(AsyncWebServerRequest* req) {  // 统一检查管理接口的访问权限
    if (storedPin[0] == '\0') return true;  // 没有设置 PIN 时允许访问
    if (sessionToken[0] == '\0') return false;  // 已设 PIN 但还没有有效会话
    if (req->hasParam("token") &&  // 先确认 URL 携带令牌
        req->getParam("token")->value().equals(sessionToken)) return true;  // 仅接受与当前会话完全相同的值
    return false;  // 缺失或不匹配均拒绝
}  // 结束 checkToken 函数

static std::atomic<uint32_t> cpuSample{UINT32_MAX};  // 高低各 16 位存储一颗核心的千分比，全 1 表示等待采样

static void serviceCpuUsage() {  // 只由 Arduino 主任务调用，独立于网页请求
    static int64_t lastUs = -1;  // 首次调用只记录基准时间
    static uint32_t lastIdle[2] = {};  // 两个核心分别保留上次的空闲计数
    const int64_t now = esp_timer_get_time();  // 与 FreeRTOS 运行时间统计共用微秒时钟
    const int64_t elapsed = now - lastUs;  // 使用实际间隔，允许主循环偶尔延迟
    if (lastUs >= 0 && elapsed < 5000000) return;  // 每隔约五秒采样一次
    const bool valid = lastUs >= 0 && elapsed <= UINT32_MAX;  // 间隔过长时无法确定计数器回绕次数
    uint32_t sample = 0;  // 在本地组装两个核心的结果
    for (unsigned core = 0; core < 2; ++core) {  // 每个核心单独以 100% 为上限
        TaskStatus_t info{};  // 仅读取指定空闲任务的信息
        vTaskGetInfo(xTaskGetIdleTaskHandleForCPU(core), &info, pdFALSE, eInvalid);  // 跳过栈余量扫描
        const uint32_t idle = info.ulRunTimeCounter - lastIdle[core];  // 无符号差值兼容计数器回绕
        lastIdle[core] = info.ulRunTimeCounter;  // 更新该核心的基准
        if (valid && idle < elapsed) {  // 任务切换造成空闲时间稍超窗口时按零负载处理
            const uint32_t busy = ((elapsed - idle) * 1000 + elapsed / 2) / elapsed;  // 以 64 位计算并四舍五入到 0.1%
            sample |= busy << (16 * core);  // Core 0 存低位，Core 1 存高位
        }  // 完成本核心换算
    }  // 完成双核采样
    lastUs = now;  // 记录本次窗口终点
    cpuSample.store(valid ? sample : UINT32_MAX);  // 向异步网页回调同时发布两个读数
}  // 结束 CPU 采样

static void appendDeviceStatus(String& json) {  // 追加运行数据，调用方负责起始字段及外层花括号
    json += ",\"cpuMHz\":"; json += String(getCpuFrequencyMhz());  // 实时读取主频，不假设设置成功
    const uint32_t sample = cpuSample.load();  // 同一响应只读取一次采样结果
    json += ",\"cpu0Pct\":"; json += sample == UINT32_MAX ? String("null") : String((sample & 0xffff) / 10.0, 1);  // 核心 0 的平均使用率
    json += ",\"cpu1Pct\":"; json += sample == UINT32_MAX ? String("null") : String((sample >> 16) / 10.0, 1);  // 核心 1 的平均使用率
    json += ",\"freeHeap\":"; json += String(ESP.getFreeHeap());  // 读取当前空闲堆字节数
    json += ",\"uptimeSec\":"; json += String((uint32_t)(esp_timer_get_time() / 1000000LL));  // 微秒换成开机秒数
    json += ",\"thermalLevel\":"; json += String((unsigned)gThermalStatus.level);  // 直接采用温控状态机的级别
    json += ",\"chipTempC\":"; json += (std::isfinite(gThermalStatus.currentC) ? String(gThermalStatus.currentC, 1) : String("null"));  // 无效温度用 null 表示
    json += ",\"chipTempAvgC\":"; json += (std::isfinite(gThermalStatus.averageC) ? String(gThermalStatus.averageC, 1) : String("null"));  // 输出平滑后的温度
    json += ",\"thermalStatus\":\""; json += wifiBridgeJsonEscape(String(thermalStatusText())); json += "\"";  // 输出当前温控级别
    json += ",\"thermalProtect\":"; json += (thermalProtectActive() ? "true" : "false");  // 指示是否暂停上游连接
}  // 结束运行指标序列化

static void setupWebServer() {  // 集中注册管理页面和 API
    server.on(AsyncURIMatcher::exact("/"), HTTP_GET, [](AsyncWebServerRequest* req) {  // 只匹配根路径，避免吞掉其他 GET 请求
        req->send(200, "text/html; charset=utf-8", DNS_PAGE);  // 按 UTF-8 返回固件内嵌的页面
    });  // 结束接口回调

    // 登录后返回当前会话令牌。
    server.on("/api/auth", HTTP_POST, [](AsyncWebServerRequest* req) {  // 处理登录表单
        String pin = req->hasParam("pin", true) ? req->getParam("pin", true)->value() : "";  // 从 POST 正文读取 PIN，缺省为空串
        if (strcmp(pin.c_str(), storedPin) == 0) {  // strcmp 返回零表示完全相同
            generateToken();  // 签发新会话
            req->send(200, "text/plain", sessionToken);  // 把令牌交给页面保存
        } else {  // 输入的 PIN 不匹配
            req->send(403, "text/plain", "WRONG");  // 返回禁止访问状态
        }  // 结束备选分支
    });  // 结束接口回调

    // 修改 PIN 前必须通过当前会话验证。
    server.on("/api/pin", HTTP_POST, [](AsyncWebServerRequest* req) {  // 接收管理 PIN 的修改
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 拒绝未授权的修改
        String newPin = req->hasParam("pin", true) ? req->getParam("pin", true)->value() : "";  // 空值表示关闭 PIN 验证
        if (newPin.length() > 16) { req->send(400, "text/plain", "TOO_LONG"); return; }  // 为缓冲区末尾的零字节留空间
        if (newPin.length() > 0 && newPin.length() < 4) { req->send(400, "text/plain", "TOO_SHORT"); return; }  // 非空 PIN 至少四字节
        strlcpy(storedPin, newPin.c_str(), sizeof(storedPin));  // 按目标容量更新内存中的 PIN
        Preferences secPrefs;  // 使用独立的 NVS 句柄
        secPrefs.begin("sec", false);  // 以读写方式打开安全配置
        secPrefs.putString(NV_PIN, newPin);  // 保存 PIN 以便重启后读取
        secPrefs.end();  // 释放配置句柄
        sessionToken[0] = '\0';  // 立即使旧会话失效
        req->send(200, "text/plain", "OK");  // 通知页面操作完成
    });  // 结束接口回调

    server.on(AsyncURIMatcher::exact("/api/wifi"), HTTP_POST, [](AsyncWebServerRequest* req) {  // 仅处理本机热点设置，避免匹配桥接接口
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 先校验管理权限
        if (!req->hasParam("ssid", true)) {  // 检查是否提交热点名称
            req->send(400, "text/plain", "Missing ssid");  // 指出缺少的字段
            return;  // 停止处理，避免读取空参数
        }  // 结束条件分支
        String newSSID = req->getParam("ssid", true)->value();  // 取出新的热点名
        String newPass = req->hasParam("pass", true) ? req->getParam("pass", true)->value() : "";  // 密码未提交时按留空处理
        newSSID.trim();  // 去掉名称两端空白
        if (newSSID.length() == 0 || newSSID.length() > 32) {  // 检查 SSID 的字节数限制
            req->send(400, "text/plain", "SSID must be 1-32 chars");  // 返回允许的长度范围
            return;  // 不写入无效名称
        }  // 结束条件分支
        if (newPass.length() > 0 && (newPass.length() < 8 || newPass.length() > 63)) {  // 允许密码留空，修改时要求 8 至 63 字节
            req->send(400, "text/plain", "Password must be 8-63 bytes");  // 告知密码长度限制
            return;  // 整次修改均不保存
        }  // 结束条件分支
        Preferences wPrefs;  // 创建热点配置句柄
        wPrefs.begin("fsd", false);  // 沿用旧命名空间以读取历史配置
        wPrefs.putString(NV_AP_SSID, newSSID);  // 持久化新热点名
        if (newPass.length() >= 8) wPrefs.putString(NV_AP_PASS, newPass);  // 留空时保留原密码
        wPrefs.end();  // 关闭配置句柄
        req->send(200, "text/plain", "OK");  // 先回复浏览器
        restartPending = true;  // 让主循环稍后重启以应用设置
    });  // 结束接口回调

    // Wi-Fi 桥接与 DNS 过滤接口
    server.on("/api/wifi-bridge/device", HTTP_GET, [](AsyncWebServerRequest* req) {  // 定时刷新无需复制规则和拦截日志
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 与完整状态接口使用相同权限
        String json;  // 仅生成顶部面板需要的字段
        json.reserve(320);  // 避免轮询时反复分配大块堆内存
        json = "{\"dnsReady\":"; json += dnsReady ? "true" : "false";  // DNS 服务启动结果
        appendDeviceStatus(json);  // 读取温度、频率、堆和运行时间
        json += "}";  // 完成 JSON 对象
        req->send(200, "application/json", json);  // 返回设备状态
    });  // 结束轻量状态接口

    server.on("/api/wifi-bridge/status", HTTP_GET, [](AsyncWebServerRequest* req) {  // 提供上游、过滤和温度的状态快照
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 限制未登录用户读取配置
        bool upConnected = WiFi.status() == WL_CONNECTED;  // 检查 STA 是否已接入路由器
        int32_t upRSSI = upConnected ? WiFi.RSSI() : 0;  // 连接时读取信号强度，单位 dBm
        String upIP = upConnected ? WiFi.localIP().toString() : String();  // 离线时不展示过期地址

        uint32_t totalBlocked = 0;  // 接收累计拦截次数
        // 50 条记录约占 6.8 KiB，可能超过 AsyncTCP 任务可用的栈空间。
        // 因此在堆上分配快照，拼完 JSON 后释放。
        auto* entries = new (std::nothrow) DNSBlockedDomainStatEntry[kDnsBlockedDomainCapacity];  // 在堆上分配记录副本，避免占满 HTTP 任务栈
        if (!entries) { req->send(500, "text/plain", "oom"); return; }  // 内存不足时返回 500
        size_t recentBlocked = gDnsFilter.copyBlockedDomains(entries, kDnsBlockedDomainCapacity, totalBlocked);  // 同步取得域名明细和请求总数

        String json;  // 构造状态响应
        json.reserve(10240);  // 预留约 10 KiB，减少反复扩容
        json += "{";  // 开始 JSON 对象
        json += "\"upstreamEnable\":"; json += (gWifiBridgeCfg.enabled ? "true" : "false");  // 配置中是否允许上游联网
        json += ",\"upstreamConnected\":"; json += (upConnected ? "true" : "false");  // 当前实际连接状态
        json += ",\"upstreamRSSI\":"; json += (upConnected ? String(upRSSI) : String("null"));  // 离线用 null 区别于真实信号值
        json += ",\"upstreamSSID\":\""; json += wifiBridgeJsonEscape(wifiBridgeActiveSSID()); json += "\"";  // 转义当前连接或正在尝试的网络名
        json += ",\"upstreamIP\":\""; json += wifiBridgeJsonEscape(upIP); json += "\"";  // 写入 STA 地址
        json += ",\"upstreamStatus\":\""; json += wifiBridgeJsonEscape(String(wifiBridgeUpstreamStatusText())); json += "\"";  // 提供可读的连接状态
        json += ",\"upstreamSignal\":\""; json += (upConnected ? wifiBridgeJsonEscape(String(wifiBridgeSignalText(upRSSI))) : String()); json += "\"";  // 有连接时给出信号等级
        // 网页线程读取列表时，主循环可能正在修改连接索引。
        // 锁内只复制快照，锁外再执行耗时的字符串处理。
        SavedUpstreamNetwork snap[MAX_UPSTREAM_NETWORKS];  // 暂存已保存网络，避免在锁内拼接 JSON
        uint8_t snapCount = 0;  // 记录快照中的有效条数
        portENTER_CRITICAL(&gWifiBridgeMux);  // 加锁保护上游网络列表
        snapCount = gWifiBridgeCfg.networkCount;  // 读取与网络数组一致的计数
        for (uint8_t i = 0; i < snapCount && i < MAX_UPSTREAM_NETWORKS; ++i) {  // 同时受有效条数和数组容量约束
            snap[i] = gWifiBridgeCfg.networks[i];  // 复制一组网络凭据供锁外使用
        }  // 结束本层循环
        portEXIT_CRITICAL(&gWifiBridgeMux);  // 释放锁，结束访问上游网络列表

        json += ",\"upstreamSavedCount\":"; json += String((unsigned)snapCount);  // 输出保存的网络数量
        json += ",\"upstreamNetworks\":[";  // 开始网络数组
        String connectedSSID = wifiBridgeConnectedSSID();  // 读取已连通的网络名
        String activeSSID = wifiBridgeActiveSSID();  // 读取本轮选中的目标
        for (uint8_t i = 0; i < snapCount; ++i) {  // 逐项序列化快照
            if (i > 0) json += ",";  // 首项前不加逗号
            json += "{\"ssid\":\""; json += wifiBridgeJsonEscape(String(snap[i].ssid));  // 转义 SSID 中的特殊字符
            json += "\",\"hasPass\":"; json += (snap[i].pass[0] != '\0' ? "true" : "false");  // 只公开密码是否存在
            json += ",\"connected\":"; json += (connectedSSID.equals(snap[i].ssid) ? "true" : "false");  // 标出已连接项
            json += ",\"active\":"; json += (activeSSID.equals(snap[i].ssid) ? "true" : "false");  // 标出当前目标
            json += "}";  // 结束单个网络对象
        }  // 结束本层循环
        json += "]";  // 结束网络数组
        json += ",\"natEnabled\":"; json += (gNatEnabled ? "true" : "false");  // 报告地址转换开关
        json += ",\"natStatus\":\""; json += wifiBridgeJsonEscape(String(wifiBridgeNatStatusText())); json += "\"";  // 说明转发是否可用
        appendDeviceStatus(json);  // 手动刷新和定时轮询使用相同的设备指标
        json += ",\"dnsEnable\":"; json += (gDnsFilterCfg.enabled ? "true" : "false");  // 域名规则总开关
        json += ",\"dnsAllowCount\":"; json += String((unsigned)wifiBridgeDnsRuleCount(gDnsFilterCfg.allowlist));  // 允许规则条数
        json += ",\"dnsBlockCount\":"; json += String((unsigned)wifiBridgeDnsRuleCount(gDnsFilterCfg.blocklist));  // 拒绝规则条数
        json += ",\"dnsAllow\":\""; json += wifiBridgeJsonEscape(String(gDnsFilterCfg.allowlist)); json += "\"";  // 供页面回填允许列表
        json += ",\"dnsBlock\":\""; json += wifiBridgeJsonEscape(String(gDnsFilterCfg.blocklist)); json += "\"";  // 供页面回填拒绝列表
        json += ",\"dnsBlockedTotal\":"; json += String((unsigned)totalBlocked);  // 累计拦截的请求数
        uint32_t ipDrops = 0, ipCache = 0, ipPeak = 0;  // 为 IP 丢包数、条目数和峰值准备变量
        dnsIpBlockerGetStats(&ipDrops, &ipCache, &ipPeak);  // 在同一临界区读取三项统计
        json += ",\"ipBlockDrops\":"; json += String((unsigned)ipDrops);  // 输出目标 IP 命中次数
        json += ",\"ipCacheCount\":"; json += String((unsigned)ipCache);  // 输出已记录的 IP 数
        json += ",\"ipCachePeak\":"; json += String((unsigned)ipPeak);  // 输出 IP 表的历史峰值
        json += ",\"dnsBlockedRecent\":[";  // 开始域名统计数组
        for (size_t i = 0; i < recentBlocked; ++i) {  // 遍历已复制的拦截记录
            if (i > 0) json += ",";  // 分隔相邻记录
            json += "{\"domain\":\""; json += wifiBridgeJsonEscape(String(entries[i].domain));  // 输出转义后的域名
            json += "\",\"count\":"; json += String(entries[i].count);  // 输出该域名被拒绝的次数
            json += ",\"lastBlockedAt\":"; json += String(entries[i].lastBlockedAtUptimeSeconds);  // 时间以开机后的秒数表示
            json += "}";  // 结束单条统计
        }  // 结束本层循环
        json += "]";  // 结束域名统计数组
        json += ",\"dnsHits\":"; json += String(gDnsFilter.hits.load());  // 原子读取缓存命中数
        json += ",\"dnsForwarded\":"; json += String(gDnsFilter.forwarded.load());  // 读取已转发的客户端查询数
        json += ",\"dnsTimeouts\":"; json += String(gDnsFilter.timeouts.load());  // 读取上游响应超时数
        json += ",\"dnsBusy\":"; json += String(gDnsFilter.busy.load());  // 读取无法提交的查询数
        json += ",\"dnsReady\":"; json += (dnsReady ? "true" : "false");  // 报告 DNS 启动结果
        json += ",\"ipBlockerEnabled\":"; json += (dnsIpBlockerEnabled ? "true" : "false");  // 返回 IP 拦截设置
        json += "}";  // 结束最外层对象
        delete[] entries;  // 释放临时记录数组
        req->send(200, "application/json", json);  // 向管理页发送 JSON
    });  // 结束接口回调

    server.on("/api/wifi-bridge/set", HTTP_POST, [](AsyncWebServerRequest* req) {  // 接收部分更新的网络和过滤设置
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 必须先通过管理验证
        // 先校验两个列表的长度，再修改内存配置。
        // 任一列表超限都返回 HTTP 413。
        // 这样就不会出现浏览器报告失败但部分设置已生效的情况。
        String allowVal, blockVal;  // 暂存待校验的两份规则
        bool hasAllow = false, hasBlock = false;  // 区分未提交字段与主动清空
        if (req->hasParam("dnsAllow", true)) {  // 本次请求包含允许列表
            allowVal = req->getParam("dnsAllow", true)->value(); allowVal.trim();  // 取出文本并清除两端空白
            if (allowVal.length() >= (int)sizeof(gDnsFilterCfg.allowlist)) {  // 预留字符串结束符
                req->send(413, "text/plain", "dnsAllow too long"); return;  // 拒绝整次更新，避免部分生效
            }  // 结束条件分支
            hasAllow = true;  // 标记允许列表已通过校验
        }  // 结束条件分支
        if (req->hasParam("dnsBlock", true)) {  // 检查是否需要更新拒绝列表
            blockVal = req->getParam("dnsBlock", true)->value(); blockVal.trim();  // 读取并清理拒绝规则
            if (blockVal.length() >= (int)sizeof(gDnsFilterCfg.blocklist)) {  // 确认文本可完整放入缓冲区
                req->send(413, "text/plain", "dnsBlock too long"); return;  // 过长时返回 HTTP 413
            }  // 结束条件分支
            hasBlock = true;  // 标记拒绝列表已通过校验
        }  // 结束条件分支

        bool changed = false, wifiChanged = false;  // 分别记录是否需要保存和重新联网
        if (req->hasParam("upstreamEnable", true)) {  // 仅处理显式提交的上游开关
            gWifiBridgeCfg.enabled = req->getParam("upstreamEnable", true)->value().toInt() != 0;  // 非零值表示允许上游连接
            changed = true; wifiChanged = true;  // 请求持久化并重新应用网络配置
        }  // 结束条件分支
        if (req->hasParam("dnsEnable", true)) {  // 检查是否提交了域名过滤开关
            gDnsFilterCfg.enabled = req->getParam("dnsEnable", true)->value().toInt() != 0;  // 更新域名过滤状态
            changed = true;  // 安排保存设置
        }  // 结束条件分支
        if (hasAllow) {  // 仅替换已提交的允许规则
            wifiBridgeCopyStr(gDnsFilterCfg.allowlist, sizeof(gDnsFilterCfg.allowlist), allowVal);  // 按缓冲区容量复制允许列表
            changed = true;  // 安排保存允许规则
        }  // 结束条件分支
        if (hasBlock) {  // 仅替换已提交的拒绝规则
            wifiBridgeCopyStr(gDnsFilterCfg.blocklist, sizeof(gDnsFilterCfg.blocklist), blockVal);  // 按缓冲区容量复制拒绝列表
            changed = true;  // 安排保存拒绝规则
        }  // 结束条件分支
        if (req->hasParam("ipBlockerEnabled", true)) {  // 检查是否提交 IP 拦截开关
            dnsIpBlockerEnabled = req->getParam("ipBlockerEnabled", true)->value().toInt() != 0;  // 更新附加 IP 拦截策略
            changed = true;  // 安排保存策略
        }  // 结束条件分支
        if (changed) {  // 至少提交了一项可更新的设置
            if (hasAllow || hasBlock || req->hasParam("dnsEnable", true) ||  // 规则或域名过滤开关需要同步
                req->hasParam("ipBlockerEnabled", true)) {  // 单独修改 IP 开关也要同步
                gDnsFilter.publish(gDnsFilterCfg, dnsIpBlockerEnabled);  // 向 DNS 任务发布一致的配置快照
            }  // 结束条件分支
            wifiBridgeSaveConfig();  // 把本次更新一次写入 NVS
        }  // 结束条件分支
        if (wifiChanged) wifiBridgeRequestApply();  // 仅在上游开关变化时请求重新联网
        req->send(200, "text/plain", "OK");  // 向页面确认处理完成
    });  // 结束接口回调

    server.on("/api/wifi-bridge/add", HTTP_POST, [](AsyncWebServerRequest* req) {  // 新增网络或更新已有凭据
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 检查管理权限
        if (!req->hasParam("ssid", true)) { req->send(400, "text/plain", "missing ssid"); return; }  // 缺少 SSID 时拒绝请求
        String ssid = req->getParam("ssid", true)->value();  // 读取目标网络名
        String pass = req->hasParam("pass", true) ? req->getParam("pass", true)->value() : String();  // 读取可选的网络密码
        ssid.trim();  // 去掉名称两端空白
        if (ssid.isEmpty() || ssid.length() > 32 || pass.length() > 63) {  // 校验上游网络名称和密码长度
            req->send(400, "text/plain", "invalid length"); return;  // 拒绝无法保存的凭据
        }  // 结束条件分支
        if (wifiBridgeFindNetwork(ssid) < 0 && gWifiBridgeCfg.networkCount >= MAX_UPSTREAM_NETWORKS) {  // 仅新增网络时检查容量上限
            req->send(400, "text/plain", "limit reached"); return;  // 网络已满时仍允许修改旧项
        }  // 结束条件分支
        bool overwritePass = req->hasParam("pass", true);  // 只有提交密码字段才替换旧值
        if (!wifiBridgeAddOrUpdateNetwork(ssid, pass, overwritePass, apSSID)) {  // 尝试更新网络表，排除本机热点
            req->send(400, "text/plain", "save failed"); return;  // 返回添加失败
        }  // 结束条件分支
        wifiBridgeSaveConfig();  // 保存网络列表
        wifiBridgeRequestApply();  // 由主循环应用变更
        req->send(200, "text/plain", "OK");  // 确认网络已保存
    });  // 结束接口回调

    server.on("/api/wifi-bridge/delete", HTTP_POST, [](AsyncWebServerRequest* req) {  // 删除指定的上游网络
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 检查删除权限
        if (!req->hasParam("ssid", true)) { req->send(400, "text/plain", "missing ssid"); return; }  // 要求提供要删除的网络名
        String ssid = req->getParam("ssid", true)->value(); ssid.trim();  // 规范化待匹配的名称
        if (!wifiBridgeRemoveNetwork(ssid)) { req->send(404, "text/plain", "not found"); return; }  // 找不到记录时返回 404
        wifiBridgeSaveConfig();  // 同步删除持久化的记录
        wifiBridgeRequestApply();  // 让主循环重新选择网络
        req->send(200, "text/plain", "OK");  // 确认删除完成
    });  // 结束接口回调

    server.on("/api/wifi-bridge/blocked-clear", HTTP_POST, [](AsyncWebServerRequest* req) {  // 清除拦截历史
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 检查清除权限
        gDnsFilter.clearBlockedRequests();  // 清空域名记录和计数
        dnsIpBlockerClear();  // 同步清空 IP 表与丢包统计
        req->send(200, "text/plain", "OK");  // 确认清除完成
    });  // 结束接口回调

    server.on("/api/wifi-bridge/blocked-download", HTTP_GET, [](AsyncWebServerRequest* req) {  // 下载拦截域名统计
        if (!checkToken(req)) { req->send(403, "text/plain", "UNAUTH"); return; }  // 检查导出权限
        uint32_t total = 0;  // 接收快照的累计请求数
        // 导出与状态接口采用相同的堆分配方式。
        // 避免在网络任务的栈上放置整张统计表。
        auto* entries = new (std::nothrow) DNSBlockedDomainStatEntry[kDnsBlockedDomainCapacity];  // 在堆上申请导出缓冲区
        if (!entries) { req->send(500, "text/plain", "oom"); return; }  // 分配失败时结束导出
        size_t n = gDnsFilter.copyBlockedDomains(entries, kDnsBlockedDomainCapacity, total);  // 复制并排序可导出的记录
        uint32_t nowSec = millis() / 1000;  // 读取当前开机秒数

        String csv;  // 组装 CSV 文本
        csv.reserve(128 + n * 160);  // 按行数估算空间并预分配
        csv += "domain,count,last_blocked_seconds_ago\n";  // 依次写入域名、次数、距上次拦截秒数
        for (size_t i = 0; i < n; ++i) {  // 逐行输出域名统计
            uint32_t ago = (entries[i].lastBlockedAtUptimeSeconds <= nowSec)  // 先检查计时器是否发生回绕
                ? (nowSec - entries[i].lastBlockedAtUptimeSeconds) : 0;  // 时间正常时求差，否则显示零
            csv += entries[i].domain;  // 写入域名列
            csv += ",";  // 分隔域名和计数
            csv += String((unsigned)entries[i].count);  // 写入次数列
            csv += ",";  // 分隔计数和时间
            csv += String((unsigned)ago);  // 写入距上次拦截的秒数
            csv += "\n";  // 结束当前记录
        }  // 结束本层循环
        delete[] entries;  // 释放记录副本
        AsyncWebServerResponse* resp = req->beginResponse(200, "text/csv; charset=utf-8", csv);  // 声明下载内容为 UTF-8 CSV
        resp->addHeader("Content-Disposition", "attachment; filename=\"dns_blocked.csv\"");  // 指定浏览器保存的文件名
        req->send(resp);  // 发送文件响应
    });  // 结束接口回调

    server.begin();  // 所有路由注册完毕后开始监听
}  // 结束 setupWebServer 函数

static void dnsTask(void*) {  // FreeRTOS 调用的 DNS 任务入口
    for (;;) gDnsFilter.service();  // 持续处理套接字事件，空闲等待由 service 负责
}  // 结束 dnsTask 函数

void setup() {  // Arduino 启动后执行一次初始化
    Serial.begin(115200);  // 串口速率与监视器保持一致
#if ESP_IDF_VERSION_MAJOR >= 5
    esp_task_wdt_config_t wdtConfig = {};
    wdtConfig.timeout_ms = 30000;
    wdtConfig.idle_core_mask = (1U << portNUM_PROCESSORS) - 1;
    wdtConfig.trigger_panic = true;
    esp_err_t wdtStatus = esp_task_wdt_reconfigure(&wdtConfig);
    if (wdtStatus == ESP_ERR_INVALID_STATE) {
        wdtStatus = esp_task_wdt_init(&wdtConfig);
    }
    ESP_ERROR_CHECK(wdtStatus);
#else
    ESP_ERROR_CHECK(esp_task_wdt_init(30, true));  // 任务看门狗设为 30 秒，超时触发 panic
#endif
    Preferences prefs;  // 创建读取启动参数的句柄
    prefs.begin("fsd", false);  // 以读写方式打开原有网络配置区
    strlcpy(apSSID, prefs.getString(NV_AP_SSID, prefs.getString("apSSID", apSSID)).c_str(), sizeof(apSSID));  // 优先读新键，再回退到旧键和默认热点名
    strlcpy(apPass, prefs.getString(NV_AP_PASS, prefs.getString("apPass", apPass)).c_str(), sizeof(apPass));  // 按相同顺序恢复热点密码
    prefs.end();  // 结束网络配置读取
    prefs.begin("sec", false);  // 切换到管理安全配置区
    strlcpy(storedPin, prefs.getString(NV_PIN, prefs.getString("pin", "")).c_str(), sizeof(storedPin));  // 兼容新旧 PIN 键名
    prefs.end();  // 释放 NVS 句柄

    WiFi.persistent(false);  // 由应用统一保存凭据，避免驱动重复写入
    WiFi.setAutoReconnect(false);  // DNS 启动成功前禁止 STA 自动重连
    WiFi.mode(WIFI_AP_STA);  // 同时作为热点和上游客户端
    setCpuFrequencyMhz(240);  // 把 CPU 主频设为 240 MHz
    esp_wifi_set_protocol(WIFI_IF_AP,  WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);  // 热点允许 802.11b、g、n 设备接入
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);  // 上游接口支持相同的无线协议
    esp_wifi_set_bandwidth(WIFI_IF_AP,  WIFI_BW_HT40);  // 请求热点使用 40 MHz 带宽
    esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT40);  // 请求上游使用 40 MHz 带宽
    const IPAddress ip(9,9,9,9);  // 选用本机管理和 DNS 地址
    WiFi.softAPConfig(ip, ip, IPAddress(255,255,255,0));  // 设置热点 IP、网关及 24 位子网掩码
    WiFi.softAP(apSSID, apPass[0] ? apPass : nullptr);  // 启动热点，空密码时传入空指针

    // 通过 DHCP 把热点地址分配为客户端的 DNS 服务器。
    // 仅把地址写入接口并不保证租约会携带 DNS 选项。
    // 因此还要显式启用 OFFER_DNS，并重新启动 DHCP 服务。
    {  // 限定 DHCP 临时变量的作用域
        esp_netif_t* apNetif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");  // 获取默认热点的网络接口
        if (apNetif) {  // 只有接口创建成功才能修改 DHCP
            esp_netif_dhcps_stop(apNetif);  // 暂停分配地址，准备修改选项
            esp_netif_dns_info_t dnsInfo = {};  // 清零 DNS 地址结构体
            dnsInfo.ip.type = ESP_IPADDR_TYPE_V4;  // 指定使用 IPv4 地址
            dnsInfo.ip.u_addr.ip4.addr = static_cast<uint32_t>(WiFi.softAPIP());  // 将热点地址作为本地解析器地址
            esp_netif_set_dns_info(apNetif, ESP_NETIF_DNS_MAIN, &dnsInfo);  // 设置热点接口的主 DNS
            dhcps_offer_t offerDns = OFFER_DNS;  // 要求 DHCP 租约包含 DNS 信息
            esp_netif_dhcps_option(apNetif, ESP_NETIF_OP_SET,  // 以写入模式设置 DHCP 选项
                ESP_NETIF_DOMAIN_NAME_SERVER, &offerDns, sizeof(offerDns));  // 传入域名服务器选项和参数长度
            esp_netif_dhcps_start(apNetif);  // 恢复 DHCP 服务
        }  // 结束条件分支
    }  // 结束局部作用域
    wifiBridgeLoadConfig();  // 恢复上游网络和域名规则
    wifiBridgeRequestApply();  // 请求主循环按配置联网
    WiFi.onEvent([](WiFiEvent_t) { gDnsFilter.networkChanged(); }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);  // STA 断开时通知 DNS 任务丢弃旧网络缓存
    if (gDnsFilter.begin(53)) {  // 绑定本地 UDP 53 并准备上游套接字
        gDnsFilter.publish(gDnsFilterCfg, dnsIpBlockerEnabled);  // 在任务启动前提供初始规则
        // 无线驱动在 Core 0，DNS 套接字和缓存由 Core 1 上的任务独占。
        dnsReady = xTaskCreatePinnedToCore(dnsTask, "DNSFilter", 6144, nullptr, 2, nullptr, 1) == pdPASS;  // 在 Core 1 创建优先级 2、栈为 6144 字节的 DNS 任务
    }  // 结束 DNS 服务启动流程
    if (!dnsReady){
        Serial.println("DNSFilter failed to start");  // DNS 初始化失败时记录串口提示
        //stop wifi if DNS failed to start
        WiFi.disconnect(true);  // 断开并清除 Wi-Fi 配置
        WiFi.mode(WIFI_OFF);  // 关闭 Wi-Fi 模块
        return;  // 停止 setup 继续执行，避免后续依赖 DNS 的操作
    }
    WiFi.setAutoReconnect(true);  // DNS 已就绪，允许 STA 断线后自动重连
    setupWebServer();  // 保留网页入口以便查看状态
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));  // 让运行 setup 和 loop 的任务接受看门狗监控
}  // 结束 setup 函数

void loop() {  // Arduino 主任务反复执行网络维护
    if (!dnsReady) {  // setup 失败返回后仍会进入 loop，禁止上游连接、重试和 NAT 转发
        delay(1000);
        return;
    }
    esp_task_wdt_reset();  // 当前主任务向看门狗签到
    if (restartPending) {  // 检查网页是否请求重启
        delay(1000);  // 给 HTTP 响应预留一秒发送时间
        ESP.restart();  // 重启并加载新配置
    }  // 结束重启处理
    serviceCpuUsage();  // 按窗口更新双核占用率
    serviceThermalStatus();  // 按采样周期更新芯片温度
    static wifi_ps_type_t sPsMode = WIFI_PS_MIN_MODEM;  // 跨循环保存上次设置的省电模式
    wifi_ps_type_t desiredPs = thermalThrottleActive() ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE;  // 高温时采用最小调制解调器省电模式，平时关闭省电
    if (desiredPs != sPsMode) {  // 只在模式切换时调用驱动
        esp_wifi_set_ps(desiredPs);  // 向 Wi-Fi 驱动提交模式
        sPsMode = desiredPs;  // 记住本次设置
    }  // 完成无线省电模式切换
    serviceUpstreamWiFi(apSSID);  // 检查连接状态并按需重试
    syncNATState();  // 使地址转换状态跟随上游连接
    vTaskDelay(pdMS_TO_TICKS(10));  // 阻塞约 10 毫秒，留出时间给其他任务
}  // 结束 loop 函数
