/**
 * @file main.cpp
 * @brief 连接达梦，读取系统表，再建一张表把写入的数据读回来。
 *
 * 不带参数时按可执行文件位置查找 config/database.json。
 * 也可以把配置文件路径作为第一个参数。
 */

#include "simdb/Database.h"

#include <cstdlib>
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

void printRows(const char *title, const simdb::QueryResult &result) {
    std::cout << title << std::endl;
    if (!(result.ok())) {
        std::cout << "  查询失败: " << result.error << std::endl;
        return;
    }
    std::cout << "  列:";
    for (std::size_t i = 0; i < result.columns.size(); ++i) {
        std::cout << (i == 0 ? " " : ", ") << result.columns[i];
    }
    std::cout << std::endl;
    if (result.rows.empty()) {
        std::cout << "  （没有数据行）" << std::endl;
        return;
    }
    for (std::size_t r = 0; r < result.rows.size(); ++r) {
        std::cout << "  行" << (r + 1) << ":";
        for (std::size_t c = 0; c < result.rows[r].size(); ++c) {
            const simdb::DbValue &value = result.rows[r][c];
            std::cout << (c == 0 ? " " : " | ");
            std::cout << (value.isNull() ? "NULL" : value.asString());
        }
        std::cout << std::endl;
    }
}

std::string cell(const simdb::QueryResult &result, std::size_t row, std::size_t column) {
    if ((!(result.ok())) || (row >= result.rows.size()) || (column >= result.rows[row].size())) {
        return "";
    }
    if (result.rows[row][column].isNull()) {
        return "";
    }
    return result.rows[row][column].asString();
}

}  // namespace

int main(int argc, char **argv) {
    const std::string configPath = argc > 1 ? argv[1] : std::string();
    simdb::Database &db = simdb::Database::instance();
    if (!(db.initialize(configPath))) {
        std::cout << "失败: 连接达梦: " << db.lastError() << std::endl;
        return 1;
    }
    expect(db.isAvailable(), "数据库服务已连接");

    const simdb::QueryResult user = db.query("SELECT USER");
    printRows("当前登录用户:", user);
    expect((user.ok()) && (!(user.rows.empty())), "读取当前用户");

    const simdb::QueryResult schemas = db.query(
        "SELECT TOP 5 NAME FROM SYSOBJECTS WHERE TYPE$ = 'SCH' ORDER BY NAME");
    printRows("系统表 SYSOBJECTS 中的模式:", schemas);
    expect((schemas.ok()) && (!(schemas.rows.empty())), "读取系统表 SYSOBJECTS");

    simdb::ExecResult dropped = db.execute("DROP TABLE IF EXISTS SIMDB_READ_PROBE");
    expect(dropped.ok(), "清理旧探针表");
    if (!(dropped.ok())) {
        std::cout << "  " << dropped.error << std::endl;
    }

    simdb::ExecResult created = db.execute(
        "CREATE TABLE SIMDB_READ_PROBE ("
        "ID INT NOT NULL, "
        "NAME VARCHAR(64), "
        "SPEED DEC(10,2), "
        "PRIMARY KEY(ID))");
    expect(created.ok(), "创建探针表 SIMDB_READ_PROBE");
    if (!(created.ok())) {
        std::cout << "  " << created.error << std::endl;
    }

    std::vector<simdb::DbValue> first;
    first.push_back(simdb::DbValue(1));
    first.push_back(simdb::DbValue(std::string("探针甲")));
    first.push_back(simdb::DbValue(12.5));
    std::vector<simdb::DbValue> second;
    second.push_back(simdb::DbValue(2));
    second.push_back(simdb::DbValue(std::string("探针乙")));
    second.push_back(simdb::DbValue(7.25));
    std::vector<std::vector<simdb::DbValue> > batch;
    batch.push_back(first);
    batch.push_back(second);
    simdb::ExecResult inserted = db.executeBatch(
        "INSERT INTO SIMDB_READ_PROBE(ID, NAME, SPEED) VALUES(?, ?, ?)", batch);
    expect(inserted.ok(), "写入两行探针数据");
    if (!(inserted.ok())) {
        std::cout << "  " << inserted.error << std::endl;
    }

    const simdb::QueryResult rows = db.query(
        "SELECT ID, NAME, SPEED FROM SIMDB_READ_PROBE ORDER BY ID");
    printRows("探针表 SIMDB_READ_PROBE 读回:", rows);
    expect((rows.ok()) && (rows.rows.size() == 2), "读回两行");
    expect((cell(rows, 0, 0) == "1") && (cell(rows, 0, 1) == "探针甲"), "第一行内容正确");
    expect((cell(rows, 1, 0) == "2") && (cell(rows, 1, 1) == "探针乙"), "第二行内容正确");
    expect(cell(rows, 0, 2).find("12.5") == 0, "第一行小数读回");

    const simdb::QueryResult listed = db.query(
        "SELECT TABLE_NAME FROM USER_TABLES WHERE TABLE_NAME = 'SIMDB_READ_PROBE'");
    printRows("USER_TABLES 中的探针表:", listed);
    expect(listed.ok() && !(listed.rows.empty()) && cell(listed, 0, 0) == "SIMDB_READ_PROBE",
           "系统目录能看到探针表");

    db.shutdown();
    if (g_failed != 0) {
        std::cout << "达梦读表测试失败，共 " << g_failed << " 项" << std::endl;
        return 1;
    }
    std::cout << "达梦读表测试通过" << std::endl;
    return 0;
}
