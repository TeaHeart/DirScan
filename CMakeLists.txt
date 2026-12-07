cmake_minimum_required(VERSION 3.16)

project(DirScan VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 顶层统一找 Qt：Core 给扫描内核，Widgets 给界面。
# 子目录不再各自 find_package，避免版本/选项重复声明。
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Widgets)

# 自动运行 uic/moc/rcc（.ui 文件会被 uic 生成 ui_*.h）。
# 目录级属性，对下面所有 add_subdirectory 生效。
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

qt_standard_project_setup()

# 依赖方向：src/gui --> src/core --> Qt6::Core
#
# 源码布局约定：
#   src/core/   扫描内核（库），公开头在 include/DirScanCore/，实现放 src/
#   src/gui/    界面（可执行程序），头文件都是内部实现，直接平铺
add_subdirectory(src/core)
add_subdirectory(src/gui)
