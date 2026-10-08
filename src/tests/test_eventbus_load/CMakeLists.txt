# =============================================================================
# test_eventbus_load：EventBus 异步发布/订阅负载测试
#
# 只走 simfw::EventBus（eventpp 队列 + 后台 worker），不嵌入 OMNeT++，
# 因此不必链 simengine，也不定义 OMNETPPLIBS_IMPORT / WITH_NETBUILDER。
# 默认 LINK_LIBS 已是 simfw + simapi；这里显式写出，方便对照 cMessage 测试。
#
# KIND TEST：VS 进解决方案文件夹 Test；SimHost 不依赖本目标。
# 运行时只需 bin/ 下有 simfw.dll（以及它依赖的运行库）。
# =============================================================================

simengine_add_executable(test_eventbus_load
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simapi
)
