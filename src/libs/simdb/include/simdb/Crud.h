#pragma once

// 按结构体字段做增删改查。表名和列名在登记时写一次，调用时不写 SQL。
// 建表、联表、范围和模糊条件仍然用 Database::execute / query。
// 删除和更新必须带条件，避免一次清空整张表。
// 表名和列名只能是字母、数字和下划线，并且不能以数字开头。
// 未加引号建出来的达梦列名用大写，例如 "ID"。可空字段用 Nullable<T>。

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

inline bool isIdentifier(const char *text) {
    if (!text || !text[0]) return false;
    std::size_t length = 0;
    for (const char *cursor = text; *cursor; ++cursor, ++length) {
        const unsigned char ch = static_cast<unsigned char>(*cursor);
        const bool letter = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_';
        const bool digit = ch >= '0' && ch <= '9';
        if (length == 0 ? !letter : !(letter || digit)) return false;
        if (length >= 64) return false;
    }
    return true;
}

inline std::string trim(const std::string &text) {
    std::size_t begin = 0;
    while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
    std::size_t end = text.size();
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
    return text.substr(begin, end - begin);
}

inline bool parseInteger(const std::string &text, long long *out, std::string *error) {
    const std::string trimmed = trim(text);
    if (trimmed.empty()) {
        *error = "值是空的";
        return false;
    }
    errno = 0;
    char *end = 0;
    const long long number = std::strtoll(trimmed.c_str(), &end, 10);
    if (end == trimmed.c_str() || *end != '\0' || errno == ERANGE) {
        *error = "不是整数";
        return false;
    }
    *out = number;
    return true;
}

inline bool parseDouble(const std::string &text, double *out, std::string *error) {
    const std::string trimmed = trim(text);
    if (trimmed.empty()) {
        *error = "值是空的";
        return false;
    }
    errno = 0;
    char *end = 0;
    const double number = std::strtod(trimmed.c_str(), &end);
    if (end == trimmed.c_str() || *end != '\0' || errno == ERANGE) {
        *error = "不是小数";
        return false;
    }
    *out = number;
    return true;
}

template <typename T, typename M>
std::string memberKey(M T::*member) {
    unsigned char raw[sizeof(member)] = {};
    std::memcpy(raw, &member, sizeof(member));
    return std::string(reinterpret_cast<const char *>(raw), sizeof(member));
}

}  // namespace crud_detail

// 数据库里的 NULL。isNull 为 true 时 value 没有意义。
template <typename T>
struct Nullable {
    bool isNull;
    T value;
    Nullable() : isNull(true), value() {}
    explicit Nullable(const T &filled) : isNull(false), value(filled) {}
};

