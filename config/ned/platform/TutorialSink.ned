// ============================================================
// 【教学】TutorialSink.ned —— 最简接收端
//
// 对应 C++：models::TutorialSink（与 TutorialModule 写在同一个 .cc 里）
// 作用：演示“门上收到别人 send 来的消息 → 处理 → delete msg”
//
// 和 TutorialModule 的对比：
//   TutorialModule 负责发（output out）
//   TutorialSink    负责收（input in）
// 二者在 TutorialScenario 里用 connections 连起来。
//
// 注意：本模块的 in 没有写 @loose，场景里必须连上，否则搭网报错。
// ============================================================

package simengine.platform;

simple TutorialSink
{
    parameters:
        // 日志里显示的名字，场景里可改成“学生模块”
        string sinkName = default("教学接收端");

    gates:
        // 只收不发。对端：teacher.out --> student.in
        input in;
}
