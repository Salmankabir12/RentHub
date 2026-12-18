#include "MySqlConnection.hpp"
#include <mysql.h>
#include <cstdlib>

namespace db {
const Cell& Row::cell(const std::string& column) const {
    auto it=index->find(column);
    if(it==index->end()) throw std::out_of_range("Unknown column: "+column);
    return cells.at(it->second);
}

std::int64_t Row::i64(const std::string& column) const {
    const auto& c=cell(column);
    if(!c||c->empty()) return 0;
    return std::stoll(*c);
}

std::optional<std::int64_t> Row::optI64(const std::string& column) const {
    const auto& c=cell(column);
    if(!c) return std::nullopt;
    return std::stoll(*c);
}

std::string escape(const std::string& text){
    std::string out;out.reserve(text.size()+8);
    for(char c:text){
        switch(c){
            case '\0': out+="\\0";break;
            case '\n': out+="\\n";break;
            case '\r': out+="\\r";break;
            case '\\': out+="\\\\";break;
            case '\'': out+="\\'";break;
            case '"': out+="\\\"";break;
            case '\x1a': out+="\\Z";break;
            default: out+=c;
        }
    }
    return out;
}

std::string Param::sql() const {
    switch(kind){
        case Kind::Null: return "NULL";
        case Kind::Int: return std::to_string(number);
        case Kind::Text: return "'"+escape(text)+"'";
    }
    return "NULL";
}

std::string bind(const std::string& sql,const std::vector<Param>& params){
    std::string out;out.reserve(sql.size()+params.size()*8);
    std::size_t next=0;
    for(char c:sql){
        if(c=='?'){
            if(next>=params.size()) throw std::invalid_argument("Too few SQL parameters");
            out+=params[next++].sql();
        }else out+=c;
    }
    if(next!=params.size()) throw std::invalid_argument("Too many SQL parameters");
    return out;
}

struct MySqlConnection::Connection {
    MYSQL* handle = mysql_init(nullptr);
    ~Connection() { if (handle) mysql_close(handle); }
};

MySqlConnection::~MySqlConnection() = default;

void MySqlConnection::fail() {
    MYSQL* m = connection->handle;
    const auto code = mysql_errno(m);
    if (code == 2006 || code == 2013) isBroken = true;
    // Keep server messages, queries and connection details out of HTTP responses and logs.
    throw DbError(code, "Database operation failed (MySQL " + std::to_string(code) + ")");
}

MySqlConnection::MySqlConnection(const ConnectionConfig& config, bool selectDatabase)
    : connection(std::make_unique<Connection>()) {
    auto* m = connection->handle;
    if (!m) throw DbError(0, "MySQL initialization failed");
    unsigned timeout = 12;
    const char* ca = std::getenv("RENTHUB_CA_FILE");
    if (!ca || !*ca) ca = "/etc/ssl/certs/ca-certificates.crt";
    unsigned mode = SSL_MODE_VERIFY_IDENTITY;
    if (mysql_options(m, MYSQL_OPT_SSL_MODE, &mode) ||
        mysql_options(m, MYSQL_OPT_SSL_CA, ca) ||
        mysql_options(m, MYSQL_OPT_CONNECT_TIMEOUT, &timeout) ||
        mysql_options(m, MYSQL_OPT_READ_TIMEOUT, &timeout) ||
        mysql_options(m, MYSQL_OPT_WRITE_TIMEOUT, &timeout) ||
        mysql_options(m, MYSQL_SET_CHARSET_NAME, "utf8mb4"))
        fail();
    if (!mysql_real_connect(m, config.host.c_str(), config.user.c_str(), config.password.c_str(),
           selectDatabase ? config.database.c_str() : nullptr, config.port, nullptr, 0))
        fail();
    query("SET SESSION sql_mode='STRICT_TRANS_TABLES,NO_ZERO_IN_DATE,NO_ZERO_DATE,ERROR_FOR_DIVISION_BY_ZERO'");
    query("SET SESSION time_zone='+00:00'");
}

Result MySqlConnection::query(const std::string& sql) {
    auto* m = connection->handle;
    if (mysql_real_query(m, sql.data(), sql.size())) fail();
    Result result;
    std::unique_ptr<MYSQL_RES, decltype(&mysql_free_result)> rows(mysql_store_result(m), mysql_free_result);
    if (!rows) {
        if (mysql_field_count(m)) fail();
        result.affectedRows = mysql_affected_rows(m);
        result.insertId = mysql_insert_id(m);
        return result;
    }
    auto index = std::make_shared<std::map<std::string, std::size_t>>();
    while (const auto* field = mysql_fetch_field(rows.get())) {
        index->emplace(field->name, result.columns.size());
        result.columns.emplace_back(field->name);
    }
    while (const auto row = mysql_fetch_row(rows.get())) {
        const auto* lengths = mysql_fetch_lengths(rows.get());
        if (!lengths) fail();
        std::vector<Cell> cells;
        for (size_t i=0; i<result.columns.size(); ++i) {
            if (row[i]) cells.emplace_back(std::string(row[i], lengths[i]));
            else cells.emplace_back(std::nullopt);
        }
        result.rows.emplace_back(index, std::move(cells));
    }
    if (mysql_errno(m)) fail();
    return result;
}
} // namespace db
