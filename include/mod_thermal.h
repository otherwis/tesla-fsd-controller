#pragma once  // 同一编译单元只展开本头文件一次
// 芯片温度监测与过热保护
// 每五秒采样一次，用指数移动平均值抑制读数波动。
// 根据温控级别调整无线负载，高温时暂停上游连接。
// 移植自 pudge9527/tesla-fsd-wifi-controller。

#ifdef WIFI_BRIDGE_ENABLED  // 仅在启用 Wi-Fi 桥接的固件中编译

#include <Arduino.h>  // Arduino 核心类型、串口和计时函数
#include <cmath>  // 检查温度读数是否为有限值
#include "esp_log.h"  // 控制传感器的日志级别

// 使用 Arduino ESP32 框架提供的温度读取函数。
extern "C" float temperatureRead();  // 声明 Arduino 框架提供的芯片温度读取接口

enum class ThermalLevel : uint8_t {  // 用一个字节表示温控级别
    Normal = 0,  // 正常工作
    Warning,  // 温度偏高，提示用户
    Throttled,  // 降低无线负载
    Protect,  // 暂停上游连接以降温
};  // 结束 ThermalLevel 枚举

struct ThermalStatus {  // 聚合温度读数和状态机数据
    float currentC = NAN;  // 最近一次有效温度，初始为未测量
    float averageC = NAN;  // 平滑后的摄氏温度
    uint32_t lastSampleMillis = 0;  // 记录上次采样的开机毫秒数
    ThermalLevel level = ThermalLevel::Normal;  // 启动时先采用正常模式
};  // 结束 ThermalStatus 定义

static ThermalStatus gThermalStatus;  // 供主循环和网页共享的温控状态

static constexpr uint32_t THERMAL_SAMPLE_MS = 5000;  // 采样间隔为 5 秒
// 升温与降温采用不同阈值。
// 例如达到 88 摄氏度时进入保护，降到 78 摄氏度才退出。
// 这种迟滞可以减少临界温度附近的频繁切换。
static constexpr float CHIP_TEMP_WARN_C = 70.0f;  // 达到 70 摄氏度进入预警
static constexpr float CHIP_TEMP_THROTTLE_C = 82.0f;  // 达到 82 摄氏度触发节流
static constexpr float CHIP_TEMP_PROTECT_C = 88.0f;  // 达到 88 摄氏度进入保护
static constexpr float CHIP_TEMP_WARN_CLEAR_C = 65.0f;  // 降至 65 摄氏度解除预警
static constexpr float CHIP_TEMP_THROTTLE_CLEAR_C = 78.0f;  // 降至 78 摄氏度退出节流
static constexpr float CHIP_TEMP_PROTECT_CLEAR_C = 78.0f;  // 降至 78 摄氏度才允许退出过热保护
static constexpr float CHIP_TEMP_EMA_ALPHA = 0.25f;  // 每次新样本占平滑值的四分之一

static inline const char* thermalStatusText() {  // 为管理接口生成温控状态文本
    switch (gThermalStatus.level) {  // 按当前生效级别选择描述
        case ThermalLevel::Warning:   return "温度偏高";  // 提示温度已达到预警线
        case ThermalLevel::Throttled: return "高温节流";  // 提示正在降低负载
        case ThermalLevel::Protect:   return "过热保护中";  // 提示已进入保护模式
        case ThermalLevel::Normal:  // 正常级别复用默认文本
        default:                      return "正常";  // 未匹配的级别也返回正常
    }  // 结束状态分支选择
}  // 结束 thermalStatusText 函数

static inline bool thermalProtectActive() {  // 判断是否应暂停上游联网
    return gThermalStatus.level == ThermalLevel::Protect;  // 仅最高保护级别返回真
}  // 结束 thermalProtectActive 函数

static inline bool thermalThrottleActive() {  // 判断是否需切换无线省电模式
    return gThermalStatus.level == ThermalLevel::Throttled ||  // 节流级别需要降低功耗
           gThermalStatus.level == ThermalLevel::Protect;  // 保护级别也保持省电
}  // 结束 thermalThrottleActive 函数

