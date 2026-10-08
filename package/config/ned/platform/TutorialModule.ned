// ============================================================
// 【教学】TutorialModule.ned —— NED 语法与参数格式全集示例
//
// 对应 C++：models::TutorialModule（见 TutorialModule.h/.cc）
// 本文件重点说明：
//   1) simple 模块怎么声明
//   2) parameters 区有哪些类型、写法、单位、默认值
//   3) gates 门怎么声明（供网络 connections 连线）
//
// 运行场景：TutorialScenario
//   SimEngine.exe models TutorialScenario 5
// ============================================================

package simengine.platform;

// ------------------------------------------------------------
// simple 模块：最常用的“叶子模块”，直接对应一个 C++ 类
// 名称必须与 C++ 类名一致（再配合主根 @namespace(models)）
// ------------------------------------------------------------
simple TutorialModule
{
    // ========================================================
    // parameters：参数区
    // - 可在 network 的子模块实例里覆盖默认值
    // - C++ 用 par("参数名") 读取
    // ========================================================
    parameters:
        // -------- string：字符串 --------
        // 写法：string 名 = default("默认值");
        // C++：par("moduleName").stdstringValue();
        string moduleName = default("教学模块");

        // -------- bool：布尔 --------
        // 写法：true / false
        // C++：par("enableVerbose").boolValue();  或 bool(par("enableVerbose"));
        bool enableVerbose = default(true);

        // -------- int：整数 --------
        // C++：par("maxTicks").intValue();  或 int(par("maxTicks"));
        int maxTicks = default(10);

        // -------- double：浮点（无单位） --------
        // C++：par("gain").doubleValue();  或 double(par("gain"));
        // 也可写：double gain = default(1.0);
        double gain = default(1.5);

        // -------- double + @unit：带物理单位 --------
        // @unit(s) 表示“秒”。NED 里可写 1s / 500ms / 0.5s
        // C++ 读到的是换算后的数值（秒）；也可用 simtime_t 接
        // C++：simtime_t t = par("tickInterval");
        //      或 double sec = par("tickInterval").doubleValue();
        double tickInterval @unit(s) = default(1s);

        // 另一个单位示例：米
        // NED 可写 100m / 0.1km（若单位系统支持换算）
        double distance @unit(m) = default(100m);

        // -------- volatile：每次读取重新求值 --------
        // 普通参数在 initialize 时“固化”；volatile 每次 par() 都可能变
        // 常用于随机数：uniform(1,3)、exponential(2) 等
        // C++：每次需要时再 par("noise")，不要只读一次存成员就完事
        volatile double noise = default(uniform(0, 1));

        // -------- 无 default：必须在网络/上层赋值 --------
        // 若不赋会报错。教学场景里我们在 TutorialScenario 里赋值。
        // 若想可省略，应写成 default(...)
        int lessonId;

        // -------- 用表达式做默认值 --------
        // default 里可以写 NED 表达式（引用同模块其它参数）
        int doubleMaxTicks = default(2 * maxTicks);

        // -------- xml：内联 XML / 外部 XML 文件 --------
        // xml("<.../>")      → 调用环境 getParsedXMLString（属性形式携带全部示例参数）
        // xmldoc("file.xml") → 调用环境 getXMLDocument（子节点形式携带全部示例参数）
        // C++：cXMLElement *n = par("xxx").xmlValue();
        xml extraConfig = default(xml("<cfg moduleName=\"教学模块\" enableVerbose=\"true\" maxTicks=\"10\" gain=\"1.5\" tickInterval=\"1\" tickIntervalUnit=\"s\" distance=\"100\" distanceUnit=\"m\" noise=\"0\" lessonId=\"0\" doubleMaxTicks=\"20\" sinkName=\"教学接收端\"/>"));
        // 外部文件：models/tutorial_config.xml（字段与上表一一对应，用子节点写法）
        xml fileConfig = default(xmldoc("tutorial_config.xml"));

    // ========================================================
    // gates：门（模块之间传消息的“端口”）
    // - input  ：只收消息
    // - output ：只发消息
    // - inout  ：双向（本教学未用）
    // - 向量门：out[3] 这种写法本教学未展开，见官方文档
    // ========================================================
    gates:
        // @loose：允许不连线（本教学场景只连 out→sink，in 留给扩展）
        input in @loose;  // 收其它模块发来的消息（可选）
        output out;       // 向其它模块发消息（场景中已连到 TutorialSink）
}
