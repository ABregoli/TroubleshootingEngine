#pragma once

#include <string>
#include <vector>

#include <sqlite3.h>


struct Alarm{
    int id = 0;
    std::string code;
    std::string title;
    std::string description;
    int severity = 0;
};

// Helper per convertire una colonna SQLite in std::string, gestendo NULL
inline std::string getColumnString(sqlite3_stmt* stmt, int colIdx)
{
    const unsigned char* text = sqlite3_column_text(stmt, colIdx);
    if (text == nullptr) {
        return "";
    }
    return reinterpret_cast<const char*>(text);
}

struct ProcedureStep
{
    int id = 0;
    int order = 0;
    std::string title;
    std::string instruction;
    bool escalationRequired = false;
    std::string escalationRole;
    std::string question;        // domanda posta all'operatore (le risposte sono i rami)
    std::string branchSummary;   // riepilogo dei rami (solo visualizzazione)
};

struct Procedure
{
    int id = 0;
    std::string name;
    std::vector<ProcedureStep> steps;
};


/********************* utenti e accessi *********************/

inline const char* ROLE_OPERATORE = "operatore";
inline const char* ROLE_ADDESTRATORE = "addestratore";

struct User
{
    int id = 0;
    std::string username;
    std::string fullName;
    std::string role = "operatore";
    bool active = true;
    std::string lastLogin;
    bool guest = false;             // accesso ospite: nessun account, solo diagnostica

    bool isTrainer() const { return !guest && role == "addestratore"; }
    bool loggedIn() const { return id > 0 || guest; }
    std::string displayName() const { return fullName.empty() ? username : fullName; }
};

struct AccessEvent
{
    std::string timestamp;
    std::string username;
    std::string fullName;
    std::string event;
    int userId = 0;
    std::string uuid;           // identificativo univoco (per non registrare due volte lo stesso evento)
};
