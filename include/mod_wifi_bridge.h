#pragma once  // 同一编译单元只展开本头文件一次
// Wi-Fi 桥接模块
// 保存最多十个上游网络并轮流重试。
// 通过 NAPT 让热点客户端共用 STA 接口的上游地址。
//
// DNS 模块负责异步查询和访问规则。
// 温控模块决定何时降低无线负载或暂停联网。
//
// 移植自 pudge9527/tesla-fsd-wifi-controller 的 main.cpp。

#ifdef WIFI_BRIDGE_ENABLED  // 仅在启用 Wi-Fi 桥接的固件中编译

#include <Arduino.h>  // Arduino 核心类型、串口和计时函数
#include <WiFi.h>  // 管理热点和上游无线连接
#include <Preferences.h>  // 读写非易失存储中的配置
#include <cstring>  // 字符数组复制与比较

extern "C" {  // 按 C 接口链接底层网络函数
#include "lwip/lwip_napt.h"  // 启停热点接口的网络地址端口转换
#include "esp_wifi.h"  // 底层 Wi-Fi 协议、带宽和省电设置
}  // 结束 C 链接声明

#include "mod_dns.h"  // 引入 DNS 服务和转发判定接口
#include "mod_thermal.h"  // 根据温度决定是否暂停联网

static constexpr uint32_t UPSTREAM_RETRY_MS = 15000;  // 普通连接尝试的间隔为 15 秒
static constexpr uint32_t UPSTREAM_FAILURE_RETRY_MS = 3000;  // 明确失败后等待 3 秒再试
static constexpr uint32_t UPSTREAM_RETRY_THROTTLED_MS = 60000;  // 温控分支使用 60 秒阈值
static constexpr uint8_t MAX_UPSTREAM_NETWORKS = 10;  // 最多保存十组上游凭据

struct SavedUpstreamNetwork {  // 保存单个上游热点的登录信息
    char ssid[33] = {};  // 容纳 32 字节网络名及结束符
    char pass[65] = {};  // 为密码及字符串结束符预留空间
};  // 结束 SavedUpstreamNetwork 定义

struct UpstreamWiFiConfig {  // 集中保存网络列表和连接进度
    bool                 enabled             = false;  // 首次启动不主动连接上游
    SavedUpstreamNetwork networks[MAX_UPSTREAM_NETWORKS];  // 按固定容量存放凭据
    uint8_t              networkCount        = 0;  // 当前已使用的槽位数
    int8_t               activeIndex         = -1;  // 负一表示未选中目标网络
    uint8_t              nextTryIndex        = 0;  // 轮询从第一个网络开始
    volatile bool        applyRequested      = false;  // 网页通知主循环应用新配置
    uint32_t             lastAttemptMillis   = 0;  // 记录最近一次尝试的毫秒时刻
};  // 结束 UpstreamWiFiConfig 定义

static UpstreamWiFiConfig gWifiBridgeCfg;  // 全局上游配置与重连状态
static bool               gNatEnabled = false;  // 跟踪热点接口的地址转换状态
static DNSWhitelistServer gDnsFilter;  // 负责接收查询并转发到上游
static DNSFilterConfig    gDnsFilterCfg;  // 供网页编辑和保存的规则原文

// 网络数组、有效条数和两个选择下标需要一起保护。
// HTTP 回调可能添加、删除或读取已保存网络。
// 主循环同时会选取凭据并调用无线驱动。
// 在临界区内仅复制必要的数据。
// 释放锁后再调用可能阻塞的 WiFi.begin。
static portMUX_TYPE gWifiBridgeMux = portMUX_INITIALIZER_UNLOCKED;  // 保护跨任务访问的网络表和选择索引

// 字符串和网络表辅助函数
static inline void wifiBridgeCopyStr(char* dest, size_t size, const String& value) {  // 把 Arduino 字符串装入固定缓冲区
    memset(dest, 0, size);  // 先清除之前保存的尾部数据
    value.toCharArray(dest, size);  // 限定写入容量，避免越界
}  // 结束 wifiBridgeCopyStr 函数

