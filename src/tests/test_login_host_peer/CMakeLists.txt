# 主机对端。只包含 HostLogin.h，只链主机库。给显控示例和显控验收当另一进程。

simengine_add_executable(test_login_host_peer
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simsession_host
)
target_include_directories(test_login_host_peer PRIVATE
    "${CMAKE_SOURCE_DIR}/src/tests/gtest/support")
