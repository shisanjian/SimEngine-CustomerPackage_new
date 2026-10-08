# 事件计数、总线队列高水位、监听器隔离计数。
simengine_add_executable(test_perf_stats
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw logger
)
