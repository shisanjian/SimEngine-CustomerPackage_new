#pragma once

/**
 * @file Crud.h
 * @brief 按结构体字段做增删改查，调用处不写 SQL。
 *
 * 典型写法：
 *   struct Unit { int id; std::string name; };
 *   const auto units = simdb::table<Unit>("SIMDB_UNIT")
 *       .column("ID", &Unit::id)
 *       .column("NAME", &Unit::name);
 *   simdb::insertRow(db, units, row);
 *   auto found = simdb::selectRows(db, units, { simdb::eq(units, &Unit::id, 1) });
 *
 * 登记一次表名和列名，后面的插入、查询、更新、删除都从这份登记生成 SQL。
 * 问号参数由库绑定，调用方不要自己把值拼进 SQL。
 *
 * 能登记的字段类型：int、int64、double、bool、std::string、枚举、Nullable<T>。
 * 枚举按整数保存。可空列用 Nullable<T>，isNull 为 true 时写成 SQL NULL。
 * 查询结果里非 NULL 的格子是字符串，读回结构体时再按字段类型转换。
 *
 * 表名和列名只能是字母、数字和下划线，不能以数字开头，最长 64。
 * 这样生成的 SQL 不会给标识符加引号。达梦里未加引号的名字会折成大写，
 * 所以登记时要写建表时的大写名，例如 "ID"，不要写 "id"。
 *
 * 更新和删除必须带条件，避免一条语句改掉或删掉整张表。
 * 多个条件用 AND 连起来。值为 NULL 的条件写成 IS NULL，不占问号。
 * 一次更新只用一个结构体的字段值，匹配到的每一行都写成同样的内容。
 *
 * 建表、删表、联表、范围、模糊查询和存储过程仍用 Database::execute / query。
 * 这些函数只接受 Database&，不接受 Transaction&。
 * 不要在仿真实时事件回调里做同步增删改查。
 */

