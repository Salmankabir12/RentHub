#include "MySqlConnection.hpp"
#include <openssl/evp.h>
#include <array>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_handle=SOCKET;
static const socket_handle BAD_SOCKET=INVALID_SOCKET;
static void closeSocket(socket_handle s){closesocket(s);}
#else
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using socket_handle=int;
static const socket_handle BAD_SOCKET=-1;
static void closeSocket(socket_handle s){::close(s);}
#endif

namespace db {
namespace crypto {
template<std::size_t Size>
std::array<std::uint8_t,Size> digest(const EVP_MD* type,const std::uint8_t* data,std::size_t size){
    std::array<std::uint8_t,Size> out{};
    unsigned length=0;
    if(EVP_Digest(data,size,out.data(),&length,type,nullptr)!=1||length!=Size)
        throw std::runtime_error("Could not hash the database password");
    return out;
}
std::array<std::uint8_t,20> sha1(const std::uint8_t* data,std::size_t size){return digest<20>(EVP_sha1(),data,size);}
std::array<std::uint8_t,32> sha256(const std::uint8_t* data,std::size_t size){return digest<32>(EVP_sha256(),data,size);}
} // namespace crypto
namespace {
constexpr std::uint32_t CLIENT_LONG_PASSWORD=1;
constexpr std::uint32_t CLIENT_LONG_FLAG=4;
constexpr std::uint32_t CLIENT_PROTOCOL_41=512;
constexpr std::uint32_t CLIENT_TRANSACTIONS=8192;
constexpr std::uint32_t CLIENT_SECURE_CONNECTION=32768;
constexpr std::uint32_t CLIENT_PLUGIN_AUTH=1u<<19;
constexpr std::uint8_t UTF8MB4_GENERAL_CI=45;

void startSockets(){
#ifdef _WIN32
    static std::once_flag once;
    std::call_once(once,[]{WSADATA data;if(WSAStartup(MAKEWORD(2,2),&data)!=0)throw DbError(0,"Windows sockets unavailable");});
#endif
}

std::uint64_t readLenenc(const std::vector<std::uint8_t>& p,std::size_t& pos){
    if(pos>=p.size()) throw DbError(0,"Malformed server packet");
    std::uint8_t first=p[pos++];
    auto take=[&](int n){if(pos+n>p.size())throw DbError(0,"Malformed server packet");std::uint64_t v=0;for(int i=0;i<n;++i)v|=std::uint64_t(p[pos+i])<<(8*i);pos+=n;return v;};
    if(first<0xFB) return first;
    if(first==0xFC) return take(2);
    if(first==0xFD) return take(3);
    if(first==0xFE) return take(8);
    throw DbError(0,"Unexpected NULL length");
}

std::string readLenencString(const std::vector<std::uint8_t>& p,std::size_t& pos){
    std::uint64_t n=readLenenc(p,pos);
    if(pos+n>p.size()) throw DbError(0,"Malformed server packet");
    std::string s(reinterpret_cast<const char*>(p.data()+pos),std::size_t(n));
    pos+=std::size_t(n);
    return s;
}

std::vector<std::uint8_t> nativePasswordToken(const std::string& password,const std::vector<std::uint8_t>& scramble){
    if(password.empty()) return {};
    auto stage1=crypto::sha1(reinterpret_cast<const std::uint8_t*>(password.data()),password.size());
    auto stage2=crypto::sha1(stage1.data(),stage1.size());
    std::vector<std::uint8_t> joined(scramble.begin(),scramble.end());
    joined.insert(joined.end(),stage2.begin(),stage2.end());
    auto mix=crypto::sha1(joined.data(),joined.size());
    std::vector<std::uint8_t> token(20);
    for(int i=0;i<20;++i) token[i]=stage1[i]^mix[i];
    return token;
}

std::vector<std::uint8_t> cachingSha2Token(const std::string& password,const std::vector<std::uint8_t>& scramble){
    if(password.empty()) return {};
    auto p1=crypto::sha256(reinterpret_cast<const std::uint8_t*>(password.data()),password.size());
    auto p2=crypto::sha256(p1.data(),p1.size());
    std::vector<std::uint8_t> joined(p2.begin(),p2.end());
    joined.insert(joined.end(),scramble.begin(),scramble.end());
    auto p3=crypto::sha256(joined.data(),joined.size());
    std::vector<std::uint8_t> token(32);
    for(int i=0;i<32;++i) token[i]=p1[i]^p3[i];
    return token;
}

std::vector<std::uint8_t> tokenFor(const std::string& plugin,const std::string& password,const std::vector<std::uint8_t>& scramble){
    if(plugin=="mysql_native_password") return nativePasswordToken(password,scramble);
    if(plugin=="caching_sha2_password") return cachingSha2Token(password,scramble);
    throw DbError(0,"MySQL account uses unsupported login plugin '"+plugin+"'. Use mysql_native_password (XAMPP default).");
}
} // namespace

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

MySqlConnection::MySqlConnection(const ConnectionConfig& config,bool selectDatabase){
    startSockets();
    connectSocket(config.host,config.port);
    try{
        authenticate(config);
        query("SET NAMES utf8mb4");
        query("SET SESSION sql_mode='STRICT_TRANS_TABLES,NO_ZERO_IN_DATE,NO_ZERO_DATE,ERROR_FOR_DIVISION_BY_ZERO'");
        query("SET SESSION time_zone='+00:00'");
        if(selectDatabase) query("USE `"+escape(config.database)+"`");
    }catch(...){
        closeSocket(static_cast<socket_handle>(sock));
        sock=-1;
        throw;
    }
}

MySqlConnection::~MySqlConnection(){
    if(sock!=-1){
        try{if(!isBroken){sequence=0;writePacket({0x01});}}catch(...){} // COM_QUIT
        closeSocket(static_cast<socket_handle>(sock));
    }
}

void MySqlConnection::connectSocket(const std::string& host,int port){
    addrinfo hints{};hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;
    addrinfo* list=nullptr;
    if(getaddrinfo(host.c_str(),std::to_string(port).c_str(),&hints,&list)!=0||!list)
        throw DbError(0,"Cannot resolve MySQL host "+host);
    socket_handle s=BAD_SOCKET;
    for(addrinfo* a=list;a;a=a->ai_next){
        s=::socket(a->ai_family,a->ai_socktype,a->ai_protocol);
        if(s==BAD_SOCKET) continue;
        if(::connect(s,a->ai_addr,static_cast<int>(a->ai_addrlen))==0) break;
        closeSocket(s);s=BAD_SOCKET;
    }
    freeaddrinfo(list);
    if(s==BAD_SOCKET) throw DbError(2003,"Cannot connect to MySQL at "+host+":"+std::to_string(port)+". Is MySQL running in the XAMPP Control Panel?");
    int one=1;
    setsockopt(s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&one),sizeof one);
#ifdef _WIN32
    DWORD timeout=30000;
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof timeout);
#else
    timeval timeout{30,0};
    setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
