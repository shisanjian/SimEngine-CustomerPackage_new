# =============================================================================
# test_cmessage_load：cMessage / FES 仿真负载测试
#
# 必须链接 simengine（从而带上 OMNeT++ 内核）。LoadPump.cc 含 Define_Module，
# 模块代码在本 exe 里，不在 libsimengine.dll。
#
# DEFINES：
#   OMNETPPLIBS_IMPORT —— 本目标不编译 OMNeT++ 库，按 dllimport 使用头文件
#   WITH_NETBUILDER    —— 与本仓库 OMNeT++ SDK 的编译开关一致
#
# 依赖 SimHost：借用它 POST_BUILD 把 config/ned、config/scenarios、OMNeT++ 运行库
# 拷到 <build>/config 与 <build>/bin，测试才能 loadModels 并加载 DLL。
# =============================================================================

simengine_add_executable(test_cmessage_load
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simengine simapi
    DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
)

if(TARGET SimHost)
    add_dependencies(test_cmessage_load SimHost)
endif()
