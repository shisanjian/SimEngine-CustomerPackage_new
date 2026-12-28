# simsession — 显控登录加解密。simsession_host — 主机登录加解密。
# 两个库各自带会话和可替换加密。不要链进同一个程序，seal / open 等同名符号会冲突。
# 不连数据库，也不收发 TCP/UDP。

simengine_watch_source_tree(DIR "${CMAKE_CURRENT_SOURCE_DIR}")

set(SIMSESSION_SOURCES
    src/Cipher.cpp
    src/Login.cpp
)

if(NOT OMNETPP_TOOLS)
    set(OMNETPP_TOOLS "${CMAKE_SOURCE_DIR}/tools/win32.x86_64")
endif()

function(simsession_add_role target_name output_name)
    add_library(${target_name} SHARED ${SIMSESSION_SOURCES})
    target_compile_definitions(${target_name} PRIVATE SIMSESSION_BUILD)
    if(target_name STREQUAL "simsession_host")
        target_compile_definitions(${target_name} PRIVATE SIMSESSION_HOST)
    endif()
    target_include_directories(${target_name}
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    if(WIN32)
        target_link_directories(${target_name} PRIVATE "${OMNETPP_TOOLS}/mingw64/lib")
        target_link_libraries(${target_name} PRIVATE crypto)
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${OMNETPP_TOOLS}/mingw64/bin/libcrypto-1_1-x64.dll"
                "${SIMENGINE_BIN_DIR}/libcrypto-1_1-x64.dll"
            VERBATIM)
    else()
        find_package(OpenSSL REQUIRED)
        target_link_libraries(${target_name} PRIVATE OpenSSL::Crypto)
    endif()
    simengine_mingw_link(${target_name})
    simengine_apply_flags(${target_name})
    simengine_debug_pdb(${target_name})
    set_target_properties(${target_name} PROPERTIES
        OUTPUT_NAME "${output_name}"
        RUNTIME_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        LIBRARY_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
        ARCHIVE_OUTPUT_DIRECTORY "${SIMENGINE_BIN_DIR}"
    )
endfunction()

simsession_add_role(simsession simsession)
simsession_add_role(simsession_host simsession_host)

install(TARGETS simsession
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION bin
)
# 给显控的包带会话和可替换加密。HostLogin.h 留在本工程。
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/include/simsession/Login.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/simsession/Cipher.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/simsession/Export.h"
    DESTINATION include/simsession)
