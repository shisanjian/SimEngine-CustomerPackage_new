# 日志归档、archive 删除、按大小滚动、内存索引回读、队列满丢弃。
simengine_add_executable(test_log_maintenance
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS logger
)
