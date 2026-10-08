# Toolchain: use bundled OMNeT++ MinGW clang (same ABI as third_party libs).
# Default: <project>/tools/win32.x86_64  （客户演示包相对路径）

if(NOT OMNETPP_TOOLS)
    get_filename_component(_simengine_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
    set(OMNETPP_TOOLS "${_simengine_root}/tools/win32.x86_64")
endif()

file(TO_CMAKE_PATH "${OMNETPP_TOOLS}" OMNETPP_TOOLS)
set(MINGW_ROOT "${OMNETPP_TOOLS}/mingw64")

if(NOT EXISTS "${MINGW_ROOT}/bin/clang++.exe")
    message(FATAL_ERROR
        "未找到 clang++: ${MINGW_ROOT}/bin/clang++.exe\n"
        "请确认演示包中的 tools/win32.x86_64/mingw64 完整。")
endif()

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_C_COMPILER   "${MINGW_ROOT}/bin/clang.exe")
set(CMAKE_CXX_COMPILER "${MINGW_ROOT}/bin/clang++.exe")
set(CMAKE_RC_COMPILER  "${MINGW_ROOT}/bin/windres.exe")
set(CMAKE_ADDR2LINE    "${MINGW_ROOT}/bin/llvm-addr2line.exe")
set(CMAKE_AR           "${MINGW_ROOT}/bin/llvm-ar.exe")
set(CMAKE_NM           "${MINGW_ROOT}/bin/llvm-nm.exe")
set(CMAKE_OBJCOPY      "${MINGW_ROOT}/bin/llvm-objcopy.exe")
set(CMAKE_OBJDUMP      "${MINGW_ROOT}/bin/llvm-objdump.exe")
set(CMAKE_RANLIB       "${MINGW_ROOT}/bin/llvm-ranlib.exe")
set(CMAKE_STRIP        "${MINGW_ROOT}/bin/llvm-strip.exe")
set(CMAKE_LINKER       "${MINGW_ROOT}/bin/ld.lld.exe")

list(APPEND CMAKE_PROGRAM_PATH "${MINGW_ROOT}/bin")
set(CMAKE_MAKE_PROGRAM "${MINGW_ROOT}/bin/ninja.exe" CACHE FILEPATH "" FORCE)
set(CMAKE_FIND_ROOT_PATH "${MINGW_ROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
