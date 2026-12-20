#pragma once  // 同一编译单元只展开本头文件一次
// DNS 事务表只由一个任务修改，适配器提供套接字和 IP 策略回调。
// 引擎使用外部传入的时间戳，不在这里等待网络。
#include <stdint.h>  // 固定宽度的无符号整数类型
#include <stddef.h>  // 声明表示长度和下标的 size_t
#include <string.h>  // 按字节复制、比较和测量字符串
#include <ctype.h>  // 判断空白及规范化域名大小写

namespace dns {  // 将协议处理工具限定在 dns 命名空间
constexpr size_t MaxPacket = 1232;  // 单个 UDP 报文最多处理 1232 字节
constexpr size_t MaxQuestion = 271;  // 报头 12 字节、域名最多 255 字节、类型与类别各 2 字节
constexpr size_t ClientSlots = 12, PolicySlots = 2, CacheSlots = 24;  // 客户端与后台探测分别占 12 和 2 个槽，另设 24 条缓存
constexpr uint32_t TimeoutMs = 1200;  // 上游事务超过 1.2 秒即超时
constexpr size_t RuleBytes = 3072;  // 每张规则表含结束符最多占 3072 字节

inline uint16_t u16(const uint8_t *p) { return (p[0] << 8) | p[1]; }  // 按网络字节序拼出 16 位整数
inline uint32_t u32(const uint8_t *p) { return (uint32_t(u16(p)) << 16) | u16(p + 2); }  // 先读高 16 位再拼接低 16 位
inline void put16(uint8_t *p, uint16_t v) {  // 把 16 位整数写入网络报文
    p[0] = v >> 8;  // 先写高字节
    p[1] = v;  // 截取低字节写到下一位置
}  // 结束 put16 函数
inline void put32(uint8_t *p, uint32_t v) {  // 按大端顺序写入 32 位字段
    put16(p, v >> 16);  // 写入高 16 位
    put16(p + 2, v);  // 在偏移 2 处写入低 16 位
}  // 结束 put32 函数

struct Rules {  // 预处理后的域名规则集合
    // 仅当配置更新时解析一次，各名称之间用零字节分隔。
    char names[RuleBytes];  // 用零字节分隔每个规范化域名
    size_t used = 0;  // 已占用的字节数，包括各项结束符
    void load(const char *src) {  // 重新解析用户提交的规则文本
        used = 0;  // 从头覆盖旧规则
        while (*src) {  // 扫描到输入字符串结束
            const size_t start = used;  // 记住本条规则起点
            while (*src && !isspace((unsigned char)*src) && *src != ',' && *src != ';') {  // 空白、逗号或分号结束当前域名
                if (used == sizeof(names) - 1) break;  // 给结束符留出一个字节
                names[used++] = (char)tolower((unsigned char)*src++);  // 转小写后存入连续缓冲区
            }  // 结束本层循环
            while (used > start && names[used - 1] == '.')  // 忽略域名末尾的根标签点号
                --used;  // 回退写入位置以去掉末尾点号
            if (used > start) names[used++] = 0;  // 非空域名以零字节结尾
            if (used >= sizeof(names)) break;  // 缓冲区满后停止解析
            if (*src) ++src;  // 跨过当前分隔符
        }  // 结束本层循环
    }  // 结束 load 函数
    size_t longest(const char *domain) const {  // 返回最长匹配后缀的长度
        size_t best = 0, n = strlen(domain);  // 初始无匹配并记下域名总长度
        for (size_t i = 0; i < used;) {  // 按各条规则实际长度遍历
            const char *name = names + i;  // 取得当前规则起点
            size_t len = strlen(name);  // 计算不含结束符的长度
            if (len > best && n >= len && (n == len || domain[n - len - 1] == '.') &&  // 只考虑更长且处在标签边界上的规则
                !memcmp(domain + n - len, name, len))  // 从域名尾部逐字节比较
                best = len;  // 记录更具体的匹配
            i += len + 1;  // 跨过当前规则和结束符
        }  // 结束本层循环
        return best;  // 零表示没有规则命中
    }  // 结束 longest 函数
};  // 结束 Rules 定义

struct Peer {  // 保存客户端的 UDP 回包地址
    uint32_t address;  // IPv4 地址保持网络字节序
    uint16_t port;  // 端口同样保持网络字节序
};  // 结束 Peer 定义

// 只解析单个未压缩的 IN 类问题。
// 域名策略匹配时统一转成小写，事务和缓存匹配仍使用原始报文字节。
inline size_t question(const uint8_t *p, size_t n, char *name) {  // 解码问题区并返回其末尾偏移，失败返回零
    if (n < 17 || u16(p + 4) != 1) return 0;  // 至少容纳根域问题且只接受一个问题
    size_t pos = 12, len = 0;  // 跳过 12 字节报头，从空域名开始拼接
    while (pos < n) {  // 读取下一个域名标签
        unsigned label = p[pos++];  // 首字节表示标签长度
        if (!label) {  // 长度为零表示根标签
            name[len] = 0;  // 结束输出字符串
            return pos + 4 <= n && pos + 4 <= MaxQuestion && u16(p + pos + 2) == 1 ? pos + 4 : 0;  // 确认类型和类别完整且属于 IN 类
        }  // 结束条件分支
        if (label > 63 || pos + label > n || len + label + 1 > 254) return 0;  // 拒绝超长标签、越界读取或过长域名
        if (len) name[len++] = '.';  // 在相邻标签之间补点号
        while (label--) {  // 逐字节解码当前标签
            unsigned c = p[pos++];  // 读取一字节并推进游标
            if (c <= 32 || c >= 127 || c == '.') return 0;  // 拒绝控制字符、非 ASCII 和标签内点号
            name[len++] = (char)tolower(c);  // 转成小写供规则匹配
        }  // 结束本层循环
    }  // 结束本层循环
    return 0;  // 查不到根标签说明报文不完整
}  // 结束 question 函数

inline bool skipName(const uint8_t *p, size_t n, size_t &i) {  // 跳过响应里的普通名称或压缩指针
    while (i < n) {  // 在报文边界内逐段跳过
        unsigned l = p[i++];  // 读取长度或压缩标志
        if (!l) return true;  // 根标签表示名称已经结束
        if ((l & 192) == 192) {  // 高两位均为 1 表示压缩指针
            if (i >= n) return false;  // 指针还需要第二个字节
            size_t ptr = ((l & 63) << 8) | p[i];  // 合成 14 位目标偏移
            ++i;  // 消费指针的第二个字节
            return ptr >= 12 && ptr < i - 2;  // 仅接受指向报头后、当前位置前的偏移
        }  // 结束条件分支
        if (l > 63 || i + l > n) return false;  // 检查标签长度及剩余空间
        i += l;  // 移动到下一标签
    }  // 结束本层循环
    return false;  // 名称被截断
}  // 结束 skipName 函数

// 只复用普通请求或带空 EDNS(0) 选项的请求。
// 避免把某个客户端的 Cookie、子网信息或特定标志带给另一个客户端。
inline bool reusable(const uint8_t *p, size_t n, size_t end) {  // 判断请求格式能否安全复用缓存
    if (u16(p + 6) || u16(p + 8)) return false;  // 请求已有回答或权威记录时不复用
    if (!u16(p + 10)) return n == end;  // 没有附加记录时要求问题后无多余字节
    return u16(p + 10) == 1 && n == end + 11 && !p[end] && u16(p + end + 1) == 41 && !u16(p + end + 9) &&  // 只接受单个不含选项数据的 OPT 记录
           !u16(p + end + 5);  // 要求扩展返回码和 EDNS 版本均为零
}  // 结束 reusable 函数

struct Cache {  // 固定容量的正向解析缓存
    struct Entry {  // 保存一条响应及匹配所需的信息
        uint8_t reply[512], opt[11];  // 分别保存原始响应和空 OPT 记录
        uint16_t length = 0, end, flags;  // 长度为零表示空槽，另记问题终点和请求标志
        bool edns;  // 记录查询有没有使用 EDNS
        uint32_t saved, lifetime;  // 写入时刻与有效期均以毫秒计
    } entries[CacheSlots];  // 一次分配全部缓存槽
    size_t next = 0;  // 下一次按轮换顺序覆盖的位置