static inline void thermalUpdateLevel() {  // 根据平均温度更新状态机
    if (!std::isfinite(gThermalStatus.averageC)) {  // 还没有可用的平滑温度时
        gThermalStatus.level = ThermalLevel::Normal;  // 保持默认正常级别
        return;  // 跳过阈值比较
    }  // 结束条件分支

    ThermalLevel prev = gThermalStatus.level;  // 保存变化前的级别
    ThermalLevel next = prev;  // 未跨越阈值就保持当前级别
    float avg = gThermalStatus.averageC;  // 用平滑温度抑制瞬时波动

    switch (prev) {  // 根据旧状态选用不同的恢复阈值
        case ThermalLevel::Protect:  // 处理最高保护级别
            if (avg <= CHIP_TEMP_PROTECT_CLEAR_C) {  // 必须冷却到解除线才能退出保护
                if (avg >= CHIP_TEMP_THROTTLE_C)      next = ThermalLevel::Throttled;  // 预留退出保护后仍需节流的情况，当前阈值下不会进入
                else if (avg >= CHIP_TEMP_WARN_C)     next = ThermalLevel::Warning;  // 若仍在预警区则降到预警
                else                                  next = ThermalLevel::Normal;  // 充分降温后恢复正常
            }  // 结束条件分支
            break;  // 结束保护状态判断
        case ThermalLevel::Throttled:  // 处理正在节流的状态
            if (avg >= CHIP_TEMP_PROTECT_C)           next = ThermalLevel::Protect;  // 温度继续升高时升级为保护
            else if (avg <= CHIP_TEMP_THROTTLE_CLEAR_C)  // 冷却到节流解除线时
                next = avg >= CHIP_TEMP_WARN_C ? ThermalLevel::Warning : ThermalLevel::Normal;  // 依据预警线决定转入预警还是正常
            break;  // 结束节流判断
        case ThermalLevel::Warning:  // 处理已有预警的情况
            if (avg >= CHIP_TEMP_PROTECT_C)           next = ThermalLevel::Protect;  // 温度骤升时直接进入保护
            else if (avg >= CHIP_TEMP_THROTTLE_C)     next = ThermalLevel::Throttled;  // 达到节流线则开始降负载
            else if (avg <= CHIP_TEMP_WARN_CLEAR_C)   next = ThermalLevel::Normal;  // 降至解除线才恢复正常
            break;  // 结束预警判断
        case ThermalLevel::Normal:  // 从正常状态判断是否升温
        default:  // 未知状态也按正常状态处理
            if (avg >= CHIP_TEMP_PROTECT_C)           next = ThermalLevel::Protect;  // 优先检查最高温度阈值
            else if (avg >= CHIP_TEMP_THROTTLE_C)     next = ThermalLevel::Throttled;  // 其次判断是否要节流
            else if (avg >= CHIP_TEMP_WARN_C)         next = ThermalLevel::Warning;  // 最后检查是否达到预警温度
            break;  // 本轮级别判断完成
    }  // 结束状态分支选择

    gThermalStatus.level = next;  // 统一提交新级别
}  // 结束 thermalUpdateLevel 函数

static inline void serviceThermalStatus() {  // 主循环定期调用的温度维护入口
    // 温度读取函数每次采样都会重新配置传感器驱动。
    // 驱动配置会产生日志，持续输出会干扰串口调试。
    // 这里只调整一次日志级别，保留警告和错误。
    static bool tsensLogSuppressed = false;  // 静态标记保证日志配置只设置一次
    if (!tsensLogSuppressed) {  // 首次调用时调整传感器日志
        esp_log_level_set("tsens", ESP_LOG_WARN);  // 仅保留温度驱动的警告和错误
        tsensLogSuppressed = true;  // 后续采样无需重复设置
    }  // 结束条件分支

    uint32_t now = millis();  // 读取当前开机毫秒数
    if (gThermalStatus.lastSampleMillis != 0 && now - gThermalStatus.lastSampleMillis < THERMAL_SAMPLE_MS) {  // 已有采样记录且距上次不足五秒
        return;  // 本次主循环无需读取传感器
    }  // 结束条件分支
    gThermalStatus.lastSampleMillis = now;  // 记录采样尝试时间，避免异常时频繁读取

    float currentC = temperatureRead();  // 获取芯片内部摄氏温度
    if (!std::isfinite(currentC) || currentC < -40.0f || currentC > 125.0f) {  // 排除非有限数值和超出检查范围的异常值
        return;  // 异常读数不覆盖上次有效结果
    }  // 结束条件分支

    gThermalStatus.currentC = currentC;  // 更新最近一次有效读数
    if (std::isfinite(gThermalStatus.averageC)) {  // 已经存在可用的历史平均值
        gThermalStatus.averageC =  // 按指数移动平均公式合并样本
            (gThermalStatus.averageC * (1.0f - CHIP_TEMP_EMA_ALPHA)) +  // 保留历史平均值的四分之三
            (currentC * CHIP_TEMP_EMA_ALPHA);  // 叠加最新样本的四分之一
    } else {  // 第一个样本没有可参考的历史值
        gThermalStatus.averageC = currentC;  // 直接用本次读数初始化平均温度
    }  // 结束备选分支

    thermalUpdateLevel();  // 根据新的平均温度推进温控状态机
}  // 结束 serviceThermalStatus 函数

#endif  // 结束条件编译 WIFI_BRIDGE_ENABLED
