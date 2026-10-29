# simapi 是 INTERFACE 库，只有头。本测试不链接 OMNeT++ 动态库。
# 字节序在 link_wire.h 里按小端逐字节写入，x86_64 与麒麟上的飞腾/鲲鹏结果一致。
simengine_add_gtest(test_gtest_wire
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simapi
)
