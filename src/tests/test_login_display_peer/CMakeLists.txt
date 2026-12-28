# 显控对端。只包含 Login.h，只链显控库。给主机示例和主机验收当另一进程。

simengine_add_executable(test_login_display_peer
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simsession
)
target_include_directories(test_login_display_peer PRIVATE
    "${CMAKE_SOURCE_DIR}/src/tests/gtest/support")
