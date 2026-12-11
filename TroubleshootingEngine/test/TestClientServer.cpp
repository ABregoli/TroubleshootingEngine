// Banco di prova (non incluso nella build). Linux: g++ -std=c++20 -DTE_HAVE_ODBC=1 -I.. $(fltk-config --cxxflags) TestClientServer.cpp ../UiTroubleshootingEngine.cpp $(fltk-config --ldflags --use-images) -lsqlite3 -lodbc -lpthread
// Banco di prova senza interfaccia: include il programma intero e ne esercita le parti nuove.
#define main te_app_main
#include "Main.cpp"
#undef main

#include <cassert>
#include <chrono>

static int failures = 0;
#define CHECK(cond, msg) do { if (cond) std::printf("  ok   %s\n", msg); else { std::printf("  FAIL %s  (%s:%d)\n", msg, __FILE__, __LINE__); failures++; } } while (0)

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static int countRows(sqlite3* db, const std::string& sql)
{
    return queryInt(db, sql.c_str());
}

static sqlite3* openInit(const std::string& path)
{
    sqlite3* saved = database;
    sqlite3_open(path.c_str(), &database);
    sqlite3_busy_timeout(database, 10000);
    executeSQL(database, "PRAGMA journal_mode=WAL;");
    bool ok = InitDatabase();
    sqlite3* db = database;
    database = saved;
    if (!ok) std::printf("InitDatabase fallita per %s\n", path.c_str());
    return db;
}

static bool waitFor(std::function<bool()> cond, int ms = 8000)
{
    for (int t = 0; t < ms; t += 100) { if (cond()) return true; sleepMs(100); }
    return cond();
}

