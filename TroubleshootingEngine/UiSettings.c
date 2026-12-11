// UiSettings.c - menu Impostazioni (solo addestratori) e stato della rete.
// NOTA: come Ui.c, questo file NON e' compilato da solo: e' incluso da Main.cpp dopo Ui.c.
//
// Impostazioni > Credenziali e accessi: archivio di utenti, password e registro accessi
//   (database locale, file SQLite esterno, database ODBC), con prova della connessione e copia degli utenti.
// Impostazioni > Rete: modalita' solo locale, server o client, chiave di rete, sincronizzazione,
//   pubblicazione delle modifiche e risoluzione dei conflitti.

#include <FL/Fl_Tabs.H>
#include <FL/Fl_Int_Input.H>
#include <FL/Fl_Native_File_Chooser.H>

Fl_Button* settingsButton = nullptr;
Fl_Box* netStatusBox = nullptr;

Fl_Double_Window* settingsWindow = nullptr;
Fl_Tabs* settingsTabs = nullptr;
Fl_Group* settingsCredTab = nullptr;
Fl_Group* settingsNetTab = nullptr;
Fl_Choice* credBackendChoice = nullptr;
Fl_Input* credSqliteInput = nullptr;
Fl_Button* credBrowseButton = nullptr;
Fl_Input* odbcConnInput = nullptr;
Fl_Input* odbcUserInput = nullptr;
Fl_Secret_Input* odbcPassInput = nullptr;
Fl_Input* credPrefixInput = nullptr;
Fl_Button* credTestButton = nullptr;
Fl_Button* credCopyButton = nullptr;
Fl_Box* credStatusBox = nullptr;
Fl_Box* credClientNote = nullptr;
Fl_Choice* netModeChoice = nullptr;
Fl_Int_Input* netPortInput = nullptr;
Fl_Int_Input* netIntervalInput = nullptr;
Fl_Input* netHostInput = nullptr;
Fl_Input* netKeyInput = nullptr;
Fl_Box* netDetailBox = nullptr;
Fl_Button* netSyncButton = nullptr;
Fl_Button* netPublishButton = nullptr;
Fl_Button* netDiscardButton = nullptr;
Fl_Button* netOverwriteButton = nullptr;
Fl_Box* settingsNoteBox = nullptr;

int lastDataVersion = 0;
bool conflictNotified = false;
time_t lastAccessFlush = 0;
bool netSettingsPendingRestart = false;

/********************************************************
**************** STATO DELLA RETE ************************
*********************************************************/

std::string clockText(time_t t)
{
    if (t == 0) return "mai";
    tm local;
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &local);
    return buf;
}

/// testo della barra di stato (riga breve) e dettaglio per la finestra Impostazioni
void networkStatusText(std::string& line, std::string& detail, bool& problem)
{
    problem = false;
    // la barra in basso a sinistra mostra gia' l'archivio in uso: qui solo se non risponde
    std::string cred = credentials.isLocal() || (credentials.backend() && credentials.backend()->connected())
                           ? "" : "  |  Credenziali OFFLINE";
    if (appSettings.isServer()) {
        tesync::SyncServer::Status st = syncServer.status();
        time_t now = std::time(nullptr);
        int active = 0;
        detail = st.running ? "Server attivo sulla porta " + std::to_string(st.port) + "\n"
                            : "Server NON attivo: controllare porta e chiave di rete, poi riavviare il programma\n";
        detail += "Richieste servite: " + std::to_string(st.requests) + ", rifiutate: " + std::to_string(st.rejected) + "\n";
        for (const auto& c : st.clients) {
            if (now - c.second.lastSeen < 120) active++;
            detail += "  " + c.first + "  ultima richiesta " + clockText(c.second.lastSeen) + "  " + c.second.lastPath + "\n";
        }
        if (!st.lastError.empty()) detail += "Ultimo rifiuto: " + st.lastError + "\n";
        line = st.running ? "Server :" + std::to_string(st.port) + "  -  " + std::to_string(active) + " client"
                          : "Server NON attivo";
        problem = !st.running;
    }
    else if (appSettings.isClient()) {
        tesync::SyncClient::Status st = syncClient.status();
        line = std::string(st.online ? "ONLINE" : "OFFLINE");
        if (st.online && st.lastSync) line += "  -  sincr. " + clockText(st.lastSync);
        int queued = st.pendingSessions + st.pendingAccess;
        if (queued) line += "  -  in coda: " + std::to_string(queued);
        if (st.localChanges) line += "  -  modifiche da pubblicare";
        if (st.conflict) line += "  -  CONFLITTO";

        detail = std::string("Server ") + appSettings.serverHost + ":" + std::to_string(appSettings.port) + ": " +
                 (st.online ? "raggiungibile" : "NON raggiungibile (si lavora sulla copia locale)") + "\n";
        detail += "Ultima sincronizzazione: " + clockText(st.lastSync) + (st.syncing ? "  (in corso...)" : "") + "\n";
        detail += "In coda da inviare: " + std::to_string(st.pendingSessions) + " sessioni, " +
                  std::to_string(st.pendingAccess) + " eventi di accesso\n";
        detail += "Revisione dei dati: locale " + std::to_string(st.baseRevision) + ", server " +
                  (st.serverRevision >= 0 ? std::to_string(st.serverRevision) : std::string("?")) + "\n";
        if (st.localChanges) {
            detail += "Modifiche locali ai dati non ancora pubblicate.";
            if (st.waitingTrainer) detail += " Per pubblicarle serve un accesso online da addestratore: 'Pubblica modifiche'.";
            detail += "\n";
        }
        if (st.conflict)
            detail += "CONFLITTO: i dati sul server sono cambiati mentre questo PC aveva modifiche non pubblicate.\n"
                      "Scegliere 'Scarica dal server' (si perdono le modifiche locali) o 'Sovrascrivi server'.\n";
        if (!st.lastError.empty()) detail += "Ultimo errore: " + st.lastError + "\n";
        problem = !st.online || st.conflict;
    }
    else {
        line = "Solo locale";
        detail = "Modalita' solo locale: nessuna rete, database " + databasePath + "\n";
    }
    if (!credentials.isLocal() && credentials.backend() && !credentials.backend()->connected()) problem = true;
    line += cred;
}

