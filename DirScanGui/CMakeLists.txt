cmake_minimum_required(VERSION 3.16)

project(DirScanGui VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets)

# 自动运行 uic/moc/rcc（.ui 文件会被 uic 生成 ui_*.h）
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

qt_standard_project_setup()

qt_add_executable(DirScanGui
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    filetablemodel.cpp
    filetablemodel.h
    scanworker.cpp
    scanworker.h
    scantypes.h
)

target_link_libraries(DirScanGui PRIVATE Qt${QT_VERSION_MAJOR}::Widgets)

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
