# Locate extracted OMNeT++ SDK under third_party/omnetpp-6.0.3 (or OMNETPP_ROOT).

set(_omnetpp_hints
    "${CMAKE_SOURCE_DIR}/third_party/omnetpp-6.0.3"
    "${OMNETPP_ROOT}"
)

find_path(OMNETPP_INCLUDE_DIR
    NAMES omnetpp.h
    HINTS ${_omnetpp_hints}
    PATH_SUFFIXES include
)

# Debug 构建优先链接 *_dbg 导入库，便于调试
set(_opp_suffix "")
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_opp_suffix "_dbg")
endif()

find_library(OMNETPP_SIM_LIBRARY
    NAMES oppsim${_opp_suffix} liboppsim${_opp_suffix} oppsim liboppsim
    HINTS ${_omnetpp_hints}
    PATH_SUFFIXES lib
)

find_library(OMNETPP_COMMON_LIBRARY
    NAMES oppcommon${_opp_suffix} liboppcommon${_opp_suffix} oppcommon liboppcommon
    HINTS ${_omnetpp_hints}
    PATH_SUFFIXES lib
)

find_library(OMNETPP_NEDXML_LIBRARY
    NAMES oppnedxml${_opp_suffix} liboppnedxml${_opp_suffix} oppnedxml liboppnedxml
    HINTS ${_omnetpp_hints}
    PATH_SUFFIXES lib
)

find_path(OMNETPP_BIN_DIR
    NAMES liboppsim.dll liboppsim.so liboppsim_dbg.dll
    HINTS ${_omnetpp_hints}
    PATH_SUFFIXES bin
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(OMNeTPP
    REQUIRED_VARS
        OMNETPP_INCLUDE_DIR
        OMNETPP_SIM_LIBRARY
        OMNETPP_COMMON_LIBRARY
        OMNETPP_NEDXML_LIBRARY
)

if(OMNeTPP_FOUND AND NOT TARGET OMNeTPP::Kernel)
    add_library(OMNeTPP::Kernel INTERFACE IMPORTED)
    target_include_directories(OMNeTPP::Kernel INTERFACE "${OMNETPP_INCLUDE_DIR}")
    target_link_libraries(OMNeTPP::Kernel INTERFACE
        "${OMNETPP_SIM_LIBRARY}"
        "${OMNETPP_COMMON_LIBRARY}"
        "${OMNETPP_NEDXML_LIBRARY}"
    )
    target_compile_definitions(OMNeTPP::Kernel INTERFACE
        OMNETPPLIBS_IMPORT
        WITH_NETBUILDER
    )
endif()

mark_as_advanced(
    OMNETPP_INCLUDE_DIR
    OMNETPP_SIM_LIBRARY
    OMNETPP_COMMON_LIBRARY
    OMNETPP_NEDXML_LIBRARY
    OMNETPP_BIN_DIR
)
