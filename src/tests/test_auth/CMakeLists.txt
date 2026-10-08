# 登录、锁定、权限、口令不进日志、数据库账号占位。
simengine_add_executable(test_auth
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simauth logger
)
