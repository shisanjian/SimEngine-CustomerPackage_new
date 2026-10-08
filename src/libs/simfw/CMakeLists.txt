# simfw — plugin framework (manager + eventpp event bus)
# src/ 与 include/ 下的 .cpp/.h 自动扫描，不必逐条列出。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

simengine_glob_sources(SIMFW_SOURCES
    DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    RECURSE
)

add_library(simfw SHARED ${SIMFW_SOURCES})
target_compile_definitions(simfw PRIVATE SIMFW_BUILD)
target_include_directories(simfw
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_SOURCE_DIR}/third_party/eventpp/include"
)
# PUBLIC simapi：EventBus.h 使用 simapi::EventPriority，插件只需链 simfw 也能看到该头
# PUBLIC logger：模型与插件通过 simfw 传递拿到 simlogger 头，不能直接依赖 spdlog
target_link_libraries(simfw PUBLIC simapi logger simauth Threads::Threads)
simengine_mingw_link(simfw)
if(UNIX AND NOT APPLE)
    target_link_libraries(simfw PRIVATE dl)
endif()
simengine_apply_flags(simfw)
simengine_debug_pdb(simfw)

set_target_properties(simfw PROPERTIES
    OUTPUT_NAME "simfw"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

install(TARGETS simfw
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
