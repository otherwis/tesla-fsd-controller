#pragma once  // 同一编译单元只展开本头文件一次
#ifdef WIFI_BRIDGE_ENABLED  // 仅在启用 Wi-Fi 桥接的固件中编译
#include <stdint.h>  // 固定宽度的无符号整数类型

// lwIP 的 C 源码也会引用此转发钩子。
#ifdef __cplusplus  // 仅在 C++ 编译时展开以下部分
extern "C" {  // 使用 C 链接约定供 lwIP 调用
#endif  // 结束条件编译
struct pbuf;  // 前置声明网络缓冲区类型
int dnsHookIp4CanForward(const struct pbuf *packet, uint32_t destHostOrder);  // 转发钩子接收原始包和主机字节序目标地址
#ifdef __cplusplus  // 仅在 C++ 编译时展开以下部分
}  // 结束 C 链接声明
#include <Arduino.h>  // Arduino 核心类型、串口和计时函数
#include <WiFi.h>  // 管理热点和上游无线连接
#include <atomic>  // 在不同任务之间安全传递标志和计数
#include <lwip/sockets.h>  // UDP 套接字和 select 事件等待接口
#include <lwip/pbuf.h>  // 按偏移读取 lwIP 链式数据包
#include "dns_forward.h"  // 复用端口判定和 IP 表逻辑
#include <freertos/semphr.h>  // FreeRTOS 互斥量接口
#include "dns_engine.h"  // 引入不依赖硬件的 DNS 事务处理逻辑

constexpr size_t kDnsRuleBufSize = dns::RuleBytes;  // 与协议引擎使用同一规则容量
struct DNSFilterConfig {  // 用于跨任务传递的完整过滤配置
    bool enabled = false;  // 默认关闭，载入配置后再决定
    char allowlist[kDnsRuleBufSize] = {};  // 保存允许列表原文
    char blocklist[kDnsRuleBufSize] = {};  // 保存拒绝列表原文
};  // 结束 DNSFilterConfig 定义

static constexpr size_t kDnsBlockedDomainCapacity = 50;  // 最多保留 50 个域名的详细统计

struct DNSBlockedDomainStatEntry {  // 单个域名的拦截摘要
    char domain[128] = {};  // 域名可保存 127 字节及结束符
    uint32_t count = 0;  // 此域名累计命中次数
    uint32_t lastBlockedAtUptimeSeconds = 0;  // 最后命中时的开机秒数
};  // 结束 DNSBlockedDomainStatEntry 定义

// 只有 DNS 任务操作套接字、未完成事务和应答缓存。
// AsyncTCP 在互斥量保护下提交新配置，避免读取到只更新了一半的规则。
static bool dnsIpBlockerEnabled = false;  // 保存网页配置的 IP 拦截开关
static portMUX_TYPE gDnsBlockedLogMux = portMUX_INITIALIZER_UNLOCKED;  // 保护域名记录和累计次数
static portMUX_TYPE ipMux = portMUX_INITIALIZER_UNLOCKED;  // 保护转发钩子与 DNS 任务共享的 IP 表
static dns::IpTable ips;  // 存储已解析的目标 IPv4 地址

static void dnsIpBlockerClear() {  // 清除 IP 表和对应统计
    portENTER_CRITICAL(&ipMux);  // 加锁保护共享 IP 表
    ips.count = ips.peak = ips.drops = 0;  // 同时重置有效条数、峰值和丢包数
    portEXIT_CRITICAL(&ipMux);  // 释放锁，结束访问共享 IP 表
}  // 结束 dnsIpBlockerClear 函数

static void dnsIpBlockerGetStats(uint32_t *drops, uint32_t *count, uint32_t *peak) {  // 通过三个输出参数返回一致快照
    portENTER_CRITICAL(&ipMux);  // 加锁保护共享 IP 表
    *drops = ips.drops;  // 读取 IP 命中丢包次数
    *count = ips.count;  // 读取有效记录数量
    *peak = ips.peak;  // 读取历史最高占用
    portEXIT_CRITICAL(&ipMux);  // 释放锁，结束访问共享 IP 表
}  // 结束 dnsIpBlockerGetStats 函数