#include "simdb/Database.h"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace simdb {
namespace crud_detail {

/**
 * @brief 判断能否直接写进 SQL。空串、数字开头、空格、引号和中文都不行。
 * 超长名字也拒绝，避免异常输入把生成的语句撑得过长。
 */
inline bool isIdentifier(const char *text) {
    if ((!(text)) || (!(text[0]))) {
        return false;
    }
    std::size_t length = 0;
    for (const char *cursor = text; *cursor; ++cursor, ++length) {
        const unsigned char ch = static_cast<unsigned char>(*cursor);
        const bool letter = ((ch >= 'A') && (ch <= 'Z')) || ((ch >= 'a') && (ch <= 'z')) || (ch == '_');
        const bool digit = (ch >= '0') && (ch <= '9');
        if (length == 0 ? !(letter) : !((letter) || (digit))) {
            return false;
        }
        if (length >= 64) {
            return false;
        }
    }
    return true;
}

/**
 * @brief 查询结果是字符串，转数字前先去掉两端空白。只处理空格和制表符。
 */
inline std::string trim(const std::string &text) {
    std::size_t begin = 0;
    while ((begin < text.size()) && ((text[begin] == ' ') || (text[begin] == '\t'))) {
        ++begin;
    }
    std::size_t end = text.size();
    while ((end > begin) && ((text[end - 1] == ' ') || (text[end - 1] == '\t'))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

/**
 * @brief 整段文本都必须是十进制整数。有多余字符、空串或超出 long long 都失败。
 * 先落到 long long，再由调用方收窄到 int 或 int64，避免各平台 long 宽度不同。
 */
inline bool parseInteger(const std::string &text, long long *out, std::string *error) {
    const std::string trimmed = trim(text);
    if (trimmed.empty()) {
        *error = "值是空的";
        return false;
    }
    errno = 0;
    char *end = nullptr;
    const long long number = std::strtoll(trimmed.c_str(), &end, 10);
    if ((end == trimmed.c_str()) || (*end != '\0') || (errno == ERANGE)) {
        *error = "不是整数";
        return false;
    }
    *out = number;
    return true;
}

/**
 * @brief 整段文本都必须是小数。科学计数法可以，后面再跟别的字符不行。
 */
inline bool parseDouble(const std::string &text, double *out, std::string *error) {
    const std::string trimmed = trim(text);
    if (trimmed.empty()) {
        *error = "值是空的";
        return false;
    }
    errno = 0;
    char *end = nullptr;
    const double number = std::strtod(trimmed.c_str(), &end);
    if ((end == trimmed.c_str()) || (*end != '\0') || (errno == ERANGE)) {
        *error = "不是小数";
        return false;
    }
    *out = number;
    return true;
}

// 成员指针不能当普通整数比较。把它的对象表示原样拷成字节串，
// 用来认出「两次 column() 登记的是不是同一个字段」。
template <typename T, typename M>
std::string memberKey(M T::*member) {
    unsigned char raw[sizeof(member)] = {};
    (void)std::memcpy(raw, &member, sizeof(member));
    return std::string(reinterpret_cast<const char *>(raw), sizeof(member));
}

}  // namespace crud_detail

// 数据库里的 NULL。isNull 为 true 时不要读 value。
// 默认构造就是 NULL。Nullable<T>(具体值) 表示这一列有值。
template <typename T>
struct Nullable {
    bool isNull;
    T value;
    Nullable(void) : isNull(true), value() {}
    explicit Nullable(const T &filled) : isNull(false), value(filled) {}
};

namespace crud_detail {

/**
 * @brief 结构体字段写成绑定参数。布尔按 DbValue(bool) 走，底层会绑成整数 0 或 1。
 * 达梦驱动若按 SQL_BIT 绑定，true 会被存成 0，所以不能用比特类型。
 */
inline DbValue toValue(bool value) { return DbValue(value); }
inline DbValue toValue(int value) { return DbValue(value); }
inline DbValue toValue(std::int64_t value) { return DbValue(value); }
inline DbValue toValue(double value) { return DbValue(value); }
inline DbValue toValue(const std::string &value) { return DbValue(value); }

// 枚举不保留名字，只存底层整数值。读回来再强转成原来的枚举类型。
template <typename Enum>
typename std::enable_if<std::is_enum<Enum>::value, DbValue>::type toValue(Enum value) {
    return DbValue(static_cast<std::int64_t>(value));
}

// 可空字段：NULL 不带具体值；有值时按内层类型继续转换。
template <typename T>
DbValue toValue(const Nullable<T> &value) {
    if (value.isNull) {
        return DbValue();
    }
    return toValue(value.value);
}

/**
 * @brief 下面这组函数把查询格子填回结构体。非 NULL 列目前都是字符串，所以数字还要再解析。
 * 不可空字段遇到 NULL 直接失败，避免把空值悄悄变成 0 或空串。
 */
inline bool fromValue(const DbValue &cell, std::string *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    *out = cell.asString();
    return true;
}

inline bool fromValue(const DbValue &cell, int *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    long long number = 0;
    if (!(parseInteger(cell.asString(), &number, error))) {
        return false;
    }
    if ((number < std::numeric_limits<int>::min()) || (number > std::numeric_limits<int>::max())) {
        *error = "整数超出范围";
        return false;
    }
    *out = static_cast<int>(number);
    return true;
}

inline bool fromValue(const DbValue &cell, std::int64_t *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    long long number = 0;
    if (!(parseInteger(cell.asString(), &number, error))) {
        return false;
    }
    *out = static_cast<std::int64_t>(number);
    return true;
}

inline bool fromValue(const DbValue &cell, double *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    return parseDouble(cell.asString(), out, error);
}

/**
 * @brief 布尔在结果里通常是 "0" 或 "1"。也接受 true/false 这几种大小写。
 */
inline bool fromValue(const DbValue &cell, bool *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    const std::string text = trim(cell.asString());
    if ((text == "1") || (text == "true") || (text == "TRUE") || (text == "True")) {
        *out = true;
        return true;
    }
    if ((text == "0") || (text == "false") || (text == "FALSE") || (text == "False")) {
        *out = false;
        return true;
    }
    *error = "不是布尔值";
    return false;
}

// 枚举从整数字符串读回。库不检查这个整数是不是枚举里声明过的值。
template <typename Enum>
typename std::enable_if<std::is_enum<Enum>::value, bool>::type
fromValue(const DbValue &cell, Enum *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    long long number = 0;
    if (!(parseInteger(cell.asString(), &number, error))) {
        return false;
    }
    *out = static_cast<Enum>(number);
    return true;
}

// NULL 格子把 Nullable 标成空，不算转换失败。有值时再按 T 解析。
template <typename T>
bool fromValue(const DbValue &cell, Nullable<T> *out, std::string *error) {
    if (cell.isNull()) {
        out->isNull = true;
        out->value = T();
        return true;
    }
    out->isNull = false;
    return fromValue(cell, &out->value, error);
}

}  // namespace crud_detail

// 一个等值条件，由 eq 生成。error 非空时不要拿它去拼 SQL。
// column 是已经登记过的列名。value 为 NULL 时，生成的语句是「列 IS NULL」。
struct Condition {
    std::string column;
    DbValue value;
    std::string error;
};

// 查询排序。columns 里是列名，顺序就是 ORDER BY 的顺序。
// error 非空表示某个成员指针没有在 table 上登记，这时 columns 会被清空。
struct OrderBy {
    std::vector<std::string> columns;
    std::string error;
};

// selectRows 的结果。success 为 false 时只看 error，records 是空的。
// 查到零行也算成功，records 为空向量。ok() 只表示语句和类型转换都成功。
template <typename T>
struct Rows {
    bool success = false;
    std::string error;
    std::vector<T> records;

    bool ok(void) const { return success; }
    static Rows failed(const std::string &reason) {
        Rows result;
        result.error = reason;
        return result;
    }
    static Rows succeeded(std::vector<T> records) {
        Rows result;
        result.success = true;
        result.records = std::move(records);
        return result;
    }
};

// 本次更新要写哪些字段。用 assign(&T::字段, ...) 生成，不要自己填这个结构。
// 值来自调用 updateRows 时传入的那一个结构体，不是这里面的数据。
template <typename T, typename... Members>
struct Assign {
    std::tuple<Members T::*...> members;
};

// 一张表的字段登记。先 table<结构体>("表名")，再链式 column("列名", &结构体::字段)。
// 登记阶段出错不会立刻抛异常，错误留在 problem() 里，真正执行增删改查时再返回。
template <typename T>
class Table {
public:
    // 一列：SQL 列名、成员指针的字节键，以及读写这个字段的两个函数。
    struct Column {
        std::string name;
        std::string memberKey;
        std::function<DbValue(const T &)> toValue;
        std::function<bool(T &, const DbValue &, std::string *)> fromValue;
    };

    /**
     * @brief 表名不合法时先记下错误，后面的 column() 不再继续登记。
     */
    explicit Table(const char *tableName) : name_(tableName ? tableName : "") {
        if (!(crud_detail::isIdentifier(tableName))) {
            error_ = "表名不合法";
        }
    }

    // 登记一列。列名和字段都不能重复，最多 64 列。返回 *this，方便连着写。
    template <typename M>
    Table &column(const char *columnName, M T::*member) {
        if (!(error_.empty())) {
            return *this;
        }
        if (!(crud_detail::isIdentifier(columnName))) {
            error_ = std::string("列名不合法: ") + (columnName ? columnName : "");
            return *this;
        }
        if (columns_.size() >= 64) {
            error_ = "列太多";
            return *this;
        }
        const std::string key = crud_detail::memberKey(member);
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            if ((columns_[i].name == columnName) || (columns_[i].memberKey == key)) {
                error_ = std::string("列重复: ") + columnName;
                return *this;
            }
        }
        Column column;
        column.name = columnName;
        column.memberKey = key;
        column.toValue = [member](const T &row) { return crud_detail::toValue(row.*member); };
        column.fromValue = [member](T &row, const DbValue &cell, std::string *error) {
            return crud_detail::fromValue(cell, &(row.*member), error);
        };
        columns_.push_back(std::move(column));
        return *this;
    }

    const std::string &name(void) const { return name_; }
    /**
     * @brief 登记过程中的第一条错误。空串表示表名和列都合法。
     */
    const std::string &problem(void) const { return error_; }
    const std::vector<Column> &columns(void) const { return columns_; }

    // 按成员指针找回登记过的列。没登记过则返回空指针。
    template <typename M>
    const Column *find(M T::*member) const {
        const std::string key = crud_detail::memberKey(member);
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            if (columns_[i].memberKey == key) {
                return &columns_[i];
            }
        }
        return nullptr;
    }

private:
    std::string name_;
    std::string error_;
    std::vector<Column> columns_;
};

