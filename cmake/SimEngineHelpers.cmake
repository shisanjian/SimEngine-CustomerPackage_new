# Shared helpers for SimEngine targets (included from root CMakeLists.txt).

function(simengine_apply_flags target_name)
    if(MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target_name} PRIVATE
            -finput-charset=UTF-8
            -fexec-charset=UTF-8
        )
    endif()
endfunction()

# 每个我们链接的模块占 16MB，从 0x20000000 往上排。
# 预编译的 libstdc++/libgcc/libopp 由 RebasePrebuiltDlls.cmake 排在 0x10000000 一带。
# 两边关掉 ASLR 后，跨 DLL 的 32 位伪重定位距离才稳定落在 2GB 以内。
set(_simengine_image_base 536870912) # 0x20000000
set_property(GLOBAL PROPERTY SIMENGINE_NEXT_IMAGE_BASE ${_simengine_image_base})

function(simengine_format_hex out_var value)
    set(digits "0123456789abcdef")
    set(hex "")
    set(v "${value}")
    if(v EQUAL 0)
        set(${out_var} "0" PARENT_SCOPE)
        return()
    endif()
    while(v GREATER 0)
        math(EXPR d "${v} % 16")
        string(SUBSTRING "${digits}" ${d} 1 digit)
        set(hex "${digit}${hex}")
        math(EXPR v "${v} / 16")
    endwhile()
    set(${out_var} "${hex}" PARENT_SCOPE)
endfunction()

