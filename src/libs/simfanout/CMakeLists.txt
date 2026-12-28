# simfanout — 验收用的最简发布订阅库。不链 simfw、logger、simapi。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(simfanout SHARED src/FanoutBus.cpp)
target_compile_definitions(simfanout PRIVATE SIMFANOUT_BUILD)
target_include_directories(simfanout PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(simfanout PRIVATE Threads::Threads)
simengine_mingw_link(simfanout)
simengine_apply_flags(simfanout)
simengine_debug_pdb(simfanout)
set_target_properties(simfanout PROPERTIES
    OUTPUT_NAME "simfanout"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)