static inline String wifiBridgeJsonEscape(const String& value) {  // 将网络名等文本转成 JSON 字符串内容
    String escaped;  // 收集转义后的字符
    escaped.reserve(value.length() + 8);  // 给常见转义序列预留额外字节
    for (size_t i = 0; i < value.length(); ++i) {  // 逐字节检查原始文本
        char c = value[i];  // 取得当前字符
        switch (c) {  // 按 JSON 特殊字符分类
            case '\\': escaped += "\\\\"; break;  // 反斜杠本身需要再次转义
            case '"':  escaped += "\\\""; break;  // 防止引号提前结束字符串
            case '\n': escaped += "\\n"; break;  // 把换行编码为转义序列
            case '\r': break;  // 忽略回车，统一行尾
            case '\t': escaped += "\\t"; break;  // 将水平制表符转义
            default:  // 处理其余字符
                escaped += (static_cast<unsigned char>(c) < 0x20) ? ' ' : c;  // 其他控制字节换为空格，保留普通字节
                break;  // 结束当前字符处理
        }  // 结束状态分支选择
    }  // 结束本层循环
    return escaped;  // 返回可拼入 JSON 值的文本
}  // 结束 wifiBridgeJsonEscape 函数

static inline bool wifiBridgeIsReservedSSID(const String& ssid, const char* apSsid) {  // 判断新网络是否与本机热点重名
    return apSsid != nullptr && ssid.equals(apSsid);  // 提供本机名称时才进行精确比较
}  // 结束 wifiBridgeIsReservedSSID 函数

static inline void wifiBridgeClearNetwork(SavedUpstreamNetwork& n) {  // 清空一个已保存网络
    n = SavedUpstreamNetwork{};  // 用默认值覆盖名称与密码
}  // 结束 wifiBridgeClearNetwork 函数

static inline void wifiBridgeClearAllNetworks() {  // 重置内存中的全部网络槽位
    for (uint8_t i = 0; i < MAX_UPSTREAM_NETWORKS; ++i) wifiBridgeClearNetwork(gWifiBridgeCfg.networks[i]);  // 逐项清空旧凭据
    gWifiBridgeCfg.networkCount = 0;  // 重置有效网络数量
    gWifiBridgeCfg.activeIndex = -1;  // 取消当前选择
    gWifiBridgeCfg.nextTryIndex = 0;  // 下次从首项开始尝试
}  // 结束 wifiBridgeClearAllNetworks 函数

static inline int wifiBridgeFindNetwork(const String& ssid) {  // 用完整 SSID 查找已保存的网络
    for (uint8_t i = 0; i < gWifiBridgeCfg.networkCount; ++i) {  // 只遍历有效项
        if (ssid.equals(gWifiBridgeCfg.networks[i].ssid)) return i;  // 匹配时立即返回数组下标
    }  // 结束本层循环
    return -1;  // 负一表示尚未保存
}  // 结束 wifiBridgeFindNetwork 函数

