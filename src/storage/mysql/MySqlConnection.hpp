#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

// Minimal MySQL / MariaDB client that speaks the client/server protocol directly
// over TCP, so the project needs no extra driver: XAMPP's MySQL (MariaDB) is enough.
// Supports mysql_native_password (XAMPP default) and the caching_sha2_password fast path.
namespace db {

struct ConnectionConfig {
    std::string host="127.0.0.1";
    int port=3306;
    std::string user="root";
    std::string password;
    std::string database="renthub";
};

class DbError: public std::runtime_error {
public:
    unsigned code;
    DbError(unsigned c,const std::string& message):std::runtime_error(message),code(c){}
};

using Cell=std::optional<std::string>;

class Row {
    std::shared_ptr<const std::map<std::string,std::size_t>> index;
    std::vector<Cell> cells;
    const Cell& cell(const std::string& column) const;
public:
    Row(std::shared_ptr<const std::map<std::string,std::size_t>> i,std::vector<Cell> c):index(std::move(i)),cells(std::move(c)){}
    bool isNull(const std::string& column) const {return !cell(column).has_value();}
    std::string str(const std::string& column) const {const auto& c=cell(column);return c?*c:std::string();}
    std::optional<std::string> opt(const std::string& column) const {return cell(column);}
    std::int64_t i64(const std::string& column) const;
    std::optional<std::int64_t> optI64(const std::string& column) const;
    bool flag(const std::string& column) const {return i64(column)!=0;}
};

struct Result {
    std::vector<std::string> columns;
    std::vector<Row> rows;
    std::uint64_t affectedRows=0;
    std::uint64_t insertId=0;
    bool empty() const {return rows.empty();}
    const Row& first() const {if(rows.empty())throw std::runtime_error("No rows");return rows.front();}
};

// A value bound to a '?' placeholder. Strings are escaped and quoted.
class Param {
public:
    enum class Kind {Null,Int,Text};
    Param(std::nullptr_t):kind(Kind::Null){}
    Param(bool v):kind(Kind::Int),number(v?1:0){}
    template<class T,std::enable_if_t<std::is_integral_v<T>&&!std::is_same_v<T,bool>,int> =0>
    Param(T v):kind(Kind::Int),number(static_cast<std::int64_t>(v)){}
    Param(const char* v):kind(Kind::Text),text(v){}
    Param(std::string v):kind(Kind::Text),text(std::move(v)){}
    Param(const std::optional<std::string>& v):kind(v?Kind::Text:Kind::Null),text(v.value_or("")){}
    Param(const std::optional<std::int64_t>& v):kind(v?Kind::Int:Kind::Null),number(v.value_or(0)){}
    std::string sql() const;
private:
    Kind kind;
    std::int64_t number=0;
    std::string text;
};

std::string escape(const std::string& text);
std::string bind(const std::string& sql,const std::vector<Param>& params);

class MySqlConnection {
public:
    explicit MySqlConnection(const ConnectionConfig& config,bool selectDatabase=true);
    ~MySqlConnection();
    MySqlConnection(const MySqlConnection&)=delete;
    MySqlConnection& operator=(const MySqlConnection&)=delete;

    Result query(const std::string& sql);
    Result query(const std::string& sql,const std::vector<Param>& params){return query(bind(sql,params));}
    bool broken() const {return isBroken;}

private:
    std::intptr_t sock=-1;
    std::uint8_t sequence=0;
    bool isBroken=false;

    void connectSocket(const std::string& host,int port);
    void readExact(std::uint8_t* buffer,std::size_t size);
    void writeAll(const std::uint8_t* buffer,std::size_t size);
    std::vector<std::uint8_t> readPacket();
    void writePacket(const std::vector<std::uint8_t>& payload);
    void authenticate(const ConnectionConfig& config);
    [[noreturn]] void throwServerError(const std::vector<std::uint8_t>& packet);
};

} // namespace db