void UpdateNetworkStatus()
{
    if (!netStatusBox) return;
    std::string line, detail;
    bool problem;
    networkStatusText(line, detail, problem);
    // il messaggio di accesso offline resta finche' la connessione non torna
    if (statusBox && statusBox->label() && std::strncmp(statusBox->label(), "  Accesso offline (", 19) == 0) {
        bool back = appSettings.isClient() ? syncClient.status().online
                                           : (credentials.backend() && credentials.backend()->connected());
        if (back)
            setStatus("Connessione ripristinata: dati e accessi sincronizzati");
    }
    line += "  ";
    if (line != (netStatusBox->label() ? netStatusBox->label() : "")) {
        netStatusBox->copy_label(line.c_str());
        netStatusBox->labelcolor(problem ? COLOR_RED : fl_rgb_color(0x5F, 0x63, 0x68));
        netStatusBox->redraw();
    }
    if (settingsWindow && settingsWindow->shown() && netDetailBox) {
        if (detail != (netDetailBox->label() ? netDetailBox->label() : "")) {
            netDetailBox->copy_label(detail.c_str());
            netDetailBox->redraw();
        }
    }
}

/// chiamata dal thread di sincronizzazione del client
void OnSyncAwake(void*)
{
    UpdateNetworkStatus();
    if (!appSettings.isClient()) return;
    tesync::SyncClient::Status st = syncClient.status();

    if (st.dataVersion != lastDataVersion) {
        lastDataVersion = st.dataVersion;
        // dati nuovi dal server: si aggiornano solo le pagine che non hanno moduli in modifica
        severityNames = loadSeverities(database);
        if (currentUser.loggedIn()) {
            if (pageDiagnostica->visible() && diagnosticSessionId <= 0) refreshDiagnosticAlarmList();
            if (pageStorico->visible()) refreshHistory();
            setStatus("Dati aggiornati dal server alle %s", clockText(std::time(nullptr)).c_str());
        }
    }
    if (st.conflict && !conflictNotified && currentUser.isTrainer()) {
        conflictNotified = true;
        fl_alert("I dati sul server sono cambiati mentre questo PC aveva modifiche non pubblicate.\n"
                 "Le modifiche locali NON sono state pubblicate.\n\n"
                 "Impostazioni > Rete: 'Scarica dal server' per scartarle, oppure 'Sovrascrivi server'.");
    }
    if (!st.conflict) conflictNotified = false;
}

void NotifySyncChange()
{
    Fl::awake(OnSyncAwake, nullptr);
}