static inline bool wifiBridgeAddOrUpdateNetwork(const String& ssidInput, const String& passInput, bool overwritePass, const char* apSsid) {  // 新增网络或更新同名网络的凭据
    String ssid = ssidInput;  // 复制名称以免修改传入参数
    ssid.trim();  // 去掉两端空白

    if (ssid.isEmpty() || ssid.length() > 32 || passInput.length() > 63 ||  // 校验名称和密码的字节长度
        wifiBridgeIsReservedSSID(ssid, apSsid)) {  // 排除设备自己的热点
        return false;  // 不接受不合规的网络
    }  // 结束条件分支

    bool ok = true;  // 默认允许写入，容量不足时改为失败
    portENTER_CRITICAL(&gWifiBridgeMux);  // 加锁保护上游网络列表
    int index = wifiBridgeFindNetwork(ssid);  // 在锁内查找，避免与删除操作交错
    bool isNew = index < 0;  // 未命中才需要分配槽位

    if (isNew) {  // 为新增网络准备位置
        if (gWifiBridgeCfg.networkCount >= MAX_UPSTREAM_NETWORKS) {  // 检查是否已达保存上限
            ok = false;  // 没有空间时禁止后续密码写入
        } else {  // 还有空闲位置
            index = gWifiBridgeCfg.networkCount++;  // 用旧计数作下标后增加计数
            wifiBridgeClearNetwork(gWifiBridgeCfg.networks[index]);  // 先擦除复用槽位中的残留凭据
            wifiBridgeCopyStr(gWifiBridgeCfg.networks[index].ssid, sizeof(gWifiBridgeCfg.networks[index].ssid), ssid);  // 写入规范化后的网络名
        }  // 结束备选分支
    }  // 结束条件分支

    if (ok && (isNew || overwritePass)) {  // 仅新建或明确要求覆盖时修改密码
        wifiBridgeCopyStr(gWifiBridgeCfg.networks[index].pass, sizeof(gWifiBridgeCfg.networks[index].pass), passInput);  // 在密码数组容量内写入新值
    }  // 结束条件分支
    portEXIT_CRITICAL(&gWifiBridgeMux);  // 释放锁，结束访问上游网络列表
    return ok;  // 返回内存更新是否成功
}  // 结束 wifiBridgeAddOrUpdateNetwork 函数

static inline bool wifiBridgeRemoveNetwork(const String& ssidInput) {  // 按名称移除已保存网络
    String ssid = ssidInput;  // 创建可修改的名称副本
    ssid.trim();  // 统一名称两端的空白处理

    portENTER_CRITICAL(&gWifiBridgeMux);  // 加锁保护上游网络列表
    int index = wifiBridgeFindNetwork(ssid);  // 在受保护的网络表中定位目标
    if (index < 0) {  // 目标不存在时提前退出
        portEXIT_CRITICAL(&gWifiBridgeMux);  // 释放锁，结束访问上游网络列表
        return false;  // 返回删除失败
    }  // 结束条件分支

    for (uint8_t i = index; i + 1 < gWifiBridgeCfg.networkCount; ++i) {  // 从删除点开始遍历后续项
        gWifiBridgeCfg.networks[i] = gWifiBridgeCfg.networks[i + 1];  // 让后面的网络向前补一位
    }  // 结束本层循环
    if (gWifiBridgeCfg.networkCount > 0) {  // 防止无符号计数向下溢出
        --gWifiBridgeCfg.networkCount;  // 减少有效项数量
        wifiBridgeClearNetwork(gWifiBridgeCfg.networks[gWifiBridgeCfg.networkCount]);  // 清除末尾多余的凭据副本
    }  // 结束条件分支

    if (gWifiBridgeCfg.networkCount == 0) {  // 已经没有可选上游
        gWifiBridgeCfg.activeIndex = -1;  // 取消正在尝试的目标
        gWifiBridgeCfg.nextTryIndex = 0;  // 重置轮询位置
    } else {  // 仍有网络时修正位置关系
        if (gWifiBridgeCfg.activeIndex == index) {  // 如果删除了当前目标
            gWifiBridgeCfg.activeIndex = -1;  // 取消该目标的活动标记
        } else if (gWifiBridgeCfg.activeIndex > index) {  // 当前目标原来排在被删项之后
            --gWifiBridgeCfg.activeIndex;  // 随数组前移修正目标下标
        }  // 结束备选分支
        if (gWifiBridgeCfg.nextTryIndex >= gWifiBridgeCfg.networkCount) {  // 检查下一次尝试是否超出新范围
            gWifiBridgeCfg.nextTryIndex = 0;  // 越界时回到首项
        }  // 结束条件分支
    }  // 结束备选分支
    portEXIT_CRITICAL(&gWifiBridgeMux);  // 释放锁，结束访问上游网络列表
    return true;  // 网络表已完成删除
}  // 结束 wifiBridgeRemoveNetwork 函数

