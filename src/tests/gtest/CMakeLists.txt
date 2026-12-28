# 验收协议功能项。每个子目录是一个可在 Windows 与银河麒麟上编译的 GTest 工程。
# 源文件里不要写 main。入口由 GTest::gtest_main 提供。
#
#   event    1.1 事件管理
#   plugin   1.2 插件管理（夹具动态库在 plugin_fixtures，不链进测试 exe）
#   time     1.3 时间管理
#   pubsub   1.4 订阅分发、记录与回放
#   thread   1.5 多线程
#   login    1.6 用户登录
#   log      1.7 日志管理
#   perf     2   性能指标
#
# 协议没达到的断言失败信息以【未通过】开头。这里不改产品代码。

add_subdirectory(event)
add_subdirectory(plugin)
add_subdirectory(time)
add_subdirectory(pubsub)
add_subdirectory(thread)
add_subdirectory(login)
add_subdirectory(login_host)
add_subdirectory(log)
add_subdirectory(perf)