extern "C" int dnsHookIp4CanForward(const struct pbuf *packet, uint32_t destHostOrder) {  // 为 lwIP 提供 IPv4 转发判定
    // 传输层头部即使横跨多个缓冲区也能按偏移正确读取。
    if (dns::externalDns(packet->tot_len, [packet](uint16_t offset) {  // 传入整个包长度和按偏移取字节的方法
            return pbuf_get_at(packet, offset);  // 读取可能跨越链式缓冲区的报文字节
        })) return 0;  // 外部 DNS 转发请求直接丢弃

    const uint32_t now = millis();  // 在加锁前读取当前时间
    portENTER_CRITICAL(&ipMux);  // 加锁保护共享 IP 表
    const bool drop = ips.contains(destHostOrder, now);  // 检查目标地址是否命中尚未过期的条目
    if (drop) ++ips.drops;  // 只统计 IP 表导致的丢包
    portEXIT_CRITICAL(&ipMux);  // 释放锁，结束访问共享 IP 表
    return drop ? 0 : -1;  // 零表示丢弃，负一让 lwIP 继续默认检查
}  // 结束 C 链接声明

class DNSWhitelistServer {  // 把 DNS 协议处理接到 ESP32 套接字和任务
    int listener = -1, resolver = -1;  // 两个文件描述符分别服务客户端和上游
    sockaddr_in target = {};  // 保存当前上游服务器地址与端口
    dns::Engine<DNSWhitelistServer> engine;  // 协议引擎通过本类回调收发数据
    uint8_t packet[dns::MaxPacket + 1];  // 多收一字节以识别超长数据报
    SemaphoreHandle_t mutex = nullptr;  // 保护网页写入的配置快照
    DNSFilterConfig pending;  // 等待 DNS 任务采用的新配置
    bool pendingIp = false;  // 随配置同步的 IP 拦截开关
    std::atomic<bool> changed{false}, reconnect{false};  // 用原子标志跨任务通知配置和网络变化
    DNSBlockedDomainStatEntry blockedDomains_[kDnsBlockedDomainCapacity];  // 预分配域名拦截统计表
    size_t blockedDomainCount_ = 0;  // 已有详细记录的域名数
    uint32_t totalBlockedCount_ = 0;  // 包含明细表满后仍发生的拦截
    unsigned burst = 0;  // 统计套接字连续就绪的轮数
    uint32_t lastPrune = 0;  // 记录上次淘汰过期 IP 的时间

