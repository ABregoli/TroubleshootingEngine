#pragma once
// Sync.h - modalita' client/server con lavoro offline.
//
// SERVER: il programma condivide il proprio database.sqlite in rete (thread HTTP con connessione SQLite propria).
// CLIENT: il programma lavora sempre su una copia locale (replica.sqlite), quindi funziona anche senza rete;
//         un thread di sincronizzazione, quando il server risponde:
//           1. invia le sessioni diagnostiche e gli eventi di accesso registrati localmente (in coda);
//           2. pubblica le modifiche dell'addestratore ai dati (allarmi, procedure, passi, rami, collegamenti),
//              solo se nel frattempo il server non e' cambiato (revisione) e con una sessione da addestratore;
//           3. scarica i dati aggiornati dal server e lo storico delle sessioni.
//
// Revisioni: la tabella te_sync contiene change_seq, incrementato da trigger a ogni modifica dei dati.
// Sul server change_seq e' la revisione; sul client base_revision e' la revisione scaricata e
// published_seq l'ultimo change_seq pubblicato (modifiche locali da pubblicare = change_seq > published_seq).
//
// Sicurezza: ogni richiesta e ogni risposta sono firmate (HMAC-SHA256) con la chiave di rete; il login e'
// a sfida e risposta (la password non viaggia); le operazioni dell'addestratore richiedono una sessione,
// con firma aggiuntiva con la chiave di sessione; le nuove password viaggiano cifrate con la chiave di sessione.
// Il contenuto (procedure, sessioni) NON e' cifrato: usare il programma in LAN o VPN.

#include <string>
#include <vector>
#include <map>
#include <set>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <functional>
#include <memory>
#include <ctime>
#include <cstdio>

#include <sqlite3.h>

#include "Net.h"
#include "Credentials.h"
#include "Settings.h"

namespace tesync {

/// tabelle dei dati gestiti dall'addestratore, nell'ordine in cui vanno inserite
inline const std::vector<std::string>& masterTables()
{
    static const std::vector<std::string> t = { "severity", "role", "alarms", "procedures", "procedure_steps",
                                                "step_branches", "alarm_procedure" };
    return t;
}

const int SCHEMA_VERSION = 6;

/********************** utilita' SQLite **********************/

inline bool sqlExec(sqlite3* db, const std::string& sql, std::string* error = nullptr)
{
    char* msg = nullptr;
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &msg) == SQLITE_OK) return true;
    if (error) *error = msg ? msg : "errore SQLite";
    sqlite3_free(msg);
    return false;
}

inline long long syncValue(sqlite3* db, const std::string& key, long long def = 0)
{
    long long v = def;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT value FROM te_sync WHERE key = ?", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) v = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return v;
}

inline void setSyncValue(sqlite3* db, const std::string& key, long long value)
{
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO te_sync (key, value) VALUES (?, ?) "
                               "ON CONFLICT(key) DO UPDATE SET value = excluded.value", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, value);
        sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
}

inline std::vector<std::string> tableColumns(sqlite3* db, const std::string& table)
{
    std::vector<std::string> cols;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, ("PRAGMA table_info(" + table + ")").c_str(), -1, &stmt, nullptr) == SQLITE_OK)
        while (sqlite3_step(stmt) == SQLITE_ROW) cols.push_back(getColumnString(stmt, 1));
    sqlite3_finalize(stmt);
    return cols;
}

/// valore tipizzato: "n" NULL, "i" intero, "r" reale, "t" testo, "b" blob esadecimale
inline std::string encodeValue(sqlite3_stmt* stmt, int col)
{
    switch (sqlite3_column_type(stmt, col)) {
    case SQLITE_NULL: return "n";
    case SQLITE_INTEGER: return "i" + std::to_string(sqlite3_column_int64(stmt, col));
    case SQLITE_FLOAT: {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.17g", sqlite3_column_double(stmt, col));
        return std::string("r") + buf;
    }
    case SQLITE_BLOB: {
        const uint8_t* p = static_cast<const uint8_t*>(sqlite3_column_blob(stmt, col));
        int n = sqlite3_column_bytes(stmt, col);
        return "b" + auth::toHex(crypto::Bytes(p, p + n));
    }
    default: return "t" + getColumnString(stmt, col);
    }
}

inline void bindValue(sqlite3_stmt* stmt, int idx, const std::string& v)
{
    char kind = v.empty() ? 'n' : v[0];
    std::string rest = v.empty() ? "" : v.substr(1);
    if (kind == 'i') sqlite3_bind_int64(stmt, idx, std::atoll(rest.c_str()));
    else if (kind == 'r') sqlite3_bind_double(stmt, idx, std::atof(rest.c_str()));
    else if (kind == 't') sqlite3_bind_text(stmt, idx, rest.c_str(), -1, SQLITE_TRANSIENT);
    else if (kind == 'b') {
        crypto::Bytes b = auth::fromHex(rest);
        sqlite3_bind_blob(stmt, idx, b.data(), static_cast<int>(b.size()), SQLITE_TRANSIENT);
    }
    else sqlite3_bind_null(stmt, idx);
}

/// esporta le righe di una tabella come record {_t: tabella, colonna: valore tipizzato, ...}
inline void exportTable(sqlite3* db, const std::string& table, const std::string& tail, std::vector<net::Record>& out)
{
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, ("SELECT * FROM " + table + " " + tail).c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        sqlite3_finalize(stmt);
        return;
    }
    int n = sqlite3_column_count(stmt);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        net::Record r;
        r.push_back({ "_t", table });
        for (int c = 0; c < n; c++) r.push_back({ sqlite3_column_name(stmt, c), encodeValue(stmt, c) });
        out.push_back(r);
    }
    sqlite3_finalize(stmt);
}

inline std::vector<net::Record> exportMaster(sqlite3* db)
{
    std::vector<net::Record> out;
    for (const std::string& t : masterTables()) exportTable(db, t, "", out);
    return out;
}

/// inserisce una riga usando solo le colonne presenti nella tabella locale
inline bool insertRecord(sqlite3* db, const std::string& table, const net::Record& r, const std::set<std::string>& columns,
                         const std::set<std::string>& skip, std::string& error, const char* verb = "INSERT")
{
    std::string names, marks;
    std::vector<std::string> values;
    for (const auto& kv : r) {
        if (kv.first == "_t" || !columns.count(kv.first) || skip.count(kv.first)) continue;
        if (!names.empty()) { names += ", "; marks += ", "; }
        names += "\"" + kv.first + "\"";
        marks += "?";
        values.push_back(kv.second);
    }
    if (names.empty()) return true;
    sqlite3_stmt* stmt = nullptr;
    std::string sql = std::string(verb) + " INTO " + table + " (" + names + ") VALUES (" + marks + ")";
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        error = sqlite3_errmsg(db);
        sqlite3_finalize(stmt);
        return false;
    }
    for (size_t i = 0; i < values.size(); i++) bindValue(stmt, static_cast<int>(i + 1), values[i]);
    bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    if (!ok) error = sqlite3_errmsg(db);
    sqlite3_finalize(stmt);
    return ok;
}

