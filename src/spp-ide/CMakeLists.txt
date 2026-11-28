cmake_minimum_required(VERSION 3.16)
project(spp_ide VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)

if(NOT WIN32)
    find_package(Threads REQUIRED)
endif()

set(SPP_IDE_SOURCES
    src/main.cpp
    src/sys/sys_core.c
    src/gui/SppHighlighter.cpp
    src/gui/CodeEditor.cpp
    src/gui/MainWindow.cpp
)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/SPP.png")
    list(APPEND SPP_IDE_SOURCES resources.qrc)
endif()

add_executable(spp_ide ${SPP_IDE_SOURCES})

target_include_directories(spp_ide PRIVATE src)

target_link_libraries(spp_ide PRIVATE Qt${QT_VERSION_MAJOR}::Widgets)

if(NOT WIN32)
    target_link_libraries(spp_ide PRIVATE Threads::Threads)
endif()

if(WIN32)
    set_target_properties(spp_ide PROPERTIES WIN32_EXECUTABLE TRUE)
endif()