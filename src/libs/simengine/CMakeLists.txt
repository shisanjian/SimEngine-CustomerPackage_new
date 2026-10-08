# simengine — embedded OMNeT++ simulation engine library
#
# 源文件自动扫描，不必在本文件逐条列出：
#   - 本目录 engine/、adapter/（递归；排除 adapter/opp_common 第三方 SAX）
#   - 仓库 src/models/ 下全部 .cc/.cpp/.h（递归，含 platform/sensors/comm/weapons）
# 新增 C++ 模型：放进 src/models/<分类>/ ；对应 NED 放进 config/ned/<分类>/（包名 simengine.<分类>）。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")
simengine_watch_source_tree(DIR "${CMAKE_SOURCE_DIR}/src/models")

simengine_glob_sources(SIMENGINE_SOURCES
    DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/engine"
        "${CMAKE_CURRENT_SOURCE_DIR}/adapter"
        "${CMAKE_SOURCE_DIR}/src/models"
    RECURSE
    EXCLUDE_REGEX "opp_common"
)

add_library(simengine SHARED ${SIMENGINE_SOURCES})

# 按 src/ 目录树分组（models/platform、models/sensors 等），便于 CMake/IDE 视图。
source_group(TREE "${CMAKE_SOURCE_DIR}/src" FILES ${SIMENGINE_SOURCES})

target_compile_definitions(simengine PRIVATE SIMENGINE_BUILD)

target_include_directories(simengine
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_SOURCE_DIR}/src/models"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/adapter/opp_common"
)

target_link_libraries(simengine PUBLIC simapi simfw simauth simrecord OMNeTPP::Kernel Threads::Threads)

simengine_mingw_link(simengine)
simengine_apply_flags(simengine)
simengine_debug_pdb(simengine)

set_target_properties(simengine PROPERTIES
    OUTPUT_NAME "simengine"
    RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
)

install(TARGETS simengine
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