/// sostituisce i dati dell'addestratore con quelli ricevuti (da chiamare dentro una transazione)
inline bool importMaster(sqlite3* db, const std::vector<net::Record>& records, std::string& error)
{
    std::map<std::string, std::set<std::string>> columns;
    for (const std::string& t : masterTables()) {
        std::vector<std::string> c = tableColumns(db, t);
        columns[t] = std::set<std::string>(c.begin(), c.end());
    }
    const std::vector<std::string>& tables = masterTables();
    for (auto it = tables.rbegin(); it != tables.rend(); ++it)
        if (!sqlExec(db, "DELETE FROM " + *it, &error)) return false;
    for (const net::Record& r : records) {
        std::string t = net::field(r, "_t");
        if (!columns.count(t)) continue;
        if (!insertRecord(db, t, r, columns[t], {}, error)) { error = t + ": " + error; return false; }
    }
    return true;
}

/// unisce sessioni diagnostiche ricevute (chiave: uuid).
/// keepLocalPending: sul client le sessioni locali non ancora inviate hanno la precedenza
inline bool mergeSessions(sqlite3* db, const std::vector<net::Record>& records, bool keepLocalPending, std::string& error)
{
    std::vector<std::string> c = tableColumns(db, "diagnostic_sessions");
    std::set<std::string> cols(c.begin(), c.end());
    sqlite3_stmt* find = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT id, sync_pending FROM diagnostic_sessions WHERE uuid = ?", -1, &find, nullptr) != SQLITE_OK) {
        error = sqlite3_errmsg(db);
        sqlite3_finalize(find);
        return false;
    }
    bool ok = true;
    for (const net::Record& r : records) {
        std::string uuid = net::field(r, "uuid");
        if (uuid.size() < 2 || uuid[0] != 't') continue;
        sqlite3_reset(find);
        sqlite3_bind_text(find, 1, uuid.substr(1).c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(find) == SQLITE_ROW) {
            int id = sqlite3_column_int(find, 0);
            int pending = sqlite3_column_int(find, 1);
            if (keepLocalPending && pending > 0) continue;
            // aggiornamento della riga esistente
            std::string set;
            std::vector<std::string> values;
            for (const auto& kv : r) {
                if (kv.first == "_t" || kv.first == "id" || kv.first == "uuid" || kv.first == "sync_pending" || !cols.count(kv.first)) continue;
                if (!set.empty()) set += ", ";
                set += "\"" + kv.first + "\" = ?";
                values.push_back(kv.second);
            }
            if (set.empty()) continue;
            sqlite3_stmt* up = nullptr;
            if (sqlite3_prepare_v2(db, ("UPDATE diagnostic_sessions SET " + set + " WHERE id = ?").c_str(), -1, &up, nullptr) != SQLITE_OK) {
                error = sqlite3_errmsg(db);
                sqlite3_finalize(up);
                ok = false;
                break;
            }
            for (size_t i = 0; i < values.size(); i++) bindValue(up, static_cast<int>(i + 1), values[i]);
            sqlite3_bind_int(up, static_cast<int>(values.size() + 1), id);
            ok = sqlite3_step(up) == SQLITE_DONE;
            if (!ok) error = sqlite3_errmsg(db);
            sqlite3_finalize(up);
            if (!ok) break;
        }
        else if (!insertRecord(db, "diagnostic_sessions", r, cols, { "id", "sync_pending" }, error)) {
            ok = false;
            break;
        }
    }
    sqlite3_finalize(find);
    return ok;
}

/********************** client: chiamate firmate **********************/

class RemoteClient
{
public:
    void configure(const std::string& host, int port, const std::string& networkKey)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_host = host;
        m_port = port;
        m_key = net::networkKeyBytes(networkKey);
        m_sid.clear();
    }

    std::atomic<bool> reachable{ false };

    /// esegue una chiamata; status = codice HTTP (0 se il server non risponde)
    bool call(const std::string& path, const std::vector<net::Record>& body, std::vector<net::Record>& out, int& status,
              std::string& error, bool withSession = false, int timeoutMs = 8000)
    {
        std::string host, sid;
        int port;
        crypto::Bytes key, sessKey;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            host = m_host; port = m_port; key = m_key;
            if (withSession) { sid = m_sid; sessKey = m_sessKey; }
        }
        status = 0;
        out.clear();
        if (host.empty()) { error = "indirizzo del server non impostato"; return false; }
        if (withSession && sid.empty()) { error = "serve un accesso da addestratore con il server raggiungibile"; status = 401; return false; }

        std::string text = net::encodeRecords(body);
        std::string time = std::to_string(static_cast<long long>(std::time(nullptr)));
        std::string nonce = crypto::randomHex(16);
        std::string canonical = net::canonicalRequest("POST", path, time, nonce, sid, text);
        std::map<std::string, std::string> headers;
        headers["X-TE-Time"] = time;
        headers["X-TE-Nonce"] = nonce;
        headers["X-TE-Sig"] = crypto::hmacHex(key, canonical);
        if (!sid.empty()) {
            headers["X-TE-Session"] = sid;
            headers["X-TE-SessSig"] = crypto::hmacHex(sessKey, canonical);
        }

        net::Response resp;
        if (!net::httpRequest(host, port, "POST", path, headers, text, resp, error, timeoutMs)) {
            reachable = false;
            return false;
        }
        reachable = true;
        auto it = resp.headers.find("x-te-sig");
        if (it == resp.headers.end() ||
            !crypto::equalConst(it->second, crypto::hmacHex(key, net::canonicalResponse(resp.status, nonce, resp.body)))) {
            error = "risposta del server non autenticata: la chiave di rete e' diversa da quella del server?";
            status = 0;
            return false;
        }
        status = resp.status;
        if (status != 200) {
            error = resp.body.empty() ? std::string(net::statusText(status)) : resp.body;
            if (status == 401 && withSession) clearSession();
            return false;
        }
        out = net::decodeRecords(resp.body);
        return true;
    }

    /// login a sfida e risposta: la password non viene inviata
    bool login(const std::string& username, const std::string& password, User& user, bool& authFailed, std::string& error)
    {
        authFailed = false;
        std::vector<net::Record> out;
        int status = 0;
        if (!call("/api/login/challenge", { { { "username", username } } }, out, status, error)) {
            authFailed = status != 0 && status != 503;
            return false;
        }
        if (out.empty()) { error = "risposta non valida"; return false; }
        std::string nonce = net::field(out[0], "nonce");
        int iterations = net::fieldInt(out[0], "iterations");
        crypto::Bytes salt = auth::fromHex(net::field(out[0], "salt"));
        if (nonce.empty() || iterations <= 0 || iterations > 5000000 || salt.empty()) { error = "sfida non valida"; return false; }

        crypto::Bytes derived = auth::pbkdf2Sha256(password, salt, iterations, 32);
        std::string proof = crypto::hmacHex(derived, "te-login|" + nonce + "|" + lowerText(username));
        if (!call("/api/login", { { { "username", username }, { "nonce", nonce }, { "proof", proof } } }, out, status, error)) {
            // il server ha risposto (password errata, account disattivato, troppi tentativi):
            // niente accesso con la cache locale. Solo 503 (archivio del server non raggiungibile) la consente
            authFailed = status != 0 && status != 503;
            return false;
        }
        if (out.empty()) { error = "risposta non valida"; return false; }
        const net::Record& r = out[0];
        user = User();
        user.id = net::fieldInt(r, "id");
        user.username = net::field(r, "username");
        user.fullName = net::field(r, "full_name");
        user.role = net::field(r, "role") == ROLE_ADDESTRATORE ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
        user.active = net::fieldInt(r, "active") != 0;
        user.lastLogin = net::field(r, "last_login");
        std::string sid = net::field(r, "sid");

        std::lock_guard<std::mutex> lock(m_mutex);
        m_sid = sid;
        m_sessKey = crypto::hmac(derived, "te-session|" + nonce + "|" + sid);
        m_sessUser = user;
        return true;
    }

    void logout()
    {
        if (hasSession()) {
            std::vector<net::Record> out;
            int status;
            std::string error;
            call("/api/logout", {}, out, status, error, true, 3000);
        }
        clearSession();
    }

    void clearSession()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_sid.clear();
        m_sessKey.clear();
        m_sessUser = User();
    }

    bool hasSession()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return !m_sid.empty();
    }

    bool hasTrainerSession()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return !m_sid.empty() && m_sessUser.isTrainer();
    }

    std::string sessionUser()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_sessUser.username;
    }

    /// cifra un campo con la chiave di sessione (per le nuove password)
    std::string seal(const std::string& plain)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return crypto::seal(m_sessKey, plain);
    }

