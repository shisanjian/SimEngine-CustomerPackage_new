# 运行期装卸插件的回归测试。
# 探针动态库输出到 bin/hotplug_probes，不放进 bin/plugins。
# SimHost 会装载插件目录里的全部动态库，坏 ABI 和故意失败的探针不能出现在那里。
# 测试可执行文件只编译 main.cpp。探针源码在 probes/，由下面的动态库目标单独编译。

set(_probe_dir "${CMAKE_CURRENT_SOURCE_DIR}/probes")
set(_probe_out "${SIMENGINE_BIN_DIR}/hotplug_probes")

function(hotplug_probe target output)
    cmake_parse_arguments(ARG "" "" "SOURCES" ${ARGN})
    add_library(${target} MODULE ${ARG_SOURCES})
    target_include_directories(${target} PRIVATE "${_probe_dir}")
    target_link_libraries(${target} PRIVATE simfw simapi)
    simengine_mingw_link(${target})
    simengine_apply_flags(${target})
    simengine_debug_pdb(${target})
    set_target_properties(${target} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "${output}"
        RUNTIME_OUTPUT_DIRECTORY "${_probe_out}"
        LIBRARY_OUTPUT_DIRECTORY "${_probe_out}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/archive"
    )
endfunction()

hotplug_probe(hp_plain "HpPlain" SOURCES "${_probe_dir}/Plain.cpp")
hotplug_probe(hp_optional "HpOptional" SOURCES "${_probe_dir}/Optional.cpp")
hotplug_probe(hp_required "HpRequired" SOURCES "${_probe_dir}/Required.cpp")
hotplug_probe(hp_requirecore "HpRequireCore" SOURCES "${_probe_dir}/RequireCore.cpp")
hotplug_probe(hp_badabi "HpBadAbi" SOURCES "${_probe_dir}/BadAbi.cpp")
hotplug_probe(hp_any "HpAny" SOURCES "${_probe_dir}/AnyBuild.cpp")
hotplug_probe(hp_failinit "HpFailInit" SOURCES "${_probe_dir}/FailInit.cpp")
hotplug_probe(hp_empty "HpEmpty" SOURCES "${_probe_dir}/Empty.cpp")
hotplug_probe(hp_owned "HpOwned" SOURCES "${_probe_dir}/Owned.cpp")
hotplug_probe(hp_raw "HpRaw" SOURCES "${_probe_dir}/Raw.cpp")
hotplug_probe(hp_pooldrop "HpPoolDrop" SOURCES "${_probe_dir}/PoolDrop.cpp")
hotplug_probe(hp_busblock "HpBusBlock" SOURCES "${_probe_dir}/BusBlock.cpp")
hotplug_probe(hp_poolblock "HpPoolBlock" SOURCES "${_probe_dir}/PoolBlock.cpp")
hotplug_probe(hp_requester "HpRequester" SOURCES "${_probe_dir}/Requester.cpp")

add_executable(test_plugin_hotplug "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp")
target_sources(test_plugin_hotplug PRIVATE "${CMAKE_SOURCE_DIR}/src/support/KeepConsole.cpp")
target_include_directories(test_plugin_hotplug PRIVATE "${_probe_dir}")
target_link_libraries(test_plugin_hotplug PRIVATE simfw simapi logger)
simengine_mingw_link(test_plugin_hotplug)
simengine_apply_flags(test_plugin_hotplug)
simengine_debug_pdb(test_plugin_hotplug)
set_target_properties(test_plugin_hotplug PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)
set_property(GLOBAL APPEND PROPERTY SIMENGINE_TEST_TARGETS test_plugin_hotplug)

file(TO_CMAKE_PATH "${_probe_out}" _probe_out_def)
target_compile_definitions(test_plugin_hotplug PRIVATE "HOTPLUG_PROBE_DIR=\"${_probe_out_def}\"")

add_dependencies(test_plugin_hotplug
    hp_plain hp_optional hp_required hp_requirecore
    hp_badabi hp_any hp_failinit hp_empty
    hp_owned hp_raw hp_pooldrop hp_busblock hp_poolblock hp_requester
)

add_custom_command(TARGET test_plugin_hotplug POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/ned"
        "${SIMENGINE_CONFIG_DIR}/ned"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/config/scenarios"
        "${SIMENGINE_CONFIG_DIR}/scenarios"
    VERBATIM
    COMMENT "Stage NED for plugin hotplug test"
)

if(TARGET SimEnginePlugin)
    add_dependencies(test_plugin_hotplug SimEnginePlugin)
endif()
if(TARGET TestHeartbeatAPlugin)
    add_dependencies(test_plugin_hotplug TestHeartbeatAPlugin)
endif()
