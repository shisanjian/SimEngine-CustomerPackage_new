// ============================================================
// 【通信电台】CommRadio.ned
// C++：models::CommRadio
// 跨平台报文经本模块：超 rangeKm 丢弃，否则转到对端 comm。
// ============================================================

package simengine.comm;

import simengine.platform.ComponentBase;

simple CommRadio extends ComponentBase
{
    parameters:
        componentId = default("comm");
        double rangeKm = default(200);
        @class(CommRadio);
}
