# simlogger — SimEngine 统一日志库（SimLogger API + 私有 spdlog 后端）
#
# 公共头文件不含 spdlog。模型、插件、其它库只能 #include "simlogger/SimLogger.h"。
# 目标名必须叫 logger：VS Makefile 工程按目录名执行 ninja --target logger。

# 源文件增删时让 CMake 重新配置，避免漏编新 cpp
simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# 自动收集 include/ 与 src/ 下的头文件和源文件（RECURSE 含 sinks/）
simengine_glob_sources(SIMLOGGER_SOURCES
    DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    RECURSE
)

# 动态库目标名 = 目录名 logger，VS 的 -Target logger 才能命中
add_library(logger SHARED ${SIMLOGGER_SOURCES})
# 兼容旧 CMake 写法 target_link_libraries(... simlogger)
add_library(simlogger ALIAS logger)
# 编译本 DLL 时定义 SIMLOGGER_BUILD，Export.h 才会走 dllexport
target_compile_definitions(logger PRIVATE SIMLOGGER_BUILD)

# PUBLIC include：宿主/插件 #include "simlogger/SimLogger.h" 能找到
# PRIVATE src：PathUtil.h 等内部头不对外
target_include_directories(logger
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

# PUBLIC Threads：使用本库的目标也需要 pthread/Win32 threads
# PRIVATE spdlog：静态链进 logger.dll，业务模块编译时看不到 spdlog 头路径
target_link_libraries(logger
    PUBLIC
        Threads::Threads
    PRIVATE
        spdlog::spdlog
)

# MinGW 下补上必要的系统库链接（与其它 libs 一致）
simengine_mingw_link(logger)
# 工程统一的字符集和调试标志。语言标准由根目录 CMAKE_CXX_STANDARD 决定。
simengine_apply_flags(logger)
# Debug 下生成 pdb，方便 VS 调试
simengine_debug_pdb(logger)

# OUTPUT_NAME logger → Windows 上得到 liblogger.dll（与 simfw/simengine 相同前缀规则）
# 三类输出目录都指到统一 bin，运行时 DLL 与 SimHost.exe 在一起
set_target_properties(logger PROPERTIES
    OUTPUT_NAME "logger"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

# 安装运行时 DLL（Windows RUNTIME）和 Unix 上的 .so（LIBRARY）
install(TARGETS logger
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)

# 对外头文件安装到 include/simlogger/，客户包可以按同样路径包含
install(DIRECTORY include/simlogger DESTINATION include)
