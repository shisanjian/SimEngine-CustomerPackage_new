simengine_add_gtest(test_gtest_acc_pubsub
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simfw simrecord simapi
)
target_include_directories(test_gtest_acc_pubsub PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../support")