static inline bool wifiBridgeHasCredentials() { return gWifiBridgeCfg.networkCount > 0; }  // 判断是否至少保存了一个网络

static inline String wifiBridgeConnectedSSID() {  // 查询实际连通的网络名
    return WiFi.status() == WL_CONNECTED ? WiFi.SSID() : String();  // 未连通时返回空串
}  // 结束 wifiBridgeConnectedSSID 函数

static inline String wifiBridgeActiveSSID() {  // 查询页面应显示的活动目标
    if (WiFi.status() == WL_CONNECTED) return WiFi.SSID();  // 优先返回驱动已连接的名称
    if (gWifiBridgeCfg.activeIndex >= 0 && gWifiBridgeCfg.activeIndex < gWifiBridgeCfg.networkCount) {  // 尚未连通时检查候选下标是否有效
        return String(gWifiBridgeCfg.networks[gWifiBridgeCfg.activeIndex].ssid);  // 显示正在尝试的网络名
    }  // 结束条件分支
    return String();  // 当前没有连接也没有候选
}  // 结束 wifiBridgeActiveSSID 函数

static inline int wifiBridgeSelectNextNetworkIndex(const char* /*apSsid*/) {  // 按轮询顺序选择下一个网络
    if (!wifiBridgeHasCredentials()) return -1;  // 无凭据时不发起尝试

    // 双模式下频繁全信道扫描可能影响本机热点的信标发送。
    // 已连接的客户端可能因此掉线。
    // 重试时按网络列表轮询，避免每轮都主动扫描。
    // 目标不在覆盖范围时由驱动报告找不到 SSID。
    if (gWifiBridgeCfg.nextTryIndex >= gWifiBridgeCfg.networkCount) {  // 防止删除网络后索引超出范围
        gWifiBridgeCfg.nextTryIndex = 0;  // 回到第一个可用网络
    }  // 结束条件分支
    int selectedIndex = gWifiBridgeCfg.nextTryIndex;  // 保存本次选中的下标
    gWifiBridgeCfg.nextTryIndex = (gWifiBridgeCfg.nextTryIndex + 1) % gWifiBridgeCfg.networkCount;  // 取模使末尾之后重新回到开头
    return selectedIndex;  // 将本次目标返回给连接流程
}  // 结束 wifiBridgeSelectNextNetworkIndex 函数

static inline void wifiBridgeStartConnect(const char* apSsid) {  // 选择一个上游并异步发起连接
    if (!gWifiBridgeCfg.enabled || !wifiBridgeHasCredentials()) return;  // 未开启或没有网络时跳过

    // 在临界区内复制凭据，连接操作必须放在临界区外。
    char ssid[33] = {};  // 暂存热点名，避免持锁调用驱动
    char pass[65] = {};  // 复制本轮连接使用的密码
    bool have = false;  // 标记凭据是否准备完毕

    portENTER_CRITICAL(&gWifiBridgeMux);  // 加锁保护上游网络列表
    int idx = wifiBridgeSelectNextNetworkIndex(apSsid);  // 从网络列表选择本轮目标
    if (idx >= 0 && idx < gWifiBridgeCfg.networkCount) {  // 检查返回的下标仍在有效范围
        gWifiBridgeCfg.activeIndex = idx;  // 记录正在尝试的网络
        gWifiBridgeCfg.nextTryIndex = (idx + 1) % gWifiBridgeCfg.networkCount;  // 下次重试从后一个网络开始
        memcpy(ssid, gWifiBridgeCfg.networks[idx].ssid, sizeof(ssid));  // 把名称复制到当前任务栈
        memcpy(pass, gWifiBridgeCfg.networks[idx].pass, sizeof(pass));  // 把密码复制到当前任务栈
        have = true;  // 标记本次可以发起连接
    } else {  // 选择结果无效
        gWifiBridgeCfg.activeIndex = -1;  // 撤销活动网络标记
    }  // 结束备选分支
    portEXIT_CRITICAL(&gWifiBridgeMux);  // 释放锁，结束访问上游网络列表

    if (!have) {  // 无可用的凭据副本
        gWifiBridgeCfg.lastAttemptMillis = millis();  // 记录失败时间，避免立即反复重试
        return;  // 跳过驱动连接操作
    }  // 结束条件分支

    WiFi.disconnect(false, false);  // 断开旧连接，保留无线接口和已存配置
    if (pass[0] != '\0') WiFi.begin(ssid, pass);  // 带密码连接受保护的网络
    else                 WiFi.begin(ssid);  // 没有密码时尝试开放网络
    gWifiBridgeCfg.lastAttemptMillis = millis();  // 保存发起连接后的时间戳
}  // 结束 wifiBridgeStartConnect 函数

