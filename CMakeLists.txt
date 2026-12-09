cmake_minimum_required(VERSION 3.20)
project(tef668x_radio_hal LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(TEF668X_BUILD_TESTS "Build host unit tests (downloads googletest)" ON)

add_library(tef668x STATIC
    src/commands.cpp
    src/elf_patch.cpp
    src/file_patch.cpp
    src/radio_control.cpp
    src/radio_core.cpp
    src/rds.cpp
    src/transport.cpp
    src/tuner.cpp
)
target_include_directories(tef668x PUBLIC include)
target_compile_options(tef668x PRIVATE -Wall -Wextra -Werror)

# Bench tool. Argument parsing is a separate library so the host tests cover it.
add_library(tefctl_cli STATIC tools/cli.cpp)
target_include_directories(tefctl_cli PUBLIC tools)
target_link_libraries(tefctl_cli PUBLIC tef668x)
target_compile_options(tefctl_cli PRIVATE -Wall -Wextra -Werror)
add_executable(tefctl tools/tefctl.cpp)
target_link_libraries(tefctl PRIVATE tefctl_cli)
target_compile_options(tefctl PRIVATE -Wall -Wextra -Werror)

if(TEF668X_BUILD_TESTS AND NOT ANDROID)
    include(FetchContent)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
        URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(googletest)
    enable_testing()
    add_executable(tef668x_tests
        tests/cli_test.cpp
        tests/elf_patch_test.cpp
        tests/file_patch_test.cpp
        tests/radio_core_test.cpp
        tests/rds_test.cpp
        tests/transport_test.cpp
        tests/tuner_test.cpp
    )
    target_link_libraries(tef668x_tests PRIVATE tefctl_cli GTest::gtest_main)
    target_compile_options(tef668x_tests PRIVATE -Wall -Wextra)
    include(GoogleTest)
    gtest_discover_tests(tef668x_tests)
endif()