    // 只缓存成功的 A 回答，同时递减别名链上每条记录的 TTL。
    // OPT 伪记录的同一字段表示扩展返回码、版本和标志，不能按时间改写。
    static uint32_t walk(uint8_t *p, size_t n, size_t end, uint32_t age) {  // 验证回答并按经过的秒数递减各条记录 TTL
        uint16_t type = u16(p + end - 4);  // 问题末尾倒数四字节处是查询类型
        if (type != 1 || (u16(p + 2) & 0x820f) != 0x8000 || !u16(p + 6) || u16(p + 8) ||  // 仅接受成功、未截断且有回答的 A 查询，排除权威区
            u16(p + 10) > 1)  // 至多保留一条附加记录
            return 0;  // 其他格式只转发不缓存
        uint32_t ttl = 300;  // 本地保留时间最多五分钟
        bool found = false;  // 还未找到有效的 IPv4 地址
        size_t i = end;  // 从问题区之后读取回答
        for (size_t k = 0; k < u16(p + 6); ++k) {  // 根据 ANCOUNT 遍历回答
            if (!skipName(p, n, i) || i + 10 > n || u16(p + i + 2) != 1) return 0;  // 跳过域名后检查固定字段和 IN 类别
            uint16_t rr = u16(p + i), len = u16(p + i + 8);  // 读取记录类型和资源数据长度
            if (i + 10 + len > n) return 0;  // 拒绝越过报文末尾的数据
            if (rr == type && len == 4)  // A 记录的地址必须占四字节
                found = true;  // 已找到可缓存的地址
            else if (rr != 5)  // 其余仅允许 CNAME 别名记录
                return 0;  // 其他类型不纳入缓存
            uint32_t t = u32(p + i + 4);  // 读取此条记录原始 TTL，单位为秒
            if (t <= age || t > 0x7fffffff) return 0;  // 拒绝已过期或高位为 1 的 TTL
            if (t < ttl) ttl = t;  // 整组记录服从最短有效期
            if (age) put32(p + i + 4, t - age);  // 只修改发送副本里的剩余 TTL
            i += 10 + len;  // 跨过固定字段和资源数据
        }  // 结束本层循环
        if (u16(p + 10)) {  // 检查可选的附加记录
            if (i + 11 != n || p[i] || u16(p + i + 1) != 41 || u16(p + i + 5) || u16(p + i + 9)) return 0;  // 只允许格式完整的空 EDNS OPT
            i += 11;  // 跨过 OPT，不改它的标志位
        }  // 结束条件分支
        return found && i == n ? ttl : 0;  // 要求存在有效 A 记录并恰好消费整包
    }  // 结束 walk 函数

