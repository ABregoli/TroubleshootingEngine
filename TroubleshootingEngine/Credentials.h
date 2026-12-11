#pragma once
// Credentials.h - archivio di utenti, password e registro accessi.
//
// Archivi possibili (scelti dall'addestratore in Impostazioni > Credenziali e accessi):
//   - locale : tabelle users e access_log del database del programma (comportamento originale)
//   - sqlite : un file SQLite esterno (es. su un percorso di rete), tabelle <prefisso>users/<prefisso>access_log
//   - odbc   : qualsiasi database con driver ODBC (SQL Server, MySQL/MariaDB, PostgreSQL, Access, ...)
//   - server : in modalita' client, l'archivio del server (RemoteCredentialBackend in Sync.h)
//
// CredentialService aggiunge il funzionamento offline: se l'archivio non risponde, l'accesso usa una
// cache locale (tabella cached_users) degli account che hanno gia' fatto accesso su questo PC, e gli
// eventi di accesso restano in coda nella tabella access_log locale finche' l'archivio torna raggiungibile.

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <ctime>
#include <cstdio>
#include <cctype>
#include <algorithm>

#include <sqlite3.h>

#include "SqlObj.h"
#include "Auth.h"
#include "Crypto.h"
#include "Settings.h"

#ifdef _WIN32
#ifndef TE_NO_ODBC
#define TE_HAVE_ODBC 1
#endif
#endif

#ifdef TE_HAVE_ODBC
#include <sql.h>
#include <sqlext.h>
#ifdef _MSC_VER
#pragma comment(lib, "odbc32.lib")
#endif
#endif

/// ora locale nel formato usato dal database: AAAA-MM-GG hh:mm:ss
inline std::string nowLocalText()
{
    time_t t = std::time(nullptr);
    tm local;
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &local);
    return buf;
}

inline std::string lowerText(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// hash fittizio: la verifica viene eseguita anche per utenti inesistenti (stesso tempo di risposta)
inline const char* DUMMY_PASSWORD_HASH =
    "pbkdf2_sha256$60000$00000000000000000000000000000000$0000000000000000000000000000000000000000000000000000000000000000";

/********************************************************
**************** ACCESSO GENERICO A SQL ******************
*********************************************************/

struct SqlValue
{
    enum Kind { Null, Int, Text } kind = Null;
    long long i = 0;
    std::string s;

    static SqlValue null() { return SqlValue(); }
    static SqlValue integer(long long v) { SqlValue x; x.kind = Int; x.i = v; return x; }
    static SqlValue text(const std::string& v) { SqlValue x; x.kind = Text; x.s = v; return x; }
    static SqlValue textOrNull(const std::string& v) { return v.empty() ? null() : text(v); }
};

typedef std::vector<std::string> SqlRow;       // valori letti come testo ("" per NULL)

/// connessione minima: esegue un'istruzione con parametri e, se richiesto, restituisce le righe
class SqlConn
{
public:
    virtual ~SqlConn() {}
    virtual bool open(std::string& error) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual bool exec(const std::string& sql, const std::vector<SqlValue>& params,
                      std::vector<SqlRow>* rows, std::string& error) = 0;
    /// famiglia del database: sqlite, sqlserver, mysql, postgresql, access, altro
    virtual std::string dbms() const = 0;
};

class SqliteConn : public SqlConn
{
public:
    explicit SqliteConn(const std::string& path) : m_path(path) {}
    ~SqliteConn() { close(); }

    bool open(std::string& error) override
    {
        close();
        if (sqlite3_open_v2(m_path.c_str(), &m_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
            error = std::string("impossibile aprire ") + m_path + ": " + (m_db ? sqlite3_errmsg(m_db) : "?");
            close();
            return false;
        }
        sqlite3_busy_timeout(m_db, 5000);
        return true;
    }

    void close() override
    {
        if (m_db) sqlite3_close(m_db);
        m_db = nullptr;
    }

    bool isOpen() const override { return m_db != nullptr; }
    std::string dbms() const override { return "sqlite"; }

    bool exec(const std::string& sql, const std::vector<SqlValue>& params, std::vector<SqlRow>* rows,
              std::string& error) override
    {
        if (!m_db) { error = "database non aperto"; return false; }
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(m_db);
            sqlite3_finalize(stmt);
            return false;
        }
        for (size_t i = 0; i < params.size(); i++) {
            int idx = static_cast<int>(i + 1);
            const SqlValue& p = params[i];
            if (p.kind == SqlValue::Int) sqlite3_bind_int64(stmt, idx, p.i);
            else if (p.kind == SqlValue::Text) sqlite3_bind_text(stmt, idx, p.s.c_str(), -1, SQLITE_TRANSIENT);
            else sqlite3_bind_null(stmt, idx);
        }
        int rc;
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            if (!rows) continue;
            SqlRow row;
            int n = sqlite3_column_count(stmt);
            for (int c = 0; c < n; c++) {
                const unsigned char* t = sqlite3_column_text(stmt, c);
                row.push_back(t ? reinterpret_cast<const char*>(t) : "");
            }
            rows->push_back(row);
        }
        bool ok = rc == SQLITE_DONE;
        if (!ok) error = sqlite3_errmsg(m_db);
        sqlite3_finalize(stmt);
        return ok;
    }

private:
    std::string m_path;
    sqlite3* m_db = nullptr;
};

#ifdef TE_HAVE_ODBC

