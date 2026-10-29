# GTest 示例与扩展

本仓库用 GoogleTest **1.15.2**（放在 `third_party/googletest`）。工程标准是 **C++14**，这一版可以按 C++14 编译。配置阶段不访问网络，Windows 和银河麒麟 V10 都用这份源码。

两套目录各编各的，测试源码相同：

| 系统 | 目录 | 怎么编译 | 怎么跑示例 |
|------|------|----------|------------|
| Windows（MinGW clang，不要用 MSVC） | `SimEngine-CustomerPackage_new` | `scripts\generate_vs2022.bat` | `powershell -File scripts\run_gtest.ps1` |
| 银河麒麟 V10 高级服务器版 | `SimEngine-CustomerPackage_kylin` | `bash scripts/build_kylin.sh` | `bash scripts/run_gtest.sh` |

三个可执行文件都进 `src/tests`，产物在对应构建目录的 `bin` 下：

| 目标 | 教什么 | 依赖 |
|------|--------|------|
| `test_gtest_tutorial` | `TEST`、`EXPECT`/`ASSERT`、夹具、参数表 | 只有 GTest |
| `test_gtest_minijson` | 给已有头文件补断言 | `simfw/MiniJson.h`，不链动态库 |
| `test_gtest_wire` | 协议往返、半包、粘包 | `simapi`（只有头） |

源文件里不要写 `main`。入口在 `GTest::gtest_main`。再写一个 `main`，链接会报重复定义。仓库里原来的 `test_auth` 等程序仍是自己的 `main`，和这三套互不替代。

## 跑法

Windows 产物默认在 `build\vs2022-mingw-debug\bin`。`libstdc++-6.dll` 等运行库已经在这个 `bin` 里，直接运行 exe 即可。只跑一条：

```bat
build\vs2022-mingw-debug\bin\test_gtest_tutorial.exe --gtest_filter=ClampPort.*
build\vs2022-mingw-debug\bin\test_gtest_tutorial.exe --gtest_list_tests
```

麒麟产物在 `build/kylin-release/bin`。根 `CMakeLists.txt` 已把运行时搜索路径设成 `$ORIGIN`，和 exe 放在一起的 `libsim*.so` 能被找到。只跑一条：

```bash
cd build/kylin-release/bin
./test_gtest_wire --gtest_filter=Wire.*
```

注册进 CTest 之后（CMake 3.18 及以上会按用例拆开）：

```bash
cd build/kylin-release
ctest --output-on-failure -R 'test_gtest_'
```

Windows 上把目录换成 `build\vs2022-mingw-debug`。用例名前缀就是目标名，例如 `test_gtest_wire.Wire.HelloRoundtrip`。

`ClampPort.DISABLED_ReadyWhenFilledIn` 默认不跑。名字以 `DISABLED_` 开头即可。要连它一起跑：

```bat
test_gtest_tutorial.exe --gtest_also_run_disabled_tests
```

## 示例里各自看哪

`test_gtest_tutorial/Assertions.cpp`：`EXPECT_EQ` 失败后还会继续看后面的检查；要用指针之前改用 `ASSERT_*`。浮点用 `EXPECT_NEAR`。`Text.Utf8Bytes` 要求字符串「显控」的长度是 6（UTF-8）。Windows 的 MinGW 和麒麟的 GCC 都加了 `-finput-charset=UTF-8 -fexec-charset=UTF-8`，两边应得到同一长度。

`Fixture.cpp`：`SetUp` 在每条用例前执行，`TearDown` 在后。每条用例是新的对象，所以 `MutationStaysInThisCase` 里加过的数，不会出现在 `AnotherCaseIsClean`。

`Parameters.cpp`：`INSTANTIATE_TEST_SUITE_P` 的 `Values(...)` 就是用例表。加一行就多一条。`PortParamName` 把用例名写成 `in_6000_out_6000`（负数写成 `n4`）。同文件的 `PrintTo` 让失败信息也按这个格式打印。名字里不要带减号，也不要使用结构体的内存字节，这样 x86_64 和飞腾/鲲鹏上的 ctest 列表一致。

