// ============================================================
// 【教学】TutorialScenario.ned —— 把模块实例化并连线
//
// 本文件演示 network 的完整结构：
//   1) network 名称 = 启动时传给引擎的网络名
//   2) submodules：创建模块实例，并覆盖 NED 参数
//   3) connections：把 output 门连到 input 门
//
// 运行：
//   SimHost.exe models TutorialScenario 5
// 说明文档：doc/教学模型说明.md
//
// 和作战场景的差别：
//   这里靠 connections 把门连上，C++ 里 send(msg, "out")。
//   CombatScenario 不写 connections，组件之间 sendDirect。
// ============================================================

package simengine.scenarios;

// 一行导入 simengine 下全部子包（含任意深度）。启用时把下面几行 import 注释掉即可。
// import simengine.**;
import simengine.platform.*;

network TutorialScenario
{
    // --------------------------------------------------------
    // submodules：子模块实例列表
    // 语法：实例名: 类型名 { 参数覆盖... }
    // 实例名在同一网络内必须唯一（teacher / student 不能各写两份同名）
    // --------------------------------------------------------
    submodules:
        // 发送端：对应 TutorialModule.ned
        teacher: TutorialModule {
            // 覆盖/补全 TutorialModule 中的参数
            moduleName = "老师模块";
            enableVerbose = true;
            // 节拍次数；到点后不再 scheduleAt
            maxTicks = 20;
            gain = 2.0;
            // 每 1 仿真秒发一拍报文
            tickInterval = 1s;
            distance = 250m;
            // 无 default 的参数，这里必须给；会塞进报文 kind
            lessonId = 101;
            // noise / doubleMaxTicks / extraConfig / fileConfig 用 NED 默认即可
        }

        // 接收端：对应 TutorialSink.ned
        student: TutorialSink {
            sinkName = "学生模块";
        }

    // --------------------------------------------------------
    // connections：连线
    // 语法：源模块.出门 --> 目标模块.入门
    // 也可用 <--> 连接 inout 门（本例不用）
    // 老师发出的 lessonPacket 会进学生的 handleMessage，处理完需 delete
    // --------------------------------------------------------
    connections:
        teacher.out --> student.in;
}
