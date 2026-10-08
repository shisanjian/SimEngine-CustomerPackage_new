// ============================================================
// 【组件基类】ComponentBase.ned
//
// 所有可挂载组件的 NED 基类。一般不单独实例化，只被 extends。
// C++：models::ComponentBase（hostPlatform / sendLocal / sendToPlatform）
//
// 派生 simple 必须写 @class(自己的类名)，否则会实例化本基类。
// 报文不靠 connections：组件 input in 为 @loose，C++ 用 sendDirect。
// ============================================================

package simengine.platform;

simple ComponentBase
{
    parameters:
        // 组件在本平台内的业务名；空则 C++ 用模块实例名（getName()）
        string componentId = default("");
        // 指定 C++ 类（配合主根 package.ned 的 @namespace(models)）
        @class(ComponentBase);
    gates:
        input in @loose;
        output out @loose;
}
