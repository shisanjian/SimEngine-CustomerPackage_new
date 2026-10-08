# simrecord — 仿真事实与总线消息的录制、回放。不连接数据库。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

simengine_glob_sources(SIMRECORD_SOURCES
    DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    RECURSE
)

add_library(simrecord SHARED ${SIMRECORD_SOURCES})
target_compile_definitions(simrecord PRIVATE SIMRECORD_BUILD)
target_include_directories(simrecord
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(simrecord
    PUBLIC
        simfw
        simauth
        logger
)
simengine_mingw_link(simrecord)
simengine_apply_flags(simrecord)
simengine_debug_pdb(simrecord)

set_target_properties(simrecord PROPERTIES
    OUTPUT_NAME "simrecord"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

install(TARGETS simrecord
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
install(DIRECTORY include/simrecord DESTINATION include)
