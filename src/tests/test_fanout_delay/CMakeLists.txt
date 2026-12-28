# 分发延迟测试。只链 simfanout，方便整夹拷到别的电脑上跑。

simengine_add_executable(test_fanout_delay
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfanout
)
if(WIN32)
    target_link_libraries(test_fanout_delay PRIVATE winmm)
endif()
