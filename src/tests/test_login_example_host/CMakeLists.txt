# 主机登录用法示例。只链主机库。显控步骤在 test_login_display_peer。

simengine_add_executable(test_login_example_host
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simsession_host
)
target_include_directories(test_login_example_host PRIVATE
    "${CMAKE_SOURCE_DIR}/src/tests/gtest/support")
