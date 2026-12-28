# 事件 / 时间 / 性能里需要启动仿真内核的目标共用这一段。
# 探针源码在 engine/，NED 在 engine/data/，两边系统用同一份。

function(simengine_add_acceptance_engine test_name)
    simengine_add_gtest(${test_name}
        DIR "${CMAKE_CURRENT_SOURCE_DIR}"
        LINK_LIBS simfw simengine simapi
        DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
    )
    target_sources(${test_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../engine/AcceptanceProbe.cc")
    target_include_directories(${test_name} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../engine"
        "${CMAKE_CURRENT_SOURCE_DIR}/../support")
    file(TO_CMAKE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../engine/data" _acc_data)
    target_compile_definitions(${test_name} PRIVATE "ACC_DATA_DIR=\"${_acc_data}\"")
endfunction()
