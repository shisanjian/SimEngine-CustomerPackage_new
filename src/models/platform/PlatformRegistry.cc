/**
 * @file PlatformRegistry.cc
 * @brief 平台名册实现：把每座平台的 core 登记成 “platformId → 指针”。
 *
 * 雷达扫描、通信转发、火控找目标、导引头锁定，都通过本文件查表，
 * 而不是去遍历网络子模块。只应在仿真线程调用。
 */

#include "PlatformRegistry.h"  // 包含本类声明：add / remove / find 等
#include "PlatformCore.h"     // 包含平台身体：需要读 platformId()、commandSuperior()
#include "weapons/DynamicSpawner.h"     // 包含动态生成器：换网络时把导弹序号 missile_N 归零

#include <omnetpp.h>  // 提供 getSimulation()、cModule 网络根

namespace models {  // 进入 models 命名空间，与头文件中的 PlatformRegistry 定义对应

/**
 * @brief 取全局唯一名册。
 *
 * static 局部变量第一次调用时才构造，之后一直用同一份。
 * 所以 CombatAircraft 和后来动态创建的导弹看到的是同一张表。
 * 全局单例入口，各模块查表时调用
 */
PlatformRegistry &PlatformRegistry::instance(void) {
    static PlatformRegistry g;  // 进程内仅此一份 PlatformRegistry，首次调用时构造
    return g;                   // 返回引用，调用方不要 delete
}  // instance 结束

/**
 * @brief 确认名册仍对应“当前这场仿真的网络”。
 *
 * 插件 restart / changeScenario 会拆掉旧网络再搭新网。
 * 旧表里的 PlatformCore* 已经是野指针，必须清空。
 * 判别方法：比较上次记下的网络根 与 现在 getSystemModule()。
 * add 前调用，处理换网场景
 */
void PlatformRegistry::ensureBoundToCurrentNetwork(void) {
    omnetpp::cSimulation *sim = omnetpp::getSimulation();  // 取得当前活动仿真；未初始化可能为空
    omnetpp::cModule *sys = sim ? sim->getSystemModule() : nullptr;  // 取得网络根，如 CombatScenario
    if (boundNetwork_ != sys) {           // 根变了 = 已经是另一场仿真
        byId_.clear();                    // 丢掉全部旧 platformId → 指针
        boundNetwork_ = sys;              // 记住新网络根（可能仍是 nullptr）
        DynamicSpawner::resetCounter();   // 导弹模块名从 missile_1 重新编号
    }  // 换网检测结束
}  // ensureBoundToCurrentNetwork 结束

/**
 * @brief 登记一座平台。
 * @param platform 刚 initialize 完的 PlatformCore；空指针直接忽略
 *
 * 以 platformId 为键。两座平台若 ID 相同，后登记的会覆盖先登记的。
 * core 在 stage0 调用本函数，导弹 create 后 initialize 也会走到这里。
 * PlatformCore stage0 或导弹 initialize 时调用
 */
void PlatformRegistry::add(PlatformCore *platform) {
    ensureBoundToCurrentNetwork();  // 先处理换网，避免把新平台写进已作废的表
    if (!(platform)) {                // 防御：调用方传空
        return;                     // 什么都不做，直接返回
    }  // 指针有效才继续
    const std::string &id = platform->platformId();  // 取业务 ID，如 "RED-STK"、"MSL-STK-1"
    if (id.empty()) {               // 没有 ID 无法当键
        return;                     // NED 漏赋 platformId 时丢弃，直接返回
    }  // ID 有效才继续
    byId_[id] = platform;           // 写入或覆盖 map：以后 find("RED-STK") 就能拿到这台 core
}  // add 结束

/**
 * @brief 按指针注销，不按 ID。
 * @param platform 要移除的 core（析构和 finish 都会调）
 *
 * 不用 platformId 当键去 erase，因为析构时字符串可能已不可靠；
 * 而且同一指针只应出现一次。找不到就当已经不在表里（允许重复调用）。
 * PlatformCore 析构或 finish 时调用
 */
void PlatformRegistry::remove(PlatformCore *platform) {
    if (!(platform)) {  // 空指针防御
        return;         // 无需处理，直接返回
    }  // 指针有效才继续
    std::map<std::string, PlatformCore *>::iterator it = byId_.begin();  // 从 map 头开始扫描
    while (it != byId_.end()) {           // 尚未扫完全部条目
        if (it->second == platform) {     // second 是指针，地址相同就是同一座平台
            byId_.erase(it);              // 删掉这一对 (id, 指针)
            return;                       // 每个指针最多一条，删完即可返回
        }  // 指针匹配结束
        ++it;                             // 未匹配，看下一条
    }  // 扫描循环结束
}  // remove 结束

/**
 * @brief 按业务 ID 查找平台身体。
 * @param platformId 如 "BLUE-TGT"
 * @return 找到返回 PlatformCore*；没有这座平台返回 nullptr（调用方必须判空）
 * 雷达、火控、导引头等查目标时调用
 */
PlatformCore *PlatformRegistry::find(const std::string &platformId) const {
    std::map<std::string, PlatformCore *>::const_iterator it = byId_.find(platformId);  // 按 platformId 键查找
    if (it == byId_.end()) {          // end() 表示没有这个 key
        return nullptr;               // 目标已摧毁拆除、或 ID 写错，返回空指针
    }  // 找到才继续
    return it->second;                // 返回 second，即那座平台的 core 指针
}  // find 结束

/**
 * @brief 列出当前名册里所有平台（飞机 + 仍在飞的导弹）。
 * @return 新 vector，顺序按 platformId 字典序（std::map 的顺序）
 *
 * 雷达 performScan 用这份列表逐个算距离。
 * RadarSensor performScan 等调用
 */
std::vector<PlatformCore *> PlatformRegistry::all(void) const {
    std::vector<PlatformCore *> out;          // 声明即将返回的平台指针列表
    out.reserve(byId_.size());                // 按表大小预留容量，避免多次扩容
    for (std::map<std::string, PlatformCore *>::const_iterator it = byId_.begin();  // 从表头开始扫
         it != byId_.end(); ++it) {           // 遍历 map 中每一对 (id, core*)
        out.push_back(it->second);            // 追加指针；调用方再用 platformId() 取名字
    }  // 遍历循环结束
    return out;                               // 值返回；C++11 起一般会走移动/省略拷贝
}  // all 结束

/**
 * @brief 查指挥链下属。
 * @param commanderId 上级的 platformId，如 "RED-CMD"
 * @return commandSuperior() 等于该 ID 的所有平台（不含上级自己）
 *
 * 指挥机 stage1 打印下属、C2 未填 orderSubordinate 时用第一名下属。
 * C2 下令或 PlatformCore stage1 打印时调用
 */
std::vector<PlatformCore *> PlatformRegistry::subordinatesOf(  // 按上级 ID 列出下属
    const std::string &commanderId) const {
    std::vector<PlatformCore *> out;  // 声明下属列表，可能为空
    if (commanderId.empty()) {        // 没有上级 ID 就谈不上下属
        return out;                   // 返回空列表
    }  // 上级 ID 有效才继续
    for (std::map<std::string, PlatformCore *>::const_iterator it = byId_.begin();  // 从表头开始扫
         it != byId_.end(); ++it) {   // 扫全部平台
        PlatformCore *p = it->second; // 取当前这座 core 指针
        if ((p) && (p->commandSuperior() == commanderId)) {  // NED 里 commandSuperior 填的就是上级 ID
            out.push_back(p);         // 追加下属，例如 RED-STK 的上级是 RED-CMD
        }  // 下属匹配结束
    }  // 遍历循环结束
    return out;  // 返回下属列表
}  // subordinatesOf 结束

/**
 * @brief 手动清空整张表。
 *
 * 一般不必调：换网时 ensureBoundToCurrentNetwork 会 clear。
 * 清空后 boundNetwork_ 置空，下次 add 会重新绑定。
 * 手动清空名册时调用
 */
void PlatformRegistry::clear(void) {
    byId_.clear();            // 删掉所有 ID→指针映射（不 delete 平台对象本身）
    boundNetwork_ = nullptr;  // 置空绑定网络，下次 add 会视为“新网络”
}  // clear 结束

}  // namespace models  // 结束 models 命名空间