static inline void wifiBridgeRequestApply() { gWifiBridgeCfg.applyRequested = true; }  // 设置待应用标志，让主循环操作 Wi-Fi

static inline void wifiBridgeApplyConfig(const char* apSsid) {  // 按新设置重建上游连接
    if (thermalProtectActive()) {  // 过热保护期间禁止重连
        WiFi.disconnect(false, true);  // 断开 STA 并请求清除驱动侧凭据
        gWifiBridgeCfg.activeIndex = -1;  // 取消活动目标
        gWifiBridgeCfg.nextTryIndex = 0;  // 重置轮询位置
        gWifiBridgeCfg.lastAttemptMillis = 0;  // 清除上次尝试时间
        return;  // 等待保护解除
    }  // 结束条件分支

    if (!gWifiBridgeCfg.enabled || !wifiBridgeHasCredentials()) {  // 用户关闭联网或删除了所有凭据
        WiFi.disconnect(false, true);  // 断开上游，保留热点接口
        gWifiBridgeCfg.activeIndex = -1;  // 清除当前连接目标
        gWifiBridgeCfg.nextTryIndex = 0;  // 重置下一次选择位置
        gWifiBridgeCfg.lastAttemptMillis = 0;  // 允许以后重新启用时从头尝试
        return;  // 本轮无需连接
    }  // 结束条件分支

    WiFi.disconnect(false, true);  // 释放旧的上游关联
    gWifiBridgeCfg.activeIndex = -1;  // 清除旧网络下标
    gWifiBridgeCfg.nextTryIndex = 0;  // 优先尝试列表第一项
    wifiBridgeStartConnect(apSsid);  // 使用最新配置重新连接
}  // 结束 wifiBridgeApplyConfig 函数