    static int openUdp(uint16_t port) {  // 按指定端口创建非阻塞 UDP 套接字
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);  // 选择 IPv4 和 UDP 数据报
        if (fd < 0) return -1;  // 创建失败时返回无效描述符
        sockaddr_in local = {};  // 清零地址，默认绑定所有本机接口
        local.sin_family = AF_INET;  // 使用 IPv4 地址族
        local.sin_port = htons(port);  // 把端口换为网络字节序
        if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0 || bind(fd, (sockaddr *)&local, sizeof local) < 0) {  // 设置非阻塞模式并绑定本地端口
            close(fd);  // 失败后释放已申请的描述符
            return -1;  // 通知调用者初始化失败
        }  // 结束条件分支
        return fd;  // 返回已绑定的套接字
    }  // 结束 openUdp 函数
    void receive(int fd, bool online) {  // 处理一个已就绪的数据报
        sockaddr_in from = {};  // 准备接收来源地址
        socklen_t len = sizeof from;  // 告诉 recvfrom 可写入的地址空间大小
        int n = recvfrom(fd, packet, sizeof packet, 0, (sockaddr *)&from, &len);  // 读取报文并取得来源 IP 和端口
        if (n <= 0 || n > (int)dns::MaxPacket) return;  // 忽略读取失败、空包和超长包
        if (fd == listener) {  // 本地监听端口收到的是客户端请求
            engine.request({from.sin_addr.s_addr, from.sin_port}, packet, n, millis(), online);  // 保留客户端地址并交给请求解析器
        } else if (online && from.sin_addr.s_addr == target.sin_addr.s_addr &&  // 上游响应必须来自当前配置的 DNS 地址
                   from.sin_port == target.sin_port) {  // 还必须匹配目标服务器端口
            engine.response(packet, n, millis());  // 把已验证来源的回答交给事务表
        }  // 结束条件分支
    }  // 结束 receive 函数

  public:  // 提供任务入口和引擎回调
    std::atomic<uint32_t> hits{0}, forwarded{0}, timeouts{0}, busy{0};  // 用原子计数供 HTTP 任务读取统计
    DNSWhitelistServer() : engine(*this) {}  // 把自身作为协议引擎的网络适配器
    bool begin(uint16_t port) {  // 建立客户端和上游两条收发通道
        mutex = xSemaphoreCreateMutex();  // 分配跨任务配置互斥量
        if (!mutex) return false;  // 无法保护共享配置时停止初始化
        listener = openUdp(port);  // 绑定提供 DNS 服务的端口
        resolver = openUdp(0);  // 端口零让系统分配临时源端口
        target.sin_family = AF_INET;  // 上游解析器使用 IPv4
        target.sin_port = htons(53);  // 上游目标端口固定为 53
        if (listener >= 0 && resolver >= 0) return true;  // 两个套接字都成功才可以启动
        if (listener >= 0) close(listener);  // 部分失败时关闭监听端口
        if (resolver >= 0) close(resolver);  // 释放已创建的上游端口
        return false;  // 向启动流程报告失败
    }  // 结束 begin 函数
    void publish(const DNSFilterConfig &config, bool ip) {  // 网页回调提交新规则而不直接修改引擎
        if (!mutex) return;  // 初始化尚未完成时不访问锁
        xSemaphoreTake(mutex, portMAX_DELAY);  // 等待上一个读写者释放配置
        pending = config;  // 复制域名文本和总开关
        pendingIp = ip;  // 一起保存 IP 拦截选项
        changed.store(true);  // 通知服务循环加载快照
        xSemaphoreGive(mutex);  // 允许 DNS 任务读取新配置
    }  // 结束 publish 函数
    void networkChanged() { reconnect.store(true); }  // 网络断开时只置位，实际清理由 DNS 任务负责

    // 同时等待两个套接字，等待上限用于控制定时维护和配置同步的延迟。
    // 任意方向有数据时都会提前唤醒，包括乱序到达的上游回答。
    void service() {  // 执行一次事件等待和维护
        fd_set fds;  // 准备读事件集合
        FD_ZERO(&fds);  // 每轮重新清空集合
        FD_SET(listener, &fds);  // 监听新的客户端请求
        FD_SET(resolver, &fds);  // 同时监听上游回答
        timeval wait = {0, 50000};  // 无流量时最多等待 50 毫秒
        int ready = select((listener > resolver ? listener : resolver) + 1, &fds, nullptr, nullptr, &wait);  // 传入最大描述符加一，有数据就立即唤醒
        if (ready < 0) {  // 等待操作出错
            vTaskDelay(1);  // 暂停一个系统节拍，避免反复空转
            return;  // 回到任务循环重试
        }  // 结束条件分支

        const uint32_t dnsIP = WiFi.status() == WL_CONNECTED ? uint32_t(WiFi.dnsIP(0)) : 0;  // 已联网时读取首选 DNS 地址，否则置零
        if (reconnect.exchange(false) || dnsIP != target.sin_addr.s_addr) {  // 消费重连标记并检查服务器是否变化
            target.sin_addr.s_addr = dnsIP;  // 更新上游目标
            engine.invalidate();  // 清空之前网络的事务和缓存
        }  // 结束条件分支
        if (changed.load()) {  // 检查是否有待应用的网页配置
            xSemaphoreTake(mutex, portMAX_DELAY);  // 读取期间阻止发布者覆盖快照
            engine.configure(pending.enabled, pendingIp, pending.allowlist, pending.blocklist);  // 加载域名规则和 IP 选项并重置旧状态
            changed.store(false);  // 标记这一版配置已处理
            xSemaphoreGive(mutex);  // 结束配置读取
        }  // 结束条件分支
        const bool online = dnsIP != 0;  // 零地址表示没有可用上游
        const uint32_t now = millis();  // 统一本轮维护使用的毫秒时间
        engine.tick(now, online);  // 处理超时并按计划发起后台探测
        // 定期清理 IP 表，让逐包运行的转发钩子只负责查找。
        if (now - lastPrune >= 60000u) {  // 每分钟清理一次过期 IP
            lastPrune = now;  // 更新时间基准
            portENTER_CRITICAL(&ipMux);  // 加锁保护共享 IP 表
            for (size_t i = ips.count; i > 0; --i) {  // 从末尾向前扫描便于原地删除
                if (now - ips.entries[i - 1].seen >= 3600000u) {  // 一小时未刷新的记录过期
                    --ips.count;  // 将有效范围缩短一项
                    ips.entries[i - 1] = ips.entries[ips.count];  // 用末项填补空位，避免整体搬移
                }  // 结束条件分支
            }  // 结束本层循环
            portEXIT_CRITICAL(&ipMux);  // 释放锁，结束访问共享 IP 表
        }  // 结束条件分支
        if (FD_ISSET(resolver, &fds)) receive(resolver, online);  // 优先处理上游回答，及时释放事务槽
        if (FD_ISSET(listener, &fds)) receive(listener, online);  // 再处理本轮到达的客户端请求
        hits.store(engine.hits);  // 发布缓存命中数
        forwarded.store(engine.forwarded);  // 发布成功提交的查询数
        timeouts.store(engine.timeouts);  // 发布超时次数
        busy.store(engine.busy);  // 发布提交失败次数
        // 持续有流量时也要给 IDLE1 留出运行时间。
        if (!ready)  // 等待期间没有套接字就绪
            burst = 0;  // 空闲轮次结束连续负载计数
        else if (++burst >= 24) {  // 累计 24 个连续忙碌轮次
            burst = 0;  // 重置连续计数
            vTaskDelay(1);  // 让低优先级任务有机会运行
        }  // 结束条件分支
    }  // 结束 service 函数

    uint16_t randomId() { return uint16_t(esp_random()); }  // 取随机数低 16 位作为候选事务编号
    bool upstream(const uint8_t *p, size_t n) {  // 向当前上游提交完整查询
        return sendto(resolver, p, n, 0, (sockaddr *)&target, sizeof target) == (int)n;  // 仅在发送字节数等于原长度时报告成功
    }  // 结束 upstream 函数
    void client(dns::Peer peer, const uint8_t *p, size_t n) {  // 用监听端口回复原始客户端
        sockaddr_in dest = {};  // 初始化目标结构
        dest.sin_family = AF_INET;  // 指定 IPv4
        dest.sin_addr.s_addr = peer.address;  // 恢复客户端网络序地址
        dest.sin_port = peer.port;  // 恢复原始源端口
        sendto(listener, p, n, 0, (sockaddr *)&dest, sizeof dest);  // 从 DNS 监听端口发出回复
    }  // 结束 client 函数
    void clearIps() {  // 规则或网络变化时失效旧 IP
        portENTER_CRITICAL(&ipMux);  // 加锁保护共享 IP 表
        ips.count = 0;  // 保留累计统计，仅清空有效条目
        portEXIT_CRITICAL(&ipMux);  // 释放锁，结束访问共享 IP 表
    }  // 结束 clearIps 函数
    void blockIp(uint32_t hostOrder) {  // 接收探测得到的主机序 IPv4 地址
        if (!hostOrder) return;  // 忽略无效的全零地址
        const uint32_t now = millis();  // 记录本次更新时间
        portENTER_CRITICAL(&ipMux);  // 加锁保护共享 IP 表
        ips.add(hostOrder, now);  // 保持与 lwIP 钩子一致的主机字节序
        portEXIT_CRITICAL(&ipMux);  // 释放锁，结束访问共享 IP 表
    }  // 结束 blockIp 函数
    void blocked(const char *name);  // 声明域名命中统计入口
    size_t copyBlockedDomains(DNSBlockedDomainStatEntry *dest, size_t maxEntries, uint32_t &total);  // 将排序后的统计复制给管理页
    void clearBlockedRequests();  // 提供清空域名历史的接口
};  // 结束 DNSWhitelistServer 定义

