# Public cross-target contracts (header-only).
# Include as: #include "simapi/Xxx.h"
# Link:       target_link_libraries(YourTarget PRIVATE simapi)
# simapi/*.h 自动扫描，供 IDE 列出；编译不生成 .cpp。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

simengine_glob_sources(SIMAPI_HEADERS
    DIRS "${CMAKE_CURRENT_SOURCE_DIR}/simapi"
    RECURSE
)

add_library(simapi INTERFACE)
target_sources(simapi INTERFACE ${SIMAPI_HEADERS})
target_include_directories(simapi INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")

install(DIRECTORY simapi/ DESTINATION include/simapi)
