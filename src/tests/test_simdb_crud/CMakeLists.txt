# 用结构体字段做增删改查，不在测试里写这些 SQL。需要本机达梦已经在听 5236。
simengine_add_executable(test_simdb_crud
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simdb
)
