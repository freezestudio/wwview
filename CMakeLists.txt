cmake_minimum_required(VERSION 3.24)
project(wwview VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(WW_BUILD_TESTS "Build wwview unit tests" ON)
option(WW_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

# 源文件统一使用 UTF-8（含中文字符串/注释）。MSVC 默认按系统代码页解析，
# 在中文 Windows 上会把 UTF-8 字节错误解码并截断字符串字面量。
if(MSVC)
    add_compile_options(/utf-8)
endif()

# 严格 C17（CMAKE_C_EXTENSIONS OFF）下 glibc 默认不暴露 fileno/fsync 等
# POSIX 接口（labelme/ROI JSON 原子落盘需要它们）。
if(NOT WIN32)
    set(WW_POSIX_DEFINITIONS _POSIX_C_SOURCE=200809L)
endif()

if(WW_ENABLE_SANITIZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    else()
        message(WARNING "WW_ENABLE_SANITIZERS is only supported with Clang/GNU C compilers")
    endif()
endif()

if(APPLE)
    list(APPEND CMAKE_PREFIX_PATH
        /opt/homebrew/opt/sdl3
        /opt/homebrew/opt/libtiff
        /opt/homebrew
        /usr/local
    )
endif()

find_package(SDL3 CONFIG REQUIRED)
find_package(TIFF REQUIRED)

add_library(wwcore STATIC
    src/core/annotations.c
    src/core/cache.c
    src/core/error.c
    src/core/image.c
    src/core/lut.c
    src/core/roi.c
    src/core/view.c
    src/core/window.c
    src/io/dicom_reader.c
    src/io/labelme.c
    src/io/roi_json.c
    src/io/series.c
    src/io/tiff_loader.c
    src/render/cpu_renderer.c
    third_party/cjson/cJSON.c
)
target_include_directories(wwcore PUBLIC include PRIVATE third_party/cjson)
target_compile_definitions(wwcore PRIVATE CJSON_NESTING_LIMIT=64)
if(WW_POSIX_DEFINITIONS)
    target_compile_definitions(wwcore PRIVATE ${WW_POSIX_DEFINITIONS})
endif()
target_link_libraries(wwcore PUBLIC SDL3::SDL3 TIFF::TIFF)
if(UNIX)
    target_link_libraries(wwcore PUBLIC m)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(wwcore PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(wwview
    src/main.c
    src/ui/app.c
    src/ui/file_dialog.c
    src/ui/font.c
    src/ui/input.c
    src/ui/nuklear_ui.c
    src/ui/overlay.c
)
target_include_directories(wwview PRIVATE third_party/stb third_party/nuklear)
target_link_libraries(wwview PRIVATE wwcore)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(wwview PRIVATE -Wall -Wextra -Wpedantic)
    # Nuklear 是第三方单头库，抑制其自身告警；GCC/Clang 的选项名不同。
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        set_source_files_properties(src/ui/nuklear_ui.c PROPERTIES
            COMPILE_OPTIONS "-Wno-unused-but-set-variable;-Wno-maybe-uninitialized")
    else()
        set_source_files_properties(src/ui/nuklear_ui.c PROPERTIES
            COMPILE_OPTIONS "-Wno-unused-but-set-variable;-Wno-null-pointer-subtraction")
    endif()
endif()

install(TARGETS wwview
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(TARGETS wwcore
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(WW_BUILD_TESTS)
    enable_testing()
    foreach(test_name annotations cache dicom image labelme window lut roi roi_io view tiff)
        add_executable(test_${test_name} tests/test_${test_name}.c)
        target_link_libraries(test_${test_name} PRIVATE wwcore)
        target_compile_definitions(test_${test_name} PRIVATE
            WW_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}")
        if(WW_POSIX_DEFINITIONS)
            target_compile_definitions(test_${test_name} PRIVATE
                ${WW_POSIX_DEFINITIONS})
        endif()
        if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(test_${test_name} PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME ${test_name} COMMAND test_${test_name})
    endforeach()
    target_compile_definitions(test_dicom PRIVATE
        WW_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
endif()
