#include "ServerHttp.h"
#include <cstdlib>
#include <iostream>

// Implementazione del server HTTP per gestire le richieste di troubleshooting
std::shared_ptr<ServerHttp> CreateTribleshootServer(int port, SqlObj* sqlObject) {
    // Crea callback che gestisce le diverse rotte HTTP
    auto handler = [](const std::string& path) -> std::pair<std::string, int> {
        if (path == "/api/troubleshoot/") {
            // Endpoint per ottenere i passi di risoluzione
            return GetTroubleshootingSteps(path);
        }
        else if (path == "/api/troubleshoot/health") {
            // Endpoint per check dello stato del server
            return GetHealthCheck();
        }
        else if (path.starts_with("/api/troubleshoot/status/")) {
            // Endpoint per ricevere lo stato finale (risolto/non risolto)
            auto [statusCode, body] = GetTroubleshootingStatus(path);
            return body, statusCode;
        }
        
        // Default 404 Not Found
        std::ostringstream oss;
        oss << "HTTP/1.1 500 Internal Server Error\r\n";
        oss << "Content-Type: text/plain\r\n";
        oss << "Connection: close\r\n\r\n";
        oss << "Not found - /api/troubleshoot/{alarmId}";
        
        return oss.str(), 500;
    };
    
    // Crea callback per le azioni di risoluzione (risolto/non risolto)
    auto statusCallback = [](int procedureId, const std::string& status) {
        std::cout << "[Tribleshoot Server] Status update: Procedure " << procedureId 
            << " - " << status << "\n";
        
        if (status == "RISOLTO" || status == "RESOLVED") {
            // Notifica che la procedura è stata completata con successo
            // Potrebbe inviare notifiche ad altri componenti del sistema
        }
        else if (status == "NON RISOLTO" || status == "NOT_RESOLVED") {
            // Notifica che la procedura non è stata completata, richiede escalation
            std::cout << "[Tribleshoot Server] Escalation required for procedure " << procedureId << "\n";
        }
    };
    
    auto callback = HttpCallback();
    callback.handler = handler;
    callback.onStatusUpdate = statusCallback;
    
    // Crea e avvia il server
    return CreateTribleshootServer(port, callback);
}

// Funzione per ottenere i passi di risoluzione di un allarme
std::pair<std::string, int> GetTroubleshootingSteps(const std::string& path) {
    int alarmId = ExtractAlarmId(path);
    
    if (alarmId <= 0) {
        // Formato non valido: "{alarmId}"
        return {GetErrorResponse("Invalid alarm ID"), 400};
    }
    
    try {
        // Usa SqlObj per ottenere la procedura associata all'alarme
        std::string jsonBody;
        
        // Recupera l'ID della procedura dall'allarme
        int procedureId = GetProcedureFromAlarm(alarmId);
        
        if (procedureId == 0) {
            return {GetErrorResponse("No procedure found for alarm"), 404};
        }
        
        // Carica i passaggi della procedura
        std::vector<ProcedureStep> steps = LoadProcedureSteps(procedureId);
        
        // Genera JSON per la risposta
        jsonBody += GetJsonResponse(steps);
        
        return {jsonBody, 200};
    }
    catch (const std::exception& e) {
        return {GetErrorResponse(e.what()), 500};
    }
}

// Funzione per ottenere lo stato finale del troubleshooting
std::pair<std::string, int> GetTroubleshootingStatus(const std::string& path) {
    // Estrae l'ID dalla URL: /api/troubleshoot/status/{procedureId}/{status}
    int procedureId = ExtractProcedureId(path);
    
    if (procedureId <= 0) {
        return {GetErrorResponse("Invalid procedure ID"), 400};
    }
    
    // Riceve lo stato finale: "RISOLTO" o "NON RISOLTO"
    // La chiamata è fatta con la callback onStatusUpdate del server
    
    // Genera risposta JSON dello stato
    std::string jsonBody = R"({"status":"completed"})";
    
    return {jsonBody, 200};
}

// Funzione per il health check
std::pair<std::string, int> GetHealthCheck() {
    return {GetJsonResponse("{\"status\":\"healthy\"}, \"timestamp\": " + std::to_string(std::time(nullptr)) + "}"), 200};
}

// Funzioni ausiliarie per estrarre ID dalle stringhe di percorso
int ExtractAlarmId(const std::string& path) {
    size_t start = path.find('/api/troubleshoot/');
    if (start != std::string::npos) {
        return atoi(path.substr(start + 21, 32).c_str()); // Assume che l'ID abbia max 5 cifre
    }
    return 0;
}

int ExtractProcedureId(const std::string& path) {
    size_t start = path.find('/api/troubleshoot/status/');
    if (start != std::string::npos) {
        return atoi(path.substr(start + 23, 32).c_str());
    }
    return 0;
}

int GetProcedureFromAlarm(int alarmId) {
    // Query SQL per ottenere l'ID della procedura associata all'allarme
    const char* sql = "SELECT ap.procedure_id FROM alarm_procedure ap WHERE ap.alarm_id = ?";
    
    sqlite3_stmt* stmt = nullptr;
    sqlite3_prepare_v2(sqlite_database, sql, -1, &stmt, nullptr);
    
    sqlite3_bind_int(stmt, 1, alarmId);
    
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        int procedureId = sqlite3_column_int(stmt, 0);
        sqlite3_finalize(stmt);
        return procedureId;
    }
    
    sqlite3_finalize(stmt);
    return 0; // Nessun'alarme trovato
}

// Carica i passaggi della procedura da SqlObj
std::vector<ProcedureStep> LoadProcedureSteps(int procedureId) {
    const char* sql = "SELECT step_order, title, instruction, escalation_required, escalation_role FROM procedure_steps WHERE procedure_id = ? ORDER BY step_order";
    
    sqlite3_stmt* stmt = nullptr;
    sqlite3_prepare_v2(sqlite_database, sql, -1, &stmt, nullptr);
    sqlite3_bind_int(stmt, 1, procedureId);
    
    std::vector<ProcedureStep> steps;
    
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ProcedureStep step = {};
        
        int order = sqlite3_column_int(stmt, 0);
        const unsigned char* titleText = sqlite3_column_text(stmt, 1);
        const unsigned char* instructionText = sqlite3_column_text(stmt, 2);
        int escalationRequired = sqlite3_column_int(stmt, 3);
        const unsigned char* roleText = sqlite3_column_text(stmt, 4);
        
        step.order = order;
        step.title = titleText ? reinterpret_cast<const char*>(titleText) : "";
        step.instruction = instructionText ? reinterpret_cast<const char*>(instructionText) : "";
        step.escalationRequired = (int)escalationRequired != 0;
        step.escalationRole = roleText ? reinterpret_cast<const char*>(roleText) : "";
        
        steps.push_back(step);
    }
    
    sqlite3_finalize(stmt);
    return steps;
}

// Genera stringa JSON da un vettore di ProcedureStep
std::string GetJsonResponse(const std::vector<ProcedureStep>& steps) {
    // Esci le virgolette doppie
    std::string jsonBody = "{";
    
    for (size_t i = 0; i < steps.size(); i++) {
        if (i > 0) jsonBody += ",";
        
        jsonBody += "\"step\":";
        jsonBody += "{\"order\":" + std::to_string(steps[i].order);
        jsonBody += ",\"title\":\"" + EscapeJson(steps[i].title) + "\"";
        jsonBody += ",\"instruction\":\"" + EscapeJson(steps[i].instruction) + "\"";
        
        // Escala richiesta
        if (steps[i].escalationRequired) {
            jsonBody += ",\"escalation_required\":true";
        }
        else {
            jsonBody += ",\"escalation_required\":false";
        }
        
        jsonBody += "},\"role\":\"" + EscapeJson(steps[i].escalationRole) + "\"}";
    }
    
    jsonBody += "}";
    return jsonBody;
}

// Funzione per ottenere la risposta di errore HTTP
std::string GetErrorResponse(const std::string& message) {
    std::ostringstream oss;
    oss << R"({"error": "Failed to retrieve troubleshooting steps", "message":"") + EscapeJson(message);
    return oss.str();
}

// Esci virgolette doppie in stringa JSON
std::string EscapeJson(const std::string& text) {
    std::ostringstream oss;
    for (size_t i = 0; i < text.length(); i++) {
        char c = text[i];
        
        if (c == '"') oss << "\\\"";
        else if (c == '\\') oss << "\\\\";
        else if (c == '\n') oss << "\\n";
        else if (c == '\r') oss << "\\r";
        else if (c == '\t') oss << "\\t";
        else oss << c;
    }
    
    return oss.str();
}

// Funzione per ottenere la risposta di errore HTTP
std::string GetErrorResponse(const std::string& message) {
    return R"({"error": "Internal server error", "message":"") + EscapeJson(message);
}
