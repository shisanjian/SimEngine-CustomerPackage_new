simengine_add_gtest(test_gtest_acc_thread
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simfw
)
target_include_directories(test_gtest_acc_thread PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../support")