void OnNetworkTimer(void*)
{
    UpdateNetworkStatus();
    // archivi esterni (SQLite/ODBC): invio periodico degli eventi di accesso rimasti in coda
    time_t now = std::time(nullptr);
    if (now - lastAccessFlush >= 60) {
        lastAccessFlush = now;
        credentials.flushAccessQueue();
    }
    Fl::repeat_timeout(1.0, OnNetworkTimer);
}

/********************************************************
**************** FINESTRA IMPOSTAZIONI *******************
*********************************************************/

const char* CRED_CHOICES[] = { CRED_LOCAL, CRED_SQLITE, CRED_ODBC };
const char* NET_CHOICES[] = { NET_LOCAL, NET_SERVER, NET_CLIENT };

void HideSettingsWindow()
{
    if (settingsWindow) settingsWindow->hide();
}

int choiceIndex(const char* const* values, int n, const std::string& v)
{
    for (int i = 0; i < n; i++) if (v == values[i]) return i;
    return 0;
}

/// impostazioni come sono scritte nella finestra
AppSettings settingsFromForm()
{
    AppSettings s = appSettings;
    s.credBackend = CRED_CHOICES[credBackendChoice->value() < 0 ? 0 : credBackendChoice->value()];
    s.credSqlitePath = trim(credSqliteInput->value());
    s.odbcConnection = trim(odbcConnInput->value());
    s.odbcUser = trim(odbcUserInput->value());
    s.odbcPassword = odbcPassInput->value();
    s.tablePrefix = trim(credPrefixInput->value());
    s.netMode = NET_CHOICES[netModeChoice->value() < 0 ? 0 : netModeChoice->value()];
    s.port = std::atoi(netPortInput->value());
    s.syncIntervalSec = std::atoi(netIntervalInput->value());
    s.serverHost = trim(netHostInput->value());
    s.networkKey = trim(netKeyInput->value());
    return s;
}

void updateSettingsActivation()
{
    bool client = NET_CHOICES[netModeChoice->value() < 0 ? 0 : netModeChoice->value()] == std::string(NET_CLIENT);
    bool server = NET_CHOICES[netModeChoice->value() < 0 ? 0 : netModeChoice->value()] == std::string(NET_SERVER);
    std::string backend = CRED_CHOICES[credBackendChoice->value() < 0 ? 0 : credBackendChoice->value()];

    Fl_Widget* credWidgets[] = { credBackendChoice, credSqliteInput, credBrowseButton, odbcConnInput, odbcUserInput,
                                 odbcPassInput, credPrefixInput, credTestButton, credCopyButton };
    for (Fl_Widget* w : credWidgets) if (client) w->deactivate(); else w->activate();
    if (!client) {
        bool sqliteOn = backend == CRED_SQLITE, odbcOn = backend == CRED_ODBC;
        if (!sqliteOn) { credSqliteInput->deactivate(); credBrowseButton->deactivate(); }
        if (!odbcOn) { odbcConnInput->deactivate(); odbcUserInput->deactivate(); odbcPassInput->deactivate(); }
        if (!sqliteOn && !odbcOn) { credPrefixInput->deactivate(); credCopyButton->deactivate(); }
    }
    if (client) credClientNote->show(); else credClientNote->hide();

    if (client || server) { netPortInput->activate(); netKeyInput->activate(); }
    else { netPortInput->deactivate(); netKeyInput->deactivate(); }
    if (client) { netHostInput->activate(); netIntervalInput->activate(); }
    else { netHostInput->deactivate(); netIntervalInput->deactivate(); }

    // i comandi di sincronizzazione agiscono sulla modalita' in uso adesso (non su quella appena scelta)
    Fl_Widget* syncWidgets[] = { netSyncButton, netPublishButton, netDiscardButton, netOverwriteButton };
    for (Fl_Widget* w : syncWidgets) if (appSettings.isClient()) w->activate(); else w->deactivate();
    settingsWindow->redraw();
}

void fillSettingsForm()
{
    credBackendChoice->value(choiceIndex(CRED_CHOICES, 3, appSettings.credBackend));
    credSqliteInput->value(appSettings.credSqlitePath.c_str());
    odbcConnInput->value(appSettings.odbcConnection.c_str());
    odbcUserInput->value(appSettings.odbcUser.c_str());
    odbcPassInput->value(appSettings.odbcPassword.c_str());
    credPrefixInput->value(appSettings.tablePrefix.c_str());
    netModeChoice->value(choiceIndex(NET_CHOICES, 3, appSettings.netMode));
    netPortInput->value(std::to_string(appSettings.port).c_str());
    netIntervalInput->value(std::to_string(appSettings.syncIntervalSec).c_str());
    netHostInput->value(appSettings.serverHost.c_str());
    netKeyInput->value(appSettings.networkKey.c_str());
    credStatusBox->copy_label(("Archivio in uso: " + credentials.describe() +
                               (credentials.isLocal() ? "" : (credentials.online() ? " (raggiungibile)" : " (NON raggiungibile)"))).c_str());
    settingsNoteBox->copy_label(netSettingsPendingRestart ? "Modalita' di rete salvata: si applica al prossimo avvio del programma" : "");
    updateSettingsActivation();
}