static inline void serviceUpstreamWiFi(const char* apSsid) {  // 主循环定期维护上游状态
    if (gWifiBridgeCfg.applyRequested) {  // 优先处理网页提交的变更
        gWifiBridgeCfg.applyRequested = false;  // 消费本次变更通知
        wifiBridgeApplyConfig(apSsid);  // 执行配置应用流程
        return;  // 避免同一轮再次重连
    }  // 结束条件分支

    if (!gWifiBridgeCfg.enabled || !wifiBridgeHasCredentials()) return;  // 未开启或没有凭据时无需维护

    if (thermalProtectActive()) {  // 过热时暂停连接维护
        if (WiFi.status() == WL_CONNECTED) {  // 仅对已连通的上游执行断开
            WiFi.disconnect(false, true);  // 断开上游以减少无线负载
            gWifiBridgeCfg.activeIndex = -1;  // 撤销当前目标
            gWifiBridgeCfg.lastAttemptMillis = 0;  // 重置尝试时间
        }  // 结束条件分支
        return;  // 保护期间跳过自动重试
    }  // 结束条件分支

    if (WiFi.status() == WL_CONNECTED) {  // 已连通时只同步索引
        int idx = wifiBridgeFindNetwork(WiFi.SSID());  // 用实际连接的 SSID 查找本地记录
        if (idx >= 0) gWifiBridgeCfg.activeIndex = idx;  // 识别到已保存网络时更新活动项
        return;  // 保持现有连接
    }  // 结束条件分支

    uint32_t now = millis();  // 为间隔计算读取当前时间
    wl_status_t status = WiFi.status();  // 读取驱动连接状态
    bool shouldRetry = gWifiBridgeCfg.lastAttemptMillis == 0;  // 尚无尝试记录时默认允许启动

    if (!shouldRetry) {  // 已有尝试记录时检查间隔
        if (status == WL_NO_SSID_AVAIL || status == WL_CONNECT_FAILED || status == WL_CONNECTION_LOST) {  // 区分找不到网络、连接失败和掉线
            shouldRetry = now - gWifiBridgeCfg.lastAttemptMillis >= UPSTREAM_FAILURE_RETRY_MS;  // 上述明确失败按短间隔重试
        } else {  // 其他状态给驱动更长连接时间
            shouldRetry = now - gWifiBridgeCfg.lastAttemptMillis >= UPSTREAM_RETRY_MS;  // 按常规间隔判定是否重试
        }  // 结束备选分支
        if (!shouldRetry && thermalThrottleActive()) {  // 常规判定未到期且触发温控时再检查
            shouldRetry = now - gWifiBridgeCfg.lastAttemptMillis >= UPSTREAM_RETRY_THROTTLED_MS;  // 此分支不会推迟已判定到期的重试
        }  // 结束条件分支
    } else if (thermalThrottleActive()) {  // 首次尝试时若芯片已经处于高温
        shouldRetry = now - gWifiBridgeCfg.lastAttemptMillis >= UPSTREAM_RETRY_THROTTLED_MS;  // 用较长阈值决定是否启动
    }  // 结束备选分支

    if (shouldRetry) wifiBridgeStartConnect(apSsid);  // 到期后切换到下一个候选网络
}  // 结束 serviceUpstreamWiFi 函数

static inline void syncNATState() {  // 使热点转发状态跟随上游连接
    bool shouldEnable = WiFi.status() == WL_CONNECTED;  // 只有 STA 已联网才请求开启 NAPT
    if (gNatEnabled == shouldEnable) return;  // 状态未变时避免重复调用底层接口

    // NAPT 接口要求传入网络字节序的地址。
    // 底层直接比较接口保存的地址值。
    // ESP32 使用小端存储，手动拼接各字节可能导致地址颠倒。
    // 错误的地址会让 NAPT 无法找到正确的网络接口。
    // Arduino 的 IPAddress 整数转换已返回这里所需的格式。
    uint32_t apAddrNbo = static_cast<uint32_t>(WiFi.softAPIP());  // 直接取热点接口的网络序地址
    ip_napt_enable(static_cast<u32_t>(apAddrNbo), shouldEnable ? 1 : 0);  // 按接口地址启停 IPv4 网络地址端口转换
    gNatEnabled = shouldEnable;  // 记住本次提交的目标状态
}  // 结束 syncNATState 函数

// 网络和 DNS 配置的非易失存储
// 为兼容旧设备，沿用主程序的 fsd 命名空间。
// 上游网络键使用 ub_ 前缀，避免和其他配置冲突。