#endif
    sock=static_cast<std::intptr_t>(s);
}

void MySqlConnection::readExact(std::uint8_t* buffer,std::size_t size){
    std::size_t done=0;
    while(done<size){
        auto n=::recv(static_cast<socket_handle>(sock),reinterpret_cast<char*>(buffer+done),static_cast<int>(size-done),0);
        if(n<=0){isBroken=true;throw DbError(2013,"Lost connection to MySQL server");}
        done+=std::size_t(n);
    }
}

void MySqlConnection::writeAll(const std::uint8_t* buffer,std::size_t size){
    std::size_t done=0;
    while(done<size){
        auto n=::send(static_cast<socket_handle>(sock),reinterpret_cast<const char*>(buffer+done),static_cast<int>(size-done),0);
        if(n<=0){isBroken=true;throw DbError(2013,"Lost connection to MySQL server");}
        done+=std::size_t(n);
    }
}

std::vector<std::uint8_t> MySqlConnection::readPacket(){
    std::vector<std::uint8_t> payload;
    while(true){
        std::uint8_t header[4];
        readExact(header,4);
        std::size_t length=header[0]|(header[1]<<8)|(header[2]<<16);
        sequence=std::uint8_t(header[3]+1);
        std::size_t old=payload.size();
        payload.resize(old+length);
        if(length) readExact(payload.data()+old,length);
        if(length<0xFFFFFF) return payload;
    }
}

