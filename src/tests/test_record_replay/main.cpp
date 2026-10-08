/**
 * @file main.cpp
 * @brief 录制机动/探测/发射/命中，回放按仿真时刻重发，命令默认跳过。
 *
 * 这段也是使用示例：start → note* → stop → ReplaySession::open/play。
 */

#include "simapi/BusEvents.h"
#include "simfw/EventBus.h"
#include "simlogger/PerfStats.h"
#include "simlogger/SimLogger.h"
#include "simrecord/Facts.h"
#include "simrecord/PluginDataStore.h"
#include "simrecord/RecordQuery.h"
#include "simrecord/Recorder.h"
#include "simrecord/ReplayService.h"
#include "simrecord/ReplaySession.h"
#include "simrecord/RunStore.h"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#endif

namespace {

int g_failed = 0;

void expect(bool cond, const char *what) {
    if (!cond) {
        std::cout << "失败: " << what << std::endl;
        ++g_failed;
    } else {
        std::cout << "通过: " << what << std::endl;
    }
}

void wipe(const std::string &path) {
#if defined(_WIN32)
    std::system(("rmdir /s /q \"" + path + "\"").c_str());
    _mkdir(path.c_str());
#else
    std::system(("rm -rf \"" + path + "\"").c_str());
#endif
}

simrecord::ManeuverFact maneuver(double t, const std::string &id) {
    simrecord::ManeuverFact fact;
    fact.simTimeSec = t;
    fact.platformId = id;
    fact.kind = "aircraft";
    fact.side = "red";
    fact.latitude = 30.0 + t;
    fact.longitude = 120.0;
    fact.altitudeM = 8000.0;
    fact.headingDeg = 90.0;
    fact.speedMps = 250.0;
    fact.alive = 1;
    return fact;
}

}  // namespace

