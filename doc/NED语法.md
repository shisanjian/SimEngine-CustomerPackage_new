# NED 语法：关键字、写法与备注

NED（Network Description）是 OMNeT++ 用来**描述模块类型和场景拓扑**的语言，不是 C++。它不写 `if (simTime() > 3)` 那种运行期分支（少数表达式除外），只回答：有哪些模块、什么参数、门怎么连。

本仓库的 NED 按类型放在 `config/ned/` 的分类子目录里。引擎把**每个分类目录单独当成 NED 根**加载，所以类型用短名：`CombatAircraft`、`Radar`、`CombatScenario`。不要写 `package sensors;`，也不必 `import`。C++ 仍在 `namespace models`，配对见 [创建新模型.md](创建新模型.md)。

![NED 声明类型，C++ 实现行为](images/ned-cpp-pairing.png)

下面按“你会碰到的顺序”讲。标了 **本仓库在用** 的，抄现成文件最稳；标了 **官方有、本仓库未用** 的，知道即可，避免和网上完整手册混淆。

---

## 1. 文件与注释

| 写法 | 含义 |
|------|------|
| `//` 到行末 | 单行注释 |
| `/* ... */` | 块注释（本仓库较少用） |
| 一个 `.ned` 文件 | 可放多个 `simple` / `module` / `network` |

文件名不必等于类型名，但本仓库习惯 **一个主类型一个文件**，例如 `TutorialModule.ned` 里是 `simple TutorialModule`。

`package.ned` 是例外：名字固定。本仓库无名包只能有一份，放在 `config/ned/platform/package.ned`。其它分类目录（`sensors/`、`comm/`、`weapons/`、`scenarios/`）不要再放。

---

## 2. `package.ned`：C++ 命名空间（本仓库必读）

```ned
@namespace(models);
```

| 关键字 / 属性 | 备注 |
|---------------|------|
| `@namespace(models)` | 本目录里 simple 对应的 C++ 类默认在 `namespace models` |

每个分类目录都是独立的 NED 根，**同属无名包**。无名包全网只能有一份 `package.ned`，本仓库放在 `config/ned/platform/package.ned`（不要 UTF-8 BOM）。其它分类目录不要再放 `package.ned`。不要在普通 `.ned` 里写 `package sensors;`：类型名就是短名。跨目录也直接写短名，不必 `import`（见第 19 节）。

对应关系：

```text
NED:  simple Radar
C++:  namespace models { class Radar : public cSimpleModule { ... }; }
C++:  Define_Module(Radar);
```

启动网络用短名 `CombatScenario`。分类目录里不要再套一层含 NED 的子目录。

---

## 3. 三种类型声明

```ned
simple  叶子名 { ... }     // 有 C++ 类
module  盒子名 { ... }     // 复合：只有子模块，通常无 @class
network 场景名 { ... }     // 可启动的顶层；名字 = 命令行第二参数
```

| 关键字 | 谁用 | 有没有 C++ |
|--------|------|------------|
| `simple` | 雷达、教学模块、`PlatformCore` | 必须有，且类名默认等于 simple 名 |
| `module` | `PlatformShell`、`CombatAircraft` | 一般没有。内核用通用 `cModule` 当容器 |
| `network` | `TutorialScenario` 等 | 没有。启动后它成为系统模块（根） |

`network` 在语法上很像 `module`，差别是：**只有 network 能作为 `startAsync("名字")` 的入口**。

官方还有 `channel`、`channelinterface`、`moduleinterface`，本仓库未用。消息在教学场景里走门连线，作战场景里走 `sendDirect`，都不自定义 channel。

---

## 4. 文件结构顺序

一个类型内部，区块顺序习惯是：

```text
simple 名字 [extends 基类] [like 接口]
{
    parameters:
        ...
    gates:
        ...
    submodules:          // simple 里几乎不用
        ...
    connections:         // simple 里几乎不用
        ...
}
```

| 区块名 | 谁需要 | 备注 |
|--------|--------|------|
| `parameters:` | 几乎总有 | 参数和属性（`@class` 也写在这里） |
| `gates:` | 要收发消息的 simple | 没有门就不能 `send`；`sendDirect` 仍要求对方有目标门 |
| `submodules:` | `module` / `network` | 列出里面的实例 |
| `connections:` | 要用 `send` 的 network | 作战场景可以整段省略 |
| `types:` | 本仓库未用 | 在类型内部再嵌套定义子类型 |

区块都可以省略。没有参数的 simple 可以只写 `simple Foo {}`。

