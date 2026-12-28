# 连接本机达梦，读取系统表，并建一张探针表再读回来。
simengine_add_executable(test_simdb
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simdb
)

add_custom_command(TARGET test_simdb POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -DSRC=${CMAKE_SOURCE_DIR}/config/database.json -DDST=${SIMENGINE_CONFIG_DIR}/database.json -P ${CMAKE_SOURCE_DIR}/cmake/CopyIfAbsent.cmake
    VERBATIM
    COMMENT "Stage database.json if the build config does not have one"
)
