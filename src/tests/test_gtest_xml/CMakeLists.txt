# Xml.h 是头文件。只加 include，不链 simfw 动态库。
simengine_add_gtest(test_gtest_xml
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    INCLUDES "${CMAKE_SOURCE_DIR}/src/libs/simfw/include"
)