`test_gtest_minijson/MiniJsonExample.cpp`：插件读 JSON 的用法，用例 `MiniJson.UsageExample`。说明在 [创建新插件.md](创建新插件.md) 的「读 JSON 配置」。

`test_gtest_minijson/MiniJsonTest.cpp`：解析带 `//` 注释的对象，检查缺字段、尾逗号、文件打不开。尾逗号目前解析失败，这条用例把这个行为固定下来。

`test_gtest_wire/WireRoundtrip.cpp`：`encode*` / `decode*` 往返，magic 的前四个字节是 `S I M B`。序列化是逐字节小端，不读主机字节序，所以 x86_64 和麒麟上的飞腾、鲲鹏结果一致。`HalfPacketThenStickyPair` 先喂 5 字节（半包），再喂完，然后一次喂进 PING+PONG（粘包）。

## 扩展：加一条检查

在已有的 `TEST(...)` 里加一行 `EXPECT_*`，或在同一个 `.cpp` 里再写一个 `TEST`。保存后重新编译这个目标。CMake 会扫描该目录下的 `.cpp`，不用把文件名写进 `CMakeLists.txt`。

只跑新用例：

```bash
./test_gtest_minijson --gtest_filter=MiniJson.你的新名字
```

参数表扩展：打开 `Parameters.cpp`，在 `Values` 里加一行 `PortCase{输入, 期望}`。

## 扩展：加一个源文件

在对应目录新建 `XxxTest.cpp`，包含 `<gtest/gtest.h>`，写 `TEST` 或 `TEST_F`。不要加 `main`。然后编整个目标：

```bat
cmake --build build\vs2022-mingw-debug --target test_gtest_tutorial
```

```bash
cmake --build build/kylin-release --target test_gtest_tutorial
```

Windows 上若 VS 解决方案里还看不到新文件，再跑一次 `scripts\generate_vs2022.bat`（或让这次构建触发的 VS 工程刷新完成）后重载 `SimEngine.sln`。麒麟不生成这套 VS 工程。

## 扩展：新建一个测试工程

1. 建目录 `src/tests/test_gtest_我的模块/`。
2. 放入 `.cpp`。目录名就是默认可执行文件名。
3. 放一个 `CMakeLists.txt`：

```cmake
simengine_add_gtest(test_gtest_我的模块
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK_LIBS simfw logger
)
```

`LINK_LIBS` 写在 GTest 后面，按需要追加。只带头文件、不链动态库时用 `INCLUDES`：

```cmake
simengine_add_gtest(test_gtest_我的模块
    DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    INCLUDES "${CMAKE_SOURCE_DIR}/src/libs/simfw/include"
)
```

`src/tests/CMakeLists.txt` 看到子目录里有 `CMakeLists.txt` 会 `add_subdirectory`，不用再去根目录登记。

链上 `simfw` 之后：

- Windows：exe 和 `libsimfw.dll` 都在同一个 `bin`，从该目录启动即可。
- 麒麟：同一 `bin` 里有 `libsimfw.so`。根 CMake 的 `$ORIGIN` 负责找到它，不必再 export `LD_LIBRARY_PATH`。

## 双系统约定

测试代码保持 C++14：不使用 `std::string_view`、`std::optional`、结构化绑定、`if constexpr`。

包含路径和字符串用 `/`。判断系统时用已有的编译条件，把 Windows 专用头包在 `#if defined(_WIN32)` 里。能用标准库完成的断言，两边都不要引入 `windows.h`。

失败信息用 `EXPECT_NE(std::string::npos, err.find("magic"))` 这种子串，避免把整句中文错误绑死。

默认套件里不放死亡测试（`EXPECT_DEATH`）。Windows 和麒麟的进程模型不同，这种用例容易一边过、一边挂。

断言写在 `TEST` 本体里。辅助函数只返回 `bool` 或写出错误字符串，由用例自己 `ASSERT_TRUE(...) << err`。

时间、端口、本机地址不要写进默认套件。示例都是纯函数和内存里的字节，不听端口、不写固定盘符。

升级 `third_party/googletest` 之前，先确认新版本仍能以 `-std=c++14` 编过。1.16 及更新的版本已抬高语言要求，不能直接替换。

本工程只链 GTest，不编 Google Mock（`BUILD_GMOCK` 为 OFF）。