void OnSettingsChoice(Fl_Widget*, void*) { updateSettingsActivation(); }

void OnCredBrowse(Fl_Widget*, void*)
{
    Fl_Native_File_Chooser chooser;
    chooser.title("File SQLite delle credenziali (esistente o nuovo)");
    chooser.type(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
    chooser.filter("Database SQLite\t*.{sqlite,db,sqlite3}");
    if (chooser.show() == 0 && chooser.filename()) credSqliteInput->value(chooser.filename());
}

/// apre l'archivio indicato nella finestra; nullptr con messaggio se non riesce
std::unique_ptr<CredentialBackend> openFormBackend(const AppSettings& s, std::string& message)
{
    std::string error;
    std::unique_ptr<CredentialBackend> b = makeCredentialBackend(s, databasePath, error);
    if (!b) { message = "Archivio non valido: " + error; return nullptr; }
    fl_cursor(FL_CURSOR_WAIT);
    Fl::check();
    bool ok = b->connect();
    fl_cursor(FL_CURSOR_DEFAULT);
    if (!ok) { message = "Connessione non riuscita: " + b->error; return nullptr; }
    return b;
}

void OnCredTest(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer()) return;
    AppSettings s = settingsFromForm();
    std::string message;
    std::unique_ptr<CredentialBackend> b = openFormBackend(s, message);
    if (b) {
        std::vector<User> users;
        int trainers = 0;
        if (b->listUsers(users) && b->countActiveTrainers(trainers)) {
            message = "Connessione riuscita";
            SqlCredentialBackend* sql = dynamic_cast<SqlCredentialBackend*>(b.get());
            if (sql && s.credBackend == CRED_ODBC) message += " (" + sql->dbms() + ")";
            message += ": " + std::to_string(users.size()) + " utenti, " + std::to_string(trainers) + " addestratori attivi.";
            if (s.credBackend != CRED_LOCAL)
                message += "\nTabelle: " + s.tablePrefix + "users e " + s.tablePrefix + "access_log (create se mancavano).";
            if (trainers == 0)
                message += "\nNessun addestratore: usare 'Copia gli utenti locali' prima di salvare.";
        }
        else message = "Connessione riuscita ma lettura non riuscita: " + b->error;
    }
    credStatusBox->copy_label(message.c_str());
    settingsWindow->redraw();
}

/// copia gli utenti del database locale (con le password) nell'archivio esterno indicato
void OnCredCopy(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer() || appSettings.isClient()) return;
    AppSettings s = settingsFromForm();
    if (s.credBackend == CRED_LOCAL) return;
    std::string message;
    std::unique_ptr<CredentialBackend> b = openFormBackend(s, message);
    if (!b) { credStatusBox->copy_label(message.c_str()); return; }

    sqlite3_stmt* stmt = prepare(database,
        "SELECT id, username, full_name, role, active, last_login, password_hash FROM users ORDER BY id");
    int copied = 0, skipped = 0, failed = 0;
    std::string lastError;
    while (stmt && sqlite3_step(stmt) == SQLITE_ROW) {
        User u;
        u.username = getColumnString(stmt, 1);
        u.fullName = getColumnString(stmt, 2);
        u.role = getColumnString(stmt, 3) == ROLE_ADDESTRATORE ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
        u.active = sqlite3_column_int(stmt, 4) != 0;
        std::string hash = getColumnString(stmt, 6);
        User existing;
        bool found = false;
        if (b->findUser(u.username, existing, nullptr, found) && found) { skipped++; continue; }
        if (b->importUser(u, hash)) copied++;
        else { failed++; lastError = b->error; }
    }
    sqlite3_finalize(stmt);

    message = "Utenti copiati: " + std::to_string(copied) + ", gia' presenti (non modificati): " + std::to_string(skipped);
    if (failed) message += ", non copiati: " + std::to_string(failed) + " (" + lastError + ")";
    credStatusBox->copy_label(message.c_str());
    logAccess(currentUser.id, currentUser.username, "IMPOSTAZIONI");
    settingsWindow->redraw();
}

