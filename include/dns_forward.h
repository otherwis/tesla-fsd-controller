#pragma once  // 同一编译单元只展开本头文件一次
#include <stdint.h>  // 固定宽度的无符号整数类型
#include <stddef.h>  // 声明表示长度和下标的 size_t

namespace dns {  // 将转发判断与 DNS 引擎放在同一命名空间
// IPv4 首片含有端口信息。
// 后续分片的相同位置属于数据区，不能按端口读取。
template <class ReadByte> bool externalDns(uint16_t size, ReadByte at) {  // 通过读取回调兼容连续数据和 lwIP 链式缓冲区
    if (size < 20 || (at(0) >> 4) != 4) return false;  // 此函数只识别具有最小报头的 IPv4 包
    const unsigned protocol = at(9);  // 取 IPv4 报头第 10 字节的协议号
    if (protocol != 6 && protocol != 17) return false;  // 只检查 TCP 和 UDP
    if ((at(6) & 0x1f) || at(7)) return false;  // 非首片不含传输层端口，不把载荷当端口
    const uint16_t header = (at(0) & 15) * 4;  // 将 IHL 的四字节单位转换为实际字节数
    if (header < 20 || size < header + 4) return true;  // 首片缺少合法报头或端口时拒绝转发
    return at(header + 2) == 0 && at(header + 3) == 53;  // 按大端顺序检查目标端口是否为 53
}  // 结束 externalDns 函数

// DNS 解码函数与 ESP-IDF 4.4 的转发钩子都传入主机序地址。
// 设备上的共享表读写均由 ipMux 保护。
struct IpTable {  // 已识别的拦截目标地址表
    struct Entry { uint32_t address, seen; } entries[256];  // 每条保存主机序地址和最后刷新时间，最多 256 条
    size_t count = 0;  // 有效条数决定扫描范围
    uint32_t peak = 0, drops = 0;  // 统计最大占用和被丢弃的包数

    bool contains(uint32_t address, uint32_t now) const {  // 按地址和有效期判定是否命中
        for (size_t i = 0; i < count; ++i) {  // 只检查有效范围
            if (entries[i].address == address && now - entries[i].seen < 3600000u) return true;  // 地址相等且距最近刷新不足一小时才命中
        }  // 结束本层循环
        return false;  // 不匹配或已过期时放行到后续判断
    }  // 结束 contains 函数
    void add(uint32_t address, uint32_t now) {  // 添加新地址或刷新已有条目
        size_t i = 0, oldest = 0;  // 同时跟踪扫描位置和最老条目
        for (; i < count; ++i) {  // 遍历现有地址
            if (entries[i].address == address) break;  // 相同地址复用原槽
            if (now - entries[i].seen > now - entries[oldest].seen) oldest = i;  // 通过无符号时间差寻找最久未刷新的项
        }  // 结束本层循环
        if (i == sizeof(entries) / sizeof(entries[0])) i = oldest;  // 表满时覆盖最旧条目
        else if (i == count) ++count;  // 追加新地址才增加计数
        entries[i] = {address, now};  // 写入地址及本次时间戳
        if (count > peak) peak = count;  // 更新历史最高占用
    }  // 结束 add 函数
};  // 结束 IpTable 定义
}  // 结束 dns 定义
