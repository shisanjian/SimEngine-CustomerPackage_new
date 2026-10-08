# src/libs：自动发现子目录并加入构建。
#
# 新增库：
#   1. 建 src/libs/<name>/，放入 .cpp/.h
#   2a. 有自定义编译选项：在该目录放 CMakeLists.txt（与 simfw / simengine 相同）
#   2b. 普通 SHARED 库：不必写 CMakeLists，本文件会 simengine_add_shared_lib(<name>)
#   3. 下次 cmake --build 或 VS「生成解决方案」会刷新目标与 VS 工程
#
# 顺序：logger → simfw → simengine → 其余目录（其余库可链接前三者）。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

function(simengine_add_lib_subdir rel)
    add_subdirectory(${rel})
    get_directory_property(_tgts DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${rel}" BUILDSYSTEM_TARGETS)
    get_property(_already GLOBAL PROPERTY SIMENGINE_LIB_TARGETS)
    foreach(_t IN LISTS _tgts)
        if(TARGET "${_t}")
            get_target_property(_type ${_t} TYPE)
            if(_type STREQUAL "SHARED_LIBRARY" OR _type STREQUAL "STATIC_LIBRARY")
                list(FIND _already "${_t}" _idx)
                if(_idx EQUAL -1)
                    set_property(GLOBAL APPEND PROPERTY SIMENGINE_LIB_TARGETS ${_t})
                    list(APPEND _already ${_t})
                endif()
            endif()
        endif()
    endforeach()
endfunction()

set(_libs_first logger simauth simfw simrecord simengine)
set(_added)

foreach(_lib IN LISTS _libs_first)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_lib}/CMakeLists.txt")
        simengine_add_lib_subdir(${_lib})
        list(APPEND _added ${_lib})
    endif()
endforeach()

file(GLOB _kids LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*")
foreach(_abs IN LISTS _kids)
    if(IS_DIRECTORY "${_abs}")
        get_filename_component(_lib "${_abs}" NAME)
        list(FIND _added "${_lib}" _already_idx)
        if(_already_idx EQUAL -1)
            if(EXISTS "${_abs}/CMakeLists.txt")
                simengine_add_lib_subdir(${_lib})
                list(APPEND _added ${_lib})
            else()
                file(GLOB_RECURSE _cxx CONFIGURE_DEPENDS
                    "${_abs}/*.cpp" "${_abs}/*.cc" "${_abs}/*.cxx" "${_abs}/*.c")
                if(_cxx)
                    simengine_add_shared_lib(${_lib} DIR "${_abs}")
                    list(APPEND _added ${_lib})
                endif()
            endif()
        endif()
    endif()
endforeach()
