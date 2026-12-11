#pragma once
// Settings.h - impostazioni del programma (TroubleshootingEngine.ini accanto all'eseguibile).
//
// [credenziali]  dove stanno utenti, password e registro accessi
//   archivio = locale | sqlite | odbc
//   sqlite_file = percorso del file SQLite esterno
//   odbc_connessione = stringa di connessione ODBC senza utente e password
//   odbc_utente / odbc_password (password protetta: DPAPI su Windows)
//   prefisso_tabelle = te_  (tabelle <prefisso>users e <prefisso>access_log nell'archivio esterno)
// [rete]
//   modalita = locale | server | client
//   porta, server (indirizzo del server per il client), intervallo_sync (secondi)
//   chiave (chiave di rete condivisa, protetta come la password)

#include <string>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <cstdlib>
#include <map>
#include <cctype>

#include "Crypto.h"

#ifdef _WIN32
#include <wincrypt.h>
#ifdef _MSC_VER
#pragma comment(lib, "crypt32.lib")
#endif
#else
#include <sys/stat.h>
#endif

std::filesystem::path GetExecutableDirectory();

const char* CRED_LOCAL = "locale";
const char* CRED_SQLITE = "sqlite";
const char* CRED_ODBC = "odbc";

const char* NET_LOCAL = "locale";
const char* NET_SERVER = "server";
const char* NET_CLIENT = "client";

struct AppSettings
{
    // credenziali
    std::string credBackend = CRED_LOCAL;
    std::string credSqlitePath;
    std::string odbcConnection;
    std::string odbcUser;
    std::string odbcPassword;
    std::string tablePrefix = "te_";

    // rete
    std::string netMode = NET_LOCAL;
    int port = 8765;
    std::string serverHost;
    std::string networkKey;
    int syncIntervalSec = 30;

    bool isClient() const { return netMode == NET_CLIENT; }
    bool isServer() const { return netMode == NET_SERVER; }

    /// identifica l'archivio credenziali (per non mescolare le cache di archivi diversi)
    std::string credentialKey() const
    {
        if (isClient()) return "server:" + serverHost + ":" + std::to_string(port);
        if (credBackend == CRED_SQLITE) return "sqlite:" + credSqlitePath;
        if (credBackend == CRED_ODBC) return "odbc:" + crypto::sha256Hex(odbcConnection + "|" + odbcUser).substr(0, 16);
        return "locale";
    }
};

inline std::filesystem::path settingsPath()
{
    return GetExecutableDirectory() / "TroubleshootingEngine.ini";
}

/********************** segreti nel file **********************/

/// protegge un segreto per il file: DPAPI (utente Windows corrente) oppure esadecimale semplice
inline std::string protectSecret(const std::string& plain)
{
    if (plain.empty()) return "";
#ifdef _WIN32
    DATA_BLOB in, out;
    in.pbData = (BYTE*)plain.data();
    in.cbData = static_cast<DWORD>(plain.size());
    if (CryptProtectData(&in, L"TroubleshootingEngine", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        std::string hex = auth::toHex(crypto::Bytes(out.pbData, out.pbData + out.cbData));
        LocalFree(out.pbData);
        return "dpapi:" + hex;
    }
#endif
    return "hex:" + auth::toHex(crypto::toBytes(plain));
}

/// false se il segreto non e' leggibile (es. file copiato da un altro utente Windows)
inline bool unprotectSecret(const std::string& stored, std::string& plain)
{
    plain.clear();
    if (stored.empty()) return true;
    if (stored.rfind("hex:", 0) == 0) {
        crypto::Bytes b = auth::fromHex(stored.substr(4));
        plain.assign(b.begin(), b.end());
        return true;
    }
#ifdef _WIN32
    if (stored.rfind("dpapi:", 0) == 0) {
        crypto::Bytes b = auth::fromHex(stored.substr(6));
        DATA_BLOB in, out;
        in.pbData = b.data();
        in.cbData = static_cast<DWORD>(b.size());
        if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
            return false;
        plain.assign(reinterpret_cast<char*>(out.pbData), out.cbData);
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);
        return true;
    }
#endif
    return false;
}