---

## 5. 标识符与名字

- 类型名、实例名、参数名、门名：字母 / 数字 / 下划线，**不能以数字开头**。
- **区分大小写**：`HelloBeacon` 和 `hellobeacon` 是两个名字。
- 同一 `network` 里实例名不能重复。
- 类型名在已加载的 NED 集合里应当唯一（本仓库所有 NED 平铺在一个目录，不要定义两个 `simple Radar`）。

三个经常被混的名字：

| 名字 | 例子 | 谁在用 |
|------|------|--------|
| 类型名 | `CombatAircraft` | `submodules` 里冒号右边；`cModuleType::find` |
| 实例名 | `striker` | 冒号左边；`getSubmodule("striker")`；模块路径 |
| 业务 ID | `platformId = "RED-STK"` | C++ 注册表、指挥链；**不是**实例名 |

作战代码查找组件时用的是实例名 `core` / `nav` / `comm`，这些字符串写死在 C++ 里，NED 里不要改名。

---

## 6. `parameters`：类型

```ned
parameters:
    bool   enableVerbose = default(true);
    int    maxTicks = default(10);
    double gain = default(1.5);
    double tickInterval @unit(s) = default(1s);
    string moduleName = default("教学模块");
    xml    extraConfig = default(xml("<cfg/>"));
    xml    fileConfig = default(xmldoc("tutorial_config.xml"));
    int    lessonId;    // 无 default：上层必须赋值
```

| 关键字 | 存什么 | C++ 怎么读 |
|--------|--------|------------|
| `bool` | `true` / `false` | `par("x").boolValue()` |
| `int` | 整数 | `par("x").intValue()` |
| `double` | 浮点，可带 `@unit` | `par("x").doubleValue()` 或赋给 `simtime_t` |
| `string` | 双引号字符串 | `par("x").stdstringValue()` |
| `xml` | XML 树 | `par("x").xmlValue()` → `cXMLElement*` |
| `object` | OMNeT 6 对象参数 | 本仓库未用 |

没有 `float`。时间、距离都用 `double` + `@unit`。

`int lessonId;` 这种**不写 default** 的参数，必须在 network / 上层实例里赋值，否则搭网失败。

---

## 7. `default`、赋值、覆盖

```ned
int maxTicks = default(10);          // 类型上的默认
int doubleMaxTicks = default(2 * maxTicks);  // 默认值可以是表达式

// 场景里覆盖：
teacher: TutorialModule {
    maxTicks = 20;                   // 覆盖 default
    lessonId = 101;                  // 补上无 default 的参数
}
```

| 写法 | 含义 |
|------|------|
| `名字 = default(值);` | 声明参数并给默认 |
| `名字;` | 声明、无默认，必须被赋值 |
| `名字 = 值;`（在实例或派生类型里） | 覆盖已有参数。**不要再写一遍类型** |
| `名字 = default(新值);`（在 `extends` 的派生里） | 改默认值，实例仍可再覆盖 |

错误示例（派生 `module` 里）：

```ned
double speedMps = default(800);   // 错：基类已经声明过 speedMps
```

正确（见 `MissilePlatform`）：

```ned
speedMps = default(800);
```

---

## 8. `@unit`：单位

```ned
double tickInterval @unit(s) = default(1s);
double distance @unit(m) = default(100m);
double moveInterval @unit(s) = default(1s);
```

| 常见单位 | NED 字面量例子 | C++ 读到的数值 |
|----------|----------------|----------------|
| 时间 `s` | `1s`、`500ms`、`0.2s`、`-1s` | 秒（`simtime_t` / double） |
| 长度 `m` | `100m`、`0.1km` | 米 |

备注：

- `@unit(s)` 写在参数名后面、等号前面。
- 字面量必须带单位（`1s`），不要写无单位的 `1` 去赋给带 `@unit(s)` 的参数（可能报类型/单位错）。
- C++ **不要自己再除 1000**。`par("tickInterval")` 已经是秒。
- 本仓库用 `-1s` 表示“关闭”：例如 `autoLaunchTime = -1s`、`issueOrderTime = -1s`。这是约定，不是 NED 语法的特殊含义。

---

## 9. `volatile`：每次读取重新求值

```ned
volatile double noise = default(uniform(0, 1));
```

| | 普通参数 | `volatile` 参数 |
|--|----------|-----------------|
| 何时定值 | 搭网 / initialize 时固化 | 每次 `par("noise")` 都可能变 |
| 典型用途 | 半径、ID、周期 | 随机噪声、每次扫描不同的误差 |

