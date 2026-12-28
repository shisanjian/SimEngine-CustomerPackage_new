# 验收插件夹具单独输出到 bin/gtest_plugins，不和产品插件混在一个目录里。
# 测试按用例把需要的几个库拷到临时目录再装载。

set(_acc_plug_dir "${SIMENGINE_BIN_DIR}/gtest_plugins")

function(acc_plugin target output)
    cmake_parse_arguments(ARG "" "" "SOURCES" ${ARGN})
    add_library(${target} MODULE ${ARG_SOURCES})
    target_link_libraries(${target} PRIVATE simfw)
    simengine_mingw_link(${target})
    simengine_apply_flags(${target})
    simengine_debug_pdb(${target})
    set_target_properties(${target} PROPERTIES
        PREFIX ""
        OUTPUT_NAME "${output}"
        RUNTIME_OUTPUT_DIRECTORY "${_acc_plug_dir}"
        LIBRARY_OUTPUT_DIRECTORY "${_acc_plug_dir}"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/archive"
    )
endfunction()

set(_fix "${CMAKE_CURRENT_SOURCE_DIR}/../plugin_fixtures")
acc_plugin(acc_plug_base "GTestPlugB_base" SOURCES "${_fix}/Base.cpp")
acc_plugin(acc_plug_need "GTestPlugA_need" SOURCES "${_fix}/Need.cpp")
acc_plugin(acc_plug_low "GTestPlugLow" SOURCES "${_fix}/Low.cpp")
acc_plugin(acc_plug_missing "GTestPlugMissing" SOURCES "${_fix}/Missing.cpp")
acc_plugin(acc_plug_cycle_a "GTestPlugCycleA" SOURCES "${_fix}/CycleA.cpp")
acc_plugin(acc_plug_cycle_b "GTestPlugCycleB" SOURCES "${_fix}/CycleB.cpp")
acc_plugin(acc_plug_badabi "GTestPlugBadAbi" SOURCES "${_fix}/BadAbi.cpp")
acc_plugin(acc_plug_fail "GTestPlugFailInit" SOURCES "${_fix}/FailInit.cpp")

simengine_add_gtest(test_gtest_acc_plugin
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simfw logger
)
target_include_directories(test_gtest_acc_plugin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../support")
file(TO_CMAKE_PATH "${_acc_plug_dir}" _acc_plug_dir_def)
target_compile_definitions(test_gtest_acc_plugin PRIVATE "ACC_PLUGIN_DIR=\"${_acc_plug_dir_def}\"")
add_dependencies(test_gtest_acc_plugin
    acc_plug_base acc_plug_need acc_plug_low acc_plug_missing
    acc_plug_cycle_a acc_plug_cycle_b acc_plug_badabi acc_plug_fail)
