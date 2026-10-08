# SimHost — loads plugins only; does not drive simulation itself
# 本目录下 .cpp/.h 自动扫描。

simengine_glob_sources(SIMHOST_SOURCES
    DIRS "${CMAKE_CURRENT_SOURCE_DIR}"
    RECURSE
)

add_executable(SimHost ${SIMHOST_SOURCES})
set_property(GLOBAL APPEND PROPERTY SIMENGINE_APP_TARGETS SimHost)

target_link_libraries(SimHost PRIVATE simfw simapi)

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
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR}/config/auth/users.json -DDST=${SIMENGINE_CONFIG_DIR}/auth/users.json -P ${CMAKE_SOURCE_DIR}/cmake/CopyIfAbsent.cmake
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