static inline void wifiBridgeLoadConfig() {  // 启动时从非易失存储恢复网络与规则
    Preferences p;  // 建立临时 NVS 句柄
    p.begin("fsd", true);  // 以只读方式打开兼容旧版的配置区
    wifiBridgeClearAllNetworks();  // 先清除内存中的旧网络列表
    gWifiBridgeCfg.enabled = p.getBool("ub_en", false);  // 未配置时默认不连接上游
    uint8_t n = p.getUChar("ub_cnt", 0);  // 读取已保存的网络数
    for (uint8_t i = 0; i < n && i < MAX_UPSTREAM_NETWORKS; ++i) {  // 限制从存储恢复的条数
        char ssidKey[10]; char passKey[10];  // 准备每一项的名称键和密码键
        snprintf(ssidKey, sizeof(ssidKey), "ub_s%u", i);  // 按下标生成网络名称键
        snprintf(passKey, sizeof(passKey), "ub_p%u", i);  // 用同一下标生成配对的密码键
        String ssid = p.getString(ssidKey, "");  // 缺少名称时按空字符串处理
        String pass = p.getString(passKey, "");  // 缺少密码时按开放网络处理
        if (!ssid.isEmpty() && pass.length() <= 63) {  // 跳过无名称或密码过长的项
            wifiBridgeAddOrUpdateNetwork(ssid, pass, true, nullptr);  // 恢复网络并合并同名记录
        }  // 结束条件分支
    }  // 结束本层循环
    gDnsFilterCfg.enabled = p.getBool("ub_dnsEn", true);  // 新设备默认开启域名列表过滤
    wifiBridgeCopyStr(gDnsFilterCfg.allowlist, sizeof(gDnsFilterCfg.allowlist), p.getString("ub_allow", ""));  // 读取允许规则，无记录时使用空表
    wifiBridgeCopyStr(gDnsFilterCfg.blocklist, sizeof(gDnsFilterCfg.blocklist), p.getString("ub_block", ""));  // 读取拒绝规则，无记录时使用空表
    dnsIpBlockerEnabled = p.getBool("de", false);  // 默认不开启额外的目标 IP 拦截
    p.end();  // 结束配置读取
}  // 结束 wifiBridgeLoadConfig 函数

static inline void wifiBridgeSaveConfig() {  // 持久化当前网络列表与过滤设置
    // 先取得完整网络表快照，避免网页同时修改凭据。
    // 确保写入存储的名称和密码属于同一次更新。
    // NVS 操作可能阻塞，应在释放临界区后执行。
    bool     snapEnabled = false;  // 暂存上游开关
    uint8_t  snapCount   = 0;  // 暂存网络条数
    SavedUpstreamNetwork snapNetworks[MAX_UPSTREAM_NETWORKS];  // 在锁外写入的网络表副本
    portENTER_CRITICAL(&gWifiBridgeMux);  // 加锁保护上游网络列表
    snapEnabled = gWifiBridgeCfg.enabled;  // 复制上游开关
    snapCount   = gWifiBridgeCfg.networkCount;  // 复制一致的有效项数量
    for (uint8_t i = 0; i < MAX_UPSTREAM_NETWORKS; ++i) {  // 遍历预分配的网络槽
        snapNetworks[i] = gWifiBridgeCfg.networks[i];  // 复制凭据，避免写入期间被修改
    }  // 结束本层循环
    portEXIT_CRITICAL(&gWifiBridgeMux);  // 释放锁，结束访问上游网络列表

    Preferences p;  // 为本次保存创建句柄
    p.begin("fsd", false);  // 读写方式打开网络配置区
    p.putBool("ub_en", snapEnabled);  // 保存联网开关
    p.putUChar("ub_cnt", snapCount);  // 保存有效网络数
    for (uint8_t i = 0; i < MAX_UPSTREAM_NETWORKS; ++i) {  // 遍历全部槽以清理已删除的旧项
        char ssidKey[10]; char passKey[10];  // 准备两个 NVS 键名
        snprintf(ssidKey, sizeof(ssidKey), "ub_s%u", i);  // 生成 SSID 的存储键
        snprintf(passKey, sizeof(passKey), "ub_p%u", i);  // 生成密码的存储键
        if (i < snapCount) {  // 仍然有效的网络需要写入
            p.putString(ssidKey, snapNetworks[i].ssid);  // 保存网络名称
            p.putString(passKey, snapNetworks[i].pass);  // 保存对应密码
        } else {  // 槽位未使用时清理旧值
            p.remove(ssidKey);  // 移除无效名称键
            p.remove(passKey);  // 移除对应的密码键
        }  // 结束备选分支
    }  // 结束本层循环
    p.putBool("ub_dnsEn", gDnsFilterCfg.enabled);  // 保存域名过滤总开关
    p.putString("ub_allow", gDnsFilterCfg.allowlist);  // 写入允许规则文本
    p.putString("ub_block", gDnsFilterCfg.blocklist);  // 写入拒绝规则文本
    p.putBool("de", dnsIpBlockerEnabled);  // 保存独立的 IP 拦截选项
    p.end();  // 关闭 NVS 句柄
}  // 结束 wifiBridgeSaveConfig 函数