/// conversioni UTF-8 <-> UTF-16 (SQLWCHAR e' a 16 bit sia su Windows sia con unixODBC)
inline std::vector<SQLWCHAR> utf8ToWide(const std::string& s)
{
    std::vector<SQLWCHAR> out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp;
        int len;
        if (c < 0x80) { cp = c; len = 1; }
        else if ((c >> 5) == 6 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); len = 2; }
        else if ((c >> 4) == 14 && i + 2 < s.size()) { cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); len = 3; }
        else if ((c >> 3) == 30 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F); len = 4;
        }
        else { cp = '?'; len = 1; }
        i += len;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(SQLWCHAR(0xD800 + (cp >> 10)));
            out.push_back(SQLWCHAR(0xDC00 + (cp & 0x3FF)));
        }
        else out.push_back(SQLWCHAR(cp));
    }
    return out;
}

inline std::string wideToUtf8(const SQLWCHAR* w, size_t n)
{
    std::string out;
    for (size_t i = 0; i < n; i++) {
        uint32_t cp = w[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < n && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (w[i + 1] - 0xDC00);
            i++;
        }
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
        }
        else {
            out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

/// valore per la stringa di connessione: tra graffe se contiene caratteri speciali
inline std::string odbcQuote(const std::string& v)
{
    if (v.find_first_of(";{}= ") == std::string::npos) return v;
    std::string out = "{";
    for (char c : v) { out += c; if (c == '}') out += '}'; }
    return out + "}";
}

class OdbcConn : public SqlConn
{
public:
    OdbcConn(const std::string& connection, const std::string& user, const std::string& password)
        : m_connection(connection), m_user(user), m_password(password) {}
    ~OdbcConn() { close(); }

    bool open(std::string& error) override
    {
        close();
        if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &m_env))) { error = "ODBC non disponibile"; return false; }
        SQLSetEnvAttr(m_env, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
        if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, m_env, &m_dbc))) { error = "ODBC: allocazione non riuscita"; close(); return false; }
        SQLSetConnectAttr(m_dbc, SQL_ATTR_LOGIN_TIMEOUT, (SQLPOINTER)(intptr_t)5, 0);
        SQLSetConnectAttr(m_dbc, SQL_ATTR_CONNECTION_TIMEOUT, (SQLPOINTER)(intptr_t)10, 0);

        std::string conn = m_connection;
        while (!conn.empty() && (conn.back() == ';' || conn.back() == ' ')) conn.pop_back();
        if (!m_user.empty()) conn += ";UID=" + odbcQuote(m_user);
        if (!m_password.empty()) conn += ";PWD=" + odbcQuote(m_password);

        std::vector<SQLWCHAR> wconn = utf8ToWide(conn);
        wconn.push_back(0);
        SQLRETURN rc = SQLDriverConnectW(m_dbc, nullptr, wconn.data(), SQL_NTS, nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT);
        if (!SQL_SUCCEEDED(rc)) {
            error = "connessione ODBC non riuscita: " + diag(SQL_HANDLE_DBC, m_dbc);
            close();
            return false;
        }
        m_connected = true;

        SQLCHAR name[256] = "";
        SQLSMALLINT len = 0;
        SQLGetInfo(m_dbc, SQL_DBMS_NAME, name, sizeof(name), &len);
        std::string n = lowerText(reinterpret_cast<char*>(name));
        if (n.find("sql server") != std::string::npos) m_dbms = "sqlserver";
        else if (n.find("mysql") != std::string::npos || n.find("mariadb") != std::string::npos) m_dbms = "mysql";
        else if (n.find("postgres") != std::string::npos) m_dbms = "postgresql";
        else if (n.find("sqlite") != std::string::npos) m_dbms = "sqlite";
        else if (n.find("access") != std::string::npos) m_dbms = "access";
        else m_dbms = "altro";
        return true;
    }

    void close() override
    {
        if (m_dbc) {
            if (m_connected) SQLDisconnect(m_dbc);
            SQLFreeHandle(SQL_HANDLE_DBC, m_dbc);
        }
        if (m_env) SQLFreeHandle(SQL_HANDLE_ENV, m_env);
        m_dbc = nullptr;
        m_env = nullptr;
        m_connected = false;
    }

    bool isOpen() const override { return m_connected; }
    std::string dbms() const override { return m_dbms; }

    bool exec(const std::string& sql, const std::vector<SqlValue>& params, std::vector<SqlRow>* rows,
              std::string& error) override
    {
        if (!m_connected) { error = "database non connesso"; return false; }
        SQLHSTMT stmt = nullptr;
        if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, m_dbc, &stmt))) {
            error = diag(SQL_HANDLE_DBC, m_dbc);
            m_connected = false;     // probabilmente connessione persa: verra' riaperta
            return false;
        }
        SQLSetStmtAttr(stmt, SQL_ATTR_QUERY_TIMEOUT, (SQLPOINTER)(intptr_t)15, 0);

        std::vector<SQLWCHAR> wsql = utf8ToWide(sql);
        wsql.push_back(0);
        bool ok = SQL_SUCCEEDED(SQLPrepareW(stmt, wsql.data(), SQL_NTS));

        // i buffer dei parametri devono restare validi fino a SQLExecute
        std::vector<std::vector<SQLWCHAR>> texts(params.size());
        std::vector<SQLINTEGER> ints(params.size());
        std::vector<SQLLEN> lens(params.size());
        for (size_t i = 0; ok && i < params.size(); i++) {
            SQLUSMALLINT idx = static_cast<SQLUSMALLINT>(i + 1);
            const SqlValue& p = params[i];
            SQLRETURN rc;
            if (p.kind == SqlValue::Int) {
                ints[i] = static_cast<SQLINTEGER>(p.i);
                lens[i] = 0;
                rc = SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_SLONG, SQL_INTEGER, 0, 0, &ints[i], 0, &lens[i]);
            }
            else if (p.kind == SqlValue::Text) {
                texts[i] = utf8ToWide(p.s);
                texts[i].push_back(0);
                lens[i] = static_cast<SQLLEN>((texts[i].size() - 1) * sizeof(SQLWCHAR));
                SQLULEN size = texts[i].size() > 1 ? texts[i].size() - 1 : 1;
                rc = SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_WCHAR, SQL_WVARCHAR, size, 0,
                                      texts[i].data(), lens[i], &lens[i]);
            }
            else {
                lens[i] = SQL_NULL_DATA;
                rc = SQLBindParameter(stmt, idx, SQL_PARAM_INPUT, SQL_C_WCHAR, SQL_WVARCHAR, 1, 0, nullptr, 0, &lens[i]);
            }
            ok = SQL_SUCCEEDED(rc);
        }

        if (ok) {
            SQLRETURN rc = SQLExecute(stmt);
            ok = SQL_SUCCEEDED(rc) || rc == SQL_NO_DATA;
        }
        if (ok && rows) {
            SQLSMALLINT cols = 0;
            SQLNumResultCols(stmt, &cols);
            while (cols > 0 && SQL_SUCCEEDED(SQLFetch(stmt))) {
                SqlRow row;
                for (SQLUSMALLINT c = 1; c <= cols; c++) row.push_back(readColumn(stmt, c));
                rows->push_back(row);
            }
        }
        if (!ok) {
            error = diag(SQL_HANDLE_STMT, stmt);
            std::string state = m_lastState;
            // SQLSTATE 08xxx: connessione persa
            if (state.rfind("08", 0) == 0) m_connected = false;
        }
        SQLFreeHandle(SQL_HANDLE_STMT, stmt);
        return ok;
    }