// 开始登记一张表。T 是行结构体，tableName 是数据库里的表名。
template <typename T>
Table<T> table(const char *tableName) {
    return Table<T>(tableName);
}

// 生成「这一列等于这个值」。V 会先转成字段类型 M，类型对不上时这里就编译失败。
// 字段没登记、表登记本身已经出错，都会把原因放进 Condition::error。
template <typename T, typename M, typename V>
Condition eq(const Table<T> &described, M T::*member, const V &value) {
    Condition condition;
    if (!(described.problem().empty())) {
        condition.error = described.problem();
        return condition;
    }
    const typename Table<T>::Column *column = described.find(member);
    if (!(column)) {
        condition.error = "字段没有登记到表上";
        return condition;
    }
    condition.column = column->name;
    M converted(value);
    condition.value = crud_detail::toValue(converted);
    return condition;
}

// 列出本次更新要赋值的字段。只收集成员指针，具体的新值在 updateRows 的 row 里取。
template <typename T, typename... Members>
Assign<T, Members...> assign(Members T::*... member) {
    Assign<T, Members...> result;
    result.members = std::tuple<Members T::*...>(member...);
    return result;
}

namespace crud_detail {

// 排序用：把成员指针换成已登记的列名。重复列直接失败。
template <typename T, typename M>
bool takeColumn(const Table<T> &described, M T::*member, std::vector<std::string> *names,
                std::string *error) {
    const typename Table<T>::Column *column = described.find(member);
    if (!(column)) {
        *error = "字段没有登记到表上";
        return false;
    }
    for (std::size_t i = 0; i < names->size(); ++i) {
        if ((*names)[i] == column->name) {
            *error = "列重复: " + column->name;
            return false;
        }
    }
    names->push_back(column->name);
    return true;
}

// 更新用：列名放进 SET，字段当前值放进绑定参数。同一列不能赋值两次。
template <typename T, typename M>
bool takeSet(const Table<T> &described, const T &row, M T::*member, std::vector<std::string> *names,
             std::vector<DbValue> *values, std::string *error) {
    const typename Table<T>::Column *column = described.find(member);
    if (!(column)) {
        *error = "字段没有登记到表上";
        return false;
    }
    for (std::size_t i = 0; i < names->size(); ++i) {
        if ((*names)[i] == column->name) {
            *error = "列重复: " + column->name;
            return false;
        }
    }
    names->push_back(column->name);
    values->push_back(column->toValue(row));
    return true;
}

// C++14 没有折叠表达式。用数组初始化把参数包逐个展开成函数调用。
// 某一列失败后 ok 变成 false，后面的列仍会看一遍，但调用方会丢掉已收集的名字。
template <typename T, typename Tuple, std::size_t... Index>
bool collectOrder(const Table<T> &described, const Tuple &members, std::index_sequence<Index...>,
                  std::vector<std::string> *names, std::string *error) {
    bool ok = true;
    int unused[] = {0, (ok = ok && takeColumn(described, std::get<Index>(members), names, error), 0)...};
    (void)unused;
    return ok;
}

// 和 collectOrder 一样展开参数包，同时取出每一列要写入的值。
template <typename T, typename Tuple, std::size_t... Index>
bool collectSets(const Table<T> &described, const T &row, const Tuple &members,
                 std::index_sequence<Index...>, std::vector<std::string> *names,
                 std::vector<DbValue> *values, std::string *error) {
    bool ok = true;
    int unused[] = {
        0, (ok = ok && takeSet(described, row, std::get<Index>(members), names, values, error), 0)...};
    (void)unused;
    return ok;
}

/**
 * @brief 执行前的公共检查：登记本身没出错，并且至少有一列。
 */
inline bool ready(const std::string &problem, std::size_t columnCount, std::string *error) {
    if (!(problem.empty())) {
        *error = problem;
        return false;
    }
    if (columnCount == 0) {
        *error = "还没有登记列";
        return false;
    }
    return true;
}

/**
 * @brief 把条件接到 SQL 后面。required 为 true 时空条件失败，用于更新和删除。
 * 查询可以不带 WHERE。NULL 值不追加问号，改成 IS NULL，避免和普通等值混用。
 */
inline bool appendWhere(const std::vector<Condition> &where, bool required, std::string *sql,
                        std::vector<DbValue> *params, std::string *error) {
    if (where.empty()) {
        if (!(required)) {
            return true;
        }
        *error = "必须带条件";
        return false;
    }
    *sql += " WHERE ";
    for (std::size_t i = 0; i < where.size(); ++i) {
        if (!(where[i].error.empty())) {
            *error = where[i].error;
            return false;
        }
        if (!(isIdentifier(where[i].column.c_str()))) {
            *error = "列名不合法";
            return false;
        }
        if (i != 0) {
            *sql += " AND ";
        }
        *sql += where[i].column;
        if (where[i].value.isNull()) {
            *sql += " IS NULL";
        } else {
            *sql += " = ?";
            params->push_back(where[i].value);
        }
    }
    return true;
}

// INSERT INTO 表 (列...) VALUES (?, ...)。列顺序就是 column() 的登记顺序。
template <typename T>
std::string insertSql(const Table<T> &described) {
    std::string sql = "INSERT INTO " + described.name() + " (";
    const std::vector<typename Table<T>::Column> &columns = described.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) {
            sql += ", ";
        }
        sql += columns[i].name;
    }
    sql += ") VALUES (";
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) {
            sql += ", ";
        }
        sql += "?";
    }
    sql += ")";
    return sql;
}

