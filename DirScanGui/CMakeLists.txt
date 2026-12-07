# 只描述界面目标本身：project() / find_package() / qt_standard_project_setup()
# 都由顶层 CMakeLists.txt 负责，这里重复会覆盖顶层选项。

qt_add_executable(DirScanGui
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    filetablemodel.cpp
    filetablemodel.h
)

# DirScanCore 的 PUBLIC 包含路径会把 scanworker.h / scantypes.h 带过来，
# 因此 mainwindow.cpp 里的 #include "scanworker.h" 不需要改。
target_link_libraries(DirScanGui PRIVATE Qt${QT_VERSION_MAJOR}::Widgets DirScanCore)

set_target_properties(DirScanGui PROPERTIES
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS DirScanGui
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
