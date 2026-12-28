simengine_add_gtest(test_gtest_acc_login
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simsession logger
)
target_include_directories(test_gtest_acc_login PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../support")
