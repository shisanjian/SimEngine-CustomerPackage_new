# MiniJson 是头文件。只加 include，不链 simfw 动态库。
# Windows 不必为这条测试加载 libsimfw.dll，麒麟也不必额外设置 LD_LIBRARY_PATH。
simengine_add_gtest(test_gtest_minijson
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    INCLUDES "${CMAKE_SOURCE_DIR}/src/libs/simfw/include"
)