private:
    std::string m_connection, m_user, m_password, m_dbms = "altro";
    std::string m_lastState;
    SQLHENV m_env = nullptr;
    SQLHDBC m_dbc = nullptr;
    bool m_connected = false;

    std::string readColumn(SQLHSTMT stmt, SQLUSMALLINT col)
    {
        std::string value;
        SQLWCHAR buf[512];
        SQLLEN ind = 0;
        while (true) {
            SQLRETURN rc = SQLGetData(stmt, col, SQL_C_WCHAR, buf, sizeof(buf), &ind);
            if (rc == SQL_NO_DATA || !SQL_SUCCEEDED(rc) || ind == SQL_NULL_DATA) break;
            size_t chars;
            if (ind == SQL_NO_TOTAL || ind >= static_cast<SQLLEN>(sizeof(buf)))
                chars = sizeof(buf) / sizeof(SQLWCHAR) - 1;
            else
                chars = static_cast<size_t>(ind) / sizeof(SQLWCHAR);
            value += wideToUtf8(buf, chars);
            if (rc == SQL_SUCCESS) break;    // SQL_SUCCESS_WITH_INFO = ci sono altri dati
        }
        return value;
    }

    std::string diag(SQLSMALLINT type, SQLHANDLE handle)
    {
        SQLCHAR state[8] = "", message[1024] = "";
        SQLINTEGER native = 0;
        SQLSMALLINT len = 0;
        m_lastState.clear();
        if (SQL_SUCCEEDED(SQLGetDiagRecA(type, handle, 1, state, &native, message, sizeof(message), &len))) {
            m_lastState = reinterpret_cast<char*>(state);
            return std::string(reinterpret_cast<char*>(message)) + " [" + m_lastState + "]";
        }
        return "errore ODBC sconosciuto";
    }
};

#endif // TE_HAVE_ODBC

/********************************************************
************* ARCHIVIO DELLE CREDENZIALI ****************
*********************************************************/

class CredentialBackend
{
public:
    std::string error;      // ultimo errore

    virtual ~CredentialBackend() {}
    virtual std::string describe() const = 0;
    virtual bool connect() = 0;              // apre la connessione e crea le tabelle mancanti
    virtual bool connected() const = 0;
    virtual void disconnect() = 0;
    virtual bool isRemote() const { return false; }

    virtual bool listUsers(std::vector<User>& out) = 0;
    virtual bool findUser(const std::string& username, User& out, std::string* hash, bool& found) = 0;
    virtual bool findUserById(int id, User& out, bool& found) = 0;
    virtual bool createUser(User& user, const std::string& password) = 0;
    virtual bool updateUser(const User& user) = 0;
    virtual bool setPassword(int userId, const std::string& password) = 0;
    virtual bool importUser(User& user, const std::string& hash) { (void)user; (void)hash; error = "non supportato"; return false; }
    virtual bool touchLastLogin(int userId) = 0;
    virtual bool appendAccess(const std::vector<AccessEvent>& events) = 0;
    virtual bool listAccessLog(int limit, std::vector<AccessEvent>& out) = 0;
    virtual bool countActiveTrainers(int& count) = 0;