void MySqlConnection::writePacket(const std::vector<std::uint8_t>& payload){
    if(payload.size()>=0xFFFFFF) throw DbError(0,"Query too large");
    std::vector<std::uint8_t> packet(4+payload.size());
    packet[0]=std::uint8_t(payload.size());
    packet[1]=std::uint8_t(payload.size()>>8);
    packet[2]=std::uint8_t(payload.size()>>16);
    packet[3]=sequence++;
    std::memcpy(packet.data()+4,payload.data(),payload.size());
    writeAll(packet.data(),packet.size());
}

void MySqlConnection::throwServerError(const std::vector<std::uint8_t>& p){
    unsigned code=p.size()>=3?unsigned(p[1]|(p[2]<<8)):0;
    std::size_t pos=3;
    if(pos<p.size()&&p[pos]=='#') pos+=6;
    std::string message=pos<p.size()?std::string(p.begin()+long(pos),p.end()):"MySQL error";
    throw DbError(code,message);
}

void MySqlConnection::authenticate(const ConnectionConfig& config){
    sequence=0;
    auto hs=readPacket();
    if(hs.empty()) throw DbError(0,"Empty handshake");
    if(hs[0]==0xFF) throwServerError(hs);
    if(hs[0]!=10) throw DbError(0,"Unsupported MySQL protocol version");
    std::size_t pos=1;
    while(pos<hs.size()&&hs[pos]) ++pos; // server version
    pos+=1+4;                             // NUL + connection id
    if(pos+8>hs.size()) throw DbError(0,"Malformed handshake");
    std::vector<std::uint8_t> scramble(hs.begin()+long(pos),hs.begin()+long(pos+8));
    pos+=8+1;
    std::uint32_t caps=hs[pos]|(hs[pos+1]<<8);
    pos+=2;
    std::string plugin="mysql_native_password";
    if(pos<hs.size()){
        pos+=1+2;                                  // charset, status
        caps|=std::uint32_t(hs[pos]|(hs[pos+1]<<8))<<16;
        pos+=2;
        std::uint8_t authLength=hs[pos];
        pos+=1+10;
        if(caps&CLIENT_SECURE_CONNECTION){
            std::size_t part2=std::max<int>(13,int(authLength)-8);
            if(pos+part2>hs.size()) throw DbError(0,"Malformed handshake");
            scramble.insert(scramble.end(),hs.begin()+long(pos),hs.begin()+long(pos+part2-1));
            pos+=part2;
        }
        if((caps&CLIENT_PLUGIN_AUTH)&&pos<hs.size()){
            std::size_t end=pos;
            while(end<hs.size()&&hs[end]) ++end;
            plugin.assign(hs.begin()+long(pos),hs.begin()+long(end));
        }
    }
    if(plugin!="mysql_native_password"&&plugin!="caching_sha2_password") plugin="mysql_native_password";

    std::uint32_t clientCaps=(CLIENT_LONG_PASSWORD|CLIENT_LONG_FLAG|CLIENT_PROTOCOL_41|CLIENT_TRANSACTIONS|CLIENT_SECURE_CONNECTION|CLIENT_PLUGIN_AUTH)&(caps|CLIENT_LONG_PASSWORD);
    if(!(caps&CLIENT_PROTOCOL_41)) throw DbError(0,"MySQL server too old");
    std::vector<std::uint8_t> out;
    auto put32=[&](std::uint32_t v){for(int i=0;i<4;++i)out.push_back(std::uint8_t(v>>(8*i)));};
    put32(clientCaps);
    put32(16*1024*1024);
    out.push_back(UTF8MB4_GENERAL_CI);
    out.insert(out.end(),23,0);
    out.insert(out.end(),config.user.begin(),config.user.end());
    out.push_back(0);
    auto token=tokenFor(plugin,config.password,scramble);
    out.push_back(std::uint8_t(token.size()));
    out.insert(out.end(),token.begin(),token.end());
    if(clientCaps&CLIENT_PLUGIN_AUTH){out.insert(out.end(),plugin.begin(),plugin.end());out.push_back(0);}
    writePacket(out);

    while(true){
        auto reply=readPacket();
        if(reply.empty()) throw DbError(0,"Empty authentication reply");
        if(reply[0]==0x00) return;
        if(reply[0]==0xFF) throwServerError(reply);
        if(reply[0]==0xFE){ // auth switch request
            std::size_t p=1,end=1;
            while(end<reply.size()&&reply[end]) ++end;
            plugin.assign(reply.begin()+long(p),reply.begin()+long(end));
            std::vector<std::uint8_t> data(reply.begin()+long(std::min(end+1,reply.size())),reply.end());
            if(!data.empty()&&data.back()==0) data.pop_back();
            writePacket(tokenFor(plugin,config.password,data));
            continue;
        }
        if(reply[0]==0x01&&reply.size()>=2){ // caching_sha2_password
            if(reply[1]==0x03) continue;   // fast auth succeeded, OK packet follows
            throw DbError(0,"MySQL requested full caching_sha2 authentication. Use a mysql_native_password account (XAMPP default).");
        }
        throw DbError(0,"Unexpected authentication reply");
    }
}

