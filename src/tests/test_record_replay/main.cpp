/**
 * @file main.cpp
 * @brief 录制机动/探测/发射/命中，回放按仿真时刻重发，命令默认跳过。
 *
 * 这段也是使用示例：start → note* → stop → ReplaySession::open/play。
 * teachTopicRecording 把主题增删改查、仿真时间戳和正序/倒序查询按调用顺序走一遍。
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
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#include <cmath>
#endif

namespace {

int g_failed = 0;

void expect(bool cond, const char *what) {
    if (!(cond)) {
        std::cout << "失败: " << what << std::endl;
        ++g_failed;
    } else {
        std::cout << "通过: " << what << std::endl;
    }
}

void wipe(const std::string &path) {
#if defined(_WIN32)
    (void)std::system(("rmdir /s /q \"" + path + "\"").c_str());
    _mkdir(path.c_str());
#else
    (void)std::system(("rm -rf \"" + path + "\"").c_str());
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

/** @brief 把一段文本写成文件。教学用的配置都从这里来，避免手改仓库里的 record.json。 */
bool writeText(const std::string &path, const std::string &text) {
    std::ofstream out(path.c_str(), std::ios::binary);
    out << text;
    return static_cast<bool>(out);
}

/** @brief 总线回调在另一线程入队，等 accepted 增加。超时就返回，由调用方断言。 */
void waitAccepted(simrecord::Recorder &rec, uint64_t before) {
    for (int i = 0; i < 50; ++i) {
        if (rec.accepted() > before) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

/**
 * @brief 主题记录的逐步示例。每一步都是真实调用，断言用来确认这一步生效。
 *
 * 照着这个顺序用：
 *   1. 默认什么都不记。
 *   2. 单个主题增、改、查、删，以及空名、重复、不存在。
 *   3. 一次改多个，跳过空名、重复和不存在的名字。
 *   4. 从配置文件整份替换。写错的文件不改当前名单。
 *   5. 录制过程中开关主题，关掉的不计丢帧。
 *   6. 事实保留自己的仿真秒；没有仿真秒的状态消息用 setSimTimeSec。
 *   7. 封口后按仿真秒正序、倒序、时间窗查询，并做序列化往返。
 */
void teachTopicRecording(simrecord::Recorder &rec) {
    // 1. 进程刚起来时名单是空的。打开文件也不会把没点名的主题写进去。
    expect(rec.queryTopics().empty(), "教学：默认名单为空");
    expect(!(rec.topicEnabled(simrecord::ManeuverFact::topic())), "教学：没配置的机动不记录");
    simrecord::RecordOptions opt;
    expect(rec.start("test_records/teach-none.srec", opt), "教学：空名单也能开始录制");
    const uint64_t droppedBefore = rec.dropped();
    rec.noteManeuver(maneuver(1.0, "NO"));
    expect(rec.accepted() == 0, "教学：默认不记机动");
    expect(rec.dropped() == droppedBefore, "教学：未打开的主题不计丢帧");
    expect(rec.stop(), "教学：空记录收尾");

    // 2. 单个增删改查。增加时开关是开的；改只改开关，不删除这一项。
    expect(!(rec.addTopic("")), "教学：空主题名不能增加");
    expect(rec.lastError() == "主题名为空", "教学：空主题名有明确原因");
    expect(rec.addTopic(simrecord::ManeuverFact::topic()), "教学：增加一个主题");
    expect(!(rec.addTopic(simrecord::ManeuverFact::topic())), "教学：重复增加失败");
    expect(rec.lastError() == "主题已存在", "教学：重复增加不覆盖原开关");
    bool topicOn = false;
    expect((rec.queryTopic(simrecord::ManeuverFact::topic(), &topicOn)) && (topicOn), "教学：查到刚增加的主题");
    expect(rec.queryTopic(simrecord::ManeuverFact::topic(), 0), "教学：不需要开关值时指针可以为空");
    expect(rec.updateTopic(simrecord::ManeuverFact::topic(), false), "教学：把这一个改成不记录");
    expect((rec.queryTopic(simrecord::ManeuverFact::topic(), &topicOn)) && (!(topicOn)), "教学：改完后项还在，开关是关");
    expect(!(rec.topicEnabled(simrecord::ManeuverFact::topic())), "教学：关掉后 topicEnabled 为假");
    expect(!(rec.updateTopic("no-such", true)), "教学：不能改一个名单里没有的主题");
    expect(rec.lastError() == "主题不存在", "教学：修改不存在的主题有明确原因");
    expect(rec.removeTopic(simrecord::ManeuverFact::topic()), "教学：删除一个主题");
    expect(!(rec.queryTopic(simrecord::ManeuverFact::topic(), &topicOn)), "教学：删除后查不到");
    expect(!(rec.removeTopic(simrecord::ManeuverFact::topic())), "教学：再删一次失败");

    // 3. 一次提交多个。空名和已存在的跳过，返回值只数真正生效的。
    std::vector<std::string> batch;
    batch.push_back(simrecord::ManeuverFact::topic());
    batch.push_back("");
    batch.push_back(simrecord::ManeuverFact::topic());
    batch.push_back(simrecord::DetectionFact::topic());
    expect(rec.addTopics(batch) == 2, "教学：一次增加多个，空名和重复被跳过");
    expect(rec.addTopics(batch) == 0, "教学：全部已存在时增加个数为 0");
    expect(rec.lastError() == "主题已存在", "教学：一个都没加上时留下原因");
    std::vector<std::string> ask;
    ask.push_back(simrecord::DetectionFact::topic());
    ask.push_back("no-such");
    ask.push_back(simrecord::ManeuverFact::topic());
    const std::vector<simrecord::TopicRecord> asked = rec.queryTopics(ask);
    expect(asked.size() == 2 && asked[0].topic == simrecord::DetectionFact::topic() &&
               asked[1].topic == simrecord::ManeuverFact::topic(),
           "教学：按给出的顺序查，没有的名字不出现");
    std::vector<simrecord::TopicRecord> updates(2);
    updates[0].topic = simrecord::DetectionFact::topic();
    updates[0].record = false;
    updates[1].topic = "no-such";
    updates[1].record = true;
    expect(rec.updateTopics(updates) == 1, "教学：一次修改多个，不存在的不新增");
    expect((rec.queryTopic(simrecord::DetectionFact::topic(), &topicOn)) && (!(topicOn)), "教学：多个修改里关掉了探测");
    std::vector<std::string> removeBatch;
    removeBatch.push_back(simrecord::ManeuverFact::topic());
    removeBatch.push_back("no-such");
    expect(rec.removeTopics(removeBatch) == 1, "教学：一次删除多个，没有的名字跳过");
    expect(rec.removeTopic(simrecord::DetectionFact::topic()), "教学：删掉剩下的探测");
    expect(rec.queryTopics().empty(), "教学：删完后名单是空的");

    // 4. 配置文件替换整份名单。失败时必须还是上一份，不能清成空的再报错。
    expect(rec.addTopic(simrecord::HitFact::topic()), "教学：先放一条，用来观察失败加载");
    expect(!(rec.loadTopicConfig("test_records/missing-record.json")), "教学：没有这个配置文件");
    expect(rec.topicEnabled(simrecord::HitFact::topic()), "教学：文件打不开时原名单还在");
    expect(writeText("test_records/bad-record.json", "{"), "教学：写下格式错误的配置");
    expect(!(rec.loadTopicConfig("test_records/bad-record.json")), "教学：格式错误被拒绝");
    expect(rec.topicEnabled(simrecord::HitFact::topic()), "教学：格式错误不改原名单");
    expect(writeText("test_records/bad-record.json",
                     "{ \"topics\": [ { \"name\": \"simrecord/maneuver\", \"record\": 1 } ] }"),
           "教学：写下 record 不是布尔的配置");
    expect(!(rec.loadTopicConfig("test_records/bad-record.json")), "教学：record 必须是 true 或 false");
    expect(rec.queryTopics().size() == 1, "教学：非法 record 不改原名单");
    expect(writeText("test_records/teach-record.json",
                     "{\n  // 字符串表示这个主题要记录\n  \"topics\": [\"simrecord/launch\", \"simrecord/hit\"]\n}\n"),
           "教学：写下带注释的字符串名单");
    expect(rec.loadTopicConfig("test_records/teach-record.json"), "教学：字符串名单加载成功");
    expect(rec.topicEnabled(simrecord::LaunchFact::topic()) && rec.topicEnabled(simrecord::HitFact::topic()) &&
               !(rec.topicEnabled(simrecord::ManeuverFact::topic())),
           "教学：字符串项默认打开，旧名单被整份换掉");
    expect(writeText("test_records/teach-record.json",
                     "{ \"topics\": ["
                     "{ \"name\": \"simrecord/maneuver\", \"record\": false },"
                     "{ \"name\": \"simrecord/maneuver\", \"record\": true }"
                     "] }"),
           "教学：写下重复主题，后者应覆盖前者");
    expect(rec.loadTopicConfig("test_records/teach-record.json"), "教学：重复主题加载成功");
    expect(rec.queryTopics().size() == 1 && rec.topicEnabled(simrecord::ManeuverFact::topic()),
           "教学：同名主题只留一条，采用后面的开关");
    expect(writeText("test_records/teach-record.json", "{ \"topics\": [] }"), "教学：写下空名单");
    expect(rec.loadTopicConfig("test_records/teach-record.json") && rec.queryTopics().empty(),
           "教学：空 topics 表示什么都不记");

    // 5. 文件已经打开之后再改名单，下一拍就按新名单决定进不进文件。
    expect(rec.start("test_records/teach-switch.srec", opt), "教学：开始一场用来开关主题");
    rec.noteManeuver(maneuver(1.0, "BEFORE"));
    expect((rec.accepted() == 0) && (rec.dropped() == 0), "教学：录制中未打开的主题仍不入队");
    expect(rec.addTopic(simrecord::ManeuverFact::topic()), "教学：录制中增加机动");
    rec.noteManeuver(maneuver(1.0, "MOVE"));
    expect(rec.addTopic(simrecord::DetectionFact::topic()), "教学：录制中增加探测");
    simrecord::DetectionFact seen;
    seen.simTimeSec = 2.0;
    seen.radarPlatformId = "RADAR";
    seen.targetId = "MOVE";
    rec.noteDetection(seen);
    expect(rec.accepted() == 2, "教学：打开之后的机动和探测都入队");
    expect(rec.updateTopic(simrecord::DetectionFact::topic(), false), "教学：录制中关掉探测");
    rec.noteDetection(seen);
    expect(rec.removeTopic(simrecord::ManeuverFact::topic()), "教学：录制中删掉机动");
    rec.noteManeuver(maneuver(3.0, "AFTER"));
    expect((rec.accepted() == 2) && (rec.dropped() == 0), "教学：关掉和删掉之后不再入队");
    expect(rec.stop(), "教学：开关那场收尾");
    std::vector<simrecord::StoredFrame> switched;
    std::string error;
    expect(simrecord::queryBySimTime("test_records/teach-switch.srec", "", 0.0, -1.0,
                                    simrecord::TimeOrder::Ascending, &switched, &error) &&
               switched.size() == 2,
           "教学：文件里只有打开期间的两帧");

    // 6. 机动帧用事实自己的仿真秒。状态消息没有这个字段，用录制器里记下的仿真秒。
    expect(rec.addTopics(std::vector<std::string>(1, simrecord::ManeuverFact::topic())) == 1, "教学：为盖戳打开机动");
    expect(rec.addTopic(simapi::StateEvent::topic()), "教学：为盖戳打开状态");
    rec.setSimTimeSec(1.5);
    expect(std::fabs(rec.simTimeSec() - 1.5) <= 1e-12, "教学：读回刚写下的仿真秒");
    expect(rec.start("test_records/teach-stamp.srec", opt), "教学：开始一场用来看时间戳");
    rec.noteManeuver(maneuver(4.0, "OWN-TIME"));
    simfw::EventBus stampBus;
    rec.attach(stampBus);
    const uint64_t beforeState = rec.accepted();
    stampBus.publish(simapi::StateEvent(simengine::SimulationState::Running,
                                        simengine::StateReason::Running));
    waitAccepted(rec, beforeState);
    rec.detach();
    expect(rec.stop(), "教学：盖戳那场收尾");
    std::vector<simrecord::StoredFrame> stamped;
    expect(simrecord::queryBySimTime("test_records/teach-stamp.srec", simrecord::ManeuverFact::topic(), 0.0, -1.0,
                                    simrecord::TimeOrder::Ascending, &stamped, &error) &&
               (stamped.size() == 1) && (std::fabs(stamped[0].simTimeSec - 4.0) <= 1e-12),
           "教学：机动用自己的仿真秒，不用录制器里的 1.5");
    expect(simrecord::queryBySimTime("test_records/teach-stamp.srec", simapi::StateEvent::topic(), 0.0, -1.0,
                                    simrecord::TimeOrder::Ascending, &stamped, &error) &&
               (stamped.size() == 1) && (std::fabs(stamped[0].simTimeSec - 1.5) <= 1e-12),
           "教学：状态帧盖上 setSimTimeSec 的仿真秒");
    rec.setSimTimeSec(0.0);

    // 7. 封口之后按仿真秒排列。同一秒里序号小的在正序里更靠前，倒序则整段反过来。
    // 探测在第 5 步被关掉但还留在名单里，先清空再只打开这一场要用的两个主题。
    std::vector<simrecord::TopicRecord> beforeOrder = rec.queryTopics();
    std::vector<std::string> beforeNames;
    for (std::size_t i = 0; i < beforeOrder.size(); ++i) {
        beforeNames.push_back(beforeOrder[i].topic);
    }
    rec.removeTopics(beforeNames);
    std::vector<std::string> orderTopics;
    orderTopics.push_back(simrecord::ManeuverFact::topic());
    orderTopics.push_back(simrecord::DetectionFact::topic());
    expect(rec.addTopics(orderTopics) == 2, "教学：这一场只打开机动和探测");
    expect(rec.start("test_records/teach-order.srec", opt), "教学：开始一场用来排序");
    rec.noteManeuver(maneuver(1.0, "A"));
    rec.noteManeuver(maneuver(3.0, "B"));
    rec.noteManeuver(maneuver(3.0, "C"));
    simrecord::DetectionFact det;
    det.simTimeSec = 4.0;
    det.radarPlatformId = "RADAR";
    det.targetId = "DET";
    rec.noteDetection(det);
    rec.noteManeuver(maneuver(5.0, "D"));
    expect(rec.stop(), "教学：排序那场收尾");

    std::vector<std::string> both;
    both.push_back(simrecord::ManeuverFact::topic());
    both.push_back(simrecord::DetectionFact::topic());
    std::vector<simrecord::StoredFrame> ordered;
    expect(simrecord::queryBySimTime("test_records/teach-order.srec", both, 0.0, -1.0,
                                    simrecord::TimeOrder::Ascending, &ordered, &error) &&
               ordered.size() == 5,
           "教学：多个主题按仿真秒正序查出 5 帧");
    simrecord::ManeuverFact decoded;
    expect(ordered.size() == 5 && simrecord::decodeStoredManeuver(ordered[0], &decoded) && decoded.platformId == "A" &&
               (simrecord::decodeStoredManeuver(ordered[1], &decoded)) && (decoded.platformId == "B") && 
               (simrecord::decodeStoredManeuver(ordered[2], &decoded)) && (decoded.platformId == "C") && 
               (ordered[3].topic == simrecord::DetectionFact::topic()) && (std::fabs(ordered[3].simTimeSec - 4.0) <= 1e-12) && 
               (simrecord::decodeStoredManeuver(ordered[4], &decoded)) && (decoded.platformId == "D"),
           "教学：同一仿真秒按记录序号，B 在 C 前面");
    expect(simrecord::queryBySimTime("test_records/teach-order.srec", both, 0.0, -1.0,
                                    simrecord::TimeOrder::Descending, &ordered, &error) &&
               (ordered.size() == 5) && (std::fabs(ordered[0].simTimeSec - 5.0) <= 1e-12) && (std::fabs(ordered[4].simTimeSec - 1.0) <= 1e-12),
           "教学：倒序从最晚的仿真秒开始");
    expect(ordered.size() == 5 && simrecord::decodeStoredManeuver(ordered[2], &decoded) && decoded.platformId == "C" &&
               (simrecord::decodeStoredManeuver(ordered[3], &decoded)) && (decoded.platformId == "B"),
           "教学：倒序里同一仿真秒也反过来，C 在 B 前面");
    expect(simrecord::queryBySimTime("test_records/teach-order.srec", simrecord::ManeuverFact::topic(), 2.0, 4.0,
                                    simrecord::TimeOrder::Ascending, &ordered, &error) &&
               ordered.size() == 2,
           "教学：闭区间只留下仿真秒 3 的两帧机动");

    std::vector<unsigned char> serial;
    expect(simrecord::querySerializedBySimTime("test_records/teach-order.srec", both, 0.0, -1.0,
                                              simrecord::TimeOrder::Ascending, &serial, &error),
           "教学：多个主题正序序列化");
    std::vector<simrecord::StoredFrame> fromBytes;
    expect(simrecord::decodeSerializedFrames(serial, &fromBytes) && fromBytes.size() == 5 &&
               (std::fabs(fromBytes[0].simTimeSec - 1.0) <= 1e-12) && (std::fabs(fromBytes[4].simTimeSec - 5.0) <= 1e-12),
           "教学：序列化字节能按原顺序解回");
    expect(simrecord::decodeStoredManeuver(fromBytes[0], &decoded) && decoded.platformId == "A",
           "教学：解回来的载荷仍是原来的机动");
    simrecord::ReplaySession opened;
    std::vector<unsigned char> fromSession;
    expect(opened.open("test_records/teach-order.srec") &&
               (opened.collectSerialized(both, 0.0, -1.0, simrecord::TimeOrder::Ascending, &fromSession)) && 
               fromSession == serial,
           "教学：已打开的回放会话查出的字节与文件查询相同");
    std::vector<unsigned char> broken = serial;
    if (!(broken.empty())) {
        broken.pop_back();
    }
    std::vector<simrecord::StoredFrame> leftover(1);
    expect((!(simrecord::decodeSerializedFrames(broken, &leftover))) && (leftover.empty()), "教学：缺一字节不能解");
    broken = serial;
    broken.push_back(0);
    leftover.push_back(simrecord::StoredFrame());
    expect((!(simrecord::decodeSerializedFrames(broken, &leftover))) && (leftover.empty()), "教学：多一字节不能解");
    expect(!(simrecord::queryBySimTime("test_records/no-such.srec", "", 0.0, -1.0, simrecord::TimeOrder::Ascending,
                                     &ordered, &error)) &&
               !(error.empty()),
           "教学：文件不存在时查询失败并给出原因");

    // 后面的旧示例仍要自己的主题名单，这里先清空，并让仿真秒回到 0。
    std::vector<simrecord::TopicRecord> left = rec.queryTopics();
    std::vector<std::string> leftNames;
    for (std::size_t i = 0; i < left.size(); ++i) {
        leftNames.push_back(left[i].topic);
    }
    rec.removeTopics(leftNames);
    rec.setSimTimeSec(0.0);
    expect((!(rec.recording())) && (rec.queryTopics().empty()), "教学：示例结束时没有在录，名单也是空的");
}

}  // namespace

int main(void) {
    wipe("test_records");
    simlogger::PerfStats::reset();

    simrecord::RecordOptions opt;
    opt.scenario = "demo-scenario";                        // 会写进运行记录
    opt.topic = "红方交战";                                 // 主题描述，和仿真时刻无关
    opt.operatorName = "admin";
    opt.runStorePath = "test_records/runs.txt";
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    teachTopicRecording(rec);

    std::vector<std::string> demoTopics;
    demoTopics.push_back(simrecord::ManeuverFact::topic());
    demoTopics.push_back(simrecord::DetectionFact::topic());
    demoTopics.push_back(simrecord::LaunchFact::topic());
    demoTopics.push_back(simrecord::HitFact::topic());
    demoTopics.push_back(simapi::HostQuitEvent::topic());
    demoTopics.push_back(simapi::StateEvent::topic());
    expect(rec.addTopics(demoTopics) == static_cast<int>(demoTopics.size()), "测试用的主题都打开");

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
    simapi::StateEvent state(simengine::SimulationState::Running, simengine::StateReason::Running);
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

    std::vector<unsigned char> serial;
    std::string serialError;
    expect(simrecord::querySerializedBySimTime("test_records/run.srec", "", 0.0, -1.0,
                                              simrecord::TimeOrder::Ascending, &serial, &serialError),
           "按仿真时刻顺序序列化查询");
    std::vector<simrecord::StoredFrame> serialFrames;
    expect(simrecord::decodeSerializedFrames(serial, &serialFrames) && serialFrames.size() >= 2,
           "顺序字节能解回帧");
    if (serialFrames.size() >= 2) {
        expect(serialFrames[0].simTimeSec <= serialFrames[1].simTimeSec, "顺序是仿真时刻从小到大");
    }
    expect(simrecord::querySerializedBySimTime("test_records/run.srec", "", 0.0, -1.0,
                                              simrecord::TimeOrder::Descending, &serial, &serialError),
           "按仿真时刻倒序序列化查询");
    expect(simrecord::decodeSerializedFrames(serial, &serialFrames) && serialFrames.size() >= 2,
           "倒序字节能解回帧");
    if (serialFrames.size() >= 2) {
        expect(serialFrames[0].simTimeSec >= serialFrames[serialFrames.size() - 1].simTimeSec,
               "倒序是仿真时刻从大到小");
    }
    std::vector<std::string> twoTopics;
    twoTopics.push_back(simrecord::ManeuverFact::topic());
    twoTopics.push_back(simrecord::HitFact::topic());
    std::vector<simrecord::StoredFrame> twoFrames;
    expect(simrecord::queryBySimTime("test_records/run.srec", twoTopics, 0.0, -1.0,
                                    simrecord::TimeOrder::Ascending, &twoFrames, &serialError) &&
               (twoFrames.size() == 2) && (std::fabs(twoFrames[0].simTimeSec - 1.0) <= 1e-12) && (std::fabs(twoFrames[1].simTimeSec - 4.0) <= 1e-12),
           "多个主题按仿真时刻顺序查出机动和命中");
    expect(simrecord::querySerializedBySimTime("test_records/run.srec", simrecord::ManeuverFact::topic(),
                                              0.0, -1.0, simrecord::TimeOrder::Descending, &serial,
                                              &serialError) &&
               (simrecord::decodeSerializedFrames(serial, &serialFrames)) && (serialFrames.size() == 1) && 
               std::fabs(serialFrames[0].simTimeSec - 1.0) <= 1e-12,
           "单个主题的倒序序列化只有那一拍机动");

    simrecord::FileRunStore runs("test_records/runs.txt");
    const std::vector<simrecord::RunRecord> runRows = runs.load();
    expect((!(runRows.empty())) && (runRows[0].scenario == "demo-scenario"), "运行记录里有场景名");
    expect((!(runRows.empty())) && (runRows[0].topic == "红方交战"), "运行记录里有录制主题");
    expect(simrecord::DatabaseRunStore().append(simrecord::RunRecord()) == false, "数据库运行记录占位拒绝写入");
    expect(simlogger::PerfStats::snapshot().recordBytes > 0, "性能快照里有录制字节");

    std::vector<std::string> order;
    simfw::EventBus playBus;
    playBus.subscribe<simapi::StateEvent>([&order](const simapi::StateEvent &event) {
        order.push_back(std::string("state:") + simapi::stateReasonName(event.message));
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
    for (int i = 0; (i < 50) && (order.size() < 5); ++i) {     // 发布在总线线程，等它派发完
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(quitCount == 0, "默认不重发退出命令");
    expect(replay.skippedCommands() >= 1, "退出命令被计为跳过");
    expect(order.size() >= 5, "重发了状态、机动、探测、发射、命中");
    if (order.size() >= 5) {
        expect(order[0] == "state:running", "仿真时刻 0 的状态在最前");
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
        bytes[bytes.size() - 8] ^= (0xFF);                   // 改坏文件尾里的索引校验
        std::ofstream out("test_records/bad.srec", std::ios::binary);
        out.write(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        bytes[bytes.size() - 8] ^= (0xFF);                   // 内存里改回去，后面还要做版本测试
    }
    simrecord::ReplaySession bad;
    expect(!(bad.open("test_records/bad.srec")), "校验失败的文件被拒绝");

    if (bytes.size() > 8) {
        bytes[8] = 99;                                     // 版本号改成不认识的
        std::ofstream out("test_records/ver.srec", std::ios::binary);
        out.write(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    simrecord::ReplaySession ver;
    expect(!(ver.open("test_records/ver.srec")), "版本不对的文件被拒绝");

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
    for (int i = 0; (i < 50) && (dropMoves < 2); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    expect(dropMoves == 2, "回放只看到没被丢掉的 2 帧");

    const std::string named = simrecord::makeRecordFileName("test_records", "红方交战", 0);
    expect(named.find("红方交战") != std::string::npos, "记录文件名带主题");
    expect((named.size() > 8) && (named.compare(named.size() - 5, 5, ".srec") == 0), "记录文件名以 .srec 结尾");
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
    for (int i = 0; (i < 50) && (replayMoves < 1); ++i) {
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
        if ((fact.platformId == "LIVE") || (fact.platformId == "LIVE-ONLY")) {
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
    for (int i = 0; (i < 50) && (liveCount < 2); ++i) {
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
    expect(!(rec.recordingPaused()), "继续之后不再暂停");
    rec.noteManeuver(maneuver(3.0, "KEEP-2"));
    expect(rec.stop(), "暂停测试收尾");

    std::vector<simrecord::StoredFrame> stored;
    std::string queryError;
    expect(simrecord::queryEngineFile("test_records/pause.srec", simrecord::ManeuverFact::topic(), 0.0, -1.0,
                                      &stored, &queryError),
           "查询引擎记录");
    expect(stored.size() == 2, "查询只看到暂停前后的两帧");
    simrecord::ManeuverFact decoded;
    expect(!(stored.empty()) && simrecord::decodeStoredManeuver(stored[0], &decoded) &&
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
    expect((pluginStore.query("EchoNote", 0.0, -1.0, &pluginRows)) && (pluginRows.size() == 1), "打开期间能查到插件数据");
    std::string pluginType;
    std::string pluginText;
    expect(!(pluginRows.empty()) &&
               (simrecord::deserializePluginPayload(pluginRows[0].payload, &pluginType, &pluginText)) && 
               (pluginType == "EchoNote") && (pluginText == "插件自己的内容"),
           "反序列化插件对象");
    const std::string pluginPath = pluginStore.path();
    expect(pluginStore.close(), "插件记录封口");
    pluginRows.clear();
    expect(simrecord::queryPluginFile(pluginPath, "EchoNote", 0.0, -1.0, &pluginRows, &queryError) &&
               pluginRows.size() == 1,
           "从插件文件再查一次");
    expect(!(simrecord::queryEngineFile(pluginPath, "", 0.0, -1.0, &stored, &queryError)), "引擎查询拒绝插件文件");
    expect(!(simrecord::queryPluginFile("test_records/pause.srec", "", 0.0, -1.0, &pluginRows, &queryError)),
           "插件查询拒绝引擎记录");
    expect(pluginPath.find("pause.srec") == std::string::npos, "插件文件不是这场仿真的 srec");
    expect((!(rec.recording())) && (!(rec.pauseRecording())), "没在录制时不能暂停");

    std::vector<simrecord::StoredFrame> window;
    expect(simrecord::queryEngineFile("test_records/pause.srec", simrecord::ManeuverFact::topic(), 2.5, 4.0,
                                      &window, &queryError) &&
               window.size() == 1,
           "按仿真时刻过滤只留下继续之后的那一帧");
    expect(!(window.empty()) && simrecord::decodeStoredManeuver(window[0], &decoded) &&
               decoded.platformId == "KEEP-2",
           "过滤结果反序列化是 KEEP-2");
    simrecord::DetectionFact notDetect;
    expect((!(window.empty())) && (!(simrecord::decodeStoredDetection(window[0], &notDetect))), "机动帧不能按探测去解");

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
        if ((simrecord::decodeStoredDetection(firstRun[i], &detection)) && (detection.targetId == "RED-1")) {
            sawDetect = true;
        }
        if ((simrecord::decodeStoredLaunch(firstRun[i], &launch)) && (launch.missileId == "M-1")) {
            sawLaunch = true;
        }
        if ((simrecord::decodeStoredHit(firstRun[i], &hitFact)) && (hitFact.targetId == "RED-1")) {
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
    expect((duringPause.query("Missing", 0.0, -1.0, &filtered)) && (filtered.empty()), "没有的类型查出来是空的");
    const std::string secondPluginPath = duringPause.path();
    expect(duringPause.close(), "第二份插件记录封口");
    std::string badType;
    std::string badText;
    std::vector<unsigned char> garbage(3, 0);
    expect(!(simrecord::deserializePluginPayload(garbage, &badType, &badText)), "残缺字节不能反序列化");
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
    expect(!(simrecord::ReplayService::instance().playing()), "关掉回放后回放线程停了");
    rec.noteManeuver(maneuver(2.0, "AFTER"));
    expect(rec.accepted() == beforeReplay + 1, "关掉回放后这场仿真记录还在收");
    expect(!(simrecord::ReplayService::instance().request("", 0.0, -1.0)), "没给记录文件时不能开回放");
    expect(rec.stop(), "中途开关回放没有弄丢这场记录");

    simlogger::SimLogger::instance().shutdown();
    if (g_failed == 0) {
        std::cout << "录制回放测试全部通过" << std::endl;
        return 0;
    }
    std::cout << "录制回放测试失败 " << g_failed << " 项" << std::endl;
    return 1;
}
