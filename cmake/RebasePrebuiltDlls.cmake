# 把 OMNeT / MinGW 预编译 DLL 重定基址并关掉 ASLR。
# 这些 DLL 自带高熵 ASLR，和我们的插件一旦被分到相距超过 2GB，
# MinGW 加载期的 32 位伪重定位就会直接把进程打掉。
# 调用：cmake -DBIN_DIR=... -DEDITBIN=... -P RebasePrebuiltDlls.cmake
# 必须排在 copy_directory 预编译运行时之后，否则会被原文件盖掉。

if(NOT BIN_DIR)
    message(FATAL_ERROR "BIN_DIR is required")
endif()
if(NOT EDITBIN OR NOT EXISTS "${EDITBIN}")
    message(FATAL_ERROR "EDITBIN is required")
endif()

set(_dlls)
foreach(_name libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll)
    if(EXISTS "${BIN_DIR}/${_name}")
        list(APPEND _dlls "${BIN_DIR}/${_name}")
    endif()
endforeach()
file(GLOB _opp "${BIN_DIR}/libopp*.dll")
list(APPEND _dlls ${_opp})
if(NOT _dlls)
    message(FATAL_ERROR "no prebuilt runtime DLLs under ${BIN_DIR}")
endif()

execute_process(
    COMMAND "${EDITBIN}" /nologo /DYNAMICBASE:NO /HIGHENTROPYVA:NO
            /REBASE:BASE=0x10000000,DOWN ${_dlls}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "editbin rebase failed (${_rc}): ${_out} ${_err}")
endif()