private:
    std::mutex m_mutex;
    std::string m_host;
    int m_port = 0;
    crypto::Bytes m_key;
    std::string m_sid;
    crypto::Bytes m_sessKey;
    User m_sessUser;
};

inline net::Record userRecord(const User& u)
{
    return { { "id", std::to_string(u.id) }, { "username", u.username }, { "full_name", u.fullName },
             { "role", u.role }, { "active", u.active ? "1" : "0" }, { "last_login", u.lastLogin } };
}

inline User recordUser(const net::Record& r)
{
    User u;
    u.id = net::fieldInt(r, "id");
    u.username = net::field(r, "username");
    u.fullName = net::field(r, "full_name");
    u.role = net::field(r, "role") == ROLE_ADDESTRATORE ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
    u.active = net::fieldInt(r, "active") != 0;
    u.lastLogin = net::field(r, "last_login");
    return u;
}

inline net::Record accessRecord(const AccessEvent& e)
{
    return { { "user_id", std::to_string(e.userId) }, { "username", e.username }, { "full_name", e.fullName },
             { "event", e.event }, { "timestamp", e.timestamp }, { "uuid", e.uuid } };
}

inline AccessEvent recordAccess(const net::Record& r)
{
    AccessEvent e;
    e.userId = net::fieldInt(r, "user_id");
    e.username = net::field(r, "username");
    e.fullName = net::field(r, "full_name");
    e.event = net::field(r, "event");
    e.timestamp = net::field(r, "timestamp");
    e.uuid = net::field(r, "uuid");
    return e;
}

/// archivio credenziali del client: e' quello del server
class RemoteCredentialBackend : public CredentialBackend
{
public:
    explicit RemoteCredentialBackend(RemoteClient& client, const std::string& where) : m_client(client), m_where(where) {}

    std::string describe() const override { return "server " + m_where; }
    bool isRemote() const override { return true; }
    bool connected() const override { return m_client.reachable; }
    void disconnect() override {}

    bool connect() override
    {
        std::vector<net::Record> out;
        int status;
        return m_client.call("/api/info", {}, out, status, error, false, 3000);
    }

    bool listUsers(std::vector<User>& out) override
    {
        std::vector<net::Record> recs;
        int status;
        if (!m_client.call("/api/users", {}, recs, status, error)) return false;
        out.clear();
        for (const net::Record& r : recs) out.push_back(recordUser(r));
        return true;
    }

    bool findUser(const std::string& username, User& out, std::string* hash, bool& found) override
    {
        if (hash) hash->clear();
        std::vector<User> users;
        if (!listUsers(users)) return false;
        found = false;
        for (const User& u : users)
            if (lowerText(u.username) == lowerText(username)) { out = u; found = true; }
        return true;
    }

    bool findUserById(int id, User& out, bool& found) override
    {
        std::vector<User> users;
        if (!listUsers(users)) return false;
        found = false;
        for (const User& u : users)
            if (u.id == id) { out = u; found = true; }
        return true;
    }

    bool createUser(User& user, const std::string& password) override { return save(user, password); }
    bool updateUser(const User& user) override { User u = user; return save(u, ""); }

    bool setPassword(int userId, const std::string& password) override
    {
        User u;
        bool found = false;
        if (!findUserById(userId, u, found)) return false;
        if (!found) { error = "utente non trovato sul server"; return false; }
        return save(u, password);
    }

    bool touchLastLogin(int) override { return true; }     // lo fa il server al login

    bool appendAccess(const std::vector<AccessEvent>& events) override
    {
        std::vector<net::Record> body, out;
        for (const AccessEvent& e : events) body.push_back(accessRecord(e));
        int status;
        return m_client.call("/api/access/push", body, out, status, error);
    }

    bool listAccessLog(int limit, std::vector<AccessEvent>& out) override
    {
        std::vector<net::Record> recs;
        int status;
        if (!m_client.call("/api/access/list", { { { "limit", std::to_string(limit) } } }, recs, status, error, true))
            return false;
        out.clear();
        for (const net::Record& r : recs) out.push_back(recordAccess(r));
        return true;
    }