void DNSWhitelistServer::blocked(const char *name) {  // 记录一次被规则拒绝的域名查询
    if (!*name) return;  // 不登记空域名

    uint32_t blockedAtUptimeSeconds = millis() / 1000;  // 以开机秒数记录最近命中时间

    portENTER_CRITICAL(&gDnsBlockedLogMux);  // 加锁保护域名拦截统计
    bool found = false;  // 标记当前域名是否已有统计
    for (size_t i = 0; i < blockedDomainCount_; ++i) {  // 扫描已经使用的记录
        if (strcmp(name, blockedDomains_[i].domain) == 0) {  // 逐字节匹配已规范化的域名
            ++blockedDomains_[i].count;  // 累计该域名的拦截次数
            blockedDomains_[i].lastBlockedAtUptimeSeconds = blockedAtUptimeSeconds;  // 刷新最后拦截时间
            found = true;  // 避免随后重复创建条目
            break;  // 找到记录后结束扫描
        }  // 结束条件分支
    }  // 结束本层循环

    if (!found && blockedDomainCount_ < kDnsBlockedDomainCapacity) {  // 仅当域名未登记且有空间时新增
        DNSBlockedDomainStatEntry entry = {};  // 将新记录清零
        strlcpy(entry.domain, name, sizeof entry.domain);  // 按域名缓冲区长度安全复制
        entry.count = 1;  // 首个请求计数为一
        entry.lastBlockedAtUptimeSeconds = blockedAtUptimeSeconds;  // 记下第一次拦截时间
        blockedDomains_[blockedDomainCount_++] = entry;  // 追加记录并递增已用条数
    }  // 结束条件分支
    ++totalBlockedCount_;  // 明细表已满时总次数仍然增长
    portEXIT_CRITICAL(&gDnsBlockedLogMux);  // 释放锁，结束访问域名拦截统计
}  // 结束 blocked 函数
size_t DNSWhitelistServer::copyBlockedDomains(DNSBlockedDomainStatEntry *dest, size_t maxEntries,  // 复制明细到调用者指定的数组
                                              uint32_t &totalBlockedCount) {  // 通过引用同时返回总拦截次数
    totalBlockedCount = 0;  // 默认总数为零
    if (dest == nullptr || maxEntries == 0) return 0;  // 没有输出空间则直接结束

    portENTER_CRITICAL(&gDnsBlockedLogMux);  // 加锁保护域名拦截统计
    totalBlockedCount = totalBlockedCount_;  // 获取与明细同一时刻的累计次数
    size_t count = blockedDomainCount_ < maxEntries ? blockedDomainCount_ : maxEntries;  // 复制条数受实际记录数和目标容量双重限制

    for (size_t i = 0; i < count; ++i) {  // 遍历所需的记录范围
        dest[i] = blockedDomains_[i];  // 复制后可在锁外排序
    }  // 结束本层循环
    portEXIT_CRITICAL(&gDnsBlockedLogMux);  // 释放锁，结束访问域名拦截统计

    for (size_t i = 0; i < count; ++i) {  // 按拦截次数从少到多排列副本
        size_t bestIndex = i;  // 先把当前位置当作最小项
        for (size_t j = i + 1; j < count; ++j) {  // 从后续记录寻找更小项
            if (dest[j].count < dest[bestIndex].count ||  // 优先选择拦截次数更少的记录
                (dest[j].count == dest[bestIndex].count &&  // 次数相同时再比较名称
                 strcmp(dest[j].domain, dest[bestIndex].domain) < 0)) {  // 字典序更小的域名排在前面
                bestIndex = j;  // 更新本轮候选位置
            }  // 结束条件分支
        }  // 结束本层循环
        if (bestIndex != i) {  // 仅在顺序不对时交换
            DNSBlockedDomainStatEntry tmp = dest[i];  // 暂存原位置的记录
            dest[i] = dest[bestIndex];  // 把选中的记录移到前面
            dest[bestIndex] = tmp;  // 将原记录放回腾出的槽位
        }  // 结束条件分支
    }  // 结束本层循环
    return count;  // 返回实际写入的记录数
}  // 结束 copyBlockedDomains 函数

void DNSWhitelistServer::clearBlockedRequests() {  // 重置网页显示的域名历史
    portENTER_CRITICAL(&gDnsBlockedLogMux);  // 加锁保护域名拦截统计
    for (size_t i = 0; i < kDnsBlockedDomainCapacity; ++i) {  // 清理所有可用位置
        blockedDomains_[i] = DNSBlockedDomainStatEntry{};  // 恢复空记录
    }  // 结束本层循环
    blockedDomainCount_ = 0;  // 下次从首项开始写入
    totalBlockedCount_ = 0;  // 同时将总拦截次数归零
    portEXIT_CRITICAL(&gDnsBlockedLogMux);  // 释放锁，结束访问域名拦截统计
}  // 结束 clearBlockedRequests 函数
#endif  // 结束条件编译 __cplusplus
#endif  // 结束条件编译 WIFI_BRIDGE_ENABLED