C++ 必须**每次用的时候再 `par()`**，不要只在 `initialize` 读一次存进成员然后用一辈子（那就和普通参数没区别）。

常用随机表达式（NED 内置，本仓库 `noise` 用了 `uniform`）：

| 表达式 | 含义 |
|--------|------|
| `uniform(a, b)` | `[a, b)` 均匀 |
| `exponential(mean)` | 指数分布 |
| `normal(mean, stddev)` | 正态 |
| `intuniform(a, b)` | 整数均匀 |
| `min(a, b)` / `max(a, b)` | 最小 / 最大 |

---

## 10. XML 参数：`xml()` 与 `xmldoc()`

```ned
xml extraConfig = default(xml("<cfg moduleName=\"教学模块\"/>"));
xml fileConfig = default(xmldoc("tutorial_config.xml"));
```

| 函数 | 含义 | 文件在哪 |
|------|------|----------|
| `xml("...")` | 内联一小段 XML 字符串 | 没有文件 |
| `xmldoc("文件.xml")` | 读外部文件 | 相对 **该文件所在的 NED 分类目录**（如 `config/ned/platform/`） |

C++：`cXMLElement *n = par("fileConfig").xmlValue();` 再取属性或子节点。教学完整例子见 `TutorialModule.ned` 与 `TutorialModule.cc`。

---

## 11. 属性（以 `@` 开头）

写在 `parameters:` 里，看起来像参数，其实是给 OMNeT++ 或本工程看的标记。

| 属性 | 本仓库 | 含义 |
|------|--------|------|
| `@class(类名)` | **作战组件必写** | 指定 C++ 类。`extends` 时若不写，会用基类的类 |
| `@namespace(models)` | 只在 `package.ned` | 默认 C++ 命名空间 |
| `@unit(s)` | 常用 | 见第 8 节 |
| `@loose` | 门上 | 见第 12 节 |
| `@display(...)` | 未用 | 给图形 IDE 的图标/颜色，本宿主无 Qtenv |
| `@isNetwork(...)` | 未用 | 少见 |

`@class` 示例（缺了就会“只有飞机在飞”）：

```ned
simple RadarSensor extends ComponentBase
{
    parameters:
        componentId = default("radar");
        @class(RadarSensor);
}
```

`PlatformShell` 这种纯盒子**不要**写 `@class`，否则内核会去找一个并不存在的 `PlatformShell` C++ 类。

---

## 12. `gates`：门

```ned
gates:
    input in @loose;
    output out;
    inout both;          // 本仓库未用
    output outVec[];     // 向量门，本仓库未用
```

| 关键字 | 方向 | 谁发谁收 |
|--------|------|----------|
| `input` | 只入 | 别人 `send` / `sendDirect` 到这扇门；本模块 `handleMessage` |
| `output` | 只出 | 本模块 `send(msg, "out")` |
| `inout` | 双向 | 用 `<-->` 连接；本仓库不用 |

`@loose`：**允许搭网时这扇门不连线**。没有 `@loose` 的门，场景里必须出现在 `connections` 中，否则构建网络失败。

容易踩的坑：

- `@loose` **不能**让你对未连接的 `out` 调用 `send`。未连的 `send` 运行时仍会失败。
- 作战组件的 `in` 都带 `@loose`，因为根本不写 `connections`，靠 `sendDirect(..., "in")`。
- `TutorialSink` 的 `in` **没有** `@loose`，所以 `TutorialScenario` 必须写 `teacher.out --> student.in`。

向量门：`output out[3];` 或 `output out[];`（大小由连接数或参数决定）。C++ 用 `send(msg, "out", 下标)`。本仓库教学未展开。

---

## 13. `submodules`：实例

```ned
submodules:
    teacher: TutorialModule {
        moduleName = "老师模块";
        lessonId = 101;
    }
    student: TutorialSink {
        sinkName = "学生模块";
    }
```

语法：

```text
实例名: 类型名 {
    参数 = 值;
}
```

| 写法 | 含义 |
|------|------|
| `alpha: HelloBeacon;` | 全用类型默认参数，大括号可省略 |
| `radar: RadarSensor { rangeKm = parent.radarRangeKm; }` | 把外壳参数传给内部 |
| `foo[10]: HelloBeacon;` | 模块向量（10 个实例），本仓库未用 |
| `foo[n]: HelloBeacon;` | 个数来自参数 `n`，本仓库未用 |

