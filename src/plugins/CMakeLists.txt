# Loadable plugins (MODULE = one DLL each)
#
# 新增插件：
#   1. 新建子文件夹，放入 .cpp / .h
#   2. 需要特殊 LINK_LIBS/DEFINES 时在下方写 simengine_add_plugin(...)
#      普通插件只需建目录，不必改本文件（会自动 simengine_add_plugin(<文件夹名>)）
#   3. 运行时装载仍需在 config/plugins.json 登记
#   4. 下次 cmake --build / VS 生成解决方案 会刷新目标与 VS 工程

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

simengine_add_plugin(SimEnginePlugin
    DIR sim_engine_plugin
    LINK_LIBS simfw simengine simapi
    DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
)

simengine_add_plugin(SampleEchoPlugin
    DIR sample_echo_plugin
    LINK_LIBS simfw simapi simrecord simdb
)

simengine_add_plugin(SampleRecordPlugin
    DIR sample_record_plugin
    LINK_LIBS simfw simapi simrecord simdb
)

# 状态监控（monitor.status）：本端插件/显控心跳判定、对端整表判定，
# 结果发到内部 Topic，由网络组件对外转发。内建外部链路 MonitorLink 连对端监测软件。
# Windows 需要 winsock。一旦写了 LINK_LIBS，就不再自动带上 simfw/simapi，所以这里一并写出。
if(WIN32)
    simengine_add_plugin(MonitorStatusPlugin
        DIR monitor_status
        LINK_LIBS simfw simapi ws2_32
    )
else()
    simengine_add_plugin(MonitorStatusPlugin
        DIR monitor_status
        LINK_LIBS simfw simapi
    )
endif()

# 内部网络组件（net.bridge）：TCP 接入显控/对端热备，与事件总线双向桥接。
if(WIN32)
    simengine_add_plugin(NetBridgePlugin
        DIR net_bridge
        LINK_LIBS simfw simapi ws2_32
    )
else()
    simengine_add_plugin(NetBridgePlugin
        DIR net_bridge
        LINK_LIBS simfw simapi
    )
endif()

# 状态监控自测。不需要时把 config/plugins.json 里对应项 enabled 改成 false。
simengine_add_plugin(TestHeartbeatAPlugin
    DIR test_heartbeat_a
)

simengine_add_plugin(TestHeartbeatBPlugin
    DIR test_heartbeat_b
)

simengine_add_plugin(HealthSinkPlugin
    DIR health_sink
)

get_property(_used_plugin_dirs GLOBAL PROPERTY SIMENGINE_PLUGIN_DIRS)
set(_used_dir_names)
foreach(_entry IN LISTS _used_plugin_dirs)
    string(FIND "${_entry}" "|" _bar)
    if(_bar GREATER -1)
        math(EXPR _from "${_bar}+1")
        string(SUBSTRING "${_entry}" ${_from} -1 _dname)
        list(APPEND _used_dir_names "${_dname}")
    endif()
endforeach()

file(GLOB _plug_kids LIST_DIRECTORIES true CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*")
foreach(_abs IN LISTS _plug_kids)
    if(IS_DIRECTORY "${_abs}")
        get_filename_component(_plug "${_abs}" NAME)
        list(FIND _used_dir_names "${_plug}" _idx)
        if(_idx EQUAL -1)
            if(EXISTS "${_abs}/CMakeLists.txt")
                add_subdirectory(${_plug})
            else()
                file(GLOB_RECURSE _cxx CONFIGURE_DEPENDS
                    "${_abs}/*.cpp" "${_abs}/*.cc" "${_abs}/*.cxx" "${_abs}/*.c")
                if(_cxx)
                    simengine_add_plugin(${_plug} DIR "${_plug}")
                endif()
            endif()
        endif()
    endif()
endforeach()

get_property(_simengine_plugins GLOBAL PROPERTY SIMENGINE_PLUGIN_TARGETS)
if(_simengine_plugins)
    install(TARGETS ${_simengine_plugins}
        RUNTIME DESTINATION bin/plugins
        LIBRARY DESTINATION bin/plugins
    )
endif()