Result MySqlConnection::query(const std::string& sql){
    if(isBroken) throw DbError(2013,"Connection is broken");
    sequence=0;
    std::vector<std::uint8_t> payload;payload.reserve(sql.size()+1);
    payload.push_back(0x03);
    payload.insert(payload.end(),sql.begin(),sql.end());
    writePacket(payload);

    Result result;
    auto first=readPacket();
    if(first.empty()){isBroken=true;throw DbError(0,"Empty reply");}
    if(first[0]==0xFF) throwServerError(first);
    if(first[0]==0x00){
        std::size_t pos=1;
        result.affectedRows=readLenenc(first,pos);
        result.insertId=readLenenc(first,pos);
        return result;
    }
    if(first[0]==0xFB){isBroken=true;throw DbError(0,"LOCAL INFILE not supported");}
    try{
        std::size_t pos=0;
        auto columns=std::size_t(readLenenc(first,pos));
        auto index=std::make_shared<std::map<std::string,std::size_t>>();
        for(std::size_t i=0;i<columns;++i){
            auto def=readPacket();
            std::size_t p=0;
            for(int skip=0;skip<4;++skip) readLenencString(def,p); // catalog, schema, table, org_table
            std::string name=readLenencString(def,p);
            result.columns.push_back(name);
            index->emplace(name,i);
        }
        auto eof=readPacket();
        if(eof.empty()||eof[0]!=0xFE) throw DbError(0,"Expected EOF packet");
        while(true){
            auto row=readPacket();
            if(!row.empty()&&row[0]==0xFE&&row.size()<9) break;
            if(!row.empty()&&row[0]==0xFF) throwServerError(row);
            std::vector<Cell> cells;cells.reserve(columns);
            std::size_t p=0;
            for(std::size_t i=0;i<columns;++i){
                if(p<row.size()&&row[p]==0xFB){++p;cells.emplace_back(std::nullopt);}
                else cells.emplace_back(readLenencString(row,p));
            }
            result.rows.emplace_back(index,std::move(cells));
        }
    }catch(const DbError& e){
        if(e.code==0) isBroken=true;
        throw;
    }
    return result;
}

} // namespace db