复合模块里，**子模块实例名**就是 C++ `getSubmodule("core")` 的参数。`PlatformShell` 里必须叫 `core`、`nav`、`comm`。

---

## 14. `parent` 与参数转发

```ned
module PlatformShell
{
    parameters:
        string platformId;
        double latitude;
        ...
    submodules:
        core: PlatformCore {
            platformId = parent.platformId;
            latitude = parent.latitude;
        }
}
```

| 关键字 | 含义 |
|--------|------|
| `parent.xxx` | 外层模块的参数 `xxx` |
| `this.xxx` | 本模块自己的参数（少用，和直接写 `xxx` 类似） |
| `xxx`（在子模块赋值右侧） | 一般指子模块自己的参数，或按 NED 作用域解析 |

场景只给外壳赋值：

```ned
striker: CombatAircraft {
    platformId = "RED-STK";
    latitude = 39.92;
}
```

内部 `core.platformId` 并不在场景里出现，而是 `CombatAircraft` ← `PlatformShell` 用 `parent.platformId` 传下去。改场景参数就能改飞机内部，不必碰 `PlatformCore.ned`。

---

## 15. `extends`：继承

```ned
simple NavigationComponent extends ComponentBase { ... }
module CombatAircraft extends PlatformShell { ... }
module MissilePlatform extends PlatformShell { ... }
```

| 规则 | 备注 |
|------|------|
| 派生拥有基类的参数、门、子模块 | `CombatAircraft` 自带 `core/nav/comm`，再自己加 `radar/...` |
| 派生 **simple** 必须 `@class(自己)` | 否则 C++ 类型还是基类 |
| 派生改默认值 | `platformKind = default("missile");` 不要重复类型 |
| 不能用继承代替 `network` | 场景仍要单独写 `network Xxx` |

NED 的 `extends` 和 C++ 的 `class RadarSensor : public ComponentBase` 要**一起改**。只改一边会错位。

官方还有 `like`（按接口插拔类型）和 `typename`（子模块类型由参数决定）。本仓库未用；动态导弹是 C++ `cModuleType::find("MissilePlatform")` 创建，不是 NED `typename`。

---

## 16. `connections`：连线

```ned
connections:
    teacher.out --> student.in;
```

| 写法 | 含义 |
|------|------|
| `A.out --> B.in` | 单向：A 的 output → B 的 input |
| `A.g <--> B.g` | 双向，两边都是 inout |
| `A.out --> B.in if cond` | 条件连接，本仓库未用 |
| `for i=0..n-1 { ... }` | 循环连线，本仓库未用 |
| `--> { delay = 10ms; } -->` | 连线上加延迟通道，本仓库未用 |
| `connections allowunconnected:` | 整网允许未连接的门（旧写法）。本仓库用门上的 `@loose` |

箭头方向必须和门方向一致：`output --> input`。写反会报错。

教学场景用连线 + C++ `send(msg, "out")`。作战场景**整段不写** `connections`，C++ 用 `sendDirect`。两种方式不要混在同一个通路上“以为连了线其实走 Direct”。

![send 走连线；sendDirect 不走连线](images/send-vs-senddirect.png)

---

## 17. `network` 完整骨架

```ned
network TutorialScenario
{
    submodules:
        teacher: TutorialModule { lessonId = 101; }
        student: TutorialSink { }
    connections:
        teacher.out --> student.in;
}
```

启动：

```bat
SimHost.exe models TutorialScenario 5
```

| 参数 | 对应 |
|------|------|
| `models` | 别名，实际加载 `<产物根>/config/ned` |
| `TutorialScenario` | `network` 标识符（短名） |
| `5` | 仿真时间上限（秒），不是 NED 语法 |

缺省网络名由 `SampleEchoPlugin` 决定（源码里当前是 `CombatScenario`），所以命令行最好三个参数都写上。

---

## 18. 表达式里还能写什么

默认值和赋值右侧是 NED 表达式，不是 C++。

| 语法 | 例子 | 备注 |
|------|------|------|
| 四则运算 | `2 * maxTicks` | 同模块参数 |
| 括号 | `(a + b) / 2` | |
| 比较 | `a > 0` | 多用于 `if` 连接，本仓库未用 |
| 布尔 | `true`、`false` | |
| 字符串 | `"RED-STK"` | 单引号不是 NED 字符串 |
| 单位字面量 | `1s`、`250m` | |
| 特殊值 | `nan`、`inf` | 少用 |
| `index` / `sizeof` | 模块向量里 | 本仓库未用 |
| `xmldoc` / `xml` | 见第 10 节 | |

