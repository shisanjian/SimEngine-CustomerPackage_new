# =============================================================================
# test_eventbus_isolate：同一事件上单个监听器抛错，后续监听器和后续事件继续
# =============================================================================

simengine_add_executable(test_eventbus_isolate
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simapi
)
