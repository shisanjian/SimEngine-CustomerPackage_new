# =============================================================================
# test_module_dyn：【示例】运行中查询 / create / delete NED 模块
#
# 对应源码注释见 main.cpp、PauseHost.*。
# 插件走总线的示例在 EchoPlugin::startDynModuleDemo()（不在本 exe）。
# =============================================================================

simengine_add_executable(test_module_dyn
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simengine simapi
    DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
)

add_custom_command(TARGET test_module_dyn POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/ned"
        "${SIMENGINE_CONFIG_DIR}/ned"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/scenarios"
        "${SIMENGINE_CONFIG_DIR}/scenarios"
    VERBATIM
    COMMENT "Stage NED for dynamic module test"
)

if(TARGET SimHost)
    add_dependencies(test_module_dyn SimHost)
endif()
