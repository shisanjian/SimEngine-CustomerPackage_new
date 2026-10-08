# 目标已存在则不覆盖，避免重新编译把运行中改过的用户文件冲掉。
if(NOT DEFINED SRC OR NOT DEFINED DST)
    message(FATAL_ERROR "CopyIfAbsent 需要 -DSRC= 和 -DDST=")
endif()
if(NOT EXISTS "${DST}")
    get_filename_component(_dir "${DST}" DIRECTORY)
    file(MAKE_DIRECTORY "${_dir}")
    configure_file("${SRC}" "${DST}" COPYONLY)
endif()
