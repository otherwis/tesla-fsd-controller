cmake_minimum_required(VERSION 3.16.0)  # 要求 CMake 版本至少为 3.16
set(ENV{PYTHONUTF8} "1")  # 让 ESP-IDF 的 Python 配置工具按 UTF-8 读取中文注释
include($ENV{IDF_PATH}/tools/cmake/project.cmake)  # 从 IDF_PATH 导入 ESP-IDF 项目构建规则
project(esp32-dns-filter)  # 设置项目名称以标识生成的固件