    bool countActiveTrainers(int& count) override
    {
        std::vector<User> users;
        if (!listUsers(users)) return false;
        count = 0;
        for (const User& u : users) if (u.active && u.isTrainer()) count++;
        return true;
    }

    bool verify(const std::string& username, const std::string& password, User& out, bool& authFailed) override
    {
        return m_client.login(username, password, out, authFailed, error);
    }

private:
    RemoteClient& m_client;
    std::string m_where;

    bool save(User& user, const std::string& password)
    {
        net::Record r = userRecord(user);
        if (!password.empty()) r.push_back({ "password_sealed", m_client.seal(password) });
        std::vector<net::Record> out;
        int status;
        if (!m_client.call("/api/user/save", { r }, out, status, error, true)) return false;
        if (!out.empty()) user.id = net::fieldInt(out[0], "id", user.id);
        return true;
    }
};

/********************** server **********************/

class SyncServer
{
public:
    struct ClientInfo { time_t lastSeen = 0; std::string lastPath; };
    struct Status
    {
        bool running = false;
        int port = 0;
        long long requests = 0;
        long long rejected = 0;
        std::string lastError;
        std::map<std::string, ClientInfo> clients;
    };

    ~SyncServer() { stop(); }

    bool start(const AppSettings& settings, const std::string& dbPath, std::string& error)
    {
        stop();
        if (settings.networkKey.size() < 16) { error = "chiave di rete mancante o troppo corta (almeno 16 caratteri)"; return false; }
        m_key = net::networkKeyBytes(settings.networkKey);
        m_secret = crypto::random(32);

        if (sqlite3_open_v2(dbPath.c_str(), &m_db, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
            error = "impossibile aprire il database per il server";
            sqlite3_close(m_db);
            m_db = nullptr;
            return false;
        }
        sqlite3_busy_timeout(m_db, 10000);

        std::string credError;
        m_creds = makeCredentialBackend(settings, dbPath, credError);
        if (!m_creds) { error = credError; stop(); return false; }
        m_creds->connect();     // se non risponde ora, riprova alla prima richiesta

        if (!m_http.start(settings.port, [this](const net::Request& r) { return handle(r); }, error)) {
            stop();
            return false;
        }
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_status = Status();
        m_status.running = true;
        m_status.port = settings.port;
        return true;
    }

    void stop()
    {
        m_http.stop();
        m_creds.reset();
        if (m_db) sqlite3_close(m_db);
        m_db = nullptr;
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_status.running = false;
    }

    Status status()
    {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_status;
    }

private:
    struct Session { int userId = 0; User user; crypto::Bytes key; time_t lastUse = 0; };
    struct Challenge { std::string username; time_t expires = 0; };
    struct Failure { int count = 0; time_t until = 0; };

    net::HttpServer m_http;
    sqlite3* m_db = nullptr;
    std::unique_ptr<CredentialBackend> m_creds;
    crypto::Bytes m_key, m_secret;
    net::NonceCache m_nonces;
    std::map<std::string, Session> m_sessions;
    std::map<std::string, Challenge> m_challenges;
    std::map<std::string, Failure> m_failures;
    std::mutex m_statusMutex;
    Status m_status;

    net::Response reply(int status, const std::string& body, const std::string& nonce)
    {
        net::Response r;
        r.status = status;
        r.body = body;
        r.headers["X-TE-Sig"] = crypto::hmacHex(m_key, net::canonicalResponse(status, nonce, body));
        return r;
    }

    net::Response replyRecords(const std::vector<net::Record>& recs, const std::string& nonce)
    {
        return reply(200, net::encodeRecords(recs), nonce);
    }

    std::string header(const net::Request& r, const char* name)
    {
        auto it = r.headers.find(name);
        return it == r.headers.end() ? "" : it->second;
    }

    net::Response handle(const net::Request& req)
    {
        std::string nonce = header(req, "x-te-nonce");
        std::string time = header(req, "x-te-time");
        std::string sid = header(req, "x-te-session");
        std::string canonical = net::canonicalRequest(req.method, req.path, time, nonce, sid, req.body);
        time_t now = std::time(nullptr);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_status.requests++;
        }
        auto reject = [&](int code, const std::string& why) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_status.rejected++;
            m_status.lastError = req.peer + ": " + why;
            return reply(code, why, nonce);
        };

