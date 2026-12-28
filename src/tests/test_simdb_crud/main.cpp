/**
 * @file main.cpp
 * @brief 用结构体字段完成增删改查。建表仍用 execute，因为那不是一行数据的增删改查。
 */

#include "simdb/Crud.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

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

enum class Duty { Scout = 1, Lead = 2 };

struct Unit {
    int id;
    std::string name;
    double speed;
    bool active;
    Duty duty;
    simdb::Nullable<std::string> note;
};

simdb::Table<Unit> unitTable(void) {
    simdb::Table<Unit> described = simdb::table<Unit>("SIMDB_CRUD");
    described.column("ID", &Unit::id)
        .column("NAME", &Unit::name)
        .column("SPEED", &Unit::speed)
        .column("ACTIVE", &Unit::active)
        .column("RANK_NO", &Unit::duty)
        .column("NOTE", &Unit::note);
    return described;
}

Unit makeUnit(int id, const std::string &name, double speed, bool active, Duty duty,
              const simdb::Nullable<std::string> &note) {
    Unit unit;
    unit.id = id;
    unit.name = name;
    unit.speed = speed;
    unit.active = active;
    unit.duty = duty;
    unit.note = note;
    return unit;
}

}  // namespace

int main(int argc, char **argv) {
    const std::string configPath = argc > 1 ? argv[1] : std::string();
    simdb::Database &db = simdb::Database::instance();
    if (!(db.initialize(configPath))) {
        std::cout << "失败: 连接达梦: " << db.lastError() << std::endl;
        return 1;
    }
    const simdb::Table<Unit> units = unitTable();
    expect(units.problem().empty(), "表字段登记成功");

    simdb::Table<Unit> badName = simdb::table<Unit>("SIMDB CRUD");
    badName.column("ID", &Unit::id);
    expect(!(simdb::insertRow(db, badName, makeUnit(1, "甲", 1.0, true, Duty::Scout, simdb::Nullable<std::string>()))
                .ok()),
           "表名含空格被拒绝");

    simdb::Table<Unit> badColumn = simdb::table<Unit>("SIMDB_CRUD");
    badColumn.column("ID;DROP", &Unit::id);
    expect(!(badColumn.problem().empty()), "列名含分号被拒绝");

    expect(db.execute("DROP TABLE IF EXISTS SIMDB_CRUD").ok(), "清理旧结构体表");
    expect(db.execute("CREATE TABLE SIMDB_CRUD ("
                      "ID INT NOT NULL, NAME VARCHAR(64), SPEED DEC(10,2), "
                      "ACTIVE INT, RANK_NO INT, NOTE VARCHAR(64), PRIMARY KEY(ID))")
               .ok(),
           "创建结构体表");

    const simdb::ExecResult inserted = simdb::insertRow(
        db, units, makeUnit(1, "探针甲", 12.5, true, Duty::Scout, simdb::Nullable<std::string>()));
    expect(inserted.ok(), "插入第一行");
    if (!(inserted.ok())) {
        std::cout << "  " << inserted.error << std::endl;
    }

    std::vector<Unit> more;
    more.push_back(makeUnit(2, "探针乙", 7.25, false, Duty::Lead, simdb::Nullable<std::string>("备注")));
    more.push_back(makeUnit(3, "探针丙", 3.0, true, Duty::Scout, simdb::Nullable<std::string>()));
    const simdb::ExecResult batch = simdb::insertRows(db, units, more);
    expect(batch.ok(), "批量插入两行");
    if (!(batch.ok())) {
        std::cout << "  " << batch.error << std::endl;
    }

    const simdb::Rows<Unit> all = simdb::selectRows(db, units, std::vector<simdb::Condition>(),
                                                    simdb::orderBy(units, &Unit::id));
    expect((all.ok()) && (all.records.size() == 3), "按主键读回三行");
    if (!(all.ok())) {
        std::cout << "  " << all.error << std::endl;
    }
    if ((all.ok()) && (all.records.size() == 3)) {
        expect(all.records[0].name == "探针甲" && all.records[1].name == "探针乙" &&
                   all.records[2].name == "探针丙",
               "三行名称正确");
        expect(all.records[0].note.isNull && !(all.records[1].note.isNull) &&
                   all.records[1].note.value == "备注",
               "空备注读回为 NULL，有备注读回原文");
        expect((all.records[0].active) && (!(all.records[1].active)), "布尔值读回正确");
        expect((all.records[0].duty == Duty::Scout) && (all.records[1].duty == Duty::Lead), "枚举读回正确");
        expect(std::fabs(all.records[0].speed - 12.5) < 0.001, "小数读回正确");
    }

    const simdb::Rows<Unit> one = simdb::selectRows(db, units, {simdb::eq(units, &Unit::id, 1)});
    expect((one.ok()) && (one.records.size() == 1) && (one.records[0].name == "探针甲"), "按主键查到一行");

    const simdb::Rows<Unit> nullNotes =
        simdb::selectRows(db, units, {simdb::eq(units, &Unit::note, simdb::Nullable<std::string>())});
    expect((nullNotes.ok()) && (nullNotes.records.size() == 2), "按 NULL 备注查到两行");

    const simdb::Rows<Unit> top = simdb::selectRows(db, units, std::vector<simdb::Condition>(),
                                                    simdb::orderBy(units, &Unit::id), 1);
    expect((top.ok()) && (top.records.size() == 1) && (top.records[0].id == 1), "只取排序后的第一行");

    Unit renamed = makeUnit(1, "探针甲改", 12.5, true, Duty::Lead, simdb::Nullable<std::string>("补上"));
    const simdb::ExecResult updated =
        simdb::updateRows(db, units, renamed, simdb::assign(&Unit::name, &Unit::duty, &Unit::note),
                          {simdb::eq(units, &Unit::id, 1)});
    expect(updated.ok(), "按主键更新三列");
    if (!(updated.ok())) {
        std::cout << "  " << updated.error << std::endl;
    }
    const simdb::Rows<Unit> afterUpdate = simdb::selectRows(db, units, {simdb::eq(units, &Unit::id, 1)});
    expect(afterUpdate.ok() && afterUpdate.records.size() == 1 && afterUpdate.records[0].name == "探针甲改" &&
               (afterUpdate.records[0].duty == Duty::Lead) && (!(afterUpdate.records[0].note.isNull)) && 
               afterUpdate.records[0].note.value == "补上",
           "更新后的列可以读回");

    expect(!(simdb::deleteRows(db, units, std::vector<simdb::Condition>()).ok()), "不带条件的删除被拒绝");
    expect(simdb::selectRows(db, units).records.size() == 3, "拒绝删除后三行还在");

    expect(simdb::deleteRows(db, units, {simdb::eq(units, &Unit::id, 2)}).ok(), "按主键删除一行");
    const simdb::Rows<Unit> left = simdb::selectRows(db, units, std::vector<simdb::Condition>(),
                                                     simdb::orderBy(units, &Unit::id));
    expect(left.ok() && left.records.size() == 2 && left.records[0].id == 1 && left.records[1].id == 3,
           "删除后剩下两行");

    struct NameAsInt {
        int id;
        int name;
    };
    simdb::Table<NameAsInt> wrong = simdb::table<NameAsInt>("SIMDB_CRUD");
    wrong.column("ID", &NameAsInt::id).column("NAME", &NameAsInt::name);
    const simdb::Rows<NameAsInt> converted = simdb::selectRows(db, wrong, {simdb::eq(wrong, &NameAsInt::id, 1)});
    expect(!(converted.ok()), "名称列不能填进整数字段");

    expect(db.execute("DROP TABLE IF EXISTS SIMDB_CRUD").ok(), "删除结构体表");
    db.shutdown();
    if (g_failed != 0) {
        std::cout << "结构体增删改查测试失败，共 " << g_failed << " 项" << std::endl;
        return 1;
    }
    std::cout << "结构体增删改查测试通过" << std::endl;
    return 0;
}
