# 构建结束后将多个分区合并为可从 0x0 烧录的完整固件。
"""
PlatformIO extra_script — post-build step.

Produces a merged firmware image for flashing at 0x0.
"""

import subprocess  # 运行外部镜像合并工具
import sys  # 获取当前 Python 解释器
import os  # 处理文件和目录路径
Import("env")  # 从 PlatformIO 的 SCons 环境导入构建变量

def merge_firmware(source, target, env):  # 注册为应用镜像生成后的回调
    build_dir   = env.subst("$BUILD_DIR")  # 解析当前板型的构建目录
    project_dir = env.subst("$PROJECT_DIR")  # 定位项目根目录
    env_name    = env["PIOENV"].replace("-", "_")  # 使用环境名区分目标板型和调试版本
    piohome = os.path.join(os.path.expanduser("~"), ".platformio")  # 定位用户目录下的 PlatformIO 工具包

    app_bin    = os.path.join(build_dir, "firmware.bin")  # 指向编译生成的应用程序
    bootloader = os.path.join(build_dir, "bootloader.bin")  # 指向引导加载程序
    partitions = os.path.join(build_dir, "partitions.bin")  # 指向本次构建的分区表
    boot_app0  = os.path.join(  # 拼接初始启动数据文件的路径
        piohome, "packages", "framework-arduinoespressif32",  # 定位 Arduino ESP32 框架安装目录
        "tools", "partitions", "boot_app0.bin"  # 选择框架随附的启动分区数据
    )  # 完成启动数据文件路径
    esptool = os.path.join(piohome, "packages", "tool-esptoolpy", "esptool.py")  # 定位 esptool 的 Python 入口

    # Read version from firmware_version.h
    version = "unknown"  # 无法读取版本时使用占位名
    version_h = os.path.join(project_dir, "include", "firmware_version.h")  # 定位项目版本头文件
    if os.path.exists(version_h):  # 确认文件存在后才读取
        with open(version_h, encoding="utf-8") as f:  # 打开文件并在退出后自动关闭
            for line in f:  # 逐行查找版本宏
                if "FIRMWARE_VERSION" in line:  # 只解析含目标宏名的行
                    import re  # 需要提取版本时加载正则模块
                    m = re.search(r'"([^"]+)"', line)  # 捕获双引号包围的版本文本
                    if m:  # 确认找到完整版本值
                        version = m.group(1)  # 去掉引号后用作输出版本号
                    break  # 处理首个版本宏后停止扫描

    out_dir = os.path.join(project_dir, "dist")  # 将完整镜像集中放入 dist 目录
    os.makedirs(out_dir, exist_ok=True)  # 允许目录已经存在
    merged_out = os.path.join(out_dir, f"dns_filter_{env_name}_v{version}.bin")  # 将板型与版本号写入文件名

    # Chip-specific flash parameters
    mcu = env.subst("$BOARD_MCU").lower()  # 规范化当前开发板的 MCU 标识
    if "esp32s3" in mcu:  # 选择 S3 的烧录布局
        chip, boot_addr, flash_freq, flash_size = "esp32s3", "0x0000", "80m", "8MB"  # S3 引导区从零开始，使用 80 MHz 和 8 MB
    else:  # 处理项目的普通 ESP32 环境
        chip, boot_addr, flash_freq, flash_size = "esp32",   "0x1000", "40m", "4MB"  # 普通版引导区从 0x1000 开始，使用 40 MHz 和 4 MB

    cmd = [  # 按 esptool 的参数顺序构造命令
        sys.executable, esptool,  # 使用当前 Python 环境执行 esptool
        "--chip", chip,  # 指定芯片型号
        "merge_bin",  # 选择二进制合并功能
        "-o", merged_out,  # 指定合并镜像的输出路径
        "--flash_mode", "dio",  # 指定 Flash 双线 I/O 模式
        "--flash_freq", flash_freq,  # 传入对应芯片的 Flash 频率
        "--flash_size", flash_size,  # 传入 Flash 容量
        boot_addr, bootloader,  # 按板型偏移放置引导程序
        "0x8000",  partitions,  # 在 0x8000 写入分区表
        "0xE000",  boot_app0,  # 在 0xE000 放入初始启动数据
        "0x10000", app_bin,  # 应用程序从 0x10000 开始
    ]  # 完成合并命令参数列表

    result = subprocess.run(cmd, capture_output=True, text=True)  # 执行合并并收集标准输出和错误信息
    if result.returncode != 0:  # 非零退出码表示失败
        print(result.stderr)  # 显示工具返回的失败原因
        raise Exception("esptool merge_bin failed — see output above")  # 向构建系统报告失败
    print(f"[merge] Merged binary : {os.path.basename(merged_out)}  (flash at 0x0)")  # 打印完整镜像名和烧录起点

env.AddPostAction("$BUILD_DIR/firmware.bin", merge_firmware)  # 应用程序镜像生成后自动执行合并
