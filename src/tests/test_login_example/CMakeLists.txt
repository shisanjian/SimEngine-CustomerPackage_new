# 显控登录用法示例。只链显控库。主机步骤在 test_login_host_peer。

simengine_add_executable(test_login_example
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simsession
)
target_include_directories(test_login_example PRIVATE
    "${CMAKE_SOURCE_DIR}/src/tests/gtest/support")
