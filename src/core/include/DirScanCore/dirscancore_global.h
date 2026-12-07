#pragma once

#include <QtCore/qglobal.h>

// 构建本库自身时由 CMake 传入 DIRSCANCORE_LIBRARY；
// 使用本库的一方看不到该定义，于是自动落到 Q_DECL_IMPORT。
// 以静态库方式链接时 CMake 会 PUBLIC 传入 DIRSCANCORE_STATIC，宏整体留空
// （MinGW 上静态库若带 dllimport 会直接链接失败）。
#if defined(DIRSCANCORE_STATIC)
#  define DIRSCANCORE_EXPORT
#elif defined(DIRSCANCORE_LIBRARY)
#  define DIRSCANCORE_EXPORT Q_DECL_EXPORT
#else
#  define DIRSCANCORE_EXPORT Q_DECL_IMPORT
#endif