void OnNetGenerateKey(Fl_Widget*, void*)
{
    if (!trim(netKeyInput->value()).empty() &&
        fl_choice("Generare una nuova chiave di rete?\nAndra' copiata su server e su tutti i client.", "Annulla", "Genera", nullptr) != 1)
        return;
    netKeyInput->value(crypto::randomHex(16).c_str());
}

void OnNetCopyKey(Fl_Widget*, void*)
{
    const char* k = netKeyInput->value();
    Fl::copy(k, static_cast<int>(std::strlen(k)), 1);
    setStatus("Chiave di rete copiata negli appunti");
}

void OnNetSyncNow(Fl_Widget*, void*)
{
    syncClient.syncNow();
}

/// sessione da addestratore sul server: serve per pubblicare (chiede di nuovo la password se manca)
bool ensureTrainerSession()
{
    if (syncClient.remote.hasTrainerSession()) return true;
    if (!syncClient.status().online) {
        fl_alert("Server non raggiungibile: le modifiche restano sulla copia locale e verranno pubblicate dopo.");
        return false;
    }
    const char* pw = fl_password("Per pubblicare sul server serve un accesso online.\nPassword di %s:", "",
                                 currentUser.username.c_str());
    if (!pw || !*pw) return false;
    User u;
    bool authFailed = false;
    std::string error;
    fl_cursor(FL_CURSOR_WAIT);
    bool ok = syncClient.remote.login(currentUser.username, pw, u, authFailed, error);
    fl_cursor(FL_CURSOR_DEFAULT);
    if (!ok) { fl_alert("Accesso al server non riuscito: %s", error.c_str()); return false; }
    if (!u.isTrainer()) { syncClient.remote.clearSession(); fl_alert("L'account non e' un addestratore sul server"); return false; }
    return true;
}

void OnNetPublish(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer() || !ensureTrainerSession()) return;
    syncClient.syncNow();
}

void OnNetDiscard(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer()) return;
    if (fl_choice("Scaricare i dati dal server?\nLe modifiche locali non pubblicate (allarmi, procedure, passi, "
                  "collegamenti) verranno PERSE.\nSessioni ed eventi in coda vengono comunque inviati.",
                  "Annulla", "Scarica e scarta", nullptr) != 1)
        return;
    syncClient.requestDiscardLocal();
}

void OnNetOverwrite(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer()) return;
    if (fl_choice("Sovrascrivere i dati del server con quelli di questo PC?\nLe modifiche fatte nel frattempo sul server "
                  "o da altri client verranno PERSE.", "Annulla", "Sovrascrivi", nullptr) != 1)
        return;
    if (!ensureTrainerSession()) return;
    syncClient.requestOverwriteServer();
}

void OnSettingsClose(Fl_Widget*, void*)
{
    settingsWindow->hide();
}