// 按登记顺序取出这一行各字段的绑定值，和 insertSql 里的问号一一对应。
template <typename T>
std::vector<DbValue> insertValues(const Table<T> &described, const T &row) {
    std::vector<DbValue> values;
    const std::vector<typename Table<T>::Column> &columns = described.columns();
    values.reserve(columns.size());
    for (std::size_t i = 0; i < columns.size(); ++i) {
        values.push_back(columns[i].toValue(row));
    }
    return values;
}

}  // namespace crud_detail

// 按给出的字段顺序生成 ORDER BY。字段必须已经 column() 过。
// 这里不写 ASC/DESC，需要倒序或表达式时改用 Database::query。
template <typename T, typename... Members>
OrderBy orderBy(const Table<T> &described, Members T::*... member) {
    OrderBy order;
    const std::tuple<Members T::*...> members{member...};
    if (!(crud_detail::collectOrder(described, members, std::index_sequence_for<Members...>(),
                                   &order.columns, &order.error))) {
        order.columns.clear();
    }
    return order;
}

// 插入一行。列没登记好时不会访问数据库。
template <typename T>
ExecResult insertRow(Database &db, const Table<T> &described, const T &row) {
    std::string error;
    if (!(crud_detail::ready(described.problem(), described.columns().size(), &error))) {
        return ExecResult::failed(error);
    }
    return db.execute(crud_detail::insertSql(described), crud_detail::insertValues(described, row));
}

