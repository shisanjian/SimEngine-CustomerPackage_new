# simdb — 达梦 DM8 ODBC 访问库。同一份源码在 Windows 和 Linux 上编译。
# 公共头文件在 include/simdb，插件只需要 Database.h 和 Crud.h。
# src 下的连接池、ODBC 和 JSON 解析不装给插件。
# Windows 链 odbc32、advapi32（读驱动注册表）。Linux 用系统的 unixODBC。

# 单独打开本目录时也能配出库和三个连库测试。嵌进 SimEngine 时走下面的公共目标。
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(simdb VERSION 1.0.0 LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    set(SIMDB_STANDALONE TRUE)
endif()

if(NOT TARGET Threads::Threads)
    find_package(Threads REQUIRED)
endif()
if(NOT SIMENGINE_BIN_DIR)
    set(SIMENGINE_BIN_DIR "${CMAKE_BINARY_DIR}/bin")
endif()

if(COMMAND simengine_watch_source_tree)
    simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

set(SIMDB_SOURCES
    src/Database.cpp
    src/ConnectionPool.cpp
    src/OdbcConnection.cpp
    src/DatabaseConfig.cpp
    src/ConfigJson.cpp
)

add_library(simdb SHARED ${SIMDB_SOURCES})
# SIMDB_BUILD 让 Export.h 把公共类标成导出。插件工程不要定义它。
target_compile_definitions(simdb PRIVATE SIMDB_BUILD)
target_include_directories(simdb
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(simdb PUBLIC Threads::Threads)
if(WIN32)
    target_link_libraries(simdb PRIVATE odbc32 advapi32)
else()
    find_package(ODBC REQUIRED)
    target_link_libraries(simdb PRIVATE ODBC::ODBC)
    set_target_properties(simdb PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES
    )
endif()

if(COMMAND simengine_mingw_link)
    simengine_mingw_link(simdb)
    simengine_apply_flags(simdb)
    simengine_debug_pdb(simdb)
endif()

set_target_properties(simdb PROPERTIES
    OUTPUT_NAME "simdb"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

# 这三个测试会连本机达梦，所以只在单独编译 simdb 时生成，不进 SimEngine 的默认构建。
if(SIMDB_STANDALONE)
    add_executable(test_simdb "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_simdb/main.cpp")
    target_link_libraries(test_simdb PRIVATE simdb)
    set_target_properties(test_simdb PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        BUILD_RPATH "$ORIGIN"
    )
    add_executable(test_simdb_faults "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_simdb_faults/main.cpp")
    target_link_libraries(test_simdb_faults PRIVATE simdb)
    set_target_properties(test_simdb_faults PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        BUILD_RPATH "$ORIGIN"
    )
    add_executable(test_simdb_crud "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/test_simdb_crud/main.cpp")
    target_link_libraries(test_simdb_crud PRIVATE simdb)
    set_target_properties(test_simdb_crud PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        BUILD_RPATH "$ORIGIN"
    )
endif()

install(TARGETS simdb
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
install(DIRECTORY include/simdb DESTINATION include)