void OnSettingsSave(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer()) { settingsWindow->hide(); return; }   // controllo anche nel codice

    AppSettings s = settingsFromForm();
    bool netChanged = s.netMode != appSettings.netMode || s.port != appSettings.port ||
                      s.serverHost != appSettings.serverHost || s.networkKey != appSettings.networkKey ||
                      s.syncIntervalSec != appSettings.syncIntervalSec;
    bool credChanged = s.credBackend != appSettings.credBackend || s.credSqlitePath != appSettings.credSqlitePath ||
                       s.odbcConnection != appSettings.odbcConnection || s.odbcUser != appSettings.odbcUser ||
                       s.odbcPassword != appSettings.odbcPassword || s.tablePrefix != appSettings.tablePrefix;

    if (s.port < 1 || s.port > 65535) { fl_alert("Porta non valida (1-65535)"); return; }
    if (s.syncIntervalSec < 5 || s.syncIntervalSec > 3600) { fl_alert("Intervallo di sincronizzazione: da 5 a 3600 secondi"); return; }
    if ((s.isServer() || s.isClient()) && s.networkKey.size() < 16) {
        fl_alert("La chiave di rete deve avere almeno 16 caratteri (pulsante 'Genera').\nDeve essere la stessa sul server e su tutti i client.");
        return;
    }
    if (s.isClient() && s.serverHost.empty()) { fl_alert("Indicare l'indirizzo del server"); return; }
    if (s.tablePrefix.empty()) s.tablePrefix = "te_";
    for (char c : s.tablePrefix)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) {
            fl_alert("Il prefisso delle tabelle puo' contenere solo lettere, cifre e '_'");
            return;
        }

    // il nuovo archivio deve funzionare e avere almeno un addestratore attivo, per non restare chiusi fuori
    bool applyCred = credChanged && !s.isClient() && !appSettings.isClient();
    if (applyCred) {
        std::string message;
        std::unique_ptr<CredentialBackend> b = openFormBackend(s, message);
        if (!b) { fl_alert("%s\nImpostazioni non salvate.", message.c_str()); return; }
        int trainers = 0;
        if (!b->countActiveTrainers(trainers)) { fl_alert("Lettura dell'archivio non riuscita: %s", b->error.c_str()); return; }
        if (trainers == 0) {
            fl_alert("L'archivio non contiene addestratori attivi.\n"
                     "Usare 'Copia gli utenti locali nell'archivio' (o creare un addestratore nell'archivio) e riprovare.");
            return;
        }
        User me;
        bool found = false;
        b->findUser(currentUser.username, me, nullptr, found);
        if (!(found && me.active && me.isTrainer()) &&
            fl_choice("Il tuo account (%s) non e' un addestratore attivo nel nuovo archivio.\n"
                      "Dopo il salvataggio dovrai accedere con un account dell'archivio. Continuare?",
                      "Annulla", "Continua", nullptr, currentUser.username.c_str()) != 1)
            return;
    }

    std::string error;
    if (!saveSettings(s, error)) { fl_alert("Salvataggio non riuscito: %s", error.c_str()); return; }
    logAccess(currentUser.id, currentUser.username, "IMPOSTAZIONI");

    std::string done = "Impostazioni salvate.";
    if (netChanged) {
        netSettingsPendingRestart = true;
        done += "\nLa modalita' di rete si applica al prossimo avvio del programma.";
        if (s.isClient() && !appSettings.isClient())
            done += "\nIn modalita' client il programma usera' una copia locale (replica.sqlite) scaricata dal server.";
        if (!s.isClient() && appSettings.isClient())
            done += "\nFuori dalla modalita' client il programma usera' di nuovo database.sqlite.";
    }

    // la parte di rete resta quella in uso fino al riavvio; le credenziali cambiano subito
    AppSettings applied = appSettings;
    applied.credBackend = s.credBackend;
    applied.credSqlitePath = s.credSqlitePath;
    applied.odbcConnection = s.odbcConnection;
    applied.odbcUser = s.odbcUser;
    applied.odbcPassword = s.odbcPassword;
    applied.tablePrefix = s.tablePrefix;

    if (applyCred) {
        if (!confirmLeaveDiagnostic()) {
            fl_message("%s\nIl nuovo archivio credenziali si applica al prossimo accesso.", done.c_str());
            return;
        }
        logAccess(currentUser.id, currentUser.username, "LOGOUT");
        if (!ConfigureCredentials(applied, error)) { fl_alert("Archivio non applicato: %s", error.c_str()); return; }
        appSettings = applied;
        currentUser = User();
        currentUser.id = 0;
        loginPreselectUserId = 0;
        settingsWindow->hide();
        fl_message("%s\nArchivio credenziali cambiato: accedere di nuovo.", done.c_str());
        ShowLogin();
        operatorWindow->hide();
        return;
    }

    appSettings = applied;
    fl_message("%s", done.c_str());
    fillSettingsForm();
}