// 同一条 INSERT 插入多行，放在一个事务里。中途失败会整批回滚。
// 空向量直接成功，不向数据库发语句。
template <typename T>
ExecResult insertRows(Database &db, const Table<T> &described, const std::vector<T> &rows) {
    std::string error;
    if (!(crud_detail::ready(described.problem(), described.columns().size(), &error))) {
        return ExecResult::failed(error);
    }
    if (rows.empty()) {
        return ExecResult::succeeded();
    }
    std::vector<std::vector<DbValue> > batch;
    batch.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        batch.push_back(crud_detail::insertValues(described, rows[i]));
    }
    return db.executeBatch(crud_detail::insertSql(described), batch);
}

// 按条件更新。row 里只有 sets 点到的字段会被写入，其它字段保持不动。
// where 不能空。匹配到的每一行都写成 row 里的同一组值。
template <typename T, typename... Members>
ExecResult updateRows(Database &db, const Table<T> &described, const T &row,
                      const Assign<T, Members...> &sets, const std::vector<Condition> &where) {
    std::string error;
    if (!(crud_detail::ready(described.problem(), described.columns().size(), &error))) {
        return ExecResult::failed(error);
    }
    std::vector<std::string> names;
    std::vector<DbValue> values;
    if (!(crud_detail::collectSets(described, row, sets.members, std::index_sequence_for<Members...>(),
                                  &names, &values, &error))) {
        return ExecResult::failed(error);
    }
    if (names.empty()) {
        return ExecResult::failed("更新没有指定列");
    }
    std::string sql = "UPDATE " + described.name() + " SET ";
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) {
            sql += ", ";
        }
        sql += names[i] + " = ?";
    }
    if (!(crud_detail::appendWhere(where, true, &sql, &values, &error))) {
        return ExecResult::failed(error);
    }
    return db.execute(sql, values);
}

