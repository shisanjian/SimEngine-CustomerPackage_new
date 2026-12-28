# =============================================================================
# test_cmessage_priority：同一仿真时刻 cMessage 按 schedulingPriority 弹出
#
# 链接 simengine；PriorityProbe.cc 含 Define_Module，模块在本 exe 里。
# POST_BUILD 自行拷 NED，避免 SimHost 未重链时 staged config 缺新文件。
# =============================================================================

simengine_add_executable(test_cmessage_priority
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simengine simapi
    DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
)

add_custom_command(TARGET test_cmessage_priority POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/ned"
        "${SIMENGINE_CONFIG_DIR}/ned"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/scenarios"
        "${SIMENGINE_CONFIG_DIR}/scenarios"
    VERBATIM
    COMMENT "Stage NED for cMessage priority test"
)

if(TARGET SimHost)
    add_dependencies(test_cmessage_priority SimHost)
endif()