void makeSettingsWindow()
{
    const Fl_Color bar = COLOR_TRAINER_BAR;
    settingsWindow = new Fl_Double_Window(720, 620, "Impostazioni");
    settingsWindow->set_modal();

    Fl_Box* head = new Fl_Box(0, 0, 720, 56, "  Impostazioni (solo addestratori)");
    head->box(FL_FLAT_BOX);
    head->color(bar);
    head->labelcolor(FL_WHITE);
    head->labelfont(FL_BOLD);
    head->labelsize(18);
    head->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    settingsTabs = new Fl_Tabs(16, 68, 688, 476);
    settingsTabs->labelsize(14);
    {
        settingsCredTab = new Fl_Group(16, 98, 688, 446, "Credenziali e accessi");
        settingsCredTab->labelsize(14);

        Fl_Box* info = new Fl_Box(32, 108, 656, 44,
            "Dove sono salvati utenti, password e registro accessi. Con un archivio esterno, se non risponde, "
            "accedono offline solo gli account gia' usati su questo PC.");
        info->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        info->labelsize(13);

        credBackendChoice = new Fl_Choice(32, 180, 656, 32, "Archivio delle credenziali");
        credBackendChoice->align(FL_ALIGN_TOP_LEFT);
        credBackendChoice->add("Database locale del programma");
        credBackendChoice->add("File SQLite esterno (es. su un percorso di rete)");
        credBackendChoice->add("Database esterno ODBC (SQL Server, MySQL, PostgreSQL, Access...)");
        credBackendChoice->callback(OnSettingsChoice);

        credSqliteInput = new Fl_Input(32, 238, 546, 32, "File SQLite esterno");
        credSqliteInput->align(FL_ALIGN_TOP_LEFT);
        credBrowseButton = new Fl_Button(588, 238, 100, 32, "Sfoglia...");
        credBrowseButton->callback(OnCredBrowse);

        odbcConnInput = new Fl_Input(32, 296, 656, 32, "Stringa di connessione ODBC (senza utente e password)");
        odbcConnInput->align(FL_ALIGN_TOP_LEFT);
        odbcConnInput->tooltip("Esempi:\n"
            "Driver={ODBC Driver 18 for SQL Server};Server=srv\\SQLEXPRESS;Database=Manutenzione;Encrypt=yes;TrustServerCertificate=yes\n"
            "Driver={MySQL ODBC 8.0 Unicode Driver};Server=srv;Database=manutenzione\n"
            "Driver={PostgreSQL Unicode};Server=srv;Port=5432;Database=manutenzione\n"
            "DSN=NomeOrigineDati");

        odbcUserInput = new Fl_Input(32, 354, 320, 32, "Utente del database");
        odbcUserInput->align(FL_ALIGN_TOP_LEFT);
        odbcPassInput = new Fl_Secret_Input(368, 354, 320, 32, "Password del database (salvata protetta)");
        odbcPassInput->align(FL_ALIGN_TOP_LEFT);

        credPrefixInput = new Fl_Input(32, 412, 140, 32, "Prefisso tabelle");
        credPrefixInput->align(FL_ALIGN_TOP_LEFT);
        credPrefixInput->tooltip("Tabelle create nell'archivio esterno: <prefisso>users e <prefisso>access_log");
        credTestButton = new Fl_Button(184, 412, 170, 32, "Prova connessione");
        credTestButton->callback(OnCredTest);
        credCopyButton = new Fl_Button(366, 412, 322, 32, "Copia gli utenti locali nell'archivio");
        credCopyButton->callback(OnCredCopy);
        credCopyButton->tooltip("Copia account e password del database locale; gli account gia' presenti non vengono toccati");

        credStatusBox = new Fl_Box(32, 452, 656, 56, "");
        credStatusBox->box(FL_BORDER_BOX);
        credStatusBox->color(FL_WHITE);
        credStatusBox->labelsize(13);
        credStatusBox->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

        credClientNote = new Fl_Box(32, 512, 656, 28, "In modalita' client le credenziali sono quelle del server.");
        credClientNote->labelsize(13);
        credClientNote->labelcolor(COLOR_RED);
        credClientNote->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

        settingsCredTab->end();
    }
    {
        settingsNetTab = new Fl_Group(16, 98, 688, 446, "Rete (client/server)");
        settingsNetTab->labelsize(14);
        settingsNetTab->hide();

        Fl_Box* info = new Fl_Box(32, 108, 656, 44,
            "Solo locale: nessuna rete. Server: questo PC condivide il suo database. Client: lavora su una copia "
            "locale sincronizzata con il server e funziona anche senza rete.");
        info->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        info->labelsize(13);

        netModeChoice = new Fl_Choice(32, 180, 320, 32, "Modalita'");
        netModeChoice->align(FL_ALIGN_TOP_LEFT);
        netModeChoice->add("Solo locale (offline)");
        netModeChoice->add("Server");
        netModeChoice->add("Client");
        netModeChoice->callback(OnSettingsChoice);

        netPortInput = new Fl_Int_Input(368, 180, 120, 32, "Porta TCP");
        netPortInput->align(FL_ALIGN_TOP_LEFT);
        netIntervalInput = new Fl_Int_Input(504, 180, 184, 32, "Sincronizza ogni (s)");
        netIntervalInput->align(FL_ALIGN_TOP_LEFT);

        netHostInput = new Fl_Input(32, 238, 656, 32, "Indirizzo del server (nome o IP, solo per il client)");
        netHostInput->align(FL_ALIGN_TOP_LEFT);

        netKeyInput = new Fl_Input(32, 296, 436, 32, "Chiave di rete (la stessa su server e client)");
        netKeyInput->align(FL_ALIGN_TOP_LEFT);
        netKeyInput->tooltip("Firma ogni richiesta e risposta: senza la chiave giusta il server rifiuta le richieste");
        Fl_Button* gen = new Fl_Button(478, 296, 100, 32, "Genera");
        gen->callback(OnNetGenerateKey);
        Fl_Button* cp = new Fl_Button(588, 296, 100, 32, "Copia");
        cp->callback(OnNetCopyKey);

        netDetailBox = new Fl_Box(32, 340, 656, 140, "");
        netDetailBox->box(FL_BORDER_BOX);
        netDetailBox->color(FL_WHITE);
        netDetailBox->labelsize(13);
        netDetailBox->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP | FL_ALIGN_CLIP);

        netSyncButton = new Fl_Button(32, 492, 150, 36, "Sincronizza ora");
        netSyncButton->callback(OnNetSyncNow);
        netPublishButton = new Fl_Button(192, 492, 160, 36, "Pubblica modifiche");
        netPublishButton->callback(OnNetPublish);
        netPublishButton->tooltip("Pubblica sul server le modifiche ai dati fatte su questo PC (chiede la password se serve)");
        netDiscardButton = new Fl_Button(362, 492, 160, 36, "Scarica dal server");
        netDiscardButton->callback(OnNetDiscard);
        netDiscardButton->tooltip("Conflitto: sostituisce i dati locali con quelli del server");
        netOverwriteButton = new Fl_Button(532, 492, 156, 36, "Sovrascrivi server");
        netOverwriteButton->callback(OnNetOverwrite);
        netOverwriteButton->tooltip("Conflitto: sostituisce i dati del server con quelli di questo PC");

        settingsNetTab->end();
    }
    settingsTabs->end();

    settingsNoteBox = new Fl_Box(16, 556, 440, 48, "");
    settingsNoteBox->labelsize(13);
    settingsNoteBox->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

    Fl_Button* close = new Fl_Button(468, 560, 110, 40, "Chiudi");
    close->callback(OnSettingsClose);
    Fl_Button* save = new Fl_Button(588, 560, 116, 40, "Salva");
    save->color(bar);
    save->labelcolor(FL_WHITE);
    save->labelfont(FL_BOLD);
    save->callback(OnSettingsSave);

    settingsWindow->end();
}

