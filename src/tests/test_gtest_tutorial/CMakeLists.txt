# 语法示例：不链 simfw / simapi，也不要在源文件里写 main。
# 进程入口由 GTest::gtest_main 提供。再写一个 main 会在链接期重复定义。
simengine_add_gtest(test_gtest_tutorial
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
)