**不能**在 NED 表达式里调用你的 C++ 函数。运行期逻辑一律写在 `handleMessage`。

---

## 19. `import`（本仓库不用）

官方 NED 有 `import 包名.类型;`，那是「整棵目录当一个 NED 根、子目录即包名」时的写法。本仓库不是那种布局：引擎把 `platform/`、`sensors/`、`comm/`、`weapons/`、`scenarios/` **各自当成 NED 根**，类型都在无名包里，所以：

- 场景里直接写 `redStk: CombatAircraft { ... }`
- 电台直接 `simple CommRadio extends ComponentBase`
- **不要**写 `package sensors;`，也 **不要** `import`

若误把整棵 `config/ned` 一次加载，又省略了 `package sensors;`，内核会报 `Declared package '' does not match expected package 'sensors'`。

---

## 20. 关键字速查表

按字母排列。标注 **用** = 本仓库出现；**知** = 官方有、这里基本不出现。

| 关键字 | 状态 | 一句话 |
|--------|------|--------|
| `allowunconnected` | 知 | 整网允许空门；本仓库改用 `@loose` |
| `bool` | 用 | 布尔参数 |
| `channel` | 知 | 自定义通道类型 |
| `connections` | 用 | 连线区 |
| `default` | 用 | 参数默认值 |
| `double` | 用 | 浮点参数 |
| `extends` | 用 | 类型继承 |
| `false` / `true` | 用 | 布尔字面量 |
| `for` | 知 | 循环生成子模块或连线 |
| `gates` | 用 | 门区 |
| `if` | 知 | 条件子模块 / 条件连线 |
| `import` | 知 | 导入其它包的类型；本仓库分类目录各自为根，不用 |
| `inout` | 知 | 双向门 |
| `input` | 用 | 输入门 |
| `int` | 用 | 整数参数 |
| `like` | 知 | 按接口指定可替换类型 |
| `module` | 用 | 复合模块 |
| `network` | 用 | 可启动场景 |
| `object` | 知 | 对象型参数 |
| `output` | 用 | 输出门 |
| `package` | 知 | 声明 NED 包名；本仓库分类目录各自为根，不用 |
| `parameters` | 用 | 参数区 |
| `parent` | 用 | 引用外层参数 |
| `property` | 知 | 自定义属性声明 |
| `simple` | 用 | 叶子模块 |
| `string` | 用 | 字符串参数 |
| `submodules` | 用 | 子模块区 |
| `this` | 知 | 引用本模块参数 |
| `typename` | 知 | 子模块类型由参数决定 |
| `types` | 知 | 内嵌类型定义 |
| `volatile` | 用 | 每次读取再求值 |
| `xml` | 用 | XML 参数类型 |

属性不是关键字，但常一起记：`@class`、`@namespace`、`@unit`、`@loose`、`@display`。

函数式写法：`xml()`、`xmldoc()`、`uniform()` 等，见第 9、10 节。

---

## 21. 和 C++ 对照时的硬规则

1. `simple 名字` = `class 名字` = `Define_Module(名字)`。
2. C++ 必须在 `namespace models`（与 `@namespace(models)` 一致）。
3. `extends` 的 simple 必须 `@class(派生类名)`。
4. `par("参数名")` 的字符串必须和 NED 参数名一致，拼错会运行时异常。
5. `send(msg, "门名")` 的门名必须和 NED `gates` 一致，且 output 必须已连接。
6. `sendDirect(msg, 模块, "in")` 要求目标有名为 `in` 的 input 门。
7. 改 NED 后要更新 `<产物根>/config/ned`（不必重编 DLL，除非同时改了 C++）。

---

## 22. 建议对照阅读的文件

| 想看的语法 | 打开 |
|------------|------|
| `@namespace` | 各分类目录共享的 `config/ned/platform/package.ned` |
| 参数类型全集、`volatile`、`xml`、`@unit`、`@loose` | `TutorialModule.ned` |
| `network` + `connections` | `TutorialScenario.ned` |
| 无门、扁平 `simple` 场景 | `Radar.ned`、`RadarScenario.ned` |
| `simple extends` + `@class` | `ComponentBase.ned` |
| `module extends` + `parent.xxx` | `CombatPlatforms.ned` |
| 只配参数、无连线的作战网 | `CombatScenario.ned` |

写新场景时：先抄 `TutorialScenario.ned`（连线）或 `RadarScenario.ned`（不连线），不要一上来改 `CombatAircraft` 的内部实例名。
