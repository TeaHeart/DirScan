# 扫描内核：只依赖 Qt6::Core，不含任何界面代码。
#
# 目录约定（库的标准布局）：
#   include/DirScanCore/  对外公开头文件，使用方按 <DirScanCore/xxx.h> 引用
#   src/                  私有实现，不导出
#
# 想从静态库改成动态库（DLL）只需把 STATIC 换成 SHARED，
# 导出宏 DIRSCANCORE_EXPORT 会自动在 dllexport/dllimport 之间切换。

# 必须在使用 ${CMAKE_INSTALL_INCLUDEDIR} 之前引入，否则变量为空
include(GNUInstallDirs)

qt_add_library(DirScanCore STATIC
    include/DirScanCore/dirscancore_global.h
    include/DirScanCore/scantypes.h
    include/DirScanCore/scanworker.h
    src/scanworker.cpp
)

# PUBLIC：*构建树*里指向源码的 include/，*安装后*指向 <prefix>/include，
# 两种情形下使用方都写 #include <DirScanCore/scanworker.h>。
target_include_directories(DirScanCore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

# PRIVATE：库自身的实现目录，不传给使用方
target_include_directories(DirScanCore PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# PUBLIC：ScanWorker 的公开接口里有 QObject，使用方也要能找到 Qt Core 的头
target_link_libraries(DirScanCore PUBLIC Qt6::Core)

# 编译本库自身时视为"导出方"
target_compile_definitions(DirScanCore PRIVATE DIRSCANCORE_LIBRARY)

# 静态库时导出宏必须留空，否则 MinGW 会按 dllimport 去找符号
get_target_property(_dirscancore_type DirScanCore TYPE)
if(_dirscancore_type STREQUAL "STATIC_LIBRARY")
    target_compile_definitions(DirScanCore PUBLIC DIRSCANCORE_STATIC)
endif()

# 按库的惯例同时安装产物和公开头，配合 INSTALL_INTERFACE 保持路径一致
install(TARGETS DirScanCore
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/DirScanCore
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