namespace crud_detail {

inline DbValue toValue(bool value) { return DbValue(value); }
inline DbValue toValue(int value) { return DbValue(value); }
inline DbValue toValue(std::int64_t value) { return DbValue(value); }
inline DbValue toValue(double value) { return DbValue(value); }
inline DbValue toValue(const std::string &value) { return DbValue(value); }

template <typename Enum>
typename std::enable_if<std::is_enum<Enum>::value, DbValue>::type toValue(Enum value) {
    return DbValue(static_cast<std::int64_t>(value));
}

template <typename T>
DbValue toValue(const Nullable<T> &value) {
    if (value.isNull) return DbValue();
    return toValue(value.value);
}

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
    if (!parseInteger(cell.asString(), &number, error)) return false;
    if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) {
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
    if (!parseInteger(cell.asString(), &number, error)) return false;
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

inline bool fromValue(const DbValue &cell, bool *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    const std::string text = trim(cell.asString());
    if (text == "1" || text == "true" || text == "TRUE" || text == "True") {
        *out = true;
        return true;
    }
    if (text == "0" || text == "false" || text == "FALSE" || text == "False") {
        *out = false;
        return true;
    }
    *error = "不是布尔值";
    return false;
}

template <typename Enum>
typename std::enable_if<std::is_enum<Enum>::value, bool>::type
fromValue(const DbValue &cell, Enum *out, std::string *error) {
    if (cell.isNull()) {
        *error = "不能是 NULL";
        return false;
    }
    long long number = 0;
    if (!parseInteger(cell.asString(), &number, error)) return false;
    *out = static_cast<Enum>(number);
    return true;
}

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

// 一个查询条件。用 eq 生成，不要自己拼列名。
struct Condition {
    std::string column;
    DbValue value;
    std::string error;
};

// 排序。用 orderBy 生成。error 非空表示某个字段没有登记。
struct OrderBy {
    std::vector<std::string> columns;
    std::string error;
};

// selectRows 的结果。records 里是填好的结构体。
template <typename T>
struct Rows {
    bool success = false;
    std::string error;
    std::vector<T> records;

    bool ok() const { return success; }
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

// 要更新的字段。用 assign(&Type::field, ...) 生成。
template <typename T, typename... Members>
struct Assign {
    std::tuple<Members T::*...> members;
};

template <typename T>
class Table {
public:
    struct Column {
        std::string name;
        std::string memberKey;
        std::function<DbValue(const T &)> toValue;
        std::function<bool(T &, const DbValue &, std::string *)> fromValue;
    };

    explicit Table(const char *tableName) : name_(tableName ? tableName : "") {
        if (!crud_detail::isIdentifier(tableName)) error_ = "表名不合法";
    }

    template <typename M>
    Table &column(const char *columnName, M T::*member) {
        if (!error_.empty()) return *this;
        if (!crud_detail::isIdentifier(columnName)) {
            error_ = std::string("列名不合法: ") + (columnName ? columnName : "");
            return *this;
        }
        if (columns_.size() >= 64) {
            error_ = "列太多";
            return *this;
        }
        const std::string key = crud_detail::memberKey(member);
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            if (columns_[i].name == columnName || columns_[i].memberKey == key) {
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

    const std::string &name() const { return name_; }
    const std::string &problem() const { return error_; }
    const std::vector<Column> &columns() const { return columns_; }

    template <typename M>
    const Column *find(M T::*member) const {
        const std::string key = crud_detail::memberKey(member);
        for (std::size_t i = 0; i < columns_.size(); ++i) {
            if (columns_[i].memberKey == key) return &columns_[i];
        }
        return 0;
    }

private:
    std::string name_;
    std::string error_;
    std::vector<Column> columns_;
};

template <typename T>
Table<T> table(const char *tableName) {
    return Table<T>(tableName);
}

template <typename T, typename M, typename V>
Condition eq(const Table<T> &described, M T::*member, const V &value) {
    Condition condition;
    if (!described.problem().empty()) {
        condition.error = described.problem();
        return condition;
    }
    const typename Table<T>::Column *column = described.find(member);
    if (!column) {
        condition.error = "字段没有登记到表上";
        return condition;
    }
    condition.column = column->name;
    M converted(value);
    condition.value = crud_detail::toValue(converted);
    return condition;
}

template <typename T, typename... Members>
Assign<T, Members...> assign(Members T::*... member) {
    Assign<T, Members...> result;
    result.members = std::tuple<Members T::*...>(member...);
    return result;
}

namespace crud_detail {

template <typename T, typename M>
bool takeColumn(const Table<T> &described, M T::*member, std::vector<std::string> *names,
                std::string *error) {
    const typename Table<T>::Column *column = described.find(member);
    if (!column) {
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

template <typename T, typename M>
bool takeSet(const Table<T> &described, const T &row, M T::*member, std::vector<std::string> *names,
             std::vector<DbValue> *values, std::string *error) {
    const typename Table<T>::Column *column = described.find(member);
    if (!column) {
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

template <typename T, typename Tuple, std::size_t... Index>
bool collectOrder(const Table<T> &described, const Tuple &members, std::index_sequence<Index...>,
                  std::vector<std::string> *names, std::string *error) {
    bool ok = true;
    int unused[] = {0, (ok = ok && takeColumn(described, std::get<Index>(members), names, error), 0)...};
    (void)unused;
    return ok;
}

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

inline bool ready(const std::string &problem, std::size_t columnCount, std::string *error) {
    if (!problem.empty()) {
        *error = problem;
        return false;
    }
    if (columnCount == 0) {
        *error = "还没有登记列";
        return false;
    }
    return true;
}

inline bool appendWhere(const std::vector<Condition> &where, bool required, std::string *sql,
                        std::vector<DbValue> *params, std::string *error) {
    if (where.empty()) {
        if (!required) return true;
        *error = "必须带条件";
        return false;
    }
    *sql += " WHERE ";
    for (std::size_t i = 0; i < where.size(); ++i) {
        if (!where[i].error.empty()) {
            *error = where[i].error;
            return false;
        }
        if (!isIdentifier(where[i].column.c_str())) {
            *error = "列名不合法";
            return false;
        }
        if (i != 0) *sql += " AND ";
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

template <typename T>
std::string insertSql(const Table<T> &described) {
    std::string sql = "INSERT INTO " + described.name() + " (";
    const std::vector<typename Table<T>::Column> &columns = described.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) sql += ", ";
        sql += columns[i].name;
    }
    sql += ") VALUES (";
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) sql += ", ";
        sql += "?";
    }
    sql += ")";
    return sql;
}

template <typename T>
std::vector<DbValue> insertValues(const Table<T> &described, const T &row) {
    std::vector<DbValue> values;
    const std::vector<typename Table<T>::Column> &columns = described.columns();
    values.reserve(columns.size());
    for (std::size_t i = 0; i < columns.size(); ++i) values.push_back(columns[i].toValue(row));
    return values;
}

}  // namespace crud_detail

template <typename T, typename... Members>
OrderBy orderBy(const Table<T> &described, Members T::*... member) {
    OrderBy order;
    const std::tuple<Members T::*...> members{member...};
    if (!crud_detail::collectOrder(described, members, std::index_sequence_for<Members...>(),
                                   &order.columns, &order.error)) {
        order.columns.clear();
    }
    return order;
}

template <typename T>
ExecResult insertRow(Database &db, const Table<T> &described, const T &row) {
    std::string error;
    if (!crud_detail::ready(described.problem(), described.columns().size(), &error))
        return ExecResult::failed(error);
    return db.execute(crud_detail::insertSql(described), crud_detail::insertValues(described, row));
}

template <typename T>
ExecResult insertRows(Database &db, const Table<T> &described, const std::vector<T> &rows) {
    std::string error;
    if (!crud_detail::ready(described.problem(), described.columns().size(), &error))
        return ExecResult::failed(error);
    if (rows.empty()) return ExecResult::succeeded();
    std::vector<std::vector<DbValue> > batch;
    batch.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i)
        batch.push_back(crud_detail::insertValues(described, rows[i]));
    return db.executeBatch(crud_detail::insertSql(described), batch);
}

template <typename T, typename... Members>
ExecResult updateRows(Database &db, const Table<T> &described, const T &row,
                      const Assign<T, Members...> &sets, const std::vector<Condition> &where) {
    std::string error;
    if (!crud_detail::ready(described.problem(), described.columns().size(), &error))
        return ExecResult::failed(error);
    std::vector<std::string> names;
    std::vector<DbValue> values;
    if (!crud_detail::collectSets(described, row, sets.members, std::index_sequence_for<Members...>(),
                                  &names, &values, &error)) {
        return ExecResult::failed(error);
    }
    if (names.empty()) return ExecResult::failed("更新没有指定列");
    std::string sql = "UPDATE " + described.name() + " SET ";
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) sql += ", ";
        sql += names[i] + " = ?";
    }
    if (!crud_detail::appendWhere(where, true, &sql, &values, &error)) return ExecResult::failed(error);
    return db.execute(sql, values);
}

template <typename T>
ExecResult deleteRows(Database &db, const Table<T> &described, const std::vector<Condition> &where) {
    std::string error;
    if (!crud_detail::ready(described.problem(), described.columns().size(), &error))
        return ExecResult::failed(error);
    std::string sql = "DELETE FROM " + described.name();
    std::vector<DbValue> values;
    if (!crud_detail::appendWhere(where, true, &sql, &values, &error)) return ExecResult::failed(error);
    return db.execute(sql, values);
}

template <typename T>
Rows<T> selectRows(Database &db, const Table<T> &described,
                   const std::vector<Condition> &where = std::vector<Condition>(),
                   const OrderBy &order = OrderBy(), int top = 0) {
    std::string error;
    if (!crud_detail::ready(described.problem(), described.columns().size(), &error))
        return Rows<T>::failed(error);
    if (!order.error.empty()) return Rows<T>::failed(order.error);
    if (top < 0 || top > 1000000) return Rows<T>::failed("行数限制不合法");
    std::string sql = "SELECT ";
    if (top > 0) sql += "TOP " + std::to_string(top) + " ";
    const std::vector<typename Table<T>::Column> &columns = described.columns();
    for (std::size_t i = 0; i < columns.size(); ++i) {
        if (i != 0) sql += ", ";
        sql += columns[i].name;
    }
    sql += " FROM " + described.name();
    std::vector<DbValue> values;
    if (!crud_detail::appendWhere(where, false, &sql, &values, &error)) return Rows<T>::failed(error);
    if (!order.columns.empty()) {
        sql += " ORDER BY ";
        for (std::size_t i = 0; i < order.columns.size(); ++i) {
            if (!crud_detail::isIdentifier(order.columns[i].c_str()))
                return Rows<T>::failed("列名不合法");
            if (i != 0) sql += ", ";
            sql += order.columns[i];
        }
    }
    const QueryResult result = db.query(sql, values);
    if (!result.ok()) return Rows<T>::failed(result.error);
    std::vector<T> records;
    records.reserve(result.rows.size());
    for (std::size_t r = 0; r < result.rows.size(); ++r) {
        if (result.rows[r].size() != columns.size()) return Rows<T>::failed("查询结果列数不对");
        T record = T();
        for (std::size_t c = 0; c < columns.size(); ++c) {
            std::string convertError;
            if (!columns[c].fromValue(record, result.rows[r][c], &convertError))
                return Rows<T>::failed(columns[c].name + ": " + convertError);
        }
        records.push_back(std::move(record));
    }
    return Rows<T>::succeeded(std::move(records));
}

}  // namespace simdb
