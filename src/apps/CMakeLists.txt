# src/apps：自动发现子目录并加入构建。
#
# 新增程序：
#   1. 建 src/apps/<name>/，放入 .cpp/.h
#   2a. 有自定义选项：在该目录放 CMakeLists.txt（与 simhost 相同）
#   2b. 普通可执行文件：不必写 CMakeLists，本文件会 simengine_add_executable(<name>)
# SimHost 最后加入，以便依赖其它 app（若有）。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

set(_apps_added)

file(GLOB _app_kids LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*")
foreach(_abs IN LISTS _app_kids)
    if(IS_DIRECTORY "${_abs}")
        get_filename_component(_app "${_abs}" NAME)
        if(NOT _app STREQUAL "simhost")
            if(EXISTS "${_abs}/CMakeLists.txt")
                file(READ "${_abs}/CMakeLists.txt" _app_cm)
                if(_app_cm MATCHES "add_executable[ \t\r\n]*\\([ \t\r\n]*SimHost[^A-Za-z0-9_]")
                    message(WARNING
                        "src/apps/${_app}/CMakeLists.txt still creates target SimHost "
                        "(copied from simhost). Building as '${_app}' instead; "
                        "delete that CMakeLists.txt or rename the executable.")
                    simengine_add_executable(${_app} DIR "${_abs}")
                else()
                    add_subdirectory(${_app})
                endif()
                list(APPEND _apps_added ${_app})
            else()
                file(GLOB_RECURSE _cxx CONFIGURE_DEPENDS
                    "${_abs}/*.cpp" "${_abs}/*.cc" "${_abs}/*.cxx" "${_abs}/*.c")
                if(_cxx)
                    simengine_add_executable(${_app} DIR "${_abs}")
                    list(APPEND _apps_added ${_app})
                endif()
            endif()
        endif()
    endif()
endforeach()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/simhost/CMakeLists.txt")
    add_subdirectory(simhost)
endif()

get_property(_extra_apps GLOBAL PROPERTY SIMENGINE_APP_TARGETS)
if(TARGET SimHost AND _extra_apps)
    foreach(_a IN LISTS _extra_apps)
        if(NOT _a STREQUAL "SimHost")
            add_dependencies(SimHost ${_a})
        endif()
    endforeach()
endif()