    /// verifica online; authFailed = true se nome o password sono sbagliati (non per errori di connessione)
    virtual bool verify(const std::string& username, const std::string& password, User& out, bool& authFailed)
    {
        authFailed = false;
        bool found = false;
        std::string hash;
        User u;
        if (!findUser(username, u, &hash, found)) return false;
        bool ok = auth::verifyPassword(password, found ? hash : DUMMY_PASSWORD_HASH);
        if (!found || !ok) { authFailed = true; return false; }
        out = u;
        return true;
    }
};

/// archivio su database SQL (SQLite locale, SQLite esterno, ODBC)
class SqlCredentialBackend : public CredentialBackend
{
public:
    /// local = tabelle users/access_log del database del programma (gia' create dalle migrazioni)
    SqlCredentialBackend(std::unique_ptr<SqlConn> conn, const std::string& description, bool local,
                         const std::string& prefix)
        : m_conn(std::move(conn)), m_description(description), m_local(local)
    {
        m_users = local ? "users" : prefix + "users";
        m_log = local ? "access_log" : prefix + "access_log";
        m_time = local ? "timestamp" : "event_time";
    }

    std::string describe() const override { return m_description; }
    bool connected() const override { return m_conn->isOpen(); }
    void disconnect() override { m_conn->close(); }
    std::string dbms() const { return m_conn->dbms(); }

    bool connect() override
    {
        if (!m_conn->open(error)) return false;
        if (m_local) return true;
        if (!ensureTable(m_users, usersDdl()) || !ensureTable(m_log, logDdl())) {
            m_conn->close();
            return false;
        }
        return true;
    }

    bool listUsers(std::vector<User>& out) override
    {
        std::vector<SqlRow> rows;
        if (!run("SELECT " + userColumns() + " FROM " + m_users + " ORDER BY active DESC, username", {}, &rows))
            return false;
        out.clear();
        for (const SqlRow& r : rows) out.push_back(toUser(r));
        return true;
    }

    bool findUser(const std::string& username, User& out, std::string* hash, bool& found) override
    {
        std::vector<SqlRow> rows;
        if (!run("SELECT " + userColumns() + ", password_hash FROM " + m_users + " WHERE LOWER(username) = LOWER(?)",
                 { SqlValue::text(username) }, &rows))
            return false;
        found = !rows.empty();
        if (found) {
            out = toUser(rows[0]);
            if (hash) *hash = rows[0][6];
        }
        return true;
    }

    bool findUserById(int id, User& out, bool& found) override
    {
        std::vector<SqlRow> rows;
        if (!run("SELECT " + userColumns() + " FROM " + m_users + " WHERE id = ?", { SqlValue::integer(id) }, &rows))
            return false;
        found = !rows.empty();
        if (found) out = toUser(rows[0]);
        return true;
    }

    bool createUser(User& user, const std::string& password) override
    {
        return importUser(user, auth::hashPassword(password));
    }

    bool importUser(User& user, const std::string& hash) override
    {
        // id assegnato dal programma (MAX+1): funziona con qualunque database, senza colonne auto-incremento
        for (int attempt = 0; attempt < 3; attempt++) {
            int id = nextId(m_users);
            if (id <= 0) return false;
            if (run("INSERT INTO " + m_users + " (id, username, full_name, role, password_hash, active, created_at) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?)",
                    { SqlValue::integer(id), SqlValue::text(user.username), SqlValue::textOrNull(user.fullName),
                      SqlValue::text(user.role), SqlValue::text(hash), SqlValue::integer(user.active ? 1 : 0),
                      SqlValue::text(nowLocalText()) }, nullptr)) {
                user.id = id;
                return true;
            }
            bool exists = false;
            User other;
            if (findUser(user.username, other, nullptr, exists) && exists) {
                error = "nome utente gia' presente nell'archivio";
                return false;
            }
        }
        return false;
    }

    bool updateUser(const User& user) override
    {
        return run("UPDATE " + m_users + " SET username = ?, full_name = ?, role = ?, active = ? WHERE id = ?",
                   { SqlValue::text(user.username), SqlValue::textOrNull(user.fullName), SqlValue::text(user.role),
                     SqlValue::integer(user.active ? 1 : 0), SqlValue::integer(user.id) }, nullptr);
    }

    bool setPassword(int userId, const std::string& password) override
    {
        return setPasswordHash(userId, auth::hashPassword(password));
    }

    bool setPasswordHash(int userId, const std::string& hash)
    {
        return run("UPDATE " + m_users + " SET password_hash = ? WHERE id = ?",
                   { SqlValue::text(hash), SqlValue::integer(userId) }, nullptr);
    }

    bool touchLastLogin(int userId) override
    {
        return run("UPDATE " + m_users + " SET last_login = ? WHERE id = ?",
                   { SqlValue::text(nowLocalText()), SqlValue::integer(userId) }, nullptr);
    }

