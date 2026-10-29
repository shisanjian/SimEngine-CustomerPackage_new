# 配置错误、SQL 错误、事务、连接池耗尽和异步队列满。需要本机达梦已经在听 5236。
simengine_add_executable(test_simdb_faults
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simdb
)