// 供管理接口使用的状态描述
static inline const char* wifiBridgeUpstreamStatusText() {  // 生成网页接口使用的上游状态说明
    if (!gWifiBridgeCfg.enabled)        return "未启用";  // 优先显示用户关闭联网
    if (!wifiBridgeHasCredentials())    return "未配置热点";  // 未保存网络时提示缺少配置
    if (thermalProtectActive())         return "过热保护中";  // 解释因过热暂停连接的原因

    switch (WiFi.status()) {  // 根据底层状态选择提示
        case WL_CONNECTED:       return "已连接";  // STA 已完成连接
        case WL_NO_SSID_AVAIL:   return "找不到热点";  // 没有发现目标网络
        case WL_CONNECT_FAILED:  return "连接失败";  // 驱动报告连接尝试失败
        case WL_CONNECTION_LOST: return "连接丢失";  // 已有连接意外中断
        case WL_DISCONNECTED:    return "未连接";  // 当前处于断开状态
        case WL_IDLE_STATUS:  // 空闲状态沿用下面的等待提示
        default:                 return "连接中";  // 尚未确定结果时显示连接中
    }  // 结束状态分支选择
}  // 结束 wifiBridgeUpstreamStatusText 函数

static inline const char* wifiBridgeNatStatusText() {  // 将 NAPT 状态转成界面文本
    if (gNatEnabled) return "已启用";  // 正在使用地址转换
    if (WiFi.status() == WL_CONNECTED) return "待启用";  // 已联网但还未开启地址转换
    return "未连接上游";  // 上游未连通时无法转发
}  // 结束 wifiBridgeNatStatusText 函数

static inline const char* wifiBridgeSignalText(int32_t rssi) {  // 按 dBm 划分无线信号等级
    if (rssi >= -55) return "优秀";  // 信号至少为负 55 dBm
    if (rssi >= -67) return "良好";  // 信号至少为负 67 dBm
    if (rssi >= -75) return "一般";  // 信号至少为负 75 dBm
    return "较弱";  // 更低信号归入弱信号
}  // 结束 wifiBridgeSignalText 函数

static inline uint8_t wifiBridgeDnsRuleCount(const char* rules) {  // 统计规则文本中的非空条目数
    uint8_t count = 0;  // 计数器从零开始
    if (rules == nullptr) return 0;  // 未传入文本时按空表处理
    const char* cursor = rules;  // 从起始字符开始扫描
    while (*cursor) {  // 逐项处理到字符串结束
        while (*cursor && (isspace(static_cast<unsigned char>(*cursor)) || *cursor == ',' || *cursor == ';')) ++cursor;  // 跳过空白、逗号和分号
        if (!*cursor) break;  // 末尾分隔符不产生新项
        ++count;  // 找到规则后计数加一
        while (*cursor && !(isspace(static_cast<unsigned char>(*cursor)) || *cursor == ',' || *cursor == ';')) ++cursor;  // 前进到本条规则的分隔位置
    }  // 结束本层循环
    return count;  // 返回供状态接口使用的条数
}  // 结束 wifiBridgeDnsRuleCount 函数

#endif  // 结束条件编译 WIFI_BRIDGE_ENABLED