int main()
{
    std::filesystem::path root = std::filesystem::temp_directory_path() / "te_test_run";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    std::printf("== Crittografia\n");
    {
        uint8_t key[32], nonce[12] = { 0, 0, 0, 0, 0, 0, 0, 0x4a, 0, 0, 0, 0 };
        for (int i = 0; i < 32; i++) key[i] = uint8_t(i);
        std::string pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
        crypto::Bytes data(pt.begin(), pt.end());
        crypto::chacha20Xor(key, nonce, 1, data.data(), data.size());
        CHECK(auth::toHex(crypto::Bytes(data.begin(), data.begin() + 16)) == "6e2e359a2568f98041ba0728dd0d6981", "ChaCha20 vettore RFC 8439");
        crypto::Bytes k = crypto::random(32);
        std::string sealed = crypto::seal(k, "segreto àè"), opened;
        CHECK(crypto::open(k, sealed, opened) && opened == "segreto àè", "seal/open");
        sealed[30] = sealed[30] == 'a' ? 'b' : 'a';
        CHECK(!crypto::open(k, sealed, opened), "seal manomesso rifiutato");
        net::Record r = { { "a b", "x&y=z\n%" }, { "vuoto", "" } };
        net::Record d = net::decodeRecord(net::encodeRecord(r));
        CHECK(d == r, "codifica dei record");
    }

    std::printf("== Database server e utenti locali\n");
    std::string srvPath = (root / "database.sqlite").string();
    database = openInit(srvPath);
    databasePath = srvPath;
    CHECK(getUserVersion(database) == 6, "migrazione alla versione 6");
    AppSettings local;
    std::string err;
    CHECK(ConfigureCredentials(local, err), "archivio locale");
    User admin; admin.username = "admin"; admin.fullName = "Anna Addestratrice"; admin.role = ROLE_ADDESTRATORE;
    CHECK(createUser(admin, "password123"), "crea addestratore locale");
    User op; op.username = "op1"; op.fullName = "Oreste Operatore"; op.role = ROLE_OPERATORE;
    CHECK(createUser(op, "oppass1"), "crea operatore locale");
    User u; std::string msg; bool offline;
    CHECK(credentials.verifyLogin("ADMIN", "password123", u, msg, offline) && u.isTrainer() && !offline, "login locale (nome senza maiuscole)");
    CHECK(!credentials.verifyLogin("admin", "sbagliata", u, msg, offline), "password errata rifiutata");
    CHECK(countActiveTrainers() == 1, "conteggio addestratori");

    Alarm a1; a1.code = "E100"; a1.title = "Pressione bassa"; a1.severity = 2;
    CHECK(insertAlarm(database, a1, &a1.id), "allarme sul server");
    int procId = 0;
    insertProcedure(database, "Controllo pressione", procId);
    ProcedureStep st; st.title = "Verifica manometro"; st.instruction = "Leggere il valore";
    insertStepAt(database, procId, 1, st);
    linkAlarmProcedure(database, a1.id, procId);
    long long rev0 = tesync::syncValue(database, "change_seq");
    CHECK(rev0 > 0, "le modifiche incrementano la revisione");

    std::printf("== Server\n");
    AppSettings srv;
    srv.netMode = NET_SERVER;
    srv.port = 18765;
    srv.networkKey = "chiave-di-prova-0123456789";
    CHECK(syncServer.start(srv, srvPath, err), ("server avviato " + err).c_str());

    std::printf("== Client: prima sincronizzazione\n");
    std::filesystem::create_directories(root / "client");
    std::string repPath = (root / "client" / "replica.sqlite").string();
    sqlite3* rep = openInit(repPath);
    AppSettings cli;
    cli.netMode = NET_CLIENT;
    cli.port = 18765;
    cli.serverHost = "127.0.0.1";
    cli.networkKey = srv.networkKey;
    cli.syncIntervalSec = 5;
    std::atomic<int> notifications{ 0 };
    tesync::SyncClient client;
    CHECK(client.start(cli, repPath, [&] { notifications++; }, err), "client avviato");
    CHECK(waitFor([&] { return client.status().lastSync > 0; }), "sincronizzazione completata");
    CHECK(countRows(rep, "SELECT COUNT(*) FROM alarms WHERE code='E100'") == 1, "allarme scaricato nella copia locale");
    CHECK(countRows(rep, "SELECT COUNT(*) FROM procedure_steps") == 1, "passi scaricati");
    CHECK(client.status().localChanges == 0 && client.status().baseRevision == tesync::syncValue(database, "change_seq"), "revisione allineata");
    CHECK(notifications > 0, "notifiche all'interfaccia");

    std::printf("== Credenziali dal server (login a sfida)\n");
    CredentialService remoteCreds;
    remoteCreds.configure(std::unique_ptr<CredentialBackend>(new tesync::RemoteCredentialBackend(client.remote, "127.0.0.1")),
                          false, cli.credentialKey(), rep);
    CHECK(remoteCreds.listUsers().size() == 2, "elenco utenti dal server");
    CHECK(!remoteCreds.verifyLogin("admin", "sbagliata", u, msg, offline) && !offline, ("password errata: " + msg).c_str());
    { bool okl = remoteCreds.verifyLogin("admin", "password123", u, msg, offline);
      std::printf("DEBUG ok=%d msg=%s err=%s\n", okl, msg.c_str(), remoteCreds.backend()->error.c_str());
      CHECK(okl && u.isTrainer() && !offline, "login addestratore via server"); }
    CHECK(client.remote.hasTrainerSession(), "sessione da addestratore");
    User op2; op2.username = "op2"; op2.fullName = "Ugo Unicode àèìòù €"; op2.role = ROLE_OPERATORE;
    CHECK(remoteCreds.createUser(op2, "nuovapw1") && op2.id > 0, "nuovo utente creato sul server (password cifrata)");
    User check;
    CHECK(findUserByName("op2").fullName == op2.fullName, "utente presente nell'archivio del server, testo UTF-8 intatto");
    {
        tesync::RemoteClient other;
        other.configure("127.0.0.1", 18765, srv.networkKey);
        bool af;
        CHECK(other.login("op2", "nuovapw1", check, af, err) && !check.isTrainer(), "il nuovo utente accede");
        std::vector<net::Record> out; int status;
        CHECK(!other.call("/api/user/save", { tesync::userRecord(check) }, out, status, err, true) && status == 403,
              "un operatore non puo' gestire utenti (403)");
    }
    {
        tesync::RemoteClient bad;
        bad.configure("127.0.0.1", 18765, "chiave-sbagliata-0123456789");
        std::vector<net::Record> out; int status;
        CHECK(!bad.call("/api/info", {}, out, status, err) && err.find("chiave di rete") != std::string::npos,
              ("chiave di rete sbagliata: " + err).c_str());
    }
    {
        // firma valida ma richiesta ripetuta
        std::string time = std::to_string((long long)std::time(nullptr));
        std::string nonce = crypto::randomHex(16);
        crypto::Bytes k = net::networkKeyBytes(srv.networkKey);
        std::map<std::string, std::string> h = { { "X-TE-Time", time }, { "X-TE-Nonce", nonce },
            { "X-TE-Sig", crypto::hmacHex(k, net::canonicalRequest("POST", "/api/info", time, nonce, "", "")) } };
        net::Response r1, r2;
        net::httpRequest("127.0.0.1", 18765, "POST", "/api/info", h, "", r1, err);
        net::httpRequest("127.0.0.1", 18765, "POST", "/api/info", h, "", r2, err);
        CHECK(r1.status == 200 && r2.status == 401, "replay della stessa richiesta rifiutato");
    }

    std::printf("== Modifiche dell'addestratore sul client: pubblicazione\n");
    Alarm a2; a2.code = "E200"; a2.title = "Temperatura alta (dal client)"; a2.severity = 3;
    CHECK(insertAlarm(rep, a2, &a2.id), "allarme creato sulla copia locale");
    CHECK(tesync::syncValue(rep, "change_seq") > tesync::syncValue(rep, "published_seq"), "modifica locale da pubblicare");
    client.syncNow();
    CHECK(waitFor([&] { return countRows(database, "SELECT COUNT(*) FROM alarms WHERE code='E200'") == 1; }), "pubblicata sul server");
    CHECK(waitFor([&] { auto s = client.status(); return s.localChanges == 0 && !s.syncing; }), "nessuna modifica in sospeso");
    CHECK(countRows(database, "SELECT COUNT(*) FROM access_log WHERE event='PUBBLICAZIONE'") == 1, "pubblicazione registrata");

    std::printf("== Conflitto\n");
    Alarm a3; a3.code = "E300"; a3.title = "Modificato sul server"; a3.severity = 1;
    insertAlarm(database, a3, &a3.id);                       // il server cambia...
    Alarm a4; a4.code = "E400"; a4.title = "Modificato sul client"; a4.severity = 1;
    insertAlarm(rep, a4, &a4.id);                            // ...e anche il client
    client.syncNow();
    CHECK(waitFor([&] { return client.status().conflict; }), "conflitto rilevato");
    CHECK(countRows(database, "SELECT COUNT(*) FROM alarms WHERE code='E400'") == 0, "il server non e' stato sovrascritto");
    CHECK(countRows(rep, "SELECT COUNT(*) FROM alarms WHERE code='E400'") == 1, "le modifiche locali sono conservate");
    client.requestDiscardLocal();
    CHECK(waitFor([&] { return !client.status().conflict && countRows(rep, "SELECT COUNT(*) FROM alarms WHERE code='E300'") == 1; }),
          "scarica dal server: copia locale uguale al server");
    CHECK(countRows(rep, "SELECT COUNT(*) FROM alarms WHERE code='E400'") == 0, "modifica locale scartata");

    std::printf("== Sessioni diagnostiche\n");
    int sid = startDiagnosticSession(rep, "E100", "Oreste", procId, op.id);
    CHECK(sid > 0, "sessione aperta sul client");
    client.syncNow();
    CHECK(waitFor([&] { return countRows(database, "SELECT COUNT(*) FROM diagnostic_sessions WHERE alarm_code='E100' AND end_time IS NULL") == 1; }),
          "sessione in corso inviata al server");
    closeDiagnosticSession(rep, sid, "RISOLTO", "", "valvola sostituita");
    client.syncNow();
    CHECK(waitFor([&] { return countRows(database, "SELECT COUNT(*) FROM diagnostic_sessions WHERE result='RISOLTO' AND notes='valvola sostituita'") == 1; }),
          "chiusura della sessione aggiornata sul server");
    CHECK(countRows(database, "SELECT COUNT(*) FROM diagnostic_sessions") == 1, "nessun duplicato sul server");
    int ssid = startDiagnosticSession(database, "E300", "Dal server", procId, admin.id);
    closeDiagnosticSession(database, ssid, "NON RISOLTO");
    client.syncNow();
    CHECK(waitFor([&] { return countRows(rep, "SELECT COUNT(*) FROM diagnostic_sessions WHERE alarm_code='E300'") == 1; }),
          "storico del server scaricato sul client");
    CHECK(countRows(rep, "SELECT COUNT(*) FROM diagnostic_sessions") == 2, "nessun duplicato sul client");

    std::printf("== Offline\n");
    syncServer.stop();
    client.syncNow();
    CHECK(waitFor([&] { return !client.status().online; }), "client offline con il server spento");
    client.remote.clearSession();
    CHECK(remoteCreds.verifyLogin("op1", "oppass1", u, msg, offline) == false, ("account mai usato qui: " + msg).c_str());
    CHECK(remoteCreds.verifyLogin("admin", "password123", u, msg, offline) && offline && u.isTrainer(), "accesso offline con la cache");
    CHECK(!remoteCreds.verifyLogin("admin", "sbagliata", u, msg, offline), "offline: password errata rifiutata");
    CHECK(!remoteCreds.createUser(op2, "xxxxxxx1"), ("offline: gestione utenti bloccata: " + remoteCreds.lastError).c_str());
    int offSid = startDiagnosticSession(rep, "E200", "Offline", procId, admin.id);
    closeDiagnosticSession(rep, offSid, "RISOLTO");
    Alarm a5; a5.code = "E500"; a5.title = "Creato offline"; a5.severity = 0;
    insertAlarm(rep, a5, &a5.id);
    remoteCreds.logAccess(admin.id, "admin", "LOGOUT");
    client.syncNow();
    sleepMs(800);
    auto stOff = client.status();
    CHECK(stOff.pendingSessions >= 1 && stOff.pendingAccess >= 2 && stOff.localChanges > 0, "sessioni, accessi e modifiche in coda");

    std::printf("== Ritorno del server\n");
    CHECK(syncServer.start(srv, srvPath, err), "server riavviato");
    client.syncNow();
    CHECK(waitFor([&] { return client.status().online && client.status().pendingSessions == 0 && client.status().pendingAccess == 0; }),
          "coda svuotata");
    CHECK(countRows(database, "SELECT COUNT(*) FROM diagnostic_sessions WHERE operator_name='Offline'") == 1, "sessione offline arrivata");
    CHECK(countRows(database, "SELECT COUNT(*) FROM access_log WHERE event='LOGIN_OFFLINE'") == 1, "accesso offline registrato sul server");
    CHECK(client.status().waitingTrainer && countRows(database, "SELECT COUNT(*) FROM alarms WHERE code='E500'") == 0,
          "modifica offline in attesa di un addestratore online");
    bool af;
    CHECK(client.remote.login("admin", "password123", u, af, err), "nuovo accesso online");
    client.syncNow();
    CHECK(waitFor([&] { return countRows(database, "SELECT COUNT(*) FROM alarms WHERE code='E500'") == 1; }), "modifica offline pubblicata");

    std::printf("== Archivio credenziali su file SQLite esterno\n");
    {
        AppSettings ext;
        ext.credBackend = CRED_SQLITE;
        ext.credSqlitePath = (root / "credenziali.sqlite").string();
        auto b = makeCredentialBackend(ext, srvPath, err);
        CHECK(b && b->connect(), "connessione (tabelle create)");
        User x = admin; x.id = 0;
        sqlite3_stmt* s = prepare(database, "SELECT password_hash FROM users WHERE username='admin'");
        sqlite3_step(s); std::string h = getColumnString(s, 0); sqlite3_finalize(s);
        CHECK(b->importUser(x, h), "utente copiato con la sua password");
        bool f2;
        User y;
        CHECK(b->verify("admin", "password123", y, f2), "stessa password nel nuovo archivio");
        CredentialService svc;
        svc.configure(std::move(b), false, ext.credentialKey(), database);
        CHECK(svc.verifyLogin("admin", "password123", u, msg, offline) && !offline, "login con archivio esterno");
        CHECK(countRows(database, "SELECT COUNT(*) FROM access_log WHERE sync_pending > 0") == 0, "evento inviato all'archivio esterno");
        sqlite3* ex; sqlite3_open(ext.credSqlitePath.c_str(), &ex);
        CHECK(countRows(ex, "SELECT COUNT(*) FROM te_access_log WHERE event='LOGIN'") == 1, "evento nella tabella te_access_log");
        sqlite3_close(ex);
    }

    std::printf("== Archivio credenziali ODBC (driver SQLite3 ODBC)\n");
    {
        AppSettings od;
        od.credBackend = CRED_ODBC;
        std::string odbcFile = (root / "odbc.db").string();
        od.odbcConnection = "Driver=SQLite3;Database=" + odbcFile;
        od.tablePrefix = "mnt_";
        auto b = makeCredentialBackend(od, srvPath, err);
        CHECK(b && b->connect(), ("connessione ODBC " + (b ? b->error : err)).c_str());
        SqlCredentialBackend* sb = dynamic_cast<SqlCredentialBackend*>(b.get());
        CHECK(sb && sb->dbms() == "sqlite", ("tipo di database riconosciuto: " + (sb ? sb->dbms() : "")).c_str());
        User t; t.username = "tecnico"; t.fullName = "Tècnico Ünicode 日本"; t.role = ROLE_ADDESTRATORE;
        CHECK(b->createUser(t, "pw-odbc-1") && t.id == 1, "utente creato via ODBC (id assegnato)");
        User t2; t2.username = "tec2"; t2.role = ROLE_OPERATORE;
        CHECK(b->createUser(t2, "pw-odbc-2") && t2.id == 2, "secondo utente");
        User dup; dup.username = "TECNICO"; dup.role = ROLE_OPERATORE;
        bool found; User tmp;
        CHECK(b->findUser("TECNICO", tmp, nullptr, found) && found && tmp.fullName == t.fullName, "ricerca senza maiuscole, UTF-8 intatto");
        bool f2;
        CHECK(b->verify("tecnico", "pw-odbc-1", tmp, f2), "verifica password via ODBC");
        CHECK(!b->verify("tecnico", "no", tmp, f2) && f2, "password errata via ODBC");
        int tr = 0;
        CHECK(b->countActiveTrainers(tr) && tr == 1, "conteggio addestratori via ODBC");
        CredentialService svc;
        svc.configure(std::move(b), false, od.credentialKey(), database);
        CHECK(svc.verifyLogin("tecnico", "pw-odbc-1", u, msg, offline) && !offline, "login con archivio ODBC");
        CHECK(svc.listAccessLog(10).size() >= 1, "registro accessi letto via ODBC");

        // archivio irraggiungibile: stessa chiave di cache, driver inesistente
        AppSettings broken = od;
        broken.odbcConnection = "Driver=DriverInesistente;Database=" + odbcFile;
        auto bb = makeCredentialBackend(broken, srvPath, err);
        CredentialService off;
        off.configure(std::move(bb), false, od.credentialKey(), database);
        CHECK(off.verifyLogin("tecnico", "pw-odbc-1", u, msg, offline) && offline, "ODBC non raggiungibile: accesso offline con la cache");
        CHECK(countRows(database, "SELECT COUNT(*) FROM access_log WHERE event='LOGIN_OFFLINE' AND sync_pending > 0") == 1, "evento in coda");
        int lockouts = 0;
        for (int i = 0; i < 6; i++) if (!off.verifyLogin("tecnico", "errata", u, msg, offline) && msg.find("Troppi") != std::string::npos) lockouts++;
        CHECK(lockouts >= 1, "blocco dopo 5 tentativi errati");
    }

    std::printf("== Impostazioni\n");
    {
        AppSettings s = cli;
        s.odbcPassword = "p@ss;word}";
        CHECK(saveSettings(s, err), "salvataggio");
        AppSettings r;
        std::string w;
        loadSettings(r, w);
        CHECK(r.netMode == NET_CLIENT && r.networkKey == s.networkKey && r.odbcPassword == s.odbcPassword && r.port == 18765 && w.empty(),
              "rilettura uguale");
        std::ifstream f(settingsPath());
        std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(text.find(s.networkKey) == std::string::npos && text.find("p@ss") == std::string::npos, "segreti non in chiaro nel file");
        std::filesystem::remove(settingsPath());
    }

    client.stop();
    syncServer.stop();
    sqlite3_close(rep);
    std::printf("\n%s: %d errori\n", failures ? "FALLITO" : "TUTTO OK", failures);
    return failures ? 1 : 0;
}