    bool appendAccess(const std::vector<AccessEvent>& events) override
    {
        for (const AccessEvent& e : events) {
            if (!e.uuid.empty()) {
                std::vector<SqlRow> rows;
                if (!run("SELECT COUNT(*) FROM " + m_log + " WHERE uuid = ?", { SqlValue::text(e.uuid) }, &rows))
                    return false;
                if (!rows.empty() && std::atoi(rows[0][0].c_str()) > 0) continue;   // gia' registrato
            }
            SqlValue uid = e.userId > 0 ? SqlValue::integer(e.userId) : SqlValue::null();
            SqlValue ts = SqlValue::text(e.timestamp.empty() ? nowLocalText() : e.timestamp);
            bool ok = false;
            if (m_local) {
                ok = run("INSERT INTO access_log (user_id, username, event, timestamp, uuid, sync_pending) "
                         "VALUES (?, ?, ?, ?, ?, 0)",
                         { uid, SqlValue::text(e.username), SqlValue::text(e.event), ts, SqlValue::textOrNull(e.uuid) }, nullptr);
            }
            else {
                for (int attempt = 0; attempt < 3 && !ok; attempt++) {
                    int id = nextId(m_log);
                    if (id <= 0) return false;
                    ok = run("INSERT INTO " + m_log + " (id, user_id, username, event, " + m_time + ", uuid) "
                             "VALUES (?, ?, ?, ?, ?, ?)",
                             { SqlValue::integer(id), uid, SqlValue::text(e.username), SqlValue::text(e.event), ts,
                               SqlValue::textOrNull(e.uuid) }, nullptr);
                }
            }
            if (!ok) return false;
        }
        return true;
    }

    bool listAccessLog(int limit, std::vector<AccessEvent>& out) override
    {
        // ordinamento e limite fatti qui: TOP/LIMIT/FETCH cambiano da un database all'altro
        std::vector<SqlRow> rows;
        if (!run("SELECT l.id, l." + m_time + ", l.username, u.full_name, l.event, l.user_id FROM " + m_log +
                 " l LEFT JOIN " + m_users + " u ON u.id = l.user_id", {}, &rows))
            return false;
        std::sort(rows.begin(), rows.end(), [](const SqlRow& a, const SqlRow& b) {
            return std::atoll(a[0].c_str()) > std::atoll(b[0].c_str());
        });
        out.clear();
        for (const SqlRow& r : rows) {
            if (static_cast<int>(out.size()) >= limit) break;
            AccessEvent e;
            e.timestamp = r[1];
            e.username = r[2];
            e.fullName = r[3];
            e.event = r[4];
            e.userId = std::atoi(r[5].c_str());
            out.push_back(e);
        }
        return true;
    }

    bool countActiveTrainers(int& count) override
    {
        std::vector<SqlRow> rows;
        if (!run("SELECT COUNT(*) FROM " + m_users + " WHERE role = 'addestratore' AND active = 1", {}, &rows))
            return false;
        count = rows.empty() ? 0 : std::atoi(rows[0][0].c_str());
        return true;
    }

private:
    std::unique_ptr<SqlConn> m_conn;
    std::string m_description;
    bool m_local;
    std::string m_users, m_log, m_time;

    static std::string userColumns() { return "id, username, full_name, role, active, last_login"; }

    static User toUser(const SqlRow& r)
    {
        User u;
        u.id = std::atoi(r[0].c_str());
        u.username = r[1];
        u.fullName = r[2];
        u.role = r[3] == ROLE_ADDESTRATORE ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
        u.active = std::atoi(r[4].c_str()) != 0;
        u.lastLogin = r[5];
        return u;
    }

    bool run(const std::string& sql, const std::vector<SqlValue>& params, std::vector<SqlRow>* rows)
    {
        if (!m_conn->isOpen() && !connect()) return false;
        if (m_conn->exec(sql, params, rows, error)) return true;
        // connessione caduta: un nuovo tentativo dopo la riapertura
        if (!m_conn->isOpen() && connect()) {
            if (rows) rows->clear();
            return m_conn->exec(sql, params, rows, error);
        }
        return false;
    }

    int nextId(const std::string& table)
    {
        std::vector<SqlRow> rows;
        if (!run("SELECT MAX(id) FROM " + table, {}, &rows)) return -1;
        return (rows.empty() ? 0 : std::atoi(rows[0][0].c_str())) + 1;
    }

    std::string textType(int n) const
    {
        return (m_conn->dbms() == "sqlserver" ? "NVARCHAR(" : "VARCHAR(") + std::to_string(n) + ")";
    }

    std::string tableSuffix() const
    {
        return m_conn->dbms() == "mysql" ? " DEFAULT CHARSET=utf8mb4" : "";
    }

    std::string usersDdl() const
    {
        return "CREATE TABLE " + m_users + " (id INTEGER NOT NULL PRIMARY KEY, username " + textType(100) +
               " NOT NULL UNIQUE, full_name " + textType(200) + ", role " + textType(20) + " NOT NULL, password_hash " +
               textType(255) + " NOT NULL, active INTEGER NOT NULL, created_at " + textType(19) + ", last_login " +
               textType(19) + ")" + tableSuffix();
    }

    std::string logDdl() const
    {
        return "CREATE TABLE " + m_log + " (id INTEGER NOT NULL PRIMARY KEY, user_id INTEGER, username " + textType(100) +
               ", event " + textType(30) + " NOT NULL, " + m_time + " " + textType(19) + ", uuid " + textType(32) + ")" +
               tableSuffix();
    }

    bool ensureTable(const std::string& table, const std::string& ddl)
    {
        std::string ignored;
        std::vector<SqlRow> rows;
        if (m_conn->exec("SELECT COUNT(*) FROM " + table + " WHERE 1 = 0", {}, &rows, ignored)) return true;
        if (!m_conn->exec(ddl, {}, nullptr, error)) {
            error = "creazione della tabella " + table + " non riuscita: " + error;
            return false;
        }
        return true;
    }
};