// 按条件删除。where 不能空，所以不会生成不带 WHERE 的 DELETE。
template <typename T>
ExecResult deleteRows(Database &db, const Table<T> &described, const std::vector<Condition> &where) {
    std::string error;
    if (!(crud_detail::ready(described.problem(), described.columns().size(), &error))) {
        return ExecResult::failed(error);
    }
    std::string sql = "DELETE FROM " + described.name();
    std::vector<DbValue> values;
    if (!(crud_detail::appendWhere(where, true, &sql, &values, &error))) {
        return ExecResult::failed(error);
    }
    return db.execute(sql, values);
}

// 按登记的列查询，并填回结构体。where 默认不过滤，order 默认不排序。
// top 为 0 表示不限制行数；大于 0 时生成达梦的 SELECT TOP n，上限 1000000。
// 某一列转换失败时，整次查询失败，不返回半截结果。
template <typename T>
Rows<T> selectRows(Database &db, const Table<T> &described,
                   const std::vector<Condition> &where = std::vector<Condition>(),
                   const OrderBy &order = OrderBy(), int top = 0) {
    std::string error;
    if (!(crud_detail::ready(described.problem(), described.columns().size(), &error))) {
        return Rows<T>::failed(error);
    }
    if (!(order.error.empty())) {
        return Rows<T>::failed(order.error);
    }
    if ((top < 0) || (top > 1000000)) {
        return Rows<T>::failed("行数限制不合法");
    }
    std::string sql = "SELECT ";
    if (top > 0) {
        sql += "TOP " + std::to_string(top) + " ";
    }
    const std::vector<typename Table<T>::Column> &columns = described.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) {
            sql += ", ";
        }
        sql += columns[i].name;
    }
    sql += " FROM " + described.name();
    std::vector<DbValue> values;
    if (!(crud_detail::appendWhere(where, false, &sql, &values, &error))) {
        return Rows<T>::failed(error);
    }
    if (!(order.columns.empty())) {
        sql += " ORDER BY ";
        for (std::size_t i = 0; i < order.columns.size(); ++i) {
            if (!(crud_detail::isIdentifier(order.columns[i].c_str()))) {
                return Rows<T>::failed("列名不合法");
            }
            if (i != 0) {
                sql += ", ";
            }
            sql += order.columns[i];
        }
    }
    const QueryResult result = db.query(sql, values);
    if (!(result.ok())) {
        return Rows<T>::failed(result.error);
    }
    std::vector<T> records;
    records.reserve(result.rows.size());
    for (std::size_t r = 0; r < result.rows.size(); ++r) {
        if (result.rows[r].size() != columns.size()) {
            return Rows<T>::failed("查询结果列数不对");
        }
        T record = T();
        for (std::size_t c = 0; c < columns.size(); ++c) {
            std::string convertError;
            if (!(columns[c].fromValue(record, result.rows[r][c], &convertError))) {
                return Rows<T>::failed(columns[c].name + ": " + convertError);
            }
        }
        records.push_back(std::move(record));
    }
    return Rows<T>::succeeded(std::move(records));
}

}  // namespace simdb
