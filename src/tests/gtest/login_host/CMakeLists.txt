simengine_add_gtest(test_gtest_acc_login_host
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simsession_host logger
)
target_include_directories(test_gtest_acc_login_host PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../support")