function(simengine_mingw_link target_name)
    # 固定镜像基址和 lld 只用于 Windows MinGW。麒麟用系统链接器。
    if(WIN32 AND (MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU"))
        get_property(_base GLOBAL PROPERTY SIMENGINE_NEXT_IMAGE_BASE)
        if(NOT _base)
            set(_base 536870912)
        endif()
        math(EXPR _next "${_base} + 16777216") # 16 MiB，大于当前最大的 liblogger
        set_property(GLOBAL PROPERTY SIMENGINE_NEXT_IMAGE_BASE ${_next})
        simengine_format_hex(_base_hex ${_base})
        target_link_options(${target_name} PRIVATE
            "-fuse-ld=lld"
            "-Wl,--disable-high-entropy-va"
            "-Wl,--disable-dynamicbase"
            "-Wl,--image-base,0x${_base_hex}"
        )
        target_link_libraries(${target_name} PRIVATE stdc++)
    endif()
endfunction()

# Debug: emit CodeView + PDB so VS2022 Windows Local Debugger can hit
# breakpoints in plugins (DWARF alone cannot). Requires -g AND -gcodeview,
# plus lld --pdb= next to the output binary.
function(simengine_debug_pdb target_name)
    if(NOT WIN32)
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            target_compile_options(${target_name} PRIVATE -g -O0 -fno-omit-frame-pointer)
        endif()
        return()
    endif()
    if(NOT (MINGW OR CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU"))
        return()
    endif()
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        return()
    endif()
    target_compile_options(${target_name} PRIVATE
        -g
        -gcodeview
        -O0
        -fno-omit-frame-pointer
        # clang 默认不把 libstdc++ 的 std::string 成员写进 PDB，VS 悬停只能看到 {...}。
        -fstandalone-debug
    )
    # PDB beside the .exe/.dll (plugins/ for MODULE outputs)
    target_link_options(${target_name} PRIVATE
        "LINKER:--pdb=$<TARGET_FILE_DIR:${target_name}>/$<TARGET_FILE_BASE_NAME:${target_name}>.pdb"
    )
endfunction()

# ---------------------------------------------------------------------------
# 扫描目录下的源码/头文件（CONFIGURE_DEPENDS：增删文件后下次构建会重新 cmake）
# 用法：
#   simengine_glob_sources(MY_SRCS
#     DIRS "${CMAKE_CURRENT_SOURCE_DIR}/src"
#     RECURSE
#     EXCLUDE_REGEX ".*/opp_common/.*"
#   )
# 收集：*.cpp *.cc *.cxx *.c *.h *.hpp *.hh
# ---------------------------------------------------------------------------
function(simengine_glob_sources out_var)
    cmake_parse_arguments(ARG "RECURSE;ALLOW_EMPTY" "" "DIRS;EXCLUDE_REGEX" ${ARGN})
    if(NOT ARG_DIRS)
        message(FATAL_ERROR "simengine_glob_sources: DIRS is required")
    endif()

    if(ARG_RECURSE)
        set(_glob_mode GLOB_RECURSE)
    else()
        set(_glob_mode GLOB)
    endif()

    set(_files)
    foreach(_dir IN LISTS ARG_DIRS)
        file(${_glob_mode} _chunk CONFIGURE_DEPENDS
            "${_dir}/*.cpp"
            "${_dir}/*.cc"
            "${_dir}/*.cxx"
            "${_dir}/*.c"
            "${_dir}/*.h"
            "${_dir}/*.hpp"
            "${_dir}/*.hh"
        )
        list(APPEND _files ${_chunk})
    endforeach()

    foreach(_re IN LISTS ARG_EXCLUDE_REGEX)
        list(FILTER _files EXCLUDE REGEX "${_re}")
    endforeach()

    if(NOT _files)
        if(ARG_ALLOW_EMPTY)
            set(${out_var} "" PARENT_SCOPE)
            return()
        endif()
        message(FATAL_ERROR "simengine_glob_sources: no sources under ${ARG_DIRS}")
    endif()
    list(SORT _files)
    set(${out_var} "${_files}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# 注册一个插件 MODULE
# 用法（在 src/plugins/CMakeLists.txt 中显式填写插件名）：
#   simengine_add_plugin(MyPlugin)                          # 读 MyPlugin/ 下源码
#   simengine_add_plugin(SampleEchoPlugin DIR sample_echo_plugin)
#   simengine_add_plugin(SimEnginePlugin
#     DIR sim_engine_plugin
#     LINK_LIBS simfw simengine simapi
#     DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
#   )
# 源文件默认递归 GLOB 自 DIR：*.cpp/*.cc/*.c/*.h/*.hpp
# ---------------------------------------------------------------------------
function(simengine_add_plugin plugin_name)
    cmake_parse_arguments(ARG "" "DIR" "LINK_LIBS;DEFINES" ${ARGN})

    if(NOT ARG_DIR)
        set(ARG_DIR "${plugin_name}")
    endif()
    if(NOT ARG_LINK_LIBS)
        set(ARG_LINK_LIBS simfw simapi)
    endif()

    if(IS_ABSOLUTE "${ARG_DIR}")
        set(_plugin_dir "${ARG_DIR}")
    else()
        set(_plugin_dir "${CMAKE_CURRENT_SOURCE_DIR}/${ARG_DIR}")
    endif()
    if(NOT IS_DIRECTORY "${_plugin_dir}")
        message(WARNING "Plugin '${plugin_name}': directory not found, skip: ${_plugin_dir}")
        return()
    endif()

    simengine_glob_sources(_plugin_files
        DIRS "${_plugin_dir}"
        RECURSE
        ALLOW_EMPTY
    )
    set(_plugin_srcs)
    foreach(_f IN LISTS _plugin_files)
        if(_f MATCHES "\\.(cpp|cc|cxx|c)$")
            list(APPEND _plugin_srcs "${_f}")
        endif()
    endforeach()
    if(NOT _plugin_srcs)
        message(WARNING "Plugin '${plugin_name}': no sources under ${_plugin_dir}, skip")
        return()
    endif()
    if(TARGET "${plugin_name}")
        message(FATAL_ERROR "Plugin target already exists: ${plugin_name}")
    endif()
    add_library(${plugin_name} MODULE ${_plugin_files})
    target_include_directories(${plugin_name} PRIVATE "${_plugin_dir}")
    target_link_libraries(${plugin_name} PRIVATE ${ARG_LINK_LIBS})
    if(ARG_DEFINES)
        target_compile_definitions(${plugin_name} PRIVATE ${ARG_DEFINES})
    endif()
    simengine_mingw_link(${plugin_name})
    simengine_apply_flags(${plugin_name})
    simengine_debug_pdb(${plugin_name})
    set_target_properties(${plugin_name} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "${plugin_name}"
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}/plugins"
        LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}/plugins"
    )

    set_property(GLOBAL APPEND PROPERTY SIMENGINE_PLUGIN_TARGETS ${plugin_name})
    # 供 VS 工程脚本等读取：NAME -> 相对目录
    set_property(GLOBAL APPEND PROPERTY SIMENGINE_PLUGIN_DIRS "${plugin_name}|${ARG_DIR}")
    message(STATUS "Plugin: ${plugin_name} <= ${ARG_DIR}/")
endfunction()

# ---------------------------------------------------------------------------
# 注册一个 src/libs 下的 SHARED 库（无独立 CMakeLists 时由 src/libs/CMakeLists.txt 调用）
# 用法：
#   simengine_add_shared_lib(mylib)                 # 读 mylib/ 下源码，链 simfw;simapi
#   simengine_add_shared_lib(mylib LINK_LIBS simfw simengine simapi)
# ---------------------------------------------------------------------------
function(simengine_add_shared_lib lib_name)
    cmake_parse_arguments(ARG "" "DIR" "LINK_LIBS;DEFINES;EXCLUDE_REGEX" ${ARGN})

    if(NOT ARG_DIR)
        set(ARG_DIR "${lib_name}")
    endif()
    if(NOT ARG_LINK_LIBS)
        set(ARG_LINK_LIBS simfw simapi)
    endif()

    if(IS_ABSOLUTE "${ARG_DIR}")
        set(_lib_dir "${ARG_DIR}")
    else()
        set(_lib_dir "${CMAKE_CURRENT_SOURCE_DIR}/${ARG_DIR}")
    endif()
    if(NOT IS_DIRECTORY "${_lib_dir}")
        message(FATAL_ERROR "Lib '${lib_name}': directory not found: ${_lib_dir}")
    endif()

    if(ARG_EXCLUDE_REGEX)
        simengine_glob_sources(_lib_files
            DIRS "${_lib_dir}"
            RECURSE
            EXCLUDE_REGEX ${ARG_EXCLUDE_REGEX}
        )
    else()
        simengine_glob_sources(_lib_files
            DIRS "${_lib_dir}"
            RECURSE
        )
    endif()

    set(_lib_srcs)
    foreach(_f IN LISTS _lib_files)
        if(_f MATCHES "\\.(cpp|cc|cxx|c)$")
            list(APPEND _lib_srcs "${_f}")
        endif()
    endforeach()
    if(NOT _lib_srcs)
        message(FATAL_ERROR "Lib '${lib_name}': no sources under ${_lib_dir}")
    endif()
    if(TARGET "${lib_name}")
        message(FATAL_ERROR "Lib target already exists: ${lib_name}")
    endif()

    add_library(${lib_name} SHARED ${_lib_files})
    string(TOUPPER "${lib_name}" _lib_upper)
    target_compile_definitions(${lib_name} PRIVATE ${_lib_upper}_BUILD)
    if(ARG_DEFINES)
        target_compile_definitions(${lib_name} PRIVATE ${ARG_DEFINES})
    endif()
    target_include_directories(${lib_name} PUBLIC "${_lib_dir}")
    if(IS_DIRECTORY "${_lib_dir}/include")
        target_include_directories(${lib_name} PUBLIC "${_lib_dir}/include")
    endif()
    target_link_libraries(${lib_name} PUBLIC ${ARG_LINK_LIBS})
    simengine_mingw_link(${lib_name})
    simengine_apply_flags(${lib_name})
    simengine_debug_pdb(${lib_name})
    set_target_properties(${lib_name} PROPERTIES
        OUTPUT_NAME "${lib_name}"
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    )
    install(TARGETS ${lib_name}
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION bin
    )
    set_property(GLOBAL APPEND PROPERTY SIMENGINE_LIB_TARGETS ${lib_name})
    message(STATUS "Lib: ${lib_name} <= ${_lib_dir}/")
endfunction()

# 让增删子目录/源文件时 cmake --build 一定会重新 configure。
# Windows 上只 GLOB 一层子目录经常发现不了「删掉整个文件夹」；把目录路径挂到
# CMAKE_CONFIGURE_DEPENDS：路径消失或目录时间戳变化都会重配。
function(simengine_watch_source_tree)
    cmake_parse_arguments(ARG "" "DIR" "" ${ARGN})
    if(NOT ARG_DIR)
        set(ARG_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    if(NOT IS_DIRECTORY "${ARG_DIR}")
        return()
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ARG_DIR}")
    file(GLOB _watch_dirs LIST_DIRECTORIES true CONFIGURE_DEPENDS "${ARG_DIR}/*")
    foreach(_d IN LISTS _watch_dirs)
        if(IS_DIRECTORY "${_d}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_d}")
        endif()
    endforeach()
    # 文件增删：只登记 glob，不要把每个 .cpp 挂到 CMAKE_CONFIGURE_DEPENDS（否则改一行就整库重配）。
    file(GLOB_RECURSE _watch_files CONFIGURE_DEPENDS
        "${ARG_DIR}/*.c"
        "${ARG_DIR}/*.cc"
        "${ARG_DIR}/*.cpp"
        "${ARG_DIR}/*.cxx"
        "${ARG_DIR}/*.h"
        "${ARG_DIR}/*.hpp"
        "${ARG_DIR}/*.hh"
        "${ARG_DIR}/*/CMakeLists.txt"
        "${ARG_DIR}/CMakeLists.txt"
    )
    file(GLOB_RECURSE _watch_all LIST_DIRECTORIES true CONFIGURE_DEPENDS "${ARG_DIR}/*")
endfunction()

# ---------------------------------------------------------------------------
# 注册可执行程序（src/apps 或 src/tests）。
# KIND=TEST：只登记 SIMENGINE_TEST_TARGETS；默认 KIND 当作 App，会让 SimHost 依赖它。
# ---------------------------------------------------------------------------
function(simengine_add_executable app_name)
    cmake_parse_arguments(ARG "" "DIR;KIND" "LINK_LIBS;DEFINES" ${ARGN})
    if(NOT ARG_DIR)
        set(ARG_DIR "${app_name}")
    endif()
    if(NOT ARG_LINK_LIBS)
        set(ARG_LINK_LIBS simfw simapi)
    endif()
    if(IS_ABSOLUTE "${ARG_DIR}")
        set(_app_dir "${ARG_DIR}")
    else()
        set(_app_dir "${CMAKE_CURRENT_SOURCE_DIR}/${ARG_DIR}")
    endif()
    if(NOT IS_DIRECTORY "${_app_dir}")
        message(FATAL_ERROR "App '${app_name}': directory not found: ${_app_dir}")
    endif()
    simengine_glob_sources(_app_files DIRS "${_app_dir}" RECURSE)
    set(_app_srcs)
    foreach(_f IN LISTS _app_files)
        if(_f MATCHES "\\.(cpp|cc|cxx|c)$")
            list(APPEND _app_srcs "${_f}")
        endif()
    endforeach()
    if(NOT _app_srcs)
        message(FATAL_ERROR "App '${app_name}': no sources under ${_app_dir}")
    endif()
    if(TARGET "${app_name}")
        message(FATAL_ERROR "App target already exists: ${app_name}")
    endif()
    add_executable(${app_name} ${_app_files})
    # VS 调试环境里带 SIMENGINE_KEEP_CONSOLE=1 时，跑完停在窗口里等 Ctrl+C。
    target_sources(${app_name} PRIVATE "${CMAKE_SOURCE_DIR}/src/support/KeepConsole.cpp")
    target_include_directories(${app_name} PRIVATE "${_app_dir}")
    target_link_libraries(${app_name} PRIVATE ${ARG_LINK_LIBS})
    if(ARG_DEFINES)
        target_compile_definitions(${app_name} PRIVATE ${ARG_DEFINES})
    endif()
    simengine_mingw_link(${app_name})
    simengine_apply_flags(${app_name})
    simengine_debug_pdb(${app_name})
    set_target_properties(${app_name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    )
    # KIND TEST：进 SIMENGINE_TEST_TARGETS（VS 解决方案文件夹 Test），
    # 不进 SIMENGINE_APP_TARGETS，因此 SimHost 不会 add_dependencies 测试 exe。
    if(ARG_KIND STREQUAL "TEST")
        set_property(GLOBAL APPEND PROPERTY SIMENGINE_TEST_TARGETS ${app_name})
        message(STATUS "Test: ${app_name} <= ${_app_dir}/")
    else()
        set_property(GLOBAL APPEND PROPERTY SIMENGINE_APP_TARGETS ${app_name})
        message(STATUS "App: ${app_name} <= ${_app_dir}/")
    endif()
endfunction()

# ---------------------------------------------------------------------------
# GoogleTest 可执行文件。Windows MinGW 与银河麒麟共用这一入口。
# 源目录里不要再写 main，入口由 GTest::gtest_main 提供。
# LINK_LIBS 追加在 GTest 之后，例如 simapi、simfw。
# INCLUDES 用于只带头文件、不链动态库的代码（例如 MiniJson.h）。
# ---------------------------------------------------------------------------
function(simengine_add_gtest test_name)
    cmake_parse_arguments(ARG "" "DIR" "LINK_LIBS;DEFINES;INCLUDES" ${ARGN})
    if(NOT ARG_DIR)
        set(ARG_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    set(_libs GTest::gtest_main Threads::Threads)
    if(ARG_LINK_LIBS)
        list(APPEND _libs ${ARG_LINK_LIBS})
    endif()
    simengine_add_executable(${test_name}
        DIR "${ARG_DIR}"
        KIND TEST
        LINK_LIBS ${_libs}
        DEFINES ${ARG_DEFINES}
    )
    if(ARG_INCLUDES)
        target_include_directories(${test_name} PRIVATE ${ARG_INCLUDES})
    endif()
    include(GoogleTest)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.18")
        gtest_discover_tests(${test_name}
            TEST_PREFIX "${test_name}."
            DISCOVERY_MODE PRE_TEST
            WORKING_DIRECTORY "${SIMENGINE_BIN_DIR}"
            PROPERTIES TIMEOUT 60
        )
    else()
        add_test(
            NAME ${test_name}
            COMMAND ${test_name}
            WORKING_DIRECTORY "${SIMENGINE_BIN_DIR}"
        )
        set_tests_properties(${test_name} PROPERTIES TIMEOUT 60)
    endif()
endfunction()

# CMake 重配后刷新 VS2022 Makefile 工程（新库/插件/app/源文件）。
function(simengine_sync_vs2022)
    if(NOT WIN32)
        return()
    endif()
    set(_script "${CMAKE_SOURCE_DIR}/scripts/write_vs_makefile_sln.ps1")
    set(_gdb "${CMAKE_SOURCE_DIR}/tools/win32.x86_64/mingw64/bin/gdb.exe")
    set(_dbg "${CMAKE_SOURCE_DIR}/build/vs2022-mingw-debug")
    set(_rel "${CMAKE_SOURCE_DIR}/build/vs2022-mingw")
    if(NOT EXISTS "${_script}" OR NOT EXISTS "${_gdb}")
        return()
    endif()
    if(NOT EXISTS "${_dbg}" OR NOT EXISTS "${_rel}")
        return()
    endif()

    set(_watch)
    foreach(_rel_src IN ITEMS "src/libs" "src/plugins" "src/apps" "src/models" "src/include" "src/tests")
        set(_base "${CMAKE_SOURCE_DIR}/${_rel_src}")
        if(IS_DIRECTORY "${_base}")
            file(GLOB _dirs LIST_DIRECTORIES true CONFIGURE_DEPENDS "${_base}/*")
            list(APPEND _watch ${_dirs})
            file(GLOB_RECURSE _files CONFIGURE_DEPENDS
                "${_base}/*.c"
                "${_base}/*.cc"
                "${_base}/*.cpp"
                "${_base}/*.cxx"
                "${_base}/*.h"
                "${_base}/*.hpp"
                "${_base}/*.hh"
                "${_base}/CMakeLists.txt"
            )
            list(APPEND _watch ${_files})
        endif()
    endforeach()
    list(SORT _watch)
    list(JOIN _watch ";" _key)
    string(SHA256 _hash "${_key}")

    # 与 write_vs_makefile_sln.ps1 的 vs_sync.stamp 分开，避免两种哈希互相覆盖后漏刷。
    set(_stamp "${CMAKE_SOURCE_DIR}/vs2022/vs_sync.cmake.stamp")
    if(EXISTS "${_stamp}")
        file(READ "${_stamp}" _old)
        string(STRIP "${_old}" _old)
        if(_old STREQUAL _hash)
            return()
        endif()
    endif()

    execute_process(
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass
            -File "${_script}"
            -Root "${CMAKE_SOURCE_DIR}"
            -BuildDirDebug "${_dbg}"
            -BuildDirRelease "${_rel}"
            -GdbPath "${_gdb}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        RESULT_VARIABLE _rc
        OUTPUT_QUIET
        ERROR_VARIABLE _err
    )
    if(NOT _rc EQUAL 0)
        message(WARNING "simengine_sync_vs2022 failed (${_rc}): ${_err}")
    else()
        file(WRITE "${_stamp}" "${_hash}")
        message(STATUS "Refreshed VS2022 Makefile projects")
    endif()
endfunction()
