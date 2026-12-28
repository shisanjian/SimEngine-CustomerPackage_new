# 把 OMNeT / MinGW / OpenSSL 预编译 DLL 收进低地址并关掉 ASLR。
# 调用：cmake -DBIN_DIR=... -P RebasePrebuiltDlls.cmake
# 必须排在 copy_directory 预编译运行时之后，否则会被原文件盖掉。
# 不使用 editbin，客户机器没有 Visual Studio 也能做。

if(NOT BIN_DIR)
    message(FATAL_ERROR "BIN_DIR is required")
endif()
find_program(_powershell powershell)
if(NOT _powershell)
    message(FATAL_ERROR "powershell.exe not found")
endif()
set(_script "${CMAKE_CURRENT_LIST_DIR}/../scripts/rebase_runtime.ps1")
if(NOT EXISTS "${_script}")
    message(FATAL_ERROR "rebase script not found: ${_script}")
endif()
execute_process(
    COMMAND "${_powershell}" -NoProfile -ExecutionPolicy Bypass
        -File "${_script}" -BinDir "${BIN_DIR}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "rebase runtime DLLs failed (${_rc}): ${_out}${_err}")
endif()
if(_out)
    message(STATUS "${_out}")
endif()