        if (!crypto::equalConst(header(req, "x-te-sig"), crypto::hmacHex(m_key, canonical)))
            return reject(401, "firma non valida: chiave di rete diversa da quella del server");
        long long t = std::atoll(time.c_str());
        if (t < now - net::CLOCK_TOLERANCE_SEC || t > now + net::CLOCK_TOLERANCE_SEC)
            return reject(401, "orologio del client troppo diverso da quello del server");
        if (!m_nonces.useOnce(nonce))
            return reject(401, "richiesta ripetuta");

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            ClientInfo& ci = m_status.clients[req.peer];
            ci.lastSeen = now;
            ci.lastPath = req.path;
        }

        // sessione (operazioni da addestratore)
        Session* session = nullptr;
        if (!sid.empty()) {
            auto it = m_sessions.find(sid);
            if (it == m_sessions.end() || now - it->second.lastUse > 12 * 3600) {
                if (it != m_sessions.end()) m_sessions.erase(it);
                return reject(401, "sessione scaduta: accedere di nuovo");
            }
            if (!crypto::equalConst(header(req, "x-te-sesssig"), crypto::hmacHex(it->second.key, canonical)))
                return reject(401, "firma di sessione non valida");
            it->second.lastUse = now;
            session = &it->second;
        }

        std::vector<net::Record> in = net::decodeRecords(req.body);
        const net::Record empty;
        const net::Record& first = in.empty() ? empty : in[0];
        const std::string& p = req.path;

        if (p == "/api/info") return info(nonce);
        if (p == "/api/login/challenge") return challenge(first, nonce, now);
        if (p == "/api/login") return login(first, nonce, now);
        if (p == "/api/logout") { if (!sid.empty()) m_sessions.erase(sid); return reply(200, "", nonce); }
        if (p == "/api/users") return users(nonce);
        if (p == "/api/snapshot") return snapshot(nonce);
        if (p == "/api/sessions/list") return sessionsList(first, nonce);
        if (p == "/api/sessions/push") return sessionsPush(in, nonce);
        if (p == "/api/access/push") return accessPush(in, nonce);

        // da qui: solo addestratori con sessione valida
        if (!session || !session->user.isTrainer()) return reject(403, "operazione riservata agli addestratori");
        if (p == "/api/user/save") return userSave(first, *session, nonce);
        if (p == "/api/access/list") return accessList(first, nonce);
        if (p == "/api/publish") return publish(in, *session, nonce);
        return reply(404, "richiesta sconosciuta", nonce);
    }

    net::Response info(const std::string& nonce)
    {
        net::Record r = { { "server", "TroubleshootingEngine" }, { "schema", std::to_string(SCHEMA_VERSION) },
                          { "revision", std::to_string(syncValue(m_db, "change_seq")) },
                          { "session_seq", std::to_string(syncValue(m_db, "session_seq")) },
                          { "time", std::to_string(static_cast<long long>(std::time(nullptr))) } };
        return replyRecords({ r }, nonce);
    }

    bool credsReady()
    {
        return m_creds && (m_creds->connected() || m_creds->connect());
    }

    net::Response challenge(const net::Record& in, const std::string& nonce, time_t now)
    {
        std::string username = net::field(in, "username");
        if (username.empty() || username.size() > 100) return reply(400, "nome utente non valido", nonce);
        if (!credsReady()) return reply(503, "archivio credenziali del server non raggiungibile: " + m_creds->error, nonce);

        User u;
        std::string hash;
        bool found = false;
        if (!m_creds->findUser(username, u, &hash, found)) return reply(503, "archivio credenziali: " + m_creds->error, nonce);

        // formato pbkdf2_sha256$iterazioni$sale$hash; per utenti inesistenti un sale fittizio stabile
        crypto::Bytes fakeSalt = crypto::hmac(m_secret, "salt|" + lowerText(username));
        fakeSalt.resize(16);
        std::string salt = auth::toHex(fakeSalt);
        std::string iterations = std::to_string(auth::PASSWORD_ITERATIONS);
        if (found) {
            std::vector<std::string> parts;
            size_t start = 0, pos;
            while ((pos = hash.find('$', start)) != std::string::npos) { parts.push_back(hash.substr(start, pos - start)); start = pos + 1; }
            parts.push_back(hash.substr(start));
            if (parts.size() == 4) { iterations = parts[1]; salt = parts[2]; }
        }

        // scadenza delle sfide non usate
        for (auto it = m_challenges.begin(); it != m_challenges.end();)
            it = it->second.expires < now ? m_challenges.erase(it) : std::next(it);
        if (m_challenges.size() > 1000) return reply(429, "troppe richieste di accesso", nonce);

        std::string loginNonce = crypto::randomHex(16);
        m_challenges[loginNonce] = { lowerText(username), now + 60 };
        return replyRecords({ { { "salt", salt }, { "iterations", iterations }, { "nonce", loginNonce } } }, nonce);
    }

    net::Response login(const net::Record& in, const std::string& nonce, time_t now)
    {
        std::string username = net::field(in, "username");
        std::string loginNonce = net::field(in, "nonce");
        std::string proof = net::field(in, "proof");

        auto ch = m_challenges.find(loginNonce);
        if (ch == m_challenges.end() || ch->second.expires < now || ch->second.username != lowerText(username))
            return reply(400, "sfida scaduta: riprovare", nonce);
        m_challenges.erase(ch);

        Failure& f = m_failures[lowerText(username)];
        if (f.until > now) return reply(429, "Troppi tentativi errati: riprovare tra qualche minuto", nonce);
        if (!credsReady()) return reply(503, "archivio credenziali del server non raggiungibile", nonce);

        User u;
        std::string hash;
        bool found = false;
        if (!m_creds->findUser(username, u, &hash, found)) return reply(503, "archivio credenziali: " + m_creds->error, nonce);

        std::vector<std::string> parts;
        size_t start = 0, pos;
        std::string stored = found ? hash : DUMMY_PASSWORD_HASH;
        while ((pos = stored.find('$', start)) != std::string::npos) { parts.push_back(stored.substr(start, pos - start)); start = pos + 1; }
        parts.push_back(stored.substr(start));
        crypto::Bytes derived = parts.size() == 4 ? auth::fromHex(parts[3]) : crypto::Bytes(32, 0);
        std::string expected = crypto::hmacHex(derived, "te-login|" + loginNonce + "|" + lowerText(username));

        AccessEvent ev;
        ev.username = username;
        ev.timestamp = nowLocalText();
        ev.uuid = crypto::randomHex(16);
        if (!found || !crypto::equalConst(proof, expected)) {
            if (++f.count >= 5) { f.until = now + 5 * 60; f.count = 0; }
            ev.userId = found ? u.id : 0;
            ev.event = "LOGIN_FALLITO";
            m_creds->appendAccess({ ev });
            return reply(401, "Nome utente o password non corretti", nonce);
        }
        f = Failure();
        ev.userId = u.id;
        if (!u.active) {
            ev.event = "LOGIN_FALLITO";
            m_creds->appendAccess({ ev });
            return reply(403, "Account disattivato: rivolgersi a un addestratore", nonce);
        }

        std::string sid = crypto::randomHex(16);
        Session s;
        s.userId = u.id;
        s.user = u;
        s.key = crypto::hmac(derived, "te-session|" + loginNonce + "|" + sid);
        s.lastUse = now;
        // al massimo 500 sessioni: si eliminano le piu' vecchie
        if (m_sessions.size() >= 500) {
            auto oldest = m_sessions.begin();
            for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it)
                if (it->second.lastUse < oldest->second.lastUse) oldest = it;
            m_sessions.erase(oldest);
        }
        m_sessions[sid] = s;

        m_creds->touchLastLogin(u.id);
        ev.event = "LOGIN";
        m_creds->appendAccess({ ev });

        net::Record r = userRecord(u);
        r.push_back({ "sid", sid });
        return replyRecords({ r }, nonce);
    }

    net::Response users(const std::string& nonce)
    {
        if (!credsReady()) return reply(503, "archivio credenziali del server non raggiungibile", nonce);
        std::vector<User> list;
        if (!m_creds->listUsers(list)) return reply(503, "archivio credenziali: " + m_creds->error, nonce);
        std::vector<net::Record> out;
        for (const User& u : list) out.push_back(userRecord(u));
        return replyRecords(out, nonce);
    }

    net::Response userSave(const net::Record& in, Session& session, const std::string& nonce)
    {
        if (!credsReady()) return reply(503, "archivio credenziali del server non raggiungibile", nonce);
        User user = recordUser(in);
        std::string password;
        std::string sealed = net::field(in, "password_sealed");
        if (!sealed.empty() && !crypto::open(session.key, sealed, password))
            return reply(400, "password cifrata non valida", nonce);

        if (user.username.empty() || user.username.find(' ') != std::string::npos)
            return reply(400, "Il nome utente e' obbligatorio e non deve contenere spazi", nonce);
        if ((user.id == 0 || !password.empty()) && password.size() < 6)
            return reply(400, "La password deve avere almeno 6 caratteri", nonce);

        User existing;
        bool found = false;
        if (!m_creds->findUser(user.username, existing, nullptr, found)) return reply(503, m_creds->error, nonce);
        if (found && existing.id != user.id) return reply(400, "Il nome utente " + user.username + " e' gia' in uso", nonce);

        if (user.id != 0) {
            User before;
            if (!m_creds->findUserById(user.id, before, found) || !found) return reply(404, "utente non trovato", nonce);
            bool wasTrainer = before.active && before.isTrainer();
            bool staysTrainer = user.active && user.isTrainer();
            if (user.id == session.userId && !staysTrainer)
                return reply(400, "Non puoi disattivare il tuo account ne' togliergli il ruolo di addestratore", nonce);
            int trainers = 0;
            if (wasTrainer && !staysTrainer && m_creds->countActiveTrainers(trainers) && trainers <= 1)
                return reply(400, "Deve restare almeno un addestratore attivo", nonce);
        }

        bool ok = user.id == 0 ? m_creds->createUser(user, password)
                               : m_creds->updateUser(user) && (password.empty() || m_creds->setPassword(user.id, password));
        if (!ok) return reply(500, "salvataggio non riuscito: " + m_creds->error, nonce);
        if (user.id == session.userId) session.user = user;
        return replyRecords({ { { "id", std::to_string(user.id) } } }, nonce);
    }

    net::Response accessList(const net::Record& in, const std::string& nonce)
    {
        if (!credsReady()) return reply(503, "archivio credenziali del server non raggiungibile", nonce);
        int limit = net::fieldInt(in, "limit", 200);
        if (limit <= 0 || limit > 5000) limit = 200;
        std::vector<AccessEvent> events;
        if (!m_creds->listAccessLog(limit, events)) return reply(503, m_creds->error, nonce);
        std::vector<net::Record> out;
        for (const AccessEvent& e : events) out.push_back(accessRecord(e));
        return replyRecords(out, nonce);
    }

    net::Response accessPush(const std::vector<net::Record>& in, const std::string& nonce)
    {
        if (!credsReady()) return reply(503, "archivio credenziali del server non raggiungibile", nonce);
        std::vector<AccessEvent> events;
        for (const net::Record& r : in) {
            AccessEvent e = recordAccess(r);
            if (e.uuid.empty() || e.event.empty()) continue;
            events.push_back(e);
        }
        if (!m_creds->appendAccess(events)) return reply(503, m_creds->error, nonce);
        return reply(200, "", nonce);
    }

    net::Response snapshot(const std::string& nonce)
    {
        std::vector<net::Record> out;
        sqlExec(m_db, "BEGIN");     // lettura coerente: revisione e dati dello stesso istante
        out.push_back({ { "_t", "_meta" }, { "revision", std::to_string(syncValue(m_db, "change_seq")) },
                        { "schema", std::to_string(SCHEMA_VERSION) } });
        std::vector<net::Record> data = exportMaster(m_db);
        sqlExec(m_db, "COMMIT");
        out.insert(out.end(), data.begin(), data.end());
        return replyRecords(out, nonce);
    }

    net::Response publish(const std::vector<net::Record>& in, Session& session, const std::string& nonce)
    {
        if (in.empty() || net::field(in[0], "_t") != "_meta") return reply(400, "pubblicazione non valida", nonce);
        long long base = net::fieldInt64(in[0], "base", -1);
        bool force = net::field(in[0], "force") == "1";
        if (net::fieldInt(in[0], "schema") != SCHEMA_VERSION) return reply(409, "versione del database diversa: aggiornare il programma", nonce);

        std::string error;
        if (!sqlExec(m_db, "BEGIN IMMEDIATE", &error)) return reply(503, "database occupato: " + error, nonce);
        long long current = syncValue(m_db, "change_seq");
        if (!force && base != current) {
            sqlExec(m_db, "ROLLBACK");
            return reply(409, "i dati sul server sono cambiati dopo l'ultimo aggiornamento di questo PC", nonce);
        }
        std::vector<net::Record> data(in.begin() + 1, in.end());
        setSyncValue(m_db, "applying", 1);
        bool ok = importMaster(m_db, data, error);
        setSyncValue(m_db, "applying", 0);
        if (!ok) {
            sqlExec(m_db, "ROLLBACK");
            return reply(400, "dati non validi: " + error, nonce);
        }
        setSyncValue(m_db, "change_seq", current + 1);
        if (!sqlExec(m_db, "COMMIT", &error)) {
            sqlExec(m_db, "ROLLBACK");
            return reply(500, error, nonce);
        }

        AccessEvent ev;
        ev.userId = session.userId;
        ev.username = session.user.username;
        ev.event = force ? "PUBBLICAZIONE_FORZATA" : "PUBBLICAZIONE";
        ev.timestamp = nowLocalText();
        ev.uuid = crypto::randomHex(16);
        if (credsReady()) m_creds->appendAccess({ ev });

        return replyRecords({ { { "revision", std::to_string(current + 1) } } }, nonce);
    }

    net::Response sessionsList(const net::Record& in, const std::string& nonce)
    {
        int limit = net::fieldInt(in, "limit", 5000);
        if (limit <= 0 || limit > 50000) limit = 5000;
        std::vector<net::Record> out;
        sqlExec(m_db, "BEGIN");
        out.push_back({ { "_t", "_meta" }, { "session_seq", std::to_string(syncValue(m_db, "session_seq")) } });
        exportTable(m_db, "diagnostic_sessions", "ORDER BY id DESC LIMIT " + std::to_string(limit), out);
        sqlExec(m_db, "COMMIT");
        return replyRecords(out, nonce);
    }

    net::Response sessionsPush(const std::vector<net::Record>& in, const std::string& nonce)
    {
        std::string error;
        if (!sqlExec(m_db, "BEGIN IMMEDIATE", &error)) return reply(503, "database occupato: " + error, nonce);
        bool ok = mergeSessions(m_db, in, false, error);
        if (!ok || !sqlExec(m_db, "COMMIT", &error)) {
            sqlExec(m_db, "ROLLBACK");
            return reply(400, "sessioni non valide: " + error, nonce);
        }
        return reply(200, "", nonce);
    }
};

