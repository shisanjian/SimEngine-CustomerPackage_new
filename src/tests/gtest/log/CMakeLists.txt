simengine_add_gtest(test_gtest_acc_log
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS logger
)
target_include_directories(test_gtest_acc_log PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../support")
