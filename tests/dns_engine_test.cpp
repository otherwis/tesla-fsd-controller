// 主机测试命令：c++ -std=c++11 tests/dns_engine_test.cpp -o dns_test
#include "../include/dns_engine.h"  // 引入不依赖硬件的 DNS 事务处理逻辑
#include "../include/dns_forward.h"  // 复用端口判定和 IP 表逻辑
#include <cassert>  // 用断言检查预期结果
#include <cstdio>  // 在控制台输出测试结果
#include <vector>  // 用动态数组保存模拟数据包
using namespace dns;  // 在测试中直接使用 DNS 模块的类型和工具
using Bytes = std::vector<uint8_t>;  // 用字节向量表示模拟报文

struct Mock {  // 用内存模拟真实设备的收发接口
    std::vector<Bytes> sent, replies;  // 分别收集发往上游和发回客户端的报文
    std::vector<Peer> clients;  // 按回包顺序记录接收者
    uint32_t ip = 0;  // 保存最近一次要求拦截的 IPv4 地址
    uint16_t randomId() { return 123; }  // 故意重复编号，触发引擎的冲突处理
    void clearIps() { ip = 0; }  // 模拟网络变化后清空 IP 表
    void blockIp(uint32_t v) { ip = v; }  // 记录从后台响应提取的地址
    void blocked(const char *) {}  // 此测试无需保存网页域名日志
    void client(Peer c, const uint8_t *p, size_t n) {  // 模拟向指定客户端回复
        clients.push_back(c);  // 保留接收者以检查乱序路由
        replies.emplace_back(p, p + n);  // 复制报文，避免后续复用缓冲修改结果
    }  // 结束 client 函数
    bool upstream(const uint8_t *p, size_t n) {  // 模拟向上游提交异步请求
        sent.emplace_back(p, p + n);  // 保留发送时的完整副本
        return true;  // 模拟套接字提交成功
    }  // 结束 upstream 函数
};  // 结束 Mock 定义
static Bytes query(char label = 'a') {  // 构造单字母子域名的 A 查询
    return {0, 42, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, (uint8_t)label, 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};  // 事务编号为 42，默认查询 a.com 的 IN 类 IPv4 地址
}  // 结束 query 函数
static Bytes reply(Bytes q, uint8_t ttl = 5) {  // 从原始请求构造可指定 TTL 的应答
    q[2] = 0x81;  // 置响应位并保留递归请求位
    q[3] = 0x80;  // 标记递归可用、返回码为成功
    q[7] = 1;  // 设置一条回答
    q.insert(q.begin() + 23, {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, ttl, 0, 4, 1, 2, 3, 4});  // 在问题后插入压缩域名指针和地址 1.2.3.4
    return q;  // 返回独立的回复副本
}  // 结束 reply 函数
int main() {  // 从这里依次运行主机端回归测试
    Mock io;  // 建立模拟传输端
    Engine<Mock> d(io);  // 让设备使用的协议引擎连接到模拟端
    auto ask = [&](Bytes q, uint32_t ms, uint16_t port = 53) {  // 按指定时间和源端口模拟客户端
        d.request({1, port}, q.data(), q.size(), ms, true);  // 使用固定客户端地址提交在线请求
    };  // 结束模拟客户端请求的函数
    auto receive = [&](Bytes p, uint32_t ms) { d.response(p.data(), p.size(), ms); };  // 在指定毫秒时刻注入上游响应
    d.configure(true, false, "", "b.com");  // 启用域名过滤，仅拒绝 b.com
    ask(query(), 0, 10);  // 端口 10 先发起 a.com 查询
    ask(query('c'), 1, 11);  // 端口 11 用相同编号查询 c.com
    assert(io.sent.size() == 2 && u16(io.sent[0].data()) != u16(io.sent[1].data()));  // 验证两笔上游事务使用不同编号
    auto wrong = reply(io.sent[1]);  // 复制第二个请求并构造回答
    wrong[13] = 'x';  // 修改问题区，使编号相同但域名不同
    receive(wrong, 2);  // 注入内容不匹配的包
    assert(io.replies.empty());  // 错误问题不能触发客户端回包
    ask(query('b'), 3);  // 在两笔查询未完成时查询被拒绝域名
    assert(io.replies.size() == 1 && io.replies.back().back() == 0);  // 应立即收到末字节为零的本地拦截回复
    receive(reply(io.sent[1]), 10);  // 让后发的查询先收到回答
    receive(reply(io.sent[0]), 20);  // 再送达早发查询的回答
    assert(io.clients[1].port == 11 && io.clients[2].port == 10);  // 确认回复按各自原始端口分发
    assert(u16(io.replies[1].data()) == 42 && u16(io.replies[2].data()) == 42);  // 两位客户端都应看见各自最初的编号
    auto q = query();  // 准备测试缓存复用
    q[1] = 99;  // 把客户端事务编号改为 99
    ask(q, 2021);  // 经过约两秒再次查询 a.com
    assert(io.sent.size() == 2 && d.hits == 1 && io.replies.back()[1] == 99);  // 缓存命中不增加上游报文并返回新编号
    assert(u32(io.replies.back().data() + 29) == 3);  // 原始五秒 TTL 现在应剩三秒
    ask(q, 5020);  // 在原缓存恰好过期时查询
    assert(io.sent.size() == 3);  // 过期条目必须重新转发
    d.tick(6220, true);  // 将时钟推进到 1200 毫秒超时点
    assert(d.timeouts == 1 && (io.replies.back()[3] & 15) == 2);  // 统计超时并向客户端返回 SERVFAIL
    size_t count = io.replies.size();  // 记住处理超时后的回包数
    receive(reply(io.sent[2]), 6221);  // 模拟超时之后才送达的回复
    assert(io.replies.size() == count);  // 迟到的响应不能产生第二次回包
    // 变更规则应取消未完成事务，并使旧策略的缓存失效。
    ask(q, 6300);  // 先启动一个尚未完成的事务
    auto late = reply(io.sent.back());  // 预留旧策略下的迟到回复
    d.configure(true, false, "A.COM.", "com");  // 用混合大小写和末尾点测试允许项覆盖父域拒绝规则
    receive(late, 6301);  // 新配置应用后才收到旧回复
    assert(io.replies.size() == count + 1);  // 只有配置切换产生的失败通知，旧回复无效
    ask(q, 6400);  // 重新请求匹配更具体允许规则的域名
    receive(reply(io.sent.back()), 6401);  // 模拟上游成功返回
    assert(io.replies.back().back() == 4);  // 检查客户端收到了实际 IPv4 地址末字节
    d.configure(true, true, "", "A.com.");  // 开启 IP 探测并把 a.com 改为拒绝项
    ask(q, 6402);  // 立即重查此前允许的域名
    assert(io.replies.back().back() == 0);  // 旧缓存不能覆盖新规则
    receive(reply(io.sent.back()), 6403);  // 注入后台地址探测的回答
    assert(io.ip == 0x01020304);  // 核对主机序的 1.2.3.4
    IpTable table;  // 创建与转发钩子相同的地址表
    table.add(io.ip, 10);  // 在第十毫秒写入探测结果
    assert(table.contains(0x01020304, 11));  // 正常字节序应命中
    assert(!table.contains(0x04030201, 11));  // 反转字节序后不应误匹配
    assert(!table.contains(0x01020304, 3600010));  // 刚好一小时后记录失效

    Bytes packet(32, 0);  // 准备 32 字节的简化 IPv4 包
    auto drop = [&]() {  // 封装转发判定以便反复改变报头
        return externalDns(uint16_t(packet.size()), [&](uint16_t i) { return packet.at(i); });  // 用带边界检查的读取器模拟 pbuf
    };  // 结束模拟 IPv4 转发判定的函数
    packet[0] = 0x45;  // 版本为 4，报头长五个 32 位字
    packet[9] = 17;  // 协议号 17 表示 UDP
    packet[23] = 53;  // 把目标端口设置成 53
    assert(drop());  // 外部 UDP DNS 必须被阻止
    packet[9] = 6;  // 切换为 TCP 协议
    assert(drop());  // 外部 TCP DNS 同样被阻止
    packet[23] = 80;  // 目标端口改为 HTTP 的 80
    assert(!drop());  // 其他普通端口不应被本规则阻止
    packet[21] = 53;  // 仅把来源端口改成 53
    assert(!drop());  // 不能把 DNS 回包误判为外发查询
    packet[0] = 0x46;  // 加入四字节 IPv4 选项
    packet[27] = 53;  // 让目标端口跟随新的报头长度
    assert(drop());  // 检查判定逻辑是否使用实际报头长度
    packet[6] = 0x20;  // 设置更多分片标志但偏移仍为零
    assert(drop());  // 首片包含端口，仍需阻止
    packet[7] = 1;  // 把分片偏移改为非零
    assert(!drop());  // 后续片的载荷不能当作端口
    packet[7] = 0;  // 恢复首片偏移
    packet[9] = 1;  // 协议号改为 ICMP
    assert(!drop());  // 非 TCP 和 UDP 数据包不由此规则阻止
    d.invalidate();  // 模拟切换上游网络
    assert(!io.ip);  // 确认关联 IP 表被重置
    d.configure(true, false, "", "");  // 重新启用空规则表
    // 空 OPT 字段应保留，不同请求标志不能共享缓存。
    q[11] = 1;  // 声明查询带一条附加记录
    q.insert(q.end(), {0, 0, 41, 4, 208, 0, 0, 0x80, 0, 0, 0});  // 附加带 DO 标志的空 EDNS OPT
    ask(q, 7000);  // 发起带扩展参数的请求
    receive(reply(io.sent.back()), 7001);  // 返回含同一 OPT 的应答
    ask(q, 8100);  // 约一秒后重查
    assert(d.hits == 2 && io.replies.back()[46] == 0x80);  // 验证复用缓存且 OPT 标志未被当作 TTL 改写
    q[3] = 16;  // 改变查询头的 CD 标志
    ask(q, 8101);  // 用新标志请求相同域名
    assert(d.hits == 2);  // 不同标志不能复用已有缓存
    receive(reply(io.sent.back(), 0), 8102);  // 提供生存期为零的回答
    ask(q, 8103);  // 立即再次提交相同请求
    assert(d.hits == 2);  // 零 TTL 也不能被缓存
    d.invalidate();  // 清除事务，隔离后续容量测试
    // 测试事务槽耗尽、超时和毫秒计数回绕。
    for (unsigned i = 0; i < ClientSlots + 1; ++i)  // 比可用客户端槽位多提交一次
        ask(query(), 0xffffff00, i + 1);  // 在毫秒计数接近回绕时发起请求
    assert(d.busy == 1);  // 仅最后一笔应报告繁忙
    d.tick(1000, true);  // 模拟时钟回绕并超过等待上限
    assert(d.timeouts == 1 + ClientSlots);  // 所有已提交事务都应超时
    // 截断或格式错误的输入不能导致越界读取。
    for (size_t n = 0; n < 23; ++n) {  // 遍历比完整问题短的每一种长度
        auto partial = query();  // 每次从合法查询开始
        partial.resize(n);  // 截断到本轮的测试长度
        ask(partial, 2000);  // 确保引擎可以处理不完整输入
    }  // 结束本层循环
    auto malformed = query();  // 创建另一个合法查询副本
    malformed[12] = 255;  // 将第一个标签长度改成非法值
    ask(malformed, 2000);  // 提交异常问题区
    assert((io.replies.back()[3] & 15) == 1);  // 应答低四位应为格式错误码 1
    // 对不同的列表、联网和 EDNS 状态组合逐一验证 AAAA 空回复。
    // 即使命中拒绝域名，也不应为 AAAA 启动后台地址探测。
    auto v6 = query();  // 复制标准查询作为 IPv6 测试基础
    v6[20] = 28;  // 将 QTYPE 低字节改成 AAAA 的 28
    const size_t upstreamBefore = io.sent.size();  // 保存原有上游报文数
    const auto hitsBefore = d.hits;  // 保存原有缓存命中次数
    for (bool filtering : {false, true}) {  // 分别测试列表关闭和开启
        d.configure(filtering, true, "", "a.com");  // 设定拒绝域名并请求 IP 探测
        for (bool online : {false, true}) {  // 分别测试离线和在线
            for (bool edns : {false, true}) {  // 同时覆盖有无 EDNS 的两种请求
                auto request = v6;  // 每个组合使用独立副本
                if (edns) {  // 为扩展请求准备附加区
                    request[11] = 1;  // 声明一条附加记录
                    request.insert(request.end(), {0, 0, 41, 4, 208, 0, 0, 0, 0, 0, 0});  // 追加空 OPT 并开启 DO 标志
                }  // 结束条件分支
                const size_t replies = io.replies.size();  // 保存这次查询前的回包数
                d.request({1, 1234}, request.data(), request.size(), 5000, online);  // 用指定联网状态和端口提交 AAAA
                auto expected = v6;  // 预期仅保留原始报头和问题
                expected[2] = 0x81;  // 设置应答与递归请求标志
                expected[3] = 0x80;  // 标记递归可用且无错误
                assert(io.replies.size() == replies + 1 && io.replies.back() == expected);  // 逐字节验证只收到一份空应答
                assert(io.clients.back().port == 1234);  // 确保本地空回复送回原端口
                assert(io.sent.size() == upstreamBefore && d.hits == hitsBefore);  // 既不访问上游也不计入缓存命中
            }  // 结束本层循环
        }  // 结束本层循环
    }  // 结束本层循环
    // 检查 IPv4 仍能解析，且整条别名链使用最短 TTL。
    d.configure(true, false, "a.com", "");  // 把 a.com 明确加入允许列表
    ask(v6, 5000);  // 再次查询允许域名的 AAAA
    assert(io.sent.size() == upstreamBefore);  // 即使允许也不得转发 AAAA
    ask(query(), 5001);  // 对同一域名发起 A 查询
    assert(io.sent.size() == upstreamBefore + 1);  // 确认 IPv4 正常提交给上游
    auto chain = io.sent.back();  // 用刚刚的上游请求构造别名链
    chain[2] = 0x81;  // 标识为查询响应
    chain[3] = 0x80;  // 启用递归可用位并返回成功
    chain[7] = 2;  // 设置两条回答记录
    chain.insert(chain.end(), {0xc0, 12, 0, 5, 0, 1, 0, 0, 0, 3, 0, 4, 1, 'z', 0xc0, 14,  // 第一条为 TTL 三秒的 CNAME 记录
                               0xc0, 35, 0, 1, 0, 1, 0, 0, 0, 40, 0, 4, 1, 2, 3, 4});  // 第二条为别名对应的 IPv4 地址，TTL 四十秒
    receive(chain, 5050);  // 注入完整的两条记录
    auto before = d.hits;  // 记录当前缓存命中量
    ask(query(), 7050);  // 过两秒查询同一域名
    assert(d.hits == before + 1 && u32(io.replies.back().data() + 29) == 1 &&  // 应命中一次，别名 TTL 只剩一秒
           u32(io.replies.back().data() + 45) == 38);  // 同时检查 A 记录 TTL 还剩三十八秒
    ask(v6, 7060);  // IPv4 缓存存在时再查 AAAA
    assert(io.replies.back().size() == v6.size() && d.hits == before + 1);  // 确认空回答未复用 A 缓存
    ask(query(), 8050);  // 别名记录刚好过期时再查 A
    assert(d.hits == before + 1);  // 最短 TTL 到期后整条缓存失效
    // 截断的响应可以转发，但不能缓存。
    d.invalidate();  // 为截断标志测试清理状态
    ask(query(), 9000);  // 先创建待处理请求
    auto truncated = reply(io.sent.back());  // 构造正常回答作为基础
    truncated[2] |= 2;  // 设置 TC 位表示报文被截断
    receive(truncated, 9001);  // 将截断回复送入处理流程
    before = d.forwarded;  // 保存转发次数用于比较
    ask(query(), 9002);  // 立刻再次查询
    assert(d.forwarded == before + 1);  // 必须再次访问上游，禁止缓存截断回复
    // 验证客户端名额与后台探测名额互不挤占。
    d.configure(true, true, "", "b.com c.com");  // 启用两个待探测的拒绝域名
    d.tick(10000, true);  // 推动首个后台查询
    d.tick(10100, true);  // 再过 100 毫秒启动第二个探测
    before = d.forwarded;  // 记录启动客户端测试前的转发次数
    for (size_t i = 0; i < ClientSlots; ++i)  // 按客户端槽位数量逐个提交
        ask(query(), 10200, 100 + i);  // 每个请求使用独立的客户端端口
    assert(d.forwarded == before + ClientSlots);  // 两个探测不能挤占任何客户端槽位
    printf("DNS engine tests passed, engine size %zu bytes\n", sizeof d);  // 所有断言通过后输出主机侧引擎大小
}  // 结束 main 函数
