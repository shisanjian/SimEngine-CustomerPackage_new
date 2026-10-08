// =============================================================================
// 【负载测试】LoadPump.ned —— 对应 C++：models::LoadPump
//
// simple 名称必须与 C++ 类名一致（LoadPump）。
// 次数/1 秒模式由测试 exe 写全局 g_loadPump，不依赖 omnetpp.ini。
// 下面两个参数仅作文档/NED 默认，C++ 当前未 par() 读取。
//
// 本模块没有 gates：不向其它模块 send，只对自己 scheduleAt 自消息。
// =============================================================================
package simengine.tests;

simple LoadPump
{
    parameters:
        @display("i=block/timer");                 // NED 编辑器图标（无 GUI 运行可忽略）
        int messageCount = default(100000);        // 文档：固定次数缺省十万
        bool oneSecondMode = default(false);       // 文档：是否按 1 秒墙钟停
}
