#pragma once

#include <FL/Fl.H>
#include <vector>
#include <string>

/* Struttura per rappresentare un allarme in attesa di procedura */
struct PendingAlarm {
    int id;
    std::string code;
    std::string title;
    bool operator<(const PendingAlarm& other) const {
        return id < other.id;
    }
};

/* Callback HTTP del server di troubleshooting */
typedef std::pair<std::string, int> HttpCallbackResult;
typedef std::function<HttpCallbackResult(const std::string& path)> HttpRequestHandler;
typedef std::function<void(int procedureId, const std::string& status)> OnStatusUpdate;

/* Classe per gestire il client HTTP verso il server locale */
class TribleshootClient {
public:
    /* Avvia connessione al server di troubleshooting */
    void Start(const std::string& serverUrl);
    
    /* Invia richiesta per ottenere i passi di troubleshooting per un allarme */
    HttpCallbackResult GetTroubleshootingSteps(int alarmId);
    
    /* Notifica lo stato finale della procedura (risolto/non risolto) */
    void ReportStatus(int procedureId, const std::string& status);
    
    /* Ferma il client */
    void Stop() { isRunning = false; }
    
    /* Restituisce se il client è attivo */
    bool IsRunning() const { return isRunning; }

private:
    HttpRequestHandler m_requestHandler;
    OnStatusUpdate m_statusCallback;
    std::string m_serverUrl;
    std::atomic<bool> isRunning{false};
};

/* Classe per la pagina FLTK del server di troubleshooting */
class WinTribleshootServer {
public:
    /* Crea e inizializza la finestra FLTK dell'interfaccia */
    static Fl_Double_Window* Create(int port = 8080);
    
    /* Avvia il server HTTP con le funzionalità di troubleshooting */
    void Start();
    
    /* Ferma e pulisce tutte le risorse */
    void Stop();
    
    /* Aggiorna lo status visivo del server */
    void RefreshStatus();

private:
    Fl_Double_Window* m_window = nullptr;
    std::string m_serverUrl = "http://localhost:" + std::to_string(8080);
    TribleshootClient m_client;
    bool m_isRunning = false;
};

/* Prototipi delle funzioni per creare le componenti FLTK */
extern Fl_Double_Window* make_TribleshootServerWindow();
extern void OnTribleshootMenu(Fl_Menu_*, void*);

#endif // WIN_TRIBOOTSHIUT_SERVER_H