/// crea l'archivio indicato dalle impostazioni (non per la modalita' client: vedi Sync.h)
inline std::unique_ptr<CredentialBackend> makeCredentialBackend(const AppSettings& s, const std::string& localDbPath,
                                                                std::string& error)
{
    if (s.credBackend == CRED_SQLITE) {
        if (s.credSqlitePath.empty()) { error = "indicare il file SQLite delle credenziali"; return nullptr; }
        return std::unique_ptr<CredentialBackend>(new SqlCredentialBackend(
            std::unique_ptr<SqlConn>(new SqliteConn(s.credSqlitePath)), "file SQLite " + s.credSqlitePath, false, s.tablePrefix));
    }
    if (s.credBackend == CRED_ODBC) {
#ifdef TE_HAVE_ODBC
        if (s.odbcConnection.empty()) { error = "indicare la stringa di connessione ODBC"; return nullptr; }
        return std::unique_ptr<CredentialBackend>(new SqlCredentialBackend(
            std::unique_ptr<SqlConn>(new OdbcConn(s.odbcConnection, s.odbcUser, s.odbcPassword)), "database ODBC", false,
            s.tablePrefix));
#else
        error = "questa versione e' stata compilata senza supporto ODBC";
        return nullptr;
#endif
    }
    return std::unique_ptr<CredentialBackend>(new SqlCredentialBackend(
        std::unique_ptr<SqlConn>(new SqliteConn(localDbPath)), "database locale", true, ""));
}

/********************************************************
******** SERVIZIO CREDENZIALI (con lavoro offline) *******
*********************************************************/

class CredentialService
{
public:
    std::string lastError;

    /// cacheDb: database del programma (cache degli account e coda degli eventi di accesso)
    void configure(std::unique_ptr<CredentialBackend> backend, bool local, const std::string& cacheKey, sqlite3* cacheDb)
    {
        m_backend = std::move(backend);
        m_local = local;
        m_cacheKey = cacheKey;
        m_cacheDb = cacheDb;
        m_lastAttempt = 0;
        m_failures.clear();
        if (m_backend) m_backend->connect();
    }

    CredentialBackend* backend() { return m_backend.get(); }
    bool isLocal() const { return m_local; }
    std::string describe() const { return m_backend ? m_backend->describe() : "nessuno"; }

    /// true se l'archivio risponde; i tentativi di riconnessione sono distanziati di 30 s
    /// (force: tentativo immediato, per le azioni dell'utente come il login)
    bool online(bool force = false)
    {
        if (!m_backend) return false;
        if (m_backend->connected()) return true;
        time_t now = std::time(nullptr);
        if (!force && now - m_lastAttempt < 30) return false;
        m_lastAttempt = now;
        return m_backend->connect();
    }

    /// gestione utenti possibile solo con l'archivio raggiungibile
    bool canManage() { return online(true); }

    std::vector<User> listUsers()
    {
        std::vector<User> users;
        if (online() && m_backend->listUsers(users)) {
            refreshCache(users);
            return users;
        }
        noteFailure();
        return cachedUsers();
    }

    bool findUserById(int id, User& out)
    {
        bool found = false;
        if (online() && m_backend->findUserById(id, out, found)) return found;
        for (const User& u : cachedUsers())
            if (u.id == id) { out = u; return true; }
        return false;
    }

    bool findUserByName(const std::string& username, User& out)
    {
        bool found = false;
        if (online() && m_backend->findUser(username, out, nullptr, found)) return found;
        for (const User& u : cachedUsers())
            if (lowerText(u.username) == lowerText(username)) { out = u; return true; }
        return false;
    }

    /// -1 se l'archivio non risponde e la cache e' vuota
    int countActiveTrainers()
    {
        int count = 0;
        if (online(true) && m_backend->countActiveTrainers(count)) return count;
        count = 0;
        bool any = false;
        for (const User& u : cachedUsers()) {
            any = true;
            if (u.active && u.isTrainer()) count++;
        }
        return any ? count : -1;
    }

    bool createUser(User& user, const std::string& password)
    {
        if (!requireOnline()) return false;
        if (m_backend->createUser(user, password)) return true;
        lastError = m_backend->error;
        return false;
    }

    bool updateUser(const User& user)
    {
        if (!requireOnline()) return false;
        if (m_backend->updateUser(user)) return true;
        lastError = m_backend->error;
        return false;
    }

    bool setPassword(int userId, const std::string& password)
    {
        if (!requireOnline()) return false;
        if (m_backend->setPassword(userId, password)) {
            if (m_cacheDb) cacheExec("UPDATE cached_users SET verifier = NULL WHERE backend_key = ? AND id = ?", userId);
            return true;
        }
        lastError = m_backend->error;
        return false;
    }

