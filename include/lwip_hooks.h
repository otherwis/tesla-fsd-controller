#pragma once  // 同一编译单元只展开本头文件一次
// 此钩子只接收需要转发的 IPv4 数据包。
// 本机收到的 DNS 请求和本机发起的上游查询均不经过该钩子。
#ifdef WIFI_BRIDGE_ENABLED  // 仅在启用 Wi-Fi 桥接的固件中编译
#include "mod_dns.h"  // 引入 DNS 服务和转发判定接口
#define LWIP_HOOK_IP4_CANFORWARD(p, dest) dnsHookIp4CanForward((p), (dest))  // 将待转发的 IPv4 包和目标地址传给项目的拦截函数
#endif  // 结束条件编译
