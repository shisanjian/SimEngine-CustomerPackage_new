# =============================================================================
# test_event_control：03-04 异常隔离 + 03-03 FES 查询/取消
# =============================================================================

simengine_add_executable(test_event_control
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simengine simapi
    DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
)

add_custom_command(TARGET test_event_control POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/ned"
        "${SIMENGINE_CONFIG_DIR}/ned"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/scenarios"
        "${SIMENGINE_CONFIG_DIR}/scenarios"
    VERBATIM
    COMMENT "Stage NED for event control test"
)

if(TARGET SimHost)
    add_dependencies(test_event_control SimHost)
endif()
