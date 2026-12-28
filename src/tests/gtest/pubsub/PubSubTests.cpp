/**
 * @file PubSubTests.cpp
 * @brief 验收协议 1.4 订阅分发。
 *
 * 进程内按主题发布、多个订阅、取消订阅、回调抛错后其它订阅仍能收到。
 * 记录可以启动、暂停、继续和保存。回放按记录顺序重发，并能暂停、继续、跳转、停止。
 * 坏文件应被拒绝。回放绑在另一条总线上，避免再写进正在录的文件。
 *
 * 帧校验覆盖仿真时刻。暂停会停在两帧之间，不把下一帧发出去。
 */

#include "LoggerGuard.h"
#include "TestFs.h"                    // 临时目录、写文件、读文件
#include "simfw/EventBus.h"            // 进程内按主题发布和订阅
#include "simrecord/RecordQuery.h"     // 从记录文件里把帧读出来
#include "simrecord/Recorder.h"        // 记录单例
#include "simrecord/ReplaySession.h"   // 回放

#include <gtest/gtest.h>

#include <atomic>      // 回放回调里加计数
#include <chrono>
#include <stdexcept>   // 订阅回调故意抛出的错误
#include <string>
#include <thread>
#include <vector>

namespace {

/**
 * @brief 测试用的一条消息。主题名是 acc/note。
 */
struct Note {
    int seq = 0;             // 序号，用来区分第几条
    std::string text;        // 正文

    /** @brief 这个类型在总线上的主题名。 */
    static const char *topic(void) { return "acc/note"; }
};

/**
 * @brief 另一个主题上的消息。用来确认发到别的主题不会进 Note 的订阅。
 */
struct Other {
    int seq = 0;

    /** @brief 和 Note 不同的主题名。 */
    static const char *topic(void) { return "acc/other"; }
};

/**
 * @brief 做一条机动记录。位置固定，只改仿真秒和平台标识。
 * @param t 仿真秒。
 * @param id 平台标识，例如 "A"。
 * @return 填好的机动事实。记录器会把它编进文件。
 */
simrecord::ManeuverFact maneuver(double t, const std::string &id) {
    simrecord::ManeuverFact fact;
    fact.simTimeSec = t;
    fact.platformId = id;
    fact.kind = "aircraft";     // 类型固定成飞机，本文件不比较这个字段
    fact.side = "blue";
    fact.latitude = 39.9;
    fact.longitude = 116.4;
    return fact;
}

/**
 * @brief 每条用例开始前停掉上一场记录，并保证机动主题是打开的。
 *
 * 记录器是进程内单例。不先停掉的话，上一条用例的文件还开着。
 */
void prepareRecorder(void) {
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    if (rec.recording()) {
        rec.stop();                                      // 结束上一场，才能开始新文件
    }
    bool on = false;
    if (!(rec.queryTopic("simrecord/maneuver", &on))) {    // 主题还没登记
        rec.addTopic("simrecord/maneuver");
    } else if (!(on)) {
        rec.updateTopic("simrecord/maneuver", true);     // 登记过但被关掉了，重新打开
    } else {
        /* 其余情况保持原处理 */
    }
}

}  // namespace

/**
 * @brief 按主题发布和订阅。同一主题的多个订阅都会收到。取消后，该订阅不再被调用。
 */
TEST(AccPubSub, TopicPublishSubscribeUnsubscribe) {
    SCOPED_TRACE("主题发布订阅");
    simfw::EventBus bus;                                 // 这条用例自己的总线，不和别的用例共用
    std::vector<int> first;                              // 第一个订阅收到的序号
    std::vector<int> second;
    std::vector<int> other;                              // 另一个主题收到的序号
    const simfw::EventBus::Handle a = bus.subscribe<Note>([&](const Note &e) { first.push_back(e.seq); });
    const simfw::EventBus::Handle b = bus.subscribe<Note>([&](const Note &e) { second.push_back(e.seq); });
    bus.subscribe<Other>([&](const Other &e) { other.push_back(e.seq); });  // 订的是另一个主题

    Note n1;
    n1.seq = 1;
    n1.text = "甲";
    bus.publish(n1);                                     // 发给 acc/note
    Other o;
    o.seq = 9;
    bus.publish(o);                                      // 发给 acc/other
    bus.flush();                                         // 在当前线程上把已发布的消息分发完
    ASSERT_EQ(first.size(), 1U);
    EXPECT_EQ(first[0], 1);                              // 第一个订阅收到序号 1
    EXPECT_EQ(second.size(), 1U);                        // 第二个订阅也收到
    EXPECT_EQ(other.size(), 1U);                         // 另一主题收到自己的 9
    EXPECT_TRUE((first.empty()) || (first[0] != 9));         // Note 的订阅不应收到 Other 的序号

    EXPECT_TRUE(bus.unsubscribe(Note::topic(), b));      // 取消第二个订阅
    Note n2;
    n2.seq = 2;
    bus.publish(n2);
    bus.flush();
    EXPECT_EQ(first.size(), 2U);                         // 第一个订阅又收到一条
    EXPECT_EQ(second.size(), 1U);                        // 第二个订阅停在取消前的那一条
    (void)a;                                             // 句柄 a 留到用例结束，避免还没测完就被取消
}

