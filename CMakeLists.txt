cmake_minimum_required(VERSION 3.16)
project(SimEngine VERSION 0.2.0 LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Layout:
#   src/include/simapi     — 公共协议头（整仓依赖；总线消息为 C++ 结构体）
#   src/apps/simhost       — plugin host executable
#   src/libs/simfw         — plugin manager + EventBus (eventpp)
#   src/libs/simengine     — OMNeT++ embed engine + adapter
#   src/models             — 仿真模型 C++（编进 libsimengine.dll）
#   src/plugins            — loadable MODULE plugins（不含装载清单）
#   src/tests              — 负载/回归测试（VS 解决方案文件夹 Test）
#   config/                — 运行配置（与 bin 同级）：plugins.json + logger.json + ned/ + scenarios/
#   cmake/ doc/ package/ scripts/ third_party/ tools/
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 麒麟用 gnu++17，glibc 的 getaddrinfo、readlink 才能用。
# 可执行文件和插件从自身目录或上一级找 libsim*.so、libopp*.so。
if(UNIX)
    set(CMAKE_CXX_EXTENSIONS ON)
    add_compile_definitions(_DEFAULT_SOURCE)
    set(CMAKE_BUILD_RPATH_USE_ORIGIN TRUE)
    set(CMAKE_INSTALL_RPATH "$ORIGIN;$ORIGIN/..")
    set(CMAKE_BUILD_RPATH "$ORIGIN;$ORIGIN/..")
endif()

# 所有运行产物统一到 <build>/bin；config 与 bin 同级：<build>/config
set(SIMENGINE_BIN_DIR "${CMAKE_BINARY_DIR}/bin")
set(SIMENGINE_CONFIG_DIR "${CMAKE_BINARY_DIR}/config")
file(MAKE_DIRECTORY "${SIMENGINE_BIN_DIR}")
file(MAKE_DIRECTORY "${SIMENGINE_CONFIG_DIR}")

# OMNeT++ Windows SDK in this repo was built with MinGW/clang (GNU ABI).
if(MSVC)
    message(FATAL_ERROR
        "This SimEngine tree links MinGW-built OMNeT++ libraries.\n"
        "Do NOT use the MSVC toolset.\n"
        "Use scripts/generate_vs2022.bat (MinGW clang + VS2022 Makefile project),\n"
        "or: cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-clang-toolchain.cmake ..")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
include(SimEngineHelpers)

if(NOT OMNETPP_ROOT)
    set(_omnet_linux "${CMAKE_SOURCE_DIR}/third_party/omnetpp-6.0.3-linux")
    set(_omnet_plain "${CMAKE_SOURCE_DIR}/third_party/omnetpp-6.0.3")
    if(UNIX AND EXISTS "${_omnet_linux}")
        set(OMNETPP_ROOT "${_omnet_linux}")
    else()
        set(OMNETPP_ROOT "${_omnet_plain}")
    endif()
endif()
set(OMNETPP_ROOT "${OMNETPP_ROOT}" CACHE PATH "Extracted OMNeT++ SDK root")

find_package(OMNeTPP REQUIRED)
find_package(Threads REQUIRED)

# spdlog：源码集成，编译为静态库并仅由 simlogger 私有链接，不暴露给业务模块。
set(SPDLOG_MASTER_PROJECT OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_EXAMPLE_HO OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS_HO OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)
set(SPDLOG_INSTALL OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_PIC ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/spdlog EXCLUDE_FROM_ALL)

# GoogleTest 1.15.2 随仓库放在 third_party/googletest，配置阶段不访问网络。
# 固定这一版。Windows MinGW 与银河麒麟都按工程的 C++17 编译。1.16 及更新版本抬高了语言要求，不能直接替换。
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(gtest_build_tests OFF CACHE BOOL "" FORCE)
set(gtest_build_samples OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/googletest EXCLUDE_FROM_ALL)

# 所有源码树：增删文件夹/文件后下次 cmake --build 必须重新 configure。
foreach(_tree IN ITEMS src/include src/libs src/plugins src/apps src/models src/tests)
    simengine_watch_source_tree(DIR "${CMAKE_SOURCE_DIR}/${_tree}")
endforeach()

add_subdirectory(src/include)
add_subdirectory(src/libs)
add_subdirectory(src/plugins)
add_subdirectory(src/apps)
enable_testing()
add_subdirectory(src/tests)

# 源文件/库/插件/app 增减后，下次 cmake --build 会重配并刷新 VS Makefile 工程。
simengine_sync_vs2022()

install(DIRECTORY config/ned/ DESTINATION config/ned)
install(DIRECTORY config/scenarios/ DESTINATION config/scenarios)
if(EXISTS "${OMNETPP_ROOT}/bin")
    install(DIRECTORY "${OMNETPP_ROOT}/bin/" DESTINATION bin)
endif()
if(EXISTS "${OMNETPP_ROOT}/runtime")
    install(DIRECTORY "${OMNETPP_ROOT}/runtime/" DESTINATION bin)
endif()
install(FILES config/plugins.json config/logger.json config/netbridge.json config/monitor.json config/record.json config/database.json DESTINATION config)
install(FILES config/auth/users.json DESTINATION config/auth)
install(DIRECTORY doc/ DESTINATION share/doc FILES_MATCHING PATTERN "*.md")
