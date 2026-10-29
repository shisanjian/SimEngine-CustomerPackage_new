# =============================================================================
# src/tests：负载/回归测试可执行文件（VS 解决方案文件夹 Test）
#
# 本文件会在配置时扫描当前目录的每个子文件夹，并注册为 CMake 可执行目标。
# write_vs_makefile_sln.ps1 再按同样规则生成 vs2022/*.vcxproj，嵌套进 sln 的 Test。
#
# 新增一个测试工程（换电脑只需带上源码，再跑 generate_vs2022.bat 或 VS「生成」）：
#   1. 建立 src/tests/<名字>/ ，放入 .cpp / .h
#   2a. 需要额外库或宏（例如链 simengine、OMNETPPLIBS_IMPORT）：
#         在该目录放 CMakeLists.txt，调用
#         simengine_add_executable(<名字> DIR "${CMAKE_CURRENT_SOURCE_DIR}" KIND TEST ...)
#   2b. 普通测试（默认链 simfw + simapi）：不必写 CMakeLists.txt
#   2c. GoogleTest（源文件不要写 main，入口在 gtest_main）：
#         simengine_add_gtest(<名字> DIR "${CMAKE_CURRENT_SOURCE_DIR}"
#             LINK_LIBS simapi
#             INCLUDES "${CMAKE_SOURCE_DIR}/src/libs/simfw/include")
#       示例：test_gtest_tutorial、test_gtest_minijson、test_gtest_wire
#       写法见 doc/GTest示例与扩展.md
#
# KIND TEST 与 src/apps 的区别：
#   - 不会加入 SIMENGINE_APP_TARGETS，SimHost 不会依赖测试工程
#   - VS 里进 Test 文件夹，不进 app
# =============================================================================

# 子目录增删后，下次 cmake --build 会重新 configure（Windows 上只 GLOB 一层经常漏检删目录）
simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

# 列出 src/tests 下一层文件夹（CONFIGURE_DEPENDS：增删目录会触发重配）
file(GLOB _test_kids LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*")
foreach(_abs IN LISTS _test_kids)
    if(IS_DIRECTORY "${_abs}")
        get_filename_component(_test "${_abs}" NAME)  # 文件夹名，默认也是目标名
        if(EXISTS "${_abs}/CMakeLists.txt")
            # 自定义选项：进入子目录执行其 CMakeLists（例如 test_cmessage_load）
            add_subdirectory(${_test})
        else()
            # 无 CMakeLists：有 C/C++ 源则按默认库注册为测试 exe
            file(GLOB_RECURSE _cxx CONFIGURE_DEPENDS
                "${_abs}/*.cpp" "${_abs}/*.cc" "${_abs}/*.cxx" "${_abs}/*.c")
            if(_cxx)
                simengine_add_executable(${_test} DIR "${_abs}" KIND TEST)
            endif()
        endif()
    endif()
endforeach()
