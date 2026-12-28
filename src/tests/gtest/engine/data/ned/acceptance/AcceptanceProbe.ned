package simengine.acceptance;

// 验收探针。mode 决定这一场要排哪些事件，测试程序只负责启动和核对。
simple AcceptanceProbe
{
    parameters:
        string mode;
        double durationSec = default(0.2);
        bool switchScale = default(false);
}
