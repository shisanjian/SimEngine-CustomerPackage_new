# 四类仿真事实、命令默认不重发、校验、丢帧、运行记录、回放与仿真互斥。
simengine_add_executable(test_record_replay
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simrecord simfw simauth logger
)