/**
 * @brief 数据分发到对应订阅方。取消一个不影响其余。某个回调抛错后，其它订阅仍然收到。
 */
TEST(AccPubSub, CallbackFaultDoesNotStopOthers) {
    SCOPED_TRACE("数据发布与订阅回调");
    simfw::EventBus bus;
    std::atomic<int> good(0);                            // 正常回调被调用的次数
    bus.subscribe<Note>([&](const Note &) { throw std::runtime_error("订阅回调失败"); });  // 第一个故意失败
    bus.subscribe<Note>([&](const Note &e) {
        EXPECT_EQ(e.text, "序号-7");                     // 第二个应看到发布时的正文
        good.fetch_add(1);
    });
    Note n;
    n.seq = 7;
    n.text = "序号-7";
    bus.publish(n);
    bus.flush();                                         // 同步分发：抛错会被总线接住，然后继续下一个订阅
    EXPECT_EQ(good.load(), 1);                           // 正常回调执行了 1 次
    EXPECT_GE(bus.isolatedListenerFaults(), 1);          // 总线记下了这次隔离
    EXPECT_NE(bus.lastListenerFault().find("订阅回调失败"), std::string::npos);  // 记录里有抛出的那句话

    // flush 在调用线程上做完，发布时用的对象这时仍然有效。
    EXPECT_EQ(n.text, "序号-7");
}

/**
 * @brief 记录可以启动、暂停、继续和保存。内容带仿真时间。暂停期间的数据不进文件。
 */
TEST(AccPubSub, RecordPauseResumeAndSave) {
    SCOPED_TRACE("数据记录");
    prepareRecorder();
    const std::string path = acctest::makeTempDir("rec") + "/run.srec";  // 这一场的记录文件
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    ASSERT_TRUE(rec.start(path)) << rec.lastError();
    rec.noteManeuver(maneuver(1.0, "A"));                // 记录中，应写入
    ASSERT_TRUE(rec.pauseRecording());
    rec.noteManeuver(maneuver(1.5, "B"));                // 暂停中，不应写入
    ASSERT_TRUE(rec.resumeRecording());
    rec.noteManeuver(maneuver(1.0, "C"));                // 和 A 同一仿真秒，顺序应跟记录顺序而不是只看时间
    rec.noteManeuver(maneuver(2.0, "D"));
    ASSERT_TRUE(rec.stop()) << rec.lastError();          // 停止即把文件保存完

    std::vector<simrecord::StoredFrame> frames;
    std::string error;
    ASSERT_TRUE(simrecord::queryEngineFile(path, "simrecord/maneuver", 0.0, -1.0, &frames, &error))
        << error;                                        // -1 表示查到文件末尾
    ASSERT_EQ(frames.size(), 3U);                        // A、C、D，没有暂停时的 B
    simrecord::ManeuverFact a;
    simrecord::ManeuverFact c;
    simrecord::ManeuverFact d;
    ASSERT_TRUE(simrecord::decodeStoredManeuver(frames[0], &a));
    ASSERT_TRUE(simrecord::decodeStoredManeuver(frames[1], &c));
    ASSERT_TRUE(simrecord::decodeStoredManeuver(frames[2], &d));
    EXPECT_EQ(a.platformId, "A");
    EXPECT_EQ(c.platformId, "C");
    EXPECT_EQ(d.platformId, "D");
    EXPECT_NEAR(a.simTimeSec, 1.0, 1e-9);
    EXPECT_NEAR(c.simTimeSec, 1.0, 1e-9);                // C 和 A 的仿真秒相同
    EXPECT_LT(frames[0].seq, frames[1].seq);             // 同一秒时，先记的序号更小
}

/**
 * @brief 按记录时间和顺序重发并触发回调。同一时间戳保持记录顺序。
 *
 * 支持暂停、继续、停止和按仿真时刻跳转。损坏文件和格式不对的文件不能进入回放。
 *
 * 翻转第一帧仿真时刻后必须拒绝打开。暂停落在两帧之间时，下一帧先不发。
 * 回放绑在另一条总线，记录文件里的帧数不应因为回放增加。
 */