    /// verifica nome e password; offline = true se l'accesso e' avvenuto con la cache locale
    bool verifyLogin(const std::string& username, const std::string& password, User& user, std::string& message,
                     bool& offline)
    {
        offline = false;
        message.clear();
        user = User();
        user.id = 0;
        std::string key = lowerText(username);

        Failure& f = m_failures[key];
        time_t now = std::time(nullptr);
        if (f.until > now) {
            message = "Troppi tentativi errati: riprovare tra " + std::to_string((f.until - now + 59) / 60) + " minuti";
            return false;
        }

        bool authFailed = false;
        if (online(true)) {
            User u;
            if (m_backend->verify(username, password, u, authFailed)) {
                if (!u.active) {
                    if (!m_backend->isRemote()) logAccess(u.id, u.username, "LOGIN_FALLITO");
                    message = "Account disattivato: rivolgersi a un addestratore";
                    return false;
                }
                f = Failure();
                m_backend->touchLastLogin(u.id);
                cacheVerifier(u, password);
                user = u;
                if (!m_backend->isRemote()) logAccess(u.id, u.username, "LOGIN");
                return true;
            }
            if (authFailed) {
                registerFailure(f, now);
                // con il server l'esito viene registrato dal server stesso
                if (!m_backend->isRemote()) logAccess(0, username, "LOGIN_FALLITO");
                message = m_backend->isRemote() && !m_backend->error.empty() ? m_backend->error
                                                                               : "Nome utente o password non corretti";
                return false;
            }
            noteFailure();
        }

        // archivio non raggiungibile: accesso con la cache locale
        std::string verifier;
        User cached;
        bool found = cachedLogin(username, cached, verifier);
        bool ok = auth::verifyPassword(password, found && !verifier.empty() ? verifier : DUMMY_PASSWORD_HASH);
        if (found && !verifier.empty() && ok) {
            if (!cached.active) {
                message = "Account disattivato: rivolgersi a un addestratore";
                return false;
            }
            f = Failure();
            user = cached;
            offline = true;
            logAccess(cached.id, cached.username, "LOGIN_OFFLINE");
            return true;
        }
        if (found && verifier.empty()) {
            message = "Archivio credenziali non raggiungibile e account mai usato su questo PC: "
                      "serve la connessione per il primo accesso";
            return false;
        }
        registerFailure(f, now);
        logAccess(0, username, "LOGIN_FALLITO");
        message = found || !cachedUsers().empty() ? "Nome utente o password non corretti"
                                                  : "Archivio credenziali non raggiungibile: " + lastError;
        return false;
    }

