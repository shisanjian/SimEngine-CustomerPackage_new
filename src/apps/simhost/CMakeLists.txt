# SimHost — loads plugins only; does not drive simulation itself
# 本目录下 .cpp/.h 自动扫描。

simengine_glob_sources(SIMHOST_SOURCES
    DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
    RECURSE
)

add_executable(SimHost ${SIMHOST_SOURCES})
set_property(GLOBAL APPEND PROPERTY SIMENGINE_APP_TARGETS SimHost)

target_link_libraries(SimHost PRIVATE simfw simapi simrecord simdb)

simengine_mingw_link(SimHost)
simengine_apply_flags(SimHost)
simengine_debug_pdb(SimHost)

set_target_properties(SimHost PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

get_property(_simengine_plugins GLOBAL PROPERTY SIMENGINE_PLUGIN_TARGETS)
get_property(_simengine_libs GLOBAL PROPERTY SIMENGINE_LIB_TARGETS)
if(_simengine_plugins)
    add_dependencies(SimHost ${_simengine_plugins})
endif()
if(_simengine_libs)
    add_dependencies(SimHost ${_simengine_libs})
endif()

# Stage runtime under bin/；config 与 bin 同级
# 插件已直接输出到 ${SIMENGINE_BIN_DIR}/plugins，无需再按名字逐个 copy
set(_runtime_dirs
    "${OMNETPP_ROOT}/bin"
    "${OMNETPP_ROOT}/runtime"
)
foreach(_dir IN LISTS _runtime_dirs)
    if(EXISTS "${_dir}")
        add_custom_command(TARGET SimHost POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${_dir}"
                "$<TARGET_FILE_DIR:SimHost>"
            COMMENT "Copy OMNeT++ runtime from ${_dir}"
        )
    endif()
endforeach()

add_custom_command(TARGET SimHost POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:SimHost>/plugins"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SIMENGINE_CONFIG_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config/plugins.json"
        "${SIMENGINE_CONFIG_DIR}/plugins.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config/logger.json"
        "${SIMENGINE_CONFIG_DIR}/logger.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config/netbridge.json"
        "${SIMENGINE_CONFIG_DIR}/netbridge.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config/monitor.json"
        "${SIMENGINE_CONFIG_DIR}/monitor.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/config/record.json"
        "${SIMENGINE_CONFIG_DIR}/record.json"
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/config/auth/users.json -DDST=${SIMENGINE_CONFIG_DIR}/auth/users.json -P ${CMAKE_SOURCE_DIR}/cmake/CopyIfAbsent.cmake
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/config/database.json -DDST=${SIMENGINE_CONFIG_DIR}/database.json -P ${CMAKE_SOURCE_DIR}/cmake/CopyIfAbsent.cmake
    COMMAND ${CMAKE_COMMAND} -E remove_directory "$<TARGET_FILE_DIR:SimHost>/models"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${SIMENGINE_CONFIG_DIR}/ned"
    COMMAND ${CMAKE_COMMAND} -E remove_directory "${SIMENGINE_CONFIG_DIR}/scenarios"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/ned"
        "${SIMENGINE_CONFIG_DIR}/ned"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/scenarios"
        "${SIMENGINE_CONFIG_DIR}/scenarios"
    COMMENT "Stage SimHost runtime under bin/ + sibling config/"
)

foreach(_lib IN LISTS _simengine_libs)
    add_custom_command(TARGET SimHost POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${_lib}>"
            "$<TARGET_FILE_DIR:SimHost>/"
        COMMENT "Stage lib ${_lib} next to SimHost"
    )
endforeach()

# 预编译运行时在上面的 copy_directory 里刚被覆盖成带高熵 ASLR 的原件。
# 这里再把它们收到 0x10000000 附近，和 simengine_mingw_link 分配的基址放在同一段 2GB 里。
set(_vswhere "$ENV{ProgramFiles\(x86\)}/Microsoft Visual Studio/Installer/vswhere.exe")
set(_editbin "")
if(EXISTS "${_vswhere}")
    execute_process(
        COMMAND "${_vswhere}" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64
                -find "VC/Tools/MSVC/*/bin/Hostx64/x64/editbin.exe"
        OUTPUT_VARIABLE _editbin
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(_editbin MATCHES "[\r\n]")
        string(REGEX REPLACE "[\r\n].*" "" _editbin "${_editbin}")
    endif()
endif()
if(NOT _editbin OR NOT EXISTS "${_editbin}")
    message(FATAL_ERROR "editbin.exe not found; cannot rebase MinGW runtime DLLs")
endif()
add_custom_command(TARGET SimHost POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        -DBIN_DIR=$<TARGET_FILE_DIR:SimHost>
        -DEDITBIN=${_editbin}
        -P ${CMAKE_SOURCE_DIR}/cmake/RebasePrebuiltDlls.cmake
    COMMENT "Rebase MinGW/OMNeT runtime DLLs below 2GB of our modules"
)

if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    foreach(_lib IN LISTS _simengine_libs)
        add_custom_command(TARGET SimHost POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE_DIR:${_lib}>/$<TARGET_FILE_BASE_NAME:${_lib}>.pdb"
                "$<TARGET_FILE_DIR:SimHost>/"
            COMMENT "Stage Debug PDB for ${_lib}"
        )
    endforeach()
    foreach(_plug IN LISTS _simengine_plugins)
        add_custom_command(TARGET SimHost POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE_DIR:${_plug}>/$<TARGET_FILE_BASE_NAME:${_plug}>.pdb"
                "$<TARGET_FILE_DIR:SimHost>/plugins/"
        )
    endforeach()
endif()

install(TARGETS SimHost
    RUNTIME DESTINATION bin
)
