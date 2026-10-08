# simauth — 本地用户文件、内存会话、权限检查。不连接数据库。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

simengine_glob_sources(SIMAUTH_SOURCES
    DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    RECURSE
)

add_library(simauth SHARED ${SIMAUTH_SOURCES})
target_compile_definitions(simauth PRIVATE SIMAUTH_BUILD)
target_include_directories(simauth
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(simauth
    PUBLIC
        logger
        Threads::Threads
)
simengine_mingw_link(simauth)
simengine_apply_flags(simauth)
simengine_debug_pdb(simauth)

set_target_properties(simauth PROPERTIES
    OUTPUT_NAME "simauth"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

install(TARGETS simauth
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
install(DIRECTORY include/simauth DESTINATION include)
