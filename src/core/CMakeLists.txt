# 扫描内核：只依赖 Qt6::Core，不含任何界面代码。
#
# 想从静态库改成动态库（DLL）只需把 STATIC 换成 SHARED，
# 导出宏 DIRSCANCORE_EXPORT 会自动在 dllexport/dllimport 之间切换。
qt_add_library(DirScanCore STATIC
    dirscancore_global.h
    scantypes.h
    scanworker.cpp
    scanworker.h
)

# PUBLIC：使用方（DirScanGui）无需自己加 -I，直接 #include "scanworker.h" 即可
target_include_directories(DirScanCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# PUBLIC：ScanWorker 的公开接口里有 QObject，使用方也要能找到 Qt Core 的头
target_link_libraries(DirScanCore PUBLIC Qt6::Core)

# 编译本库自身时视为"导出方"
target_compile_definitions(DirScanCore PRIVATE DIRSCANCORE_LIBRARY)

# 静态库时导出宏必须留空，否则 MinGW 会按 dllimport 去找符号
get_target_property(_dirscancore_type DirScanCore TYPE)
if(_dirscancore_type STREQUAL "STATIC_LIBRARY")
    target_compile_definitions(DirScanCore PUBLIC DIRSCANCORE_STATIC)
endif()