/********************** client: sincronizzazione **********************/

class SyncClient
{
public:
    struct Status
    {
        bool configured = false;
        bool online = false;
        bool syncing = false;
        time_t lastSync = 0;             // ultima sincronizzazione completa
        std::string lastError;
        long long localChanges = 0;      // modifiche ai dati non ancora pubblicate (> 0)
        bool conflict = false;           // il server e' cambiato mentre qui c'erano modifiche
        bool waitingTrainer = false;     // modifiche pronte, ma serve un accesso online da addestratore
        int pendingSessions = 0;
        int pendingAccess = 0;
        long long baseRevision = -1;
        long long serverRevision = -1;
        int dataVersion = 0;             // cambia quando arrivano dati nuovi dal server
    };

    RemoteClient remote;

    ~SyncClient() { stop(); }

    /// avvia il thread; onChange viene chiamato (dal thread) quando lo stato cambia
    bool start(const AppSettings& settings, const std::string& replicaPath, std::function<void()> onChange, std::string& error)
    {
        stop();
        if (settings.serverHost.empty()) { error = "indirizzo del server non impostato"; return false; }
        if (settings.networkKey.size() < 16) { error = "chiave di rete mancante o troppo corta (almeno 16 caratteri)"; return false; }
        remote.configure(settings.serverHost, settings.port, settings.networkKey);
        m_path = replicaPath;
        m_cacheKey = settings.credentialKey();
        m_interval = settings.syncIntervalSec;
        m_onChange = onChange;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status = Status();
            m_status.configured = true;
        }
        m_running = true;
        m_thread = std::thread(&SyncClient::loop, this);
        return true;
    }

    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_running = false;
        }
        m_wake.notify_all();
        if (m_thread.joinable()) m_thread.join();
    }

    /// sincronizzazione immediata (pulsante "Sincronizza ora", login, fine sessione diagnostica)
    void syncNow()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_requested = true;
        m_wake.notify_all();
    }

    /// risoluzione di un conflitto: scarica i dati del server scartando le modifiche locali
    void requestDiscardLocal() { std::lock_guard<std::mutex> lock(m_mutex); m_forcePull = true; m_requested = true; m_wake.notify_all(); }
    /// risoluzione di un conflitto: sovrascrive i dati del server con quelli locali (serve una sessione da addestratore)
    void requestOverwriteServer() { std::lock_guard<std::mutex> lock(m_mutex); m_forcePublish = true; m_requested = true; m_wake.notify_all(); }

    Status status()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_status;
    }

