# =============================================================================
# test_eventbus_priority：EventBus 按优先级派发（积压后再弹出）
# =============================================================================

simengine_add_executable(test_eventbus_priority
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    KIND TEST
    LINK_LIBS simfw simapi
)
