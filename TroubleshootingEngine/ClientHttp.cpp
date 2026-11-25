#include <WinSock2.h>
#include <curl/curl.h>
#include "ClientHttp.h"

// Helper per convertire stringa in byte_array
std::vector<uint8_t> ConvertStringToBytes(const std::string& str) {
    std::vector<uint8_t> result;
    for (const auto& c : str) {
        result.push_back(c);
    }
    return result;
}

// Funzione per gestire la risposta HTTP da curl
int WriteResponse(void* contents, size_t size, size_t nitems, std::string* userp) {
    // Scrittura della risposta nel contenitore
    if (userp && !userp->empty()) {
        // Aggiorna se il buffer è pieno
        if ((size * nitems) > userp->size()) {
            size_t newSize = userp->size() + size * nitems;
            std::string tmp(userp);
            userp = &tmp;
            (*userp).clear();
        }
        
        // Appendi i byte alle risposte precedenti
        userp->append((const char*)contents, size * nitems);
    }
    return 0;
}

// Inizializza la connessione al server di troubleshooting
void TribleshootClient::Start(const std::string& serverUrl) {
    m_serverUrl = serverUrl;
    
    // Apri una nuova sessione curl
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        return;
    }
    
    m_requestHandler = [&curl](const std::string& path) -> HttpCallbackResult {
        // Esegui la richiesta HTTP GET
        char requestBuffer[256];
        
        // Costruisci URL completo con path
        std::ostringstream url;
        url << m_serverUrl << path;
        std::string fullUrl = url.str();
        
        sprintf(requestBuffer, "GET %s HTTP/1.1\r\nHost: localhost:%d\r\nConnection: close\r\n\r\n", 
                path.c_str(), 8080);
        
        // Esegui la richiesta
        int httpResponseCode = curl_easy_perform(curl, requestBuffer);
        size_t responseLength;
        std::string responseBody;
        
        if (curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpResponseCode) != CURLE_OK) {
            return {"CURL error", 500};
        }
        
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &responseBody);
        curl_easy_setopt(curl, CURLOPT_USERDATA, nullptr);
        
        // Leggi la risposta completa
        std::string responseBody;
        if (curl_easy_perform(curl, requestBuffer) == CURLE_OK) {
            responseBody = std::string((const char*)curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE));
        }
        
        curl_easy_cleanup(curl);
        
        return {"", httpResponseCode};
    };
    
    m_isRunning = true;
}

// Invia richiesta per ottenere i passi di troubleshooting
HttpCallbackResult TribleshootClient::GetTroubleshootingSteps(int alarmId) {
    if (!IsRunning()) {
        return {"Client non avviato", 400};
    }
    
    // Costruisci URL della richiesta
    std::ostringstream url;
    url << m_serverUrl << "/api/troubleshoot/" << alarmId;
    
    std::string path = url.str();
    
    return m_requestHandler(path);
}

// Notifica lo stato finale della procedura
void TribleshootClient::ReportStatus(int procedureId, const std::string& status) {
    if (!IsRunning()) {
        return;
    }
    
    // Costruisci URL per invio dello stato
    std::ostringstream url;
    url << m_serverUrl << "/api/troubleshoot/status/" << procedureId << "/" << status;
    
    // Qui viene inviata la notifica allo stato finale al server HTTP
}