int main() {
    wipe("test_records");
    simlogger::PerfStats::reset();

    simrecord::RecordOptions opt;
    opt.scenario = "demo-scenario";                        // 会写进运行记录
    opt.topic = "红方交战";                                 // 主题描述，和仿真时刻无关
    opt.operatorName = "admin";
    opt.runStorePath = "test_records/runs.txt";
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    expect(rec.start("test_records/run.srec", opt), "开始录制");

    rec.noteManeuver(maneuver(1.0, "RED-1"));              // t=1 位置
    simrecord::DetectionFact seen;
    seen.simTimeSec = 2.0;                                 // t=2 发现
    seen.radarPlatformId = "BLUE-RADAR";
    seen.targetId = "RED-1";
    seen.distanceKm = 12.5;
    seen.latitude = 31.0;
    seen.longitude = 120.0;
    rec.noteDetection(seen);
    rec.noteHostQuit("operator", 2.5);                     // 命令：记下，但默认不重发
    simrecord::LaunchFact fired;
    fired.simTimeSec = 3.0;                                // t=3 发射
    fired.shooterId = "BLUE-1";
    fired.missileId = "M-1";
    fired.targetId = "RED-1";
    fired.latitude = 32.0;
    fired.longitude = 121.0;
    fired.headingDeg = 10.0;
    rec.noteLaunch(fired);
    simrecord::HitFact hit;
    hit.simTimeSec = 4.0;                                  // t=4 命中
    hit.missileId = "M-1";
    hit.targetId = "RED-1";
    hit.shooterId = "BLUE-1";
    hit.distanceKm = 0.02;
    hit.latitude = 31.2;
    hit.longitude = 120.2;
    rec.noteHit(hit);

    simfw::EventBus recordBus;
    rec.attach(recordBus);                                 // 同时录总线状态
    const uint64_t before = rec.accepted();
    simapi::StateEvent state(simengine::SimulationState::Running, "running-marker");
    recordBus.publish(state);
    bool sawState = false;
    for (int i = 0; i < 50; ++i) {
        if (rec.accepted() > before) {
            sawState = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(sawState, "总线上的 StateEvent 进入录制队列");
    rec.detach();                                          // 先卸订阅，再销毁总线
    expect(rec.stop(), "停止录制并写上索引");

    simrecord::FileRunStore runs("test_records/runs.txt");
    const std::vector<simrecord::RunRecord> runRows = runs.load();
    expect(!runRows.empty() && runRows[0].scenario == "demo-scenario", "运行记录里有场景名");
    expect(!runRows.empty() && runRows[0].topic == "红方交战", "运行记录里有录制主题");
    expect(simrecord::DatabaseRunStore().append(simrecord::RunRecord()) == false, "数据库运行记录占位拒绝写入");
    expect(simlogger::PerfStats::snapshot().recordBytes > 0, "性能快照里有录制字节");

    std::vector<std::string> order;
    simfw::EventBus playBus;
    playBus.subscribe<simapi::StateEvent>([&order](const simapi::StateEvent &event) {
        order.push_back(std::string("state:") + event.message);
    });
    playBus.subscribe<simrecord::ManeuverFact>([&order](const simrecord::ManeuverFact &fact) {
        order.push_back(std::string("move:") + fact.platformId);
    });
    playBus.subscribe<simrecord::DetectionFact>([&order](const simrecord::DetectionFact &fact) {
        order.push_back(std::string("detect:") + fact.targetId);
    });
    playBus.subscribe<simrecord::LaunchFact>([&order](const simrecord::LaunchFact &fact) {
        order.push_back(std::string("launch:") + fact.missileId);
    });
    playBus.subscribe<simrecord::HitFact>([&order](const simrecord::HitFact &fact) {
        order.push_back(std::string("hit:") + fact.targetId);
    });
    int quitCount = 0;
    playBus.subscribe<simapi::HostQuitEvent>([&quitCount](const simapi::HostQuitEvent &) { ++quitCount; });

    simrecord::ReplaySession replay;
    expect(replay.open("test_records/run.srec"), "打开记录文件");
    replay.bind(playBus);
    replay.setScale(0);                                    // 尽快重发，测试不跟墙钟睡
    expect(replay.play(), "开始回放");
    replay.wait();
    for (int i = 0; i < 50 && order.size() < 5; ++i) {     // 发布在总线线程，等它派发完
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(quitCount == 0, "默认不重发退出命令");
    expect(replay.skippedCommands() >= 1, "退出命令被计为跳过");
    expect(order.size() >= 5, "重发了状态、机动、探测、发射、命中");
    if (order.size() >= 5) {
        expect(order[0] == "state:running-marker", "仿真时刻 0 的状态在最前");
        expect(order[1] == "move:RED-1", "t=1 是机动");
        expect(order[2] == "detect:RED-1", "t=2 是探测");
        expect(order[3] == "launch:M-1", "t=3 是发射");
        expect(order[4] == "hit:RED-1", "t=4 是命中");
    }

    std::vector<unsigned char> bytes;
    {
        std::ifstream in("test_records/run.srec", std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    if (bytes.size() > 32) {
        bytes[bytes.size() - 8] ^= 0xff;                   // 改坏文件尾里的索引校验
        std::ofstream out("test_records/bad.srec", std::ios::binary);
        out.write(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        bytes[bytes.size() - 8] ^= 0xff;                   // 内存里改回去，后面还要做版本测试
    }
    simrecord::ReplaySession bad;
    expect(!bad.open("test_records/bad.srec"), "校验失败的文件被拒绝");

    if (bytes.size() > 8) {
        bytes[8] = 99;                                     // 版本号改成不认识的
        std::ofstream out("test_records/ver.srec", std::ios::binary);
        out.write(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    simrecord::ReplaySession ver;
    expect(!ver.open("test_records/ver.srec"), "版本不对的文件被拒绝");

    simrecord::RecordOptions dropOpt;
    dropOpt.queueCapacity = 2;
    dropOpt.holdWriter = true;                            // 按住写线程，队列才会满
    expect(rec.start("test_records/drop.srec", dropOpt), "开始一场用来测丢帧的录制");
    for (int i = 0; i < 5; ++i) {
        rec.noteManeuver(maneuver(static_cast<double>(i), "D"));
    }
    expect(rec.dropped() >= 3, "队列容量 2 时至少丢掉 3 帧");
    rec.setWriterHold(false);
    expect(rec.stop(), "丢帧那场也能正常收尾");
    simrecord::ReplaySession dropReplay;
    expect(dropReplay.open("test_records/drop.srec"), "丢帧后的文件仍可打开");
    simfw::EventBus dropBus;
    int dropMoves = 0;
    dropBus.subscribe<simrecord::ManeuverFact>([&dropMoves](const simrecord::ManeuverFact &) { ++dropMoves; });
    dropReplay.bind(dropBus);
    dropReplay.setScale(0);
    expect(dropReplay.play(), "回放丢帧后剩下的帧");
    dropReplay.wait();
    for (int i = 0; i < 50 && dropMoves < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(dropMoves == 2, "回放只看到没被丢掉的 2 帧");

    const std::string named = simrecord::makeRecordFileName("test_records", "红方交战", 0);
    expect(named.find("红方交战") != std::string::npos, "记录文件名带主题");
    expect(named.size() > 8 && named.compare(named.size() - 5, 5, ".srec") == 0, "记录文件名以 .srec 结尾");
    {
        std::ofstream touch(named.c_str(), std::ios::binary);
        touch << "x";
    }
    const std::string namedAgain = simrecord::makeRecordFileName("test_records", "红方交战", 0);
    expect(named != namedAgain, "同名已存在时换一个文件名");

    simrecord::RecordOptions liveOpt;
    liveOpt.scenario = "live-run";
    liveOpt.topic = "本场";
    liveOpt.runStorePath = "test_records/runs.txt";
    expect(rec.start("test_records/live.srec", liveOpt), "本场仿真开始录制");
    rec.noteManeuver(maneuver(1.0, "LIVE"));               // 只属于这场
    const uint64_t mid = rec.accepted();
    int replayMoves = 0;
    int liveOnReplayBus = 0;
    simrecord::ReplayService::instance().bus().subscribe<simrecord::ManeuverFact>(
        [&replayMoves, &liveOnReplayBus](const simrecord::ManeuverFact &fact) {
            if (fact.platformId == "RED-1") {
                ++replayMoves;
            }
            if (fact.platformId == "LIVE") {
                ++liveOnReplayBus;
            }
        });
    expect(simrecord::ReplayService::instance().request("test_records/run.srec", 0.0, -1.0),
           "录制进行中可以请求回放");
    simrecord::ReplayService::instance().wait();
    for (int i = 0; i < 50 && replayMoves < 1; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(replayMoves >= 1, "回放总线收到上一场的机动");
    expect(liveOnReplayBus == 0, "正在录的帧没有出现在回放总线上");
    expect(rec.accepted() == mid, "回放没有写进本场录制");
    expect(rec.recording(), "回放结束后本场仍在录制");
    rec.noteManeuver(maneuver(9.0, "LIVE-ONLY"));
    expect(rec.stop(), "结束本场录制");

    int liveCount = 0;
    int oldCount = 0;
    simfw::EventBus livePlay;
    livePlay.subscribe<simrecord::ManeuverFact>([&liveCount, &oldCount](const simrecord::ManeuverFact &fact) {
        if (fact.platformId == "LIVE" || fact.platformId == "LIVE-ONLY") {
            ++liveCount;
        }
        if (fact.platformId == "RED-1") {
            ++oldCount;
        }
    });
    simrecord::ReplaySession liveReplay;
    expect(liveReplay.open("test_records/live.srec"), "打开本场记录");
    liveReplay.bind(livePlay);
    liveReplay.setScale(0);
    expect(liveReplay.play(), "回放本场记录");
    liveReplay.wait();
    for (int i = 0; i < 50 && liveCount < 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(liveCount == 2, "本场文件只有本场的两帧机动");
    expect(oldCount == 0, "上一场的机动不在本场文件里");

    simrecord::RecordOptions pauseOpt;
    pauseOpt.scenario = "pause-run";
    expect(rec.start("test_records/pause.srec", pauseOpt), "为暂停测试开始录制");
    rec.noteManeuver(maneuver(1.0, "KEEP-1"));
    expect(rec.pauseRecording(), "仿真运行中暂停录制");
    expect(rec.recordingPaused(), "录制处于暂停");
    const uint64_t pausedAt = rec.accepted();
    rec.noteManeuver(maneuver(2.0, "SKIP"));
    expect(rec.accepted() == pausedAt, "暂停期间的机动不入队");
    expect(rec.resumeRecording(), "继续录制到同一个文件");
    expect(!rec.recordingPaused(), "继续之后不再暂停");
    rec.noteManeuver(maneuver(3.0, "KEEP-2"));
    expect(rec.stop(), "暂停测试收尾");

    std::vector<simrecord::StoredFrame> stored;
    std::string queryError;
    expect(simrecord::queryEngineFile("test_records/pause.srec", simrecord::ManeuverFact::topic(), 0.0, -1.0,
                                      &stored, &queryError),
           "查询引擎记录");
    expect(stored.size() == 2, "查询只看到暂停前后的两帧");
    simrecord::ManeuverFact decoded;
    expect(!stored.empty() && simrecord::decodeStoredManeuver(stored[0], &decoded) &&
               decoded.platformId == "KEEP-1",
           "反序列化出暂停前的机动");
    if (stored.size() >= 2) {
        expect(simrecord::decodeStoredManeuver(stored[1], &decoded) && decoded.platformId == "KEEP-2",
               "反序列化出继续之后的机动");
    }

    simrecord::PluginDataStore pluginStore;
    expect(pluginStore.open("sample.echo", "test_records/plugins"), "插件打开自己的记录");
    std::vector<unsigned char> pluginBytes;
    expect(simrecord::serializePluginPayload("EchoNote", "插件自己的内容", &pluginBytes), "序列化插件对象");
    expect(pluginStore.append("EchoNote", 2.5, pluginBytes), "插件追加一条");
    std::vector<simrecord::PluginObject> pluginRows;
    expect(pluginStore.query("EchoNote", 0.0, -1.0, &pluginRows) && pluginRows.size() == 1, "打开期间能查到插件数据");
    std::string pluginType;
    std::string pluginText;
    expect(!pluginRows.empty() &&
               simrecord::deserializePluginPayload(pluginRows[0].payload, &pluginType, &pluginText) &&
               pluginType == "EchoNote" && pluginText == "插件自己的内容",
           "反序列化插件对象");
    const std::string pluginPath = pluginStore.path();
    expect(pluginStore.close(), "插件记录封口");
    pluginRows.clear();
    expect(simrecord::queryPluginFile(pluginPath, "EchoNote", 0.0, -1.0, &pluginRows, &queryError) &&
               pluginRows.size() == 1,
           "从插件文件再查一次");
    expect(!simrecord::queryEngineFile(pluginPath, "", 0.0, -1.0, &stored, &queryError), "引擎查询拒绝插件文件");
    expect(!simrecord::queryPluginFile("test_records/pause.srec", "", 0.0, -1.0, &pluginRows, &queryError),
           "插件查询拒绝引擎记录");
    expect(pluginPath.find("pause.srec") == std::string::npos, "插件文件不是这场仿真的 srec");
    expect(!rec.recording() && !rec.pauseRecording(), "没在录制时不能暂停");

    std::vector<simrecord::StoredFrame> window;
    expect(simrecord::queryEngineFile("test_records/pause.srec", simrecord::ManeuverFact::topic(), 2.5, 4.0,
                                      &window, &queryError) &&
               window.size() == 1,
           "按仿真时刻过滤只留下继续之后的那一帧");
    expect(!window.empty() && simrecord::decodeStoredManeuver(window[0], &decoded) &&
               decoded.platformId == "KEEP-2",
           "过滤结果反序列化是 KEEP-2");
    simrecord::DetectionFact notDetect;
    expect(!window.empty() && !simrecord::decodeStoredDetection(window[0], &notDetect), "机动帧不能按探测去解");

    std::vector<simrecord::StoredFrame> firstRun;
    expect(simrecord::queryEngineFile("test_records/run.srec", "", 0.0, -1.0, &firstRun, &queryError) &&
               firstRun.size() >= 4,
           "第一场记录可以按全部主题查出来");
    bool sawDetect = false;
    bool sawLaunch = false;
    bool sawHit = false;
    for (std::size_t i = 0; i < firstRun.size(); ++i) {
        simrecord::DetectionFact detection;
        simrecord::LaunchFact launch;
        simrecord::HitFact hitFact;
        if (simrecord::decodeStoredDetection(firstRun[i], &detection) && detection.targetId == "RED-1") {
            sawDetect = true;
        }
        if (simrecord::decodeStoredLaunch(firstRun[i], &launch) && launch.missileId == "M-1") {
            sawLaunch = true;
        }
        if (simrecord::decodeStoredHit(firstRun[i], &hitFact) && hitFact.targetId == "RED-1") {
            sawHit = true;
        }
    }
    expect(sawDetect && sawLaunch && sawHit, "探测、发射、命中都能从记录里反序列化");

    expect(rec.pauseRecording() == false, "再次确认空闲时暂停失败");
    simrecord::PluginDataStore duringPause;
    expect(duringPause.open("sample.echo", "test_records/plugins"), "引擎没在录时插件仍可开自己的文件");
    std::vector<unsigned char> otherBytes;
    expect(simrecord::serializePluginPayload("Other", "另一条", &otherBytes), "再序列化一种类型");
    expect(duringPause.append("EchoNote", 1.0, pluginBytes), "插件记下 t=1");
    expect(duringPause.append("Other", 9.0, otherBytes), "插件记下另一种类型");
    std::vector<simrecord::PluginObject> filtered;
    expect(duringPause.query("EchoNote", 0.0, 2.0, &filtered) && filtered.size() == 1,
           "按类型和时刻过滤只剩 t=1 的 EchoNote");
    expect(duringPause.query("Missing", 0.0, -1.0, &filtered) && filtered.empty(), "没有的类型查出来是空的");
    const std::string secondPluginPath = duringPause.path();
    expect(duringPause.close(), "第二份插件记录封口");
    std::string badType;
    std::string badText;
    std::vector<unsigned char> garbage(3, 0);
    expect(!simrecord::deserializePluginPayload(garbage, &badType, &badText), "残缺字节不能反序列化");
    std::ifstream catalog("test_records/plugins/plugin-catalog.txt");
    std::string catalogText((std::istreambuf_iterator<char>(catalog)), std::istreambuf_iterator<char>());
    expect(catalogText.find("sample.echo") != std::string::npos, "插件清单里有插件 ID");
    expect(catalogText.find("runs.txt") == std::string::npos, "插件清单不是引擎运行摘要");
    expect(secondPluginPath != pluginPath, "两次打开插件记录不是同一个文件");

    simrecord::RecordOptions duringOpt;
    duringOpt.scenario = "during-sim";
    expect(rec.start("test_records/during-sim.srec", duringOpt), "仿真记录开着，准备中途开回放");
    rec.noteManeuver(maneuver(1.0, "STILL"));
    const uint64_t beforeReplay = rec.accepted();
    expect(simrecord::ReplayService::instance().request("test_records/run.srec", 0.0, -1.0),
           "记录进行中选择开启回放");
    simrecord::ReplayService::instance().stop();             // 对应 ReplayChoice.enabled = false
    expect(!simrecord::ReplayService::instance().playing(), "关掉回放后回放线程停了");
    rec.noteManeuver(maneuver(2.0, "AFTER"));
    expect(rec.accepted() == beforeReplay + 1, "关掉回放后这场仿真记录还在收");
    expect(!simrecord::ReplayService::instance().request("", 0.0, -1.0), "没给记录文件时不能开回放");
    expect(rec.stop(), "中途开关回放没有弄丢这场记录");

    simlogger::SimLogger::instance().shutdown();
    if (g_failed == 0) {
        std::cout << "录制回放测试全部通过" << std::endl;
        return 0;
    }
    std::cout << "录制回放测试失败 " << g_failed << " 项" << std::endl;
    return 1;
}