    void clear() {  // 批量使缓存失效
        for (auto &e : entries)  // 遍历所有槽位
            e.length = 0;  // 清零长度即可阻止读取旧内容
    }  // 结束 clear 函数
    void store(const uint8_t *query, size_t qlen, size_t end, uint8_t *reply, size_t n, uint32_t now) {  // 尝试保存上游成功回答
        if (n > 512 || !reusable(query, qlen, end)) return;  // 超出 512 字节或有专用选项时跳过
        uint32_t ttl = walk(reply, n, end, 0);  // 以零年龄校验并取得最短 TTL
        if (!ttl) return;  // 无有效期的记录不入缓存
        Entry &e = entries[next++ % CacheSlots];  // 按环形顺序选择覆盖位置
        e.saved = now;  // 记下缓存写入时间
        e.lifetime = ttl * 1000;  // 把秒换成毫秒
        e.end = end;  // 保存问题区边界
        e.length = n;  // 记录回复字节数
        e.flags = u16(query + 2);  // 保存影响回答的请求标志
        e.edns = qlen != end;  // 判断问题后是否带 OPT
        if (e.edns) memcpy(e.opt, query + end, 11);  // 保留 EDNS 参数用于精确匹配
        memcpy(e.reply, reply, n);  // 复制回复，避免复用网络缓冲时被覆盖
    }  // 结束 store 函数
    size_t lookup(const uint8_t *q, size_t n, size_t end, uint32_t now, uint8_t *out) {  // 查找可复用的回复并返回其长度
        if (!reusable(q, n, end)) return 0;  // 特殊请求直接交给上游
        for (auto &e : entries) {  // 线性查找固定数量的条目
            if (!e.length) continue;  // 跳过无效槽
            uint32_t elapsed = now - e.saved;  // 计算自写入起经过的毫秒
            if (elapsed >= e.lifetime) {  // 到达任意记录的过期时间
                e.length = 0;  // 使整组回答失效
                continue;  // 继续检查下一槽
            }  // 结束条件分支
            if (e.end != end || e.flags != u16(q + 2) || e.edns != (n != end) ||  // 比较问题长度、请求标志和 EDNS 使用方式
                (e.edns && memcmp(e.opt, q + end, 11)) || memcmp(e.reply + 12, q + 12, end - 12))  // 比较 OPT 及原始问题区，保留域名大小写差异
                continue;  // 任一不匹配都不能复用
            memcpy(out, e.reply, e.length);  // 先复制，避免修改原始缓存
            put16(out, u16(q));  // 把旧事务编号换成本次客户端编号
            if (walk(out, e.length, end, elapsed / 1000)) return e.length;  // 按已过秒数更新 TTL 并返回报文长度
        }  // 结束本层循环
        return 0;  // 未命中时返回零
    }  // 结束 lookup 函数
};  // 结束 Cache 定义

template <class IO> class Engine {  // 通过模板注入设备或测试用的收发接口
    struct Pending {  // 记录尚未完成的一笔上游查询
        uint8_t query[MaxQuestion + 11];  // 保留报头、问题和最多一个空 OPT
        Peer client;  // 记住需要回包的客户端
        uint32_t started;  // 用发送时刻计算超时
        uint16_t end = 0, id, length;  // end 为零表示空闲，id 为上游编号，length 为可缓存请求长度
        bool policy;  // 区分后台探测与客户端请求
    } slots[ClientSlots + PolicySlots];  // 为两类事务分别预留槽位
    IO &io;  // 引用外部收发适配器
    Rules allow, block;  // 两张预处理后的域名表
    Cache cache;  // 保存可复用的 IPv4 回答
    uint8_t scratch[512];  // 共用本地回复缓冲，减少任务栈开销
    bool enabled = false, ipEnabled = false;  // 域名过滤和 IP 探测的有效开关
    size_t cursor = 0;  // 指向下一条待探测的拒绝规则
    uint32_t lastProbe = 0, lastTick = 0;  // 记录探测时间和上次维护时间
    bool initialSweep = true;  // 首次扫描采用较短的间隔

    bool denied(const char *name) const {  // 判断域名是否应被拒绝
        if (!enabled) return false;  // 关闭列表时跳过域名匹配
        size_t a = allow.longest(name), b = block.longest(name);  // 分别计算两张表里最长匹配的长度
        return !*name || b > a || (!a && allow.used);  // 拒绝空名称、拒绝项更具体或非空允许表未命中的请求
    }  // 结束 denied 函数

    void answer(Peer peer, const uint8_t *q, size_t end, uint16_t code, bool blocked = false) {  // 构造本地错误、空应答或拦截应答
        memcpy(scratch, q, end);  // 保留客户端编号及有效的问题区
        put16(scratch + 2, 0x8080 | (u16(q + 2) & 0x0100) | code);  // 标记响应和递归可用，继承递归请求位并设置返回码
        put16(scratch + 4, end > 12 ? 1 : 0);  // 格式错误仅回报头时问题数置零
        memset(scratch + 6, 0, 6);  // 先清空回答、权威和附加区计数
        if (blocked && u16(q + end - 4) == 1) {  // 仅为被拒绝的 A 请求合成地址
            put16(scratch + 6, 1);  // 报告一条回答
            const uint8_t zeroA[] = {0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 0, 0, 0, 0};  // 压缩指针指向原域名，TTL 60 秒，地址为 0.0.0.0
            memcpy(scratch + end, zeroA, sizeof zeroA);  // 把合成记录追加到问题区后
            end += sizeof zeroA;  // 更新待发送的总长度
        }  // 结束条件分支
        io.client(peer, scratch, end);  // 将完整回复交回客户端
    }  // 结束 answer 函数

    bool start(Peer peer, uint8_t *q, size_t n, size_t end, uint32_t now, bool policy) {  // 提交异步查询，不在此等待上游
        Pending *freeSlot = nullptr;  // 开始时还未找到可用槽
        for (size_t i = policy ? ClientSlots : 0; i < (policy ? ClientSlots + PolicySlots : ClientSlots);  // 根据查询来源选择专属槽区间
             ++i) {  // 逐个检查候选槽
            auto &s = slots[i];  // 引用当前事务
            if (!s.end) {  // 问题区终点为零代表空闲
                freeSlot = &s;  // 暂存可用槽地址
                continue;  // 仍需检查后续是否存在重复探测
            }  // 结束条件分支
            if (policy && s.end == end && !memcmp(s.query + 12, q + 12, end - 12)) return true;  // 相同问题的后台探测只保留一份
        }  // 完成对该类事务槽的扫描
        if (!freeSlot) return false;  // 满载时快速失败
        auto &s = *freeSlot;  // 使用找到的空槽
        uint16_t id = io.randomId();  // 为本次上游查询生成独立编号
        for (;;) {  // 解决活动事务编号碰撞
            bool taken = false;  // 先假设编号未被使用
            for (auto &other : slots)  // 扫描两组活动事务
                if (other.end && other.id == id) taken = true;  // 发现相同编号则标为已用
            if (!taken) break;  // 没有碰撞就采用该编号
            ++id;  // 碰撞时依次尝试下一个值
        }  // 结束本层循环
        s.length = reusable(q, n, end) ? n : 0;  // 不可缓存的请求不保留额外参数
        memcpy(s.query, q, s.length ? s.length : end);  // 至少保存原始报头和问题区
        s.id = id;  // 保存上游事务编号
        s.client = peer;  // 记下原始回包目标
        s.started = now;  // 启动超时计时
        s.policy = policy;  // 记录这是否属于 IP 探测
        put16(q, id);  // 临时替换客户端编号
        bool sent = io.upstream(q, n);  // 提交 UDP 数据报
        put16(q, u16(s.query));  // 恢复调用方原始编号
        if (sent) s.end = end;  // 发送成功才标记该槽为活动
        return sent;  // 返回本次发送结果
    }  // 结束 start 函数

    bool probe(const char *name, uint32_t now) {  // 为被拒绝域名发起后台 IPv4 查询
        if (!*name || !denied(name)) return true;  // 跳过空名称及允许规则覆盖的域名
        uint8_t q[MaxQuestion] = {};  // 清零缓冲，预留域名结束字节
        put16(q + 2, 0x0100);  // 设置请求递归解析位
        put16(q + 4, 1);  // 仅放入一个问题
        size_t pos = 12;  // 从 DNS 报头之后编码域名
        while (*name) {  // 逐段写入标签
            size_t len = strcspn(name, ".");  // 查找下一个点号的位置
            if (!len || len > 63 || pos + len + 6 > sizeof q) return true;  // 跳过无效规则，为根标签及类型类别留空间
            q[pos++] = len;  // 先写标签字节数
            memcpy(q + pos, name, len);  // 复制标签内容
            pos += len;  // 推进输出偏移
            name += len;  // 推进输入指针
            if (*name) ++name;  // 若还有点号则跳过
        }  // 结束本层循环
        ++pos;  // 跨过预置为零的根标签
        put16(q + pos, 1);  // 查询类型 A
        put16(q + pos + 2, 1);  // 查询类别 IN
        return start({}, q, pos + 4, pos + 4, now, true);  // 使用后台名额提交，无客户端回包地址
    }  // 结束 probe 函数

    void remember(const uint8_t *p, size_t n, size_t i) {  // 从后台回答提取需要拦截的 IP
        if (u16(p + 2) & 0x020f) return;  // 忽略被截断或带错误码的回复
        for (unsigned k = 0; k < u16(p + 6); ++k) {  // 遍历回答区
            if (!skipName(p, n, i) || i + 10 > n) return;  // 检查名称和固定字段是否完整
            size_t len = u16(p + i + 8);  // 获取数据长度
            if (i + 10 + len > n) return;  // 防止读取不完整记录
            if (u16(p + i) == 1 && u16(p + i + 2) == 1 && len == 4) io.blockIp(u32(p + i + 10));  // 只将 IN 类四字节 A 地址交给 IP 表
            i += 10 + len;  // 移动到下一条记录
        }  // 结束本层循环
    }  // 结束 remember 函数

  public:  // 对外提供查询和维护入口
    explicit Engine(IO &adapter) : io(adapter) {}  // 绑定适配器，避免复制套接字状态
    uint32_t hits = 0, forwarded = 0, timeouts = 0, busy = 0;  // 统计命中、转发、超时和提交失败
    void invalidate() {  // 网络或规则变化时重置旧状态
        cache.clear();  // 丢弃旧网络的缓存
        for (auto &s : slots) {  // 检查所有未完成事务
            if (s.end && !s.policy) answer(s.client, s.query, s.end, 2);  // 对等待中的客户端立即返回 SERVFAIL
            s.end = 0;  // 释放客户端和探测槽
        }  // 结束本层循环
        cursor = 0;  // 从拒绝列表首项重新扫描
        initialSweep = true;  // 恢复首次扫描节奏
        lastProbe = 0;  // 重置上次探测时刻
        io.clearIps();  // 移除旧策略产生的 IP 地址
    }  // 结束 invalidate 函数
    void configure(bool filter, bool ip, const char *yes, const char *no) {  // 用完整配置替换当前策略
        invalidate();  // 先撤销旧缓存和事务
        enabled = filter;  // 设置域名列表总开关
        ipEnabled = ip && filter;  // 两个开关都开启才探测 IP
        allow.load(yes);  // 预解析允许规则
        block.load(no);  // 预解析拒绝规则
    }  // 结束 configure 函数
    void tick(uint32_t now, bool online) {  // 在事件循环内维护超时和后台探测
        // 毫秒计数器回绕后，长期未使用的记录不能重新变为有效。
        if (now < lastTick) cache.clear();  // 毫秒计数回绕时防止旧缓存重新生效
        lastTick = now;  // 记住当前时间以检测下次回绕
        for (auto &s : slots) {  // 扫描未完成的事务
            if (!s.end || now - s.started < TimeoutMs) continue;  // 跳过空槽和未超时请求
            if (!s.policy) {  // 只有客户端查询需要回复
                ++timeouts;  // 累计客户端超时数
                answer(s.client, s.query, s.end, 2);  // 用 SERVFAIL 通知本次解析失败
            }  // 结束条件分支
            s.end = 0;  // 释放已超时的名额
        }  // 结束本层循环
        if (!ipEnabled || !online || !block.used || now - lastProbe < (initialSweep ? 100u : 15000u)) return;  // 仅在线且有规则时探测，首次间隔 100 毫秒，此后 15 秒
        lastProbe = now;  // 记录本轮探测时间
        if (probe(block.names + cursor, now)) {  // 成功提交或确认无需探测后才推进
            cursor += strlen(block.names + cursor) + 1;  // 跨过当前规则及结束符
            if (cursor >= block.used) {  // 判断是否完成一轮扫描
                cursor = 0;  // 回到第一条规则
                initialSweep = false;  // 之后使用常规刷新间隔
            }  // 结束条件分支
        }  // 结束条件分支
    }  // 结束 tick 函数
    void request(Peer peer, uint8_t *q, size_t n, uint32_t now, bool online) {  // 处理一份客户端 UDP 请求
        if (n < 12 || n > MaxPacket || (q[2] & 0x80)) return;  // 忽略过短、过大或误发到此端口的响应
        char domain[256];  // 为解码后的域名留出空间
        size_t end = question(q, n, domain);  // 读取问题并获取结束偏移
        if (!end || (q[2] & 0x78)) {  // 检查格式和查询操作码
            answer(peer, q, 12, 1);  // 仅回复带 FORMERR 的报头
            return;  // 拒绝继续解析异常输入
        }  // 结束条件分支
        // 无论联网状态和域名列表开关如何，AAAA 查询都在本机结束。
        // 返回 NOERROR 和空回答，保留同一域名的 IPv4 查询能力。
        if (u16(q + end - 4) == 28) {  // 类型 28 代表 IPv6 地址查询
            answer(peer, q, end, 0);  // 返回成功但没有回答记录的响应
            return;  // 不访问缓存或上游
        }  // 结束条件分支
        if (denied(domain)) {  // 使用域名规则判断是否拒绝
            answer(peer, q, end, 0, true);  // 先本地应答，避免等待探测
            io.blocked(domain);  // 累计域名拦截次数
            if (ipEnabled && online) probe(domain, now);  // 按需在后台收集该域名的 IPv4 地址
            return;  // 被拒绝的请求不走普通转发
        }  // 结束条件分支
        if (!online) {  // 当前没有可用上游
            answer(peer, q, end, 2);  // 返回临时解析失败
            return;  // 避免向无效地址发送
        }  // 结束条件分支
        size_t len = cache.lookup(q, n, end, now, scratch);  // 根据问题与请求参数查询缓存
        if (len) {  // 非零长度代表有效命中
            ++hits;  // 累计缓存命中次数
            io.client(peer, scratch, len);  // 返回已替换编号和 TTL 的副本
            return;  // 无需占用上游槽位
        }  // 结束条件分支
        if (start(peer, q, n, end, now, false))  // 尝试占用客户端查询名额
            ++forwarded;  // 只统计提交成功的请求
        else {  // 名额不足或 UDP 发送失败
            ++busy;  // 累计未能提交的请求
            answer(peer, q, end, 2);  // 立即回复 SERVFAIL 供客户端重试
        }  // 结束条件分支
    }  // 结束 request 函数
    // 适配器在调用本函数前已核对上游源 IP 和端口。
    void response(uint8_t *p, size_t n, uint32_t now) {  // 处理已由适配器核对来源的上游响应
        if (n < 12 || n > MaxPacket || (p[2] & 0xf8) != 0x80 || u16(p + 4) != 1) return;  // 只接受有一个问题的标准查询响应
        for (auto &s : slots) {  // 按编号定位可能乱序到达的回答
            if (!s.end || s.id != u16(p) || n < s.end || now - s.started >= TimeoutMs ||  // 核对活动状态、编号、包长和时限
                memcmp(p + 12, s.query + 12, s.end - 12))  // 还要精确比对原始问题内容
                continue;  // 不匹配就跳过，不释放其他事务
            if (s.policy)  // 若为内部 IP 探测
                remember(p, n, s.end);  // 提取地址而不向客户端发送
            else {  // 普通客户端查询走回包分支
                put16(p, u16(s.query));  // 恢复客户端最初的 DNS 编号
                if (s.length) cache.store(s.query, s.length, s.end, p, n, now);  // 只有可复用请求才尝试入缓存
                io.client(s.client, p, n);  // 按保存的地址与端口回包
            }  // 结束条件分支
            s.end = 0;  // 完成本次事务并释放槽位
            return;  // 每个回复只交给一个匹配事务
        }  // 结束本层循环
    }  // 结束 response 函数
};  // 结束 Engine 定义
}  // 结束 dns 定义