    /// registra un evento; con un archivio non locale l'evento va in coda e viene inviato appena possibile
    void logAccess(int userId, const std::string& username, const std::string& event)
    {
        AccessEvent e;
        e.userId = userId;
        e.username = username;
        e.event = event;
        e.timestamp = nowLocalText();
        e.uuid = crypto::randomHex(16);

        if (m_local) {
            if (m_backend && m_backend->appendAccess({ e })) return;
        }
        if (!m_cacheDb) return;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_cacheDb,
                "INSERT INTO access_log (user_id, username, event, timestamp, uuid, sync_pending) VALUES (?, ?, ?, ?, ?, ?)",
                -1, &stmt, nullptr) == SQLITE_OK) {
            if (userId > 0) sqlite3_bind_int(stmt, 1, userId); else sqlite3_bind_null(stmt, 1);
            sqlite3_bind_text(stmt, 2, username.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 3, event.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, e.timestamp.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 5, e.uuid.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 6, m_local ? 0 : 1);
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
        if (!m_local && m_backend && !m_backend->isRemote()) flushAccessQueue();
    }

    /// invia all'archivio gli eventi di accesso rimasti in coda (archivi SQLite esterno e ODBC)
    int flushAccessQueue()
    {
        if (m_local || !m_cacheDb || !m_backend || m_backend->isRemote() || !online()) return 0;
        std::vector<AccessEvent> events = pendingAccessEvents(m_cacheDb, 500);
        if (events.empty()) return 0;
        if (!m_backend->appendAccess(events)) { noteFailure(); return 0; }
        markAccessSent(m_cacheDb, events);
        return static_cast<int>(events.size());
    }

    std::vector<AccessEvent> listAccessLog(int limit)
    {
        std::vector<AccessEvent> events;
        if (online() && m_backend->listAccessLog(limit, events)) return events;
        noteFailure();
        return events;
    }

    /// eventi in coda nella tabella access_log locale
    static std::vector<AccessEvent> pendingAccessEvents(sqlite3* db, int limit)
    {
        std::vector<AccessEvent> events;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, "SELECT user_id, username, event, timestamp, uuid FROM access_log "
                                   "WHERE sync_pending > 0 ORDER BY id LIMIT ?", -1, &stmt, nullptr) != SQLITE_OK) {
            sqlite3_finalize(stmt);
            return events;
        }
        sqlite3_bind_int(stmt, 1, limit);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            AccessEvent e;
            e.userId = sqlite3_column_int(stmt, 0);
            e.username = getColumnString(stmt, 1);
            e.event = getColumnString(stmt, 2);
            e.timestamp = getColumnString(stmt, 3);
            e.uuid = getColumnString(stmt, 4);
            events.push_back(e);
        }
        sqlite3_finalize(stmt);
        return events;
    }

    static void markAccessSent(sqlite3* db, const std::vector<AccessEvent>& events)
    {
        sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, "UPDATE access_log SET sync_pending = 0 WHERE uuid = ?", -1, &stmt, nullptr) == SQLITE_OK) {
            for (const AccessEvent& e : events) {
                sqlite3_reset(stmt);
                sqlite3_bind_text(stmt, 1, e.uuid.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(stmt);
            }
        }
        sqlite3_finalize(stmt);
        sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr);
    }

    /// aggiorna la cache con l'elenco degli utenti dell'archivio (mantiene i codici di verifica locali)
    static void refreshCacheIn(sqlite3* db, const std::string& cacheKey, const std::vector<User>& users)
    {
        if (!db) return;
        sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr);
        sqlite3_stmt* del = nullptr;
        // gli account spariti dall'archivio non possono piu' accedere offline
        if (sqlite3_prepare_v2(db, "UPDATE cached_users SET active = 0 WHERE backend_key = ?", -1, &del, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(del, 1, cacheKey.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_step(del);
        }
        sqlite3_finalize(del);

        sqlite3_stmt* up = nullptr;
        if (sqlite3_prepare_v2(db,
                "INSERT INTO cached_users (backend_key, id, username, full_name, role, active, last_login) "
                "VALUES (?, ?, ?, ?, ?, ?, ?) "
                "ON CONFLICT(backend_key, id) DO UPDATE SET "
                "  verifier = CASE WHEN lower(cached_users.username) = lower(excluded.username) THEN cached_users.verifier END, "
                "  username = excluded.username, full_name = excluded.full_name, role = excluded.role, "
                "  active = excluded.active, last_login = excluded.last_login",
                -1, &up, nullptr) == SQLITE_OK) {
            for (const User& u : users) {
                sqlite3_reset(up);
                sqlite3_bind_text(up, 1, cacheKey.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(up, 2, u.id);
                sqlite3_bind_text(up, 3, u.username.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(up, 4, u.fullName.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(up, 5, u.role.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(up, 6, u.active ? 1 : 0);
                sqlite3_bind_text(up, 7, u.lastLogin.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_step(up);
            }
        }
        sqlite3_finalize(up);
        sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr);
    }

private:
    struct Failure { int count = 0; time_t until = 0; };

    std::unique_ptr<CredentialBackend> m_backend;
    bool m_local = true;
    std::string m_cacheKey;
    sqlite3* m_cacheDb = nullptr;
    time_t m_lastAttempt = 0;
    std::map<std::string, Failure> m_failures;

    void registerFailure(Failure& f, time_t now)
    {
        if (++f.count >= 5) { f.until = now + 5 * 60; f.count = 0; }
    }

    void noteFailure()
    {
        if (m_backend && !m_backend->error.empty()) lastError = m_backend->error;
    }

    bool requireOnline()
    {
        if (online(true)) return true;
        lastError = "archivio credenziali non raggiungibile (" + describe() + "): " +
                    (m_backend ? m_backend->error : std::string("?")) + ". La gestione utenti richiede la connessione.";
        return false;
    }

    void refreshCache(const std::vector<User>& users)
    {
        if (!m_local) refreshCacheIn(m_cacheDb, m_cacheKey, users);
    }

    void cacheExec(const char* sql, int id)
    {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_cacheDb, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, m_cacheKey.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 2, id);
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
    }

    /// dopo un accesso online riuscito: codice di verifica locale (con sale proprio) per l'accesso offline
    void cacheVerifier(const User& u, const std::string& password)
    {
        if (m_local || !m_cacheDb) return;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_cacheDb,
                "INSERT INTO cached_users (backend_key, id, username, full_name, role, active, last_login, verifier) "
                "VALUES (?, ?, ?, ?, ?, 1, ?, ?) "
                "ON CONFLICT(backend_key, id) DO UPDATE SET username = excluded.username, full_name = excluded.full_name, "
                "  role = excluded.role, active = 1, last_login = excluded.last_login, verifier = excluded.verifier",
                -1, &stmt, nullptr) == SQLITE_OK) {
            std::string verifier = auth::hashPassword(password);
            std::string now = nowLocalText();
            sqlite3_bind_text(stmt, 1, m_cacheKey.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 2, u.id);
            sqlite3_bind_text(stmt, 3, u.username.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, u.fullName.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 5, u.role.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 6, now.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 7, verifier.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
    }

    std::vector<User> cachedUsers()
    {
        std::vector<User> users;
        if (m_local || !m_cacheDb) return users;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_cacheDb, "SELECT id, username, full_name, role, active, last_login FROM cached_users "
                                          "WHERE backend_key = ? ORDER BY active DESC, username", -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, m_cacheKey.c_str(), -1, SQLITE_TRANSIENT);
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                User u;
                u.id = sqlite3_column_int(stmt, 0);
                u.username = getColumnString(stmt, 1);
                u.fullName = getColumnString(stmt, 2);
                u.role = getColumnString(stmt, 3) == ROLE_ADDESTRATORE ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
                u.active = sqlite3_column_int(stmt, 4) != 0;
                u.lastLogin = getColumnString(stmt, 5);
                users.push_back(u);
            }
        }
        sqlite3_finalize(stmt);
        return users;
    }

    bool cachedLogin(const std::string& username, User& out, std::string& verifier)
    {
        if (m_local || !m_cacheDb) return false;
        bool found = false;
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_cacheDb, "SELECT id, username, full_name, role, active, last_login, verifier "
                                          "FROM cached_users WHERE backend_key = ? AND lower(username) = lower(?)",
                               -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, m_cacheKey.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 2, username.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                found = true;
                out.id = sqlite3_column_int(stmt, 0);
                out.username = getColumnString(stmt, 1);
                out.fullName = getColumnString(stmt, 2);
                out.role = getColumnString(stmt, 3) == ROLE_ADDESTRATORE ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
                out.active = sqlite3_column_int(stmt, 4) != 0;
                out.lastLogin = getColumnString(stmt, 5);
                verifier = getColumnString(stmt, 6);
            }
        }
        sqlite3_finalize(stmt);
        return found;
    }
};