TEST(AccPubSub, ReplayOrderSeekPauseAndRejectBadFile) {
    SCOPED_TRACE("数据回放");
    prepareRecorder();
    const std::string path = acctest::makeTempDir("replay") + "/run.srec";
    simrecord::Recorder &rec = simrecord::Recorder::instance();
    ASSERT_TRUE(rec.start(path)) << rec.lastError();
    rec.noteManeuver(maneuver(0.0, "T0"));
    rec.noteManeuver(maneuver(0.5, "T1"));
    rec.noteManeuver(maneuver(1.0, "T2"));
    ASSERT_TRUE(rec.stop()) << rec.lastError();
    const uint64_t accepted = rec.accepted();            // 记下已经接收的条数，回放后不应增加

    simrecord::ReplaySession replay;
    ASSERT_TRUE(replay.open(path)) << replay.lastError();
    std::vector<simrecord::StoredFrame> stored;
    ASSERT_TRUE(replay.collectStored("simrecord/maneuver", 0.0, -1.0, &stored));
    ASSERT_EQ(stored.size(), 3U);
    EXPECT_LE(stored[0].simTimeSec, stored[1].simTimeSec);  // 时间不倒序
    EXPECT_LT(stored[0].seq, stored[1].seq);                // 序号保持记录顺序

    simfw::EventBus bus;                                 // 回放用的总线，不是记录器那条
    std::vector<std::string> got;
    bus.subscribe<simrecord::ManeuverFact>([&](const simrecord::ManeuverFact &fact) {
        got.push_back(fact.platformId);                 // 按收到的顺序记下平台标识
    });
    replay.bind(bus);
    replay.setScale(0);                                  // 0 倍表示不等墙钟，尽快重发
    ASSERT_TRUE(replay.seek(0.5)) << replay.lastError(); // 跳到 0.5 秒，T0 被跳过
    ASSERT_TRUE(replay.play()) << replay.lastError();
    replay.wait();                                       // 等到这次回放结束
    ASSERT_EQ(got.size(), 2U);
    EXPECT_EQ(got[0], "T1");
    EXPECT_EQ(got[1], "T2");
    EXPECT_EQ(rec.accepted(), accepted);                 // 回放没有再往记录里写

    const std::string junk = acctest::makeTempDir("bad") + "/bad.srec";
    ASSERT_TRUE(acctest::writeFile(junk, "this is not a record"));  // 一段根本不是记录格式的文字
    simrecord::ReplaySession bad;
    EXPECT_FALSE(bad.open(junk));                        // 应拒绝
    EXPECT_FALSE(bad.lastError().empty());               // 并留下原因

    std::string bytes = acctest::readFile(path);
    ASSERT_GT(bytes.size(), 40U);                        // 文件至少长过要改的那个字节
    bytes[40] = static_cast<char>((bytes[40]) ^ (0x5A));     // 翻转第 40 字节，改掉第一帧的仿真时刻
    const std::string damaged = acctest::makeTempDir("dmg") + "/damaged.srec";
    ASSERT_TRUE(acctest::writeFile(damaged, bytes));
    simrecord::ReplaySession broken;
    // 第 40 字节落在第一帧的仿真时刻上。帧校验从这一字节算起，打开应失败。
    EXPECT_FALSE(broken.open(damaged)) << "翻转第一帧仿真时刻后应拒绝打开";
    EXPECT_NE(broken.lastError().find("校验"), std::string::npos) << broken.lastError();

    // 暂停、继续、停止。用 1 倍墙钟，事件拉开到 0 秒、0.4 秒、0.8 秒，暂停点落在中间。
    prepareRecorder();
    const std::string slowPath = acctest::makeTempDir("slow") + "/slow.srec";
    ASSERT_TRUE(rec.start(slowPath)) << rec.lastError();
    rec.noteManeuver(maneuver(0.0, "S0"));
    rec.noteManeuver(maneuver(0.4, "S1"));
    rec.noteManeuver(maneuver(0.8, "S2"));
    ASSERT_TRUE(rec.stop()) << rec.lastError();
    simfw::EventBus slowBus;
    std::atomic<int> published(0);
    slowBus.subscribe<simrecord::ManeuverFact>([&](const simrecord::ManeuverFact &) {
        published.fetch_add(1);                         // 每发出一帧加一
    });
    simrecord::ReplaySession slow;
    ASSERT_TRUE(slow.open(slowPath)) << slow.lastError();
    slow.bind(slowBus);
    slow.setScale(1.0);                                  // 按仿真秒和墙钟 1:1 等待
    ASSERT_TRUE(slow.play()) << slow.lastError();
    std::this_thread::sleep_for(std::chrono::milliseconds(120));  // 第一帧已发，第二帧还在睡眠中
    slow.pause();
    const int atPause = published.load();                // 记下暂停瞬间已经发出的条数
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // 再等一会儿，看暂停后还会不会发
    EXPECT_EQ(published.load(), atPause)
        << "暂停之后又发出了 " << (published.load() - atPause) << " 条";
    slow.resume();
    slow.wait();
    EXPECT_EQ(published.load(), 3);                      // 继续后三条最终都会发出

    simrecord::ReplaySession stopped;
    ASSERT_TRUE(stopped.open(slowPath));
    simfw::EventBus stopBus;
    std::atomic<int> stopCount(0);
    stopBus.subscribe<simrecord::ManeuverFact>([&](const simrecord::ManeuverFact &) {
        stopCount.fetch_add(1);
    });
    stopped.bind(stopBus);
    stopped.setScale(1.0);
    ASSERT_TRUE(stopped.play());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));  // 刚开始就停
    stopped.stop();
    EXPECT_FALSE(stopped.playing());                     // 停止后不再处于播放
    EXPECT_LT(stopCount.load(), 3);                      // 不应把三条都发完
}