void OnSettingsButton(Fl_Widget*, void*)
{
    if (!currentUser.isTrainer()) return;     // riservato agli addestratori anche se il pulsante fosse visibile
    if (!settingsWindow) makeSettingsWindow();
    fillSettingsForm();
    settingsWindow->position(operatorWindow->x() + (operatorWindow->w() - settingsWindow->w()) / 2,
                             operatorWindow->y() + (operatorWindow->h() - settingsWindow->h()) / 2);
    settingsWindow->show();
    UpdateNetworkStatus();
}

/// da chiamare dopo InitUi(): pulsante Impostazioni nella barra in alto e stato della rete in basso
void InitSettingsUi()
{
    // navigazione: sei pagine piu' Impostazioni, nella stessa larghezza
    Fl_Button* navs[] = { navDiagnostica, navStorico, navAllarmi, navProcedure, navCollegamenti, navUtenti };
    for (int i = 0; i < 6; i++) navs[i]->resize(262 + 112 * i, 8, 108, 44);

    settingsButton = new Fl_Button(262 + 112 * 6, 8, 108, 44, "Impostazioni");
    settingsButton->box(FL_FLAT_BOX);
    settingsButton->down_box(FL_FLAT_BOX);
    settingsButton->color(COLOR_TRAINER_BAR);
    settingsButton->labelfont(FL_BOLD);
    settingsButton->labelsize(14);
    settingsButton->labelcolor(FL_WHITE);
    settingsButton->tooltip("Archivio credenziali e modalita' di rete (solo addestratori)");
    settingsButton->callback(OnSettingsButton);
    settingsButton->hide();
    headerBar->add(settingsButton);
    userBox->resize(1048, 0, 118, 60);

    statusBox->resize(0, 770, 760, 30);
    netStatusBox = new Fl_Box(760, 770, 520, 30, "");
    netStatusBox->box(FL_FLAT_BOX);
    netStatusBox->color(statusBox->color());
    netStatusBox->labelsize(13);
    netStatusBox->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    operatorWindow->add(netStatusBox);

    UpdateNetworkStatus();
    Fl::add_timeout(1.0, OnNetworkTimer);
}