private:
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_running = false;
    bool m_requested = false;
    bool m_forcePull = false;
    bool m_forcePublish = false;
    std::string m_path, m_cacheKey;
    int m_interval = 30;
    std::function<void()> m_onChange;
    Status m_status;

    void notify() { if (m_onChange) m_onChange(); }

    void update(const std::function<void(Status&)>& f)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            f(m_status);
        }
        notify();
    }

    void loop()
    {
        sqlite3* db = nullptr;
        if (sqlite3_open_v2(m_path.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
            update([](Status& s) { s.lastError = "copia locale non apribile"; });
            sqlite3_close(db);
            return;
        }
        sqlite3_busy_timeout(db, 10000);

        while (true) {
            bool forcePull, forcePublish;
            {
                std::unique_lock<std::mutex> lock(m_mutex);
                if (!m_running) break;
                forcePull = m_forcePull;
                forcePublish = m_forcePublish;
                m_forcePull = m_forcePublish = false;
                m_requested = false;
            }

            syncOnce(db, forcePull, forcePublish);

            std::unique_lock<std::mutex> lock(m_mutex);
            if (!m_running) break;
            // offline si riprova prima (10 s), online ogni intervallo impostato
            int wait = m_status.online ? m_interval : (m_interval < 10 ? m_interval : 10);
            m_wake.wait_for(lock, std::chrono::seconds(wait), [this] { return !m_running || m_requested; });
        }
        sqlite3_close(db);
    }

    void countPending(sqlite3* db, Status& s)
    {
        sqlite3_stmt* stmt = nullptr;
        s.pendingSessions = 0;
        s.pendingAccess = 0;
        if (sqlite3_prepare_v2(db, "SELECT (SELECT COUNT(*) FROM diagnostic_sessions WHERE sync_pending > 0), "
                                   "(SELECT COUNT(*) FROM access_log WHERE sync_pending > 0)", -1, &stmt, nullptr) == SQLITE_OK &&
            sqlite3_step(stmt) == SQLITE_ROW) {
            s.pendingSessions = sqlite3_column_int(stmt, 0);
            s.pendingAccess = sqlite3_column_int(stmt, 1);
        }
        sqlite3_finalize(stmt);
        long long change = syncValue(db, "change_seq");
        long long published = syncValue(db, "published_seq");
        s.localChanges = change > published ? change - published : 0;
        s.baseRevision = syncValue(db, "base_revision", -1);
    }

    void syncOnce(sqlite3* db, bool forcePull, bool forcePublish)
    {
        update([&](Status& s) { s.syncing = true; countPending(db, s); });

        std::vector<net::Record> out;
        int status = 0;
        std::string error;
        if (!remote.call("/api/info", {}, out, status, error, false, 4000) || out.empty()) {
            update([&](Status& s) { s.online = false; s.syncing = false; s.lastError = error; });
            return;
        }
        long long serverRevision = net::fieldInt64(out[0], "revision", -1);
        long long serverSessionSeq = net::fieldInt64(out[0], "session_seq", -1);
        if (net::fieldInt(out[0], "schema") != SCHEMA_VERSION) {
            update([&](Status& s) { s.online = true; s.syncing = false;
                                    s.lastError = "versione del programma diversa da quella del server: aggiornare"; });
            return;
        }
        long long t = net::fieldInt64(out[0], "time");
        long long skew = t - static_cast<long long>(std::time(nullptr));
        if (skew > 60 || skew < -60) {
            update([&](Status& s) { s.lastError = "attenzione: orologio diverso da quello del server di " +
                                                  std::to_string(skew) + " s"; });
        }
        update([&](Status& s) { s.online = true; s.serverRevision = serverRevision; });

        std::string problem;
        if (!pushSessions(db, problem)) { finish(db, problem); return; }
        if (!pushAccess(db, problem)) { finish(db, problem); return; }
        refreshUsers(db);

        bool conflict = false, waiting = false, dataChanged = false;
        long long change = syncValue(db, "change_seq");
        long long published = syncValue(db, "published_seq");
        long long base = syncValue(db, "base_revision", -1);
        bool dirty = change > published;

        if (forcePull) {
            if (!pull(db, true, problem)) { finish(db, problem); return; }
            dataChanged = true;
        }
        else if (dirty) {
            if (base == serverRevision || forcePublish) {
                if (!remote.hasTrainerSession()) waiting = true;
                else {
                    int code = 0;
                    if (!publish(db, base, forcePublish, code, problem)) {
                        if (code == 409) { conflict = true; problem.clear(); }
                        else if (code == 401 || code == 403) { waiting = true; problem.clear(); }
                        else { finish(db, problem); return; }
                    }
                }
            }
            else conflict = true;
        }
        else if (serverRevision != base) {
            if (!pull(db, false, problem)) { finish(db, problem); return; }
            dataChanged = true;
        }

        if (serverSessionSeq != syncValue(db, "server_session_seq", -1)) {
            if (pullSessions(db, problem)) dataChanged = true;
        }

        update([&](Status& s) {
            s.conflict = conflict;
            s.waitingTrainer = waiting;
            if (dataChanged) s.dataVersion++;
        });
        finish(db, problem);
    }

    void finish(sqlite3* db, const std::string& problem)
    {
        update([&](Status& s) {
            s.syncing = false;
            countPending(db, s);
            if (problem.empty()) { s.lastSync = std::time(nullptr); s.lastError.clear(); }
            else s.lastError = problem;
        });
    }

    bool pushSessions(sqlite3* db, std::string& problem)
    {
        std::vector<net::Record> recs;
        exportTable(db, "diagnostic_sessions", "WHERE sync_pending > 0 ORDER BY id LIMIT 500", recs);
        if (recs.empty()) return true;
        std::vector<std::pair<std::string, std::string>> sent;   // uuid, sync_pending
        for (net::Record& r : recs) {
            std::string uuid = net::field(r, "uuid");
            std::string pending = net::field(r, "sync_pending");
            sent.push_back({ uuid.size() > 1 ? uuid.substr(1) : "", pending.size() > 1 ? pending.substr(1) : "0" });
        }
        std::vector<net::Record> out;
        int status;
        if (!remote.call("/api/sessions/push", recs, out, status, problem)) return false;
        // azzera solo le righe non modificate nel frattempo
        sqlite3_stmt* stmt = nullptr;
        sqlExec(db, "BEGIN IMMEDIATE");
        if (sqlite3_prepare_v2(db, "UPDATE diagnostic_sessions SET sync_pending = 0 WHERE uuid = ? AND sync_pending = ?",
                               -1, &stmt, nullptr) == SQLITE_OK) {
            for (const auto& s : sent) {
                sqlite3_reset(stmt);
                sqlite3_bind_text(stmt, 1, s.first.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(stmt, 2, std::atoll(s.second.c_str()));
                sqlite3_step(stmt);
            }
        }
        sqlite3_finalize(stmt);
        sqlExec(db, "COMMIT");
        return true;
    }

    bool pushAccess(sqlite3* db, std::string& problem)
    {
        std::vector<AccessEvent> events = CredentialService::pendingAccessEvents(db, 500);
        if (events.empty()) return true;
        std::vector<net::Record> recs, out;
        for (const AccessEvent& e : events) recs.push_back(accessRecord(e));
        int status;
        if (!remote.call("/api/access/push", recs, out, status, problem)) return false;
        CredentialService::markAccessSent(db, events);
        return true;
    }

    void refreshUsers(sqlite3* db)
    {
        std::vector<net::Record> recs;
        int status;
        std::string error;
        if (!remote.call("/api/users", {}, recs, status, error)) return;
        std::vector<User> users;
        for (const net::Record& r : recs) users.push_back(recordUser(r));
        CredentialService::refreshCacheIn(db, m_cacheKey, users);
    }

    bool pull(sqlite3* db, bool force, std::string& problem)
    {
        std::vector<net::Record> recs;
        int status;
        if (!remote.call("/api/snapshot", {}, recs, status, problem, false, 30000)) return false;
        if (recs.empty() || net::field(recs[0], "_t") != "_meta") { problem = "dati del server non validi"; return false; }
        long long revision = net::fieldInt64(recs[0], "revision", -1);

        if (!sqlExec(db, "BEGIN IMMEDIATE", &problem)) return false;
        // ricontrollo dentro la transazione: un addestratore potrebbe aver appena modificato qualcosa
        if (!force && syncValue(db, "change_seq") > syncValue(db, "published_seq")) {
            sqlExec(db, "ROLLBACK");
            return true;
        }
        std::vector<net::Record> data(recs.begin() + 1, recs.end());
        setSyncValue(db, "applying", 1);
        bool ok = importMaster(db, data, problem);
        setSyncValue(db, "applying", 0);
        if (!ok) { sqlExec(db, "ROLLBACK"); return false; }
        setSyncValue(db, "base_revision", revision);
        setSyncValue(db, "published_seq", syncValue(db, "change_seq"));
        return sqlExec(db, "COMMIT", &problem);
    }

    bool publish(sqlite3* db, long long base, bool force, int& code, std::string& problem)
    {
        std::vector<net::Record> recs;
        sqlExec(db, "BEGIN");
        long long seqAt = syncValue(db, "change_seq");
        recs.push_back({ { "_t", "_meta" }, { "base", std::to_string(base) }, { "force", force ? "1" : "0" },
                         { "schema", std::to_string(SCHEMA_VERSION) } });
        std::vector<net::Record> data = exportMaster(db);
        sqlExec(db, "COMMIT");
        recs.insert(recs.end(), data.begin(), data.end());

        std::vector<net::Record> out;
        if (!remote.call("/api/publish", recs, out, code, problem, true, 30000)) return false;
        long long revision = out.empty() ? -1 : net::fieldInt64(out[0], "revision", -1);
        if (!sqlExec(db, "BEGIN IMMEDIATE", &problem)) return false;
        setSyncValue(db, "base_revision", revision);
        setSyncValue(db, "published_seq", seqAt);
        return sqlExec(db, "COMMIT", &problem);
    }

    bool pullSessions(sqlite3* db, std::string& problem)
    {
        std::vector<net::Record> recs;
        int status;
        if (!remote.call("/api/sessions/list", {}, recs, status, problem, false, 30000)) return false;
        if (recs.empty() || net::field(recs[0], "_t") != "_meta") return false;
        long long seq = net::fieldInt64(recs[0], "session_seq", -1);
        std::vector<net::Record> data(recs.begin() + 1, recs.end());
        if (!sqlExec(db, "BEGIN IMMEDIATE", &problem)) return false;
        setSyncValue(db, "applying", 1);
        bool ok = mergeSessions(db, data, true, problem);
        setSyncValue(db, "applying", 0);
        if (!ok) { sqlExec(db, "ROLLBACK"); return false; }
        setSyncValue(db, "server_session_seq", seq);
        return sqlExec(db, "COMMIT", &problem);
    }
};

} // namespace tesync