/********************** lettura e scrittura **********************/

inline std::string iniTrim(const std::string& s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

/// legge le impostazioni; senza file restano i valori predefiniti (modalita' locale)
inline bool loadSettings(AppSettings& s, std::string& warning)
{
    s = AppSettings();
    warning.clear();
    std::ifstream in(settingsPath(), std::ios::binary);
    if (!in) return true;

    std::map<std::string, std::string> kv;
    std::string section, line;
    while (std::getline(in, line)) {
        line = iniTrim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') { section = line.substr(1, line.size() - 2); continue; }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[section + "." + iniTrim(line.substr(0, eq))] = iniTrim(line.substr(eq + 1));
    }

    auto get = [&](const char* key, const std::string& def) {
        auto it = kv.find(key);
        return it == kv.end() ? def : it->second;
    };
    auto getInt = [&](const char* key, int def, int lo, int hi) {
        auto it = kv.find(key);
        if (it == kv.end()) return def;
        int v = std::atoi(it->second.c_str());
        return (v < lo || v > hi) ? def : v;
    };

    s.credBackend = get("credenziali.archivio", CRED_LOCAL);
    if (s.credBackend != CRED_SQLITE && s.credBackend != CRED_ODBC) s.credBackend = CRED_LOCAL;
    s.credSqlitePath = get("credenziali.sqlite_file", "");
    s.odbcConnection = get("credenziali.odbc_connessione", "");
    s.odbcUser = get("credenziali.odbc_utente", "");
    s.tablePrefix = get("credenziali.prefisso_tabelle", "te_");
    // il prefisso finisce nei nomi delle tabelle: solo lettere, cifre e '_'
    for (char c : s.tablePrefix)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) { s.tablePrefix = "te_"; break; }

    if (!unprotectSecret(get("credenziali.odbc_password", ""), s.odbcPassword))
        warning += "Password ODBC non leggibile (impostazioni create da un altro utente Windows): reinserirla.\n";

    s.netMode = get("rete.modalita", NET_LOCAL);
    if (s.netMode != NET_SERVER && s.netMode != NET_CLIENT) s.netMode = NET_LOCAL;
    s.port = getInt("rete.porta", 8765, 1, 65535);
    s.serverHost = get("rete.server", "");
    s.syncIntervalSec = getInt("rete.intervallo_sync", 30, 5, 3600);
    if (!unprotectSecret(get("rete.chiave", ""), s.networkKey))
        warning += "Chiave di rete non leggibile (impostazioni create da un altro utente Windows): reinserirla.\n";
    return true;
}

inline bool saveSettings(const AppSettings& s, std::string& error)
{
    std::ostringstream out;
    out << "; TroubleshootingEngine - impostazioni (modificabili dal menu Impostazioni, solo addestratori)\n"
        << "[credenziali]\n"
        << "archivio=" << s.credBackend << "\n"
        << "sqlite_file=" << s.credSqlitePath << "\n"
        << "odbc_connessione=" << s.odbcConnection << "\n"
        << "odbc_utente=" << s.odbcUser << "\n"
        << "odbc_password=" << protectSecret(s.odbcPassword) << "\n"
        << "prefisso_tabelle=" << s.tablePrefix << "\n"
        << "\n[rete]\n"
        << "modalita=" << s.netMode << "\n"
        << "porta=" << s.port << "\n"
        << "server=" << s.serverHost << "\n"
        << "intervallo_sync=" << s.syncIntervalSec << "\n"
        << "chiave=" << protectSecret(s.networkKey) << "\n";

    std::filesystem::path path = settingsPath();
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { error = "Impossibile scrivere " + tmp.string(); return false; }
        f << out.str();
        if (!f.good()) { error = "Errore di scrittura in " + tmp.string(); return false; }
    }
#ifndef _WIN32
    chmod(tmp.string().c_str(), 0600);
#endif
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) { error = "Impossibile sostituire " + path.string() + ": " + ec.message(); return false; }
    return true;
}
