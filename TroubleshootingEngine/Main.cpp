#ifdef _WIN32
// NOMINMAX: windows.h non deve definire le macro min/max, che rompono std::min/std::max
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <WinSock2.h>

#ifdef _MSC_VER
// librerie di sistema richieste da FLTK (con MinGW sono passate dal Makefile)
#pragma comment(lib, "Winmm.lib" )
#pragma comment(lib, "wsock32.lib" )
#pragma comment(lib, "glu32.lib" )
#pragma comment(lib, "uuid.lib" )
#pragma comment(lib, "comctl32.lib" )
#pragma comment(lib, "ws2_32.lib" )
#pragma comment(lib, "Gdiplus.lib" )
#endif
#else
#include <unistd.h>     // readlink, per trovare la cartella dell'eseguibile su Linux
#endif

#include <sqlite3.h>
#include <string>
#include <iostream>
#include <vector>
#include <sstream>
#include <map>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "UiTroubleshootingEngine.h"
#include "SqlObj.h"
#include "UiTable.h"
#include "Auth.h"
#include "DecisionTree.h"
#include "Settings.h"
#include "Credentials.h"
#include "Net.h"
#include "Sync.h"

#include <FL/fl_ask.H>

#include <filesystem>
#include <cstring>


sqlite3 *database;
std::string databasePath;


/********************************************************
******************** UTILITA' SQL ************************
*********************************************************/

/** Esegue uno o piu' statement SQL senza parametri */
bool executeSQL(sqlite3* db, const char* sql)
{
    char* errMsg = nullptr;
    int rc = sqlite3_exec(db, sql, nullptr, nullptr, &errMsg);

    if(rc != SQLITE_OK){
        std::cout << "SQLite Error: " << (errMsg ? errMsg : "?") << std::endl;
        sqlite3_free(errMsg);
        return false;
    }
    return true;
}

/** Prepara uno statement; in caso di errore lo scrive su console e restituisce nullptr */
sqlite3_stmt* prepare(sqlite3* db, const char* sql)
{
    sqlite3_stmt* stmt = nullptr;
    if(sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK){
        std::cout << "SQLite Error: " << sqlite3_errmsg(db) << std::endl;
        sqlite3_finalize(stmt);
        return nullptr;
    }
    return stmt;
}

/** Esegue uno statement gia' preparato e lo finalizza */
bool stepDone(sqlite3_stmt* stmt)
{
    bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

/** Esegue una query che restituisce un intero (es. COUNT) con parametri interi opzionali */
int queryInt(sqlite3* db, const char* sql, int p1 = 0, int p2 = 0, bool bind1 = false, bool bind2 = false)
{
    sqlite3_stmt* stmt = prepare(db, sql);
    if(!stmt) return 0;
    if(bind1) sqlite3_bind_int(stmt, 1, p1);
    if(bind2) sqlite3_bind_int(stmt, 2, p2);
    int value = 0;
    if(sqlite3_step(stmt) == SQLITE_ROW)
        value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

void bindTextOrNull(sqlite3_stmt* stmt, int idx, const std::string& text)
{
    if(text.empty())
        sqlite3_bind_null(stmt, idx);
    else
        sqlite3_bind_text(stmt, idx, text.c_str(), -1, SQLITE_TRANSIENT);
}


/********************************************************
*********************** ALLARMI **************************
*********************************************************/

Alarm readAlarm(sqlite3_stmt* stmt)
{
    Alarm alarm;
    alarm.id = sqlite3_column_int(stmt, 0);
    alarm.code = getColumnString(stmt, 1);
    alarm.title = getColumnString(stmt, 2);
    alarm.description = getColumnString(stmt, 3);
    alarm.severity = sqlite3_column_int(stmt, 4);
    return alarm;
}

/** @brief lettura dell'allarme dal codice; id = 0 se non trovato */
Alarm findByCode(sqlite3 *db, const std::string &code)
{
    Alarm alarm;
    sqlite3_stmt* stmt = prepare(db, "SELECT id,code,title,description,severity FROM alarms WHERE code=?");
    if(!stmt) return alarm;
    sqlite3_bind_text(stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
    if(sqlite3_step(stmt) == SQLITE_ROW)
        alarm = readAlarm(stmt);
    sqlite3_finalize(stmt);
    return alarm;
}

/** @brief lettura dell'allarme dall'id; id = 0 se non trovato */
Alarm findAlarmById(sqlite3 *db, int id)
{
    Alarm alarm;
    sqlite3_stmt* stmt = prepare(db, "SELECT id,code,title,description,severity FROM alarms WHERE id=?");
    if(!stmt) return alarm;
    sqlite3_bind_int(stmt, 1, id);
    if(sqlite3_step(stmt) == SQLITE_ROW)
        alarm = readAlarm(stmt);
    sqlite3_finalize(stmt);
    return alarm;
}

std::vector<Alarm> listAlarms(sqlite3* db)
{
    std::vector<Alarm> alarms;
    sqlite3_stmt* stmt = prepare(db, "SELECT id,code,title,description,severity FROM alarms ORDER BY code");
    if(!stmt) return alarms;
    while(sqlite3_step(stmt) == SQLITE_ROW)
        alarms.push_back(readAlarm(stmt));
    sqlite3_finalize(stmt);
    return alarms;
}

bool insertAlarm(sqlite3* db, const Alarm& alarm, int* newId = nullptr)
{
    sqlite3_stmt* stmt = prepare(db, "INSERT INTO alarms (code,title,description,severity) VALUES (?,?,?,?)");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, alarm.code.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, alarm.title.c_str(), -1, SQLITE_TRANSIENT);
    bindTextOrNull(stmt, 3, alarm.description);
    sqlite3_bind_int(stmt, 4, alarm.severity);
    bool ok = stepDone(stmt);
    if(ok && newId) *newId = static_cast<int>(sqlite3_last_insert_rowid(db));
    return ok;
}

bool updateAlarm(sqlite3* db, const Alarm& alarm)
{
    sqlite3_stmt* stmt = prepare(db, "UPDATE alarms SET code=?, title=?, description=?, severity=? WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, alarm.code.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, alarm.title.c_str(), -1, SQLITE_TRANSIENT);
    bindTextOrNull(stmt, 3, alarm.description);
    sqlite3_bind_int(stmt, 4, alarm.severity);
    sqlite3_bind_int(stmt, 5, alarm.id);
    return stepDone(stmt);
}

/** @brief elimina l'allarme e i suoi collegamenti; lo storico (alarm_code) resta invariato */
bool deleteAlarm(sqlite3* db, int alarmId)
{
    if(!executeSQL(db, "BEGIN TRANSACTION;")) return false;

    sqlite3_stmt* s1 = prepare(db, "DELETE FROM alarm_procedure WHERE alarm_id=?");
    sqlite3_stmt* s2 = prepare(db, "DELETE FROM alarms WHERE id=?");
    bool ok = s1 && s2;
    if(ok){
        sqlite3_bind_int(s1, 1, alarmId);
        sqlite3_bind_int(s2, 1, alarmId);
        ok = stepDone(s1);
        s1 = nullptr;
        ok = ok && stepDone(s2);
        s2 = nullptr;
    }
    sqlite3_finalize(s1);
    sqlite3_finalize(s2);

    executeSQL(db, ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}

int countLinksForAlarm(sqlite3* db, int alarmId)
{
    return queryInt(db, "SELECT COUNT(*) FROM alarm_procedure WHERE alarm_id=?", alarmId, 0, true);
}

int countSessionsForAlarm(sqlite3* db, const std::string& code)
{
    sqlite3_stmt* stmt = prepare(db, "SELECT COUNT(*) FROM diagnostic_sessions WHERE alarm_code=?");
    if(!stmt) return 0;
    sqlite3_bind_text(stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
    int n = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : 0;
    sqlite3_finalize(stmt);
    return n;
}

/** @brief descrizioni dei livelli di gravita' (tabella severity) */
std::map<int, std::string> loadSeverities(sqlite3* db)
{
    std::map<int, std::string> result;
    sqlite3_stmt* stmt = prepare(db, "SELECT id, description FROM severity ORDER BY id");
    if(!stmt) return result;
    while(sqlite3_step(stmt) == SQLITE_ROW)
        result[sqlite3_column_int(stmt, 0)] = getColumnString(stmt, 1);
    sqlite3_finalize(stmt);
    return result;
}

std::vector<std::string> listRoles(sqlite3* db)
{
    std::vector<std::string> roles;
    sqlite3_stmt* stmt = prepare(db, "SELECT user_role FROM role ORDER BY user_role");
    if(!stmt) return roles;
    while(sqlite3_step(stmt) == SQLITE_ROW){
        std::string r = getColumnString(stmt, 0);
        if(!r.empty()) roles.push_back(r);
    }
    sqlite3_finalize(stmt);
    return roles;
}


/********************************************************
********************** PROCEDURE *************************
*********************************************************/

struct ProcedureInfo
{
    int id = 0;
    std::string name;
    int stepCount = 0;
    int alarmCount = 0;
};

std::vector<ProcedureInfo> listProcedures(sqlite3* db)
{
    std::vector<ProcedureInfo> result;
    sqlite3_stmt* stmt = prepare(db,
        "SELECT p.id, p.name, "
        "(SELECT COUNT(*) FROM procedure_steps s WHERE s.procedure_id = p.id), "
        "(SELECT COUNT(*) FROM alarm_procedure ap WHERE ap.procedure_id = p.id) "
        "FROM procedures p ORDER BY p.name");
    if(!stmt) return result;
    while(sqlite3_step(stmt) == SQLITE_ROW){
        ProcedureInfo info;
        info.id = sqlite3_column_int(stmt, 0);
        info.name = getColumnString(stmt, 1);
        info.stepCount = sqlite3_column_int(stmt, 2);
        info.alarmCount = sqlite3_column_int(stmt, 3);
        result.push_back(info);
    }
    sqlite3_finalize(stmt);
    return result;
}

/** @brief id della procedura con quel nome, 0 se non esiste */
int findProcedureByName(sqlite3* db, const std::string& name)
{
    sqlite3_stmt* stmt = prepare(db, "SELECT id FROM procedures WHERE name = ?");
    if(!stmt) return 0;
    sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    int id = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : 0;
    sqlite3_finalize(stmt);
    return id;
}

bool insertProcedure(sqlite3* db, const std::string& name, int& procedureId)
{
    sqlite3_stmt* stmt = prepare(db, "INSERT INTO procedures(name) VALUES(?)");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = stepDone(stmt);
    if(ok) procedureId = static_cast<int>(sqlite3_last_insert_rowid(db));
    return ok;
}

bool renameProcedure(sqlite3* db, int procedureId, const std::string& name)
{
    sqlite3_stmt* stmt = prepare(db, "UPDATE procedures SET name=? WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, procedureId);
    return stepDone(stmt);
}

/** @brief elimina procedura, passi e collegamenti agli allarmi */
bool deleteProcedure(sqlite3* db, int procedureId)
{
    if(!executeSQL(db, "BEGIN TRANSACTION;")) return false;
    const char* sqls[] = {
        "DELETE FROM step_branches WHERE step_id IN (SELECT id FROM procedure_steps WHERE procedure_id=?)",
        "DELETE FROM procedure_steps WHERE procedure_id=?",
        "DELETE FROM alarm_procedure WHERE procedure_id=?",
        "DELETE FROM procedures WHERE id=?"
    };
    bool ok = true;
    for(const char* sql : sqls){
        sqlite3_stmt* stmt = prepare(db, sql);
        if(!stmt){ ok = false; break; }
        sqlite3_bind_int(stmt, 1, procedureId);
        if(!stepDone(stmt)){ ok = false; break; }
    }
    executeSQL(db, ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}

/** @brief procedura collegata a un allarme
*
* Restituisce la prima procedura (id piu' basso) collegata all'allarme con i suoi step
* ordinati per step_order. Se l'allarme non ha procedure con step, procedure.id vale 0.
*/
Procedure loadFromAlarmId(sqlite3* db, int alarmId)
{
    Procedure procedure;

    sqlite3_stmt* stmt = prepare(db,
        "SELECT p.id, p.name, s.id, s.step_order, s.title, s.instruction, "
        "s.escalation_required, s.escalation_role "
        "FROM procedures p "
        "JOIN alarm_procedure ap ON p.id = ap.procedure_id "
        "JOIN procedure_steps s ON p.id = s.procedure_id "
        "WHERE ap.alarm_id=? "
        "ORDER BY p.id, s.step_order");
    if(!stmt) return procedure;

    sqlite3_bind_int(stmt, 1, alarmId);

    bool firstRow = true;

    while(sqlite3_step(stmt) == SQLITE_ROW)
    {
        int procedureId = sqlite3_column_int(stmt, 0);

        if(firstRow){
            procedure.id = procedureId;
            procedure.name = getColumnString(stmt, 1);
            firstRow = false;
        }
        else if(procedureId != procedure.id){
            break; // solo la prima procedura collegata
        }

        ProcedureStep step;
        step.id = sqlite3_column_int(stmt, 2);
        step.order = sqlite3_column_int(stmt, 3);
        step.title = getColumnString(stmt, 4);
        step.instruction = getColumnString(stmt, 5);
        step.escalationRequired = sqlite3_column_int(stmt, 6) != 0;
        step.escalationRole = getColumnString(stmt, 7);

        procedure.steps.push_back(step);
    }

    sqlite3_finalize(stmt);

    return procedure;
}


/********************************************************
************************ PASSI ***************************
*********************************************************/

std::vector<ProcedureStep> loadProcedureSteps(sqlite3* db, int procedureId)
{
    std::vector<ProcedureStep> steps;

    sqlite3_stmt* stmt = prepare(db,
        "SELECT id, step_order, title, instruction, escalation_required, escalation_role, question "
        "FROM procedure_steps WHERE procedure_id = ? ORDER BY step_order");
    if(!stmt) return steps;

    sqlite3_bind_int(stmt, 1, procedureId);

    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        ProcedureStep step;
        step.id = sqlite3_column_int(stmt, 0);
        step.order = sqlite3_column_int(stmt, 1);
        step.title = getColumnString(stmt, 2);
        step.instruction = getColumnString(stmt, 3);
        step.escalationRequired = sqlite3_column_int(stmt, 4) != 0;
        step.escalationRole = getColumnString(stmt, 5);
        step.question = getColumnString(stmt, 6);
        steps.push_back(step);
    }

    sqlite3_finalize(stmt);

    // riepilogo dei rami di ogni passo (es. "SI -> 2, NO -> Escalation")
    std::map<int, std::string> summary;
    sqlite3_stmt* b = prepare(db,
        "SELECT b.step_id, b.label, t.step_order, b.outcome FROM step_branches b "
        "JOIN procedure_steps s ON s.id = b.step_id "
        "LEFT JOIN procedure_steps t ON t.id = b.next_step_id "
        "WHERE s.procedure_id = ? ORDER BY b.step_id, b.sort_order, b.id");
    if(b){
        sqlite3_bind_int(b, 1, procedureId);
        while(sqlite3_step(b) == SQLITE_ROW){
            std::string& text = summary[sqlite3_column_int(b, 0)];
            if(!text.empty()) text += ", ";
            std::string outcome = getColumnString(b, 3);
            text += getColumnString(b, 1) + " -> " +
                    (outcome == "RISOLTO" ? std::string("Risolto") :
                     outcome == "ESCALATION" ? std::string("Escalation") :
                     std::to_string(sqlite3_column_int(b, 2)));
        }
        sqlite3_finalize(b);
    }
    for(ProcedureStep& st : steps){
        auto it = summary.find(st.id);
        st.branchSummary = it != summary.end() ? it->second : "";
    }

    return steps;
}

int countSteps(sqlite3* db, int procedureId)
{
    return queryInt(db, "SELECT COUNT(*) FROM procedure_steps WHERE procedure_id=?", procedureId, 0, true);
}

bool stepOrderExists(sqlite3* db, int procedureId, int stepOrder)
{
    return queryInt(db, "SELECT COUNT(*) FROM procedure_steps WHERE procedure_id=? AND step_order=?",
                    procedureId, stepOrder, true, true) > 0;
}

/** @brief sposta di delta (+1/-1) i passi con ordine nell'intervallo [from, to]
*
* Usa valori negativi temporanei per non violare l'indice unico (procedure_id, step_order).
*/
bool shiftSteps(sqlite3* db, int procedureId, int from, int to, int delta)
{
    sqlite3_stmt* s1 = prepare(db,
        "UPDATE procedure_steps SET step_order = -(step_order + ?) "
        "WHERE procedure_id = ? AND step_order BETWEEN ? AND ?");
    if(!s1) return false;
    sqlite3_bind_int(s1, 1, delta);
    sqlite3_bind_int(s1, 2, procedureId);
    sqlite3_bind_int(s1, 3, from);
    sqlite3_bind_int(s1, 4, to);
    if(!stepDone(s1)) return false;

    sqlite3_stmt* s2 = prepare(db,
        "UPDATE procedure_steps SET step_order = -step_order WHERE procedure_id = ? AND step_order < 0");
    if(!s2) return false;
    sqlite3_bind_int(s2, 1, procedureId);
    return stepDone(s2);
}

/** @brief inserisce un passo nella posizione indicata, spostando in avanti i successivi */
bool insertStepAt(sqlite3* db, int procedureId, int order, const ProcedureStep& step, int* newId = nullptr)
{
    int count = countSteps(db, procedureId);
    if(order < 1) order = 1;
    if(order > count + 1) order = count + 1;

    if(!executeSQL(db, "BEGIN TRANSACTION;")) return false;

    bool ok = true;
    if(order <= count)
        ok = shiftSteps(db, procedureId, order, count, +1);

    if(ok){
        sqlite3_stmt* stmt = prepare(db,
            "INSERT INTO procedure_steps "
            "(procedure_id, step_order, title, instruction, escalation_required, escalation_role, question) "
            "VALUES(?,?,?,?,?,?,?)");
        ok = stmt != nullptr;
        if(ok){
            sqlite3_bind_int(stmt, 1, procedureId);
            sqlite3_bind_int(stmt, 2, order);
            sqlite3_bind_text(stmt, 3, step.title.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(stmt, 4, step.instruction.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(stmt, 5, step.escalationRequired ? 1 : 0);
            bindTextOrNull(stmt, 6, step.escalationRole);
            bindTextOrNull(stmt, 7, step.question);
            ok = stepDone(stmt);
            if(ok && newId) *newId = static_cast<int>(sqlite3_last_insert_rowid(db));
        }
    }

    executeSQL(db, ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}

/** @brief aggiorna testo, escalation e ruolo di un passo (non la posizione) */
bool updateStep(sqlite3* db, const ProcedureStep& step)
{
    sqlite3_stmt* stmt = prepare(db,
        "UPDATE procedure_steps SET title=?, instruction=?, escalation_required=?, escalation_role=?, question=? WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, step.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, step.instruction.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, step.escalationRequired ? 1 : 0);
    bindTextOrNull(stmt, 4, step.escalationRole);
    bindTextOrNull(stmt, 5, step.question);
    sqlite3_bind_int(stmt, 6, step.id);
    return stepDone(stmt);
}

/** @brief legge procedura e posizione di un passo; false se non esiste */
bool getStepPosition(sqlite3* db, int stepId, int& procedureId, int& order)
{
    sqlite3_stmt* stmt = prepare(db, "SELECT procedure_id, step_order FROM procedure_steps WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_int(stmt, 1, stepId);
    bool found = sqlite3_step(stmt) == SQLITE_ROW;
    if(found){
        procedureId = sqlite3_column_int(stmt, 0);
        order = sqlite3_column_int(stmt, 1);
    }
    sqlite3_finalize(stmt);
    return found;
}

bool setStepOrder(sqlite3* db, int stepId, int order)
{
    sqlite3_stmt* stmt = prepare(db, "UPDATE procedure_steps SET step_order=? WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_int(stmt, 1, order);
    sqlite3_bind_int(stmt, 2, stepId);
    return stepDone(stmt);
}

/** @brief sposta un passo nella posizione newOrder, riordinando gli altri */
bool moveStepTo(sqlite3* db, int stepId, int newOrder)
{
    int procedureId = 0, oldOrder = 0;
    if(!getStepPosition(db, stepId, procedureId, oldOrder)) return false;

    int count = countSteps(db, procedureId);
    if(newOrder < 1) newOrder = 1;
    if(newOrder > count) newOrder = count;
    if(newOrder == oldOrder) return true;

    if(!executeSQL(db, "BEGIN TRANSACTION;")) return false;

    bool ok = setStepOrder(db, stepId, 0);   // posizione temporanea libera
    if(ok){
        if(newOrder < oldOrder)
            ok = shiftSteps(db, procedureId, newOrder, oldOrder - 1, +1);
        else
            ok = shiftSteps(db, procedureId, oldOrder + 1, newOrder, -1);
    }
    ok = ok && setStepOrder(db, stepId, newOrder);

    executeSQL(db, ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}

/** @brief elimina un passo e ricompatta la numerazione dei successivi */
bool deleteStep(sqlite3* db, int stepId)
{
    int procedureId = 0, order = 0;
    if(!getStepPosition(db, stepId, procedureId, order)) return false;

    int count = countSteps(db, procedureId);

    if(!executeSQL(db, "BEGIN TRANSACTION;")) return false;

    // prima i rami del passo e quelli che puntano al passo, poi il passo
    sqlite3_stmt* s1 = prepare(db, "DELETE FROM step_branches WHERE step_id=?1 OR next_step_id=?1");
    bool ok = s1 != nullptr;
    if(ok){
        sqlite3_bind_int(s1, 1, stepId);
        ok = stepDone(s1);
    }
    if(ok){
        sqlite3_stmt* s2 = prepare(db, "DELETE FROM procedure_steps WHERE id=?");
        ok = s2 != nullptr;
        if(ok){
            sqlite3_bind_int(s2, 1, stepId);
            ok = stepDone(s2);
        }
    }
    if(ok && order < count)
        ok = shiftSteps(db, procedureId, order + 1, count, -1);

    executeSQL(db, ok ? "COMMIT;" : "ROLLBACK;");
    return ok;
}


/********************************************************
***************** RAMI (ALBERO DECISIONALE) **************
*********************************************************/

/** Ramo di un passo: porta a un altro passo (nextStepId) oppure a una fine (outcome RISOLTO / ESCALATION) */
struct StepBranch
{
    int id = 0;
    int stepId = 0;
    std::string label;
    int nextStepId = 0;
    std::string outcome;
    int sortOrder = 0;
};

StepBranch readBranch(sqlite3_stmt* stmt)
{
    StepBranch b;
    b.id = sqlite3_column_int(stmt, 0);
    b.stepId = sqlite3_column_int(stmt, 1);
    b.label = getColumnString(stmt, 2);
    b.nextStepId = sqlite3_column_int(stmt, 3);
    b.outcome = getColumnString(stmt, 4);
    b.sortOrder = sqlite3_column_int(stmt, 5);
    return b;
}

std::vector<StepBranch> loadBranches(sqlite3* db, int stepId)
{
    std::vector<StepBranch> result;
    sqlite3_stmt* stmt = prepare(db,
        "SELECT id, step_id, label, next_step_id, outcome, sort_order FROM step_branches "
        "WHERE step_id=? ORDER BY sort_order, id");
    if(!stmt) return result;
    sqlite3_bind_int(stmt, 1, stepId);
    while(sqlite3_step(stmt) == SQLITE_ROW)
        result.push_back(readBranch(stmt));
    sqlite3_finalize(stmt);
    return result;
}

/** @brief rami di tutti i passi di una procedura, raggruppati per passo */
std::map<int, std::vector<StepBranch>> loadProcedureBranches(sqlite3* db, int procedureId)
{
    std::map<int, std::vector<StepBranch>> result;
    sqlite3_stmt* stmt = prepare(db,
        "SELECT b.id, b.step_id, b.label, b.next_step_id, b.outcome, b.sort_order FROM step_branches b "
        "JOIN procedure_steps s ON s.id = b.step_id WHERE s.procedure_id=? ORDER BY b.step_id, b.sort_order, b.id");
    if(!stmt) return result;
    sqlite3_bind_int(stmt, 1, procedureId);
    while(sqlite3_step(stmt) == SQLITE_ROW){
        StepBranch b = readBranch(stmt);
        result[b.stepId].push_back(b);
    }
    sqlite3_finalize(stmt);
    return result;
}

void bindBranchTarget(sqlite3_stmt* stmt, int idxNext, int idxOutcome, const StepBranch& b)
{
    if(b.nextStepId > 0) sqlite3_bind_int(stmt, idxNext, b.nextStepId); else sqlite3_bind_null(stmt, idxNext);
    bindTextOrNull(stmt, idxOutcome, b.nextStepId > 0 ? std::string() : b.outcome);
}

bool insertBranch(sqlite3* db, StepBranch& b)
{
    b.sortOrder = queryInt(db, "SELECT COALESCE(MAX(sort_order), 0) + 1 FROM step_branches WHERE step_id=?", b.stepId, 0, true);
    sqlite3_stmt* stmt = prepare(db,
        "INSERT INTO step_branches (step_id, label, next_step_id, outcome, sort_order) VALUES (?,?,?,?,?)");
    if(!stmt) return false;
    sqlite3_bind_int(stmt, 1, b.stepId);
    sqlite3_bind_text(stmt, 2, b.label.c_str(), -1, SQLITE_TRANSIENT);
    bindBranchTarget(stmt, 3, 4, b);
    sqlite3_bind_int(stmt, 5, b.sortOrder);
    bool ok = stepDone(stmt);
    if(ok) b.id = static_cast<int>(sqlite3_last_insert_rowid(db));
    return ok;
}

bool updateBranch(sqlite3* db, const StepBranch& b)
{
    sqlite3_stmt* stmt = prepare(db, "UPDATE step_branches SET label=?, next_step_id=?, outcome=? WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, b.label.c_str(), -1, SQLITE_TRANSIENT);
    bindBranchTarget(stmt, 2, 3, b);
    sqlite3_bind_int(stmt, 4, b.id);
    return stepDone(stmt);
}

/** @brief true se almeno un passo della procedura ha rami espliciti.
*
* Solo le procedure SENZA rami proseguono automaticamente al passo con ordine successivo;
* in quelle con diramazioni ogni collegamento e' esplicito.
*/
bool procedureHasBranches(sqlite3* db, int procedureId)
{
    return queryInt(db,
        "SELECT COUNT(*) FROM step_branches b JOIN procedure_steps s ON s.id = b.step_id WHERE s.procedure_id=?",
        procedureId, 0, true) > 0;
}

bool deleteBranch(sqlite3* db, int branchId)
{
    sqlite3_stmt* stmt = prepare(db, "DELETE FROM step_branches WHERE id=?");
    if(!stmt) return false;
    sqlite3_bind_int(stmt, 1, branchId);
    return stepDone(stmt);
}


/********************************************************
******************* COLLEGAMENTI *************************
*********************************************************/

struct LinkInfo
{
    int alarmId = 0;
    int procedureId = 0;
    std::string alarmCode;
    std::string alarmTitle;
    std::string procedureName;
};

std::vector<LinkInfo> listLinks(sqlite3* db)
{
    std::vector<LinkInfo> links;
    sqlite3_stmt* stmt = prepare(db,
        "SELECT ap.alarm_id, ap.procedure_id, a.code, a.title, p.name "
        "FROM alarm_procedure ap "
        "JOIN alarms a ON a.id = ap.alarm_id "
        "JOIN procedures p ON p.id = ap.procedure_id "
        "ORDER BY a.code, p.name");
    if(!stmt) return links;
    while(sqlite3_step(stmt) == SQLITE_ROW){
        LinkInfo l;
        l.alarmId = sqlite3_column_int(stmt, 0);
        l.procedureId = sqlite3_column_int(stmt, 1);
        l.alarmCode = getColumnString(stmt, 2);
        l.alarmTitle = getColumnString(stmt, 3);
        l.procedureName = getColumnString(stmt, 4);
        links.push_back(l);
    }
    sqlite3_finalize(stmt);
    return links;
}

bool linkAlarmProcedure(sqlite3* db, int alarmId, int procedureId)
{
    sqlite3_stmt* stmt = prepare(db, "INSERT OR IGNORE INTO alarm_procedure (alarm_id,procedure_id) VALUES(?,?)");
    if(!stmt) return false;
    sqlite3_bind_int(stmt, 1, alarmId);
    sqlite3_bind_int(stmt, 2, procedureId);
    return stepDone(stmt);
}

bool unlinkAlarmProcedure(sqlite3* db, int alarmId, int procedureId)
{
    sqlite3_stmt* stmt = prepare(db, "DELETE FROM alarm_procedure WHERE alarm_id=? AND procedure_id=?");
    if(!stmt) return false;
    sqlite3_bind_int(stmt, 1, alarmId);
    sqlite3_bind_int(stmt, 2, procedureId);
    return stepDone(stmt);
}


/********************************************************
**************** SESSIONI DIAGNOSTICHE ********************
*********************************************************/

/** @brief apre una sessione diagnostica; restituisce l'id della sessione o -1 */
int startDiagnosticSession(sqlite3* db, const std::string& alarmCode, const std::string& operatorName, int procedureId,
                           int userId)
{
    sqlite3_stmt* stmt = prepare(db,
        "INSERT INTO diagnostic_sessions (alarm_code, operator_name, procedure_id, step_order, start_time, user_id) "
        "VALUES(?, ?, ?, 1, datetime('now','localtime'), ?)");
    if(!stmt) return -1;
    sqlite3_bind_text(stmt, 1, alarmCode.c_str(), -1, SQLITE_TRANSIENT);
    bindTextOrNull(stmt, 2, operatorName);
    sqlite3_bind_int(stmt, 3, procedureId);
    if(userId > 0) sqlite3_bind_int(stmt, 4, userId); else sqlite3_bind_null(stmt, 4);
    if(!stepDone(stmt)) return -1;
    return static_cast<int>(sqlite3_last_insert_rowid(db));
}

/** @brief memorizza l'ultimo passo raggiunto e il percorso seguito (es. "1 [SI] 2 [NO] 4") */
void updateSessionStep(sqlite3* db, int sessionId, int stepOrder, const std::string& path)
{
    sqlite3_stmt* stmt = prepare(db, "UPDATE diagnostic_sessions SET step_order=?, path=? WHERE id=?");
    if(!stmt) return;
    sqlite3_bind_int(stmt, 1, stepOrder);
    bindTextOrNull(stmt, 2, path);
    sqlite3_bind_int(stmt, 3, sessionId);
    stepDone(stmt);
}

/** @brief chiude la sessione registrando esito, ora di fine ed eventuale escalation */
bool closeDiagnosticSession(sqlite3* db, int sessionId, const std::string& result,
                            const std::string& escalationRole = "", const std::string& notes = "")
{
    sqlite3_stmt* stmt = prepare(db,
        "UPDATE diagnostic_sessions "
        "SET end_time = datetime('now','localtime'), result = ?, escalation_role = ?, notes = ? "
        "WHERE id = ? AND end_time IS NULL");
    if(!stmt) return false;
    sqlite3_bind_text(stmt, 1, result.c_str(), -1, SQLITE_TRANSIENT);
    bindTextOrNull(stmt, 2, escalationRole);
    bindTextOrNull(stmt, 3, notes);
    sqlite3_bind_int(stmt, 4, sessionId);
    bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db) == 1;
    sqlite3_finalize(stmt);
    return ok;
}

std::string formatDuration(int seconds)
{
    if(seconds < 0) return "";
    char buffer[32];
    if(seconds >= 3600)
        snprintf(buffer, sizeof(buffer), "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60, seconds % 60);
    else
        snprintf(buffer, sizeof(buffer), "%d:%02d", seconds / 60, seconds % 60);
    return buffer;
}

/** @brief storico sessioni, piu' recenti per prime; codeFilter = parte del codice allarme */
std::vector<SessionRow> listSessions(sqlite3* db, const std::string& codeFilter)
{
    std::vector<SessionRow> rows;
    sqlite3_stmt* stmt = prepare(db,
        "SELECT s.id, s.alarm_code, s.operator_name, p.name, s.start_time, s.end_time, "
        "CASE WHEN s.end_time IS NULL THEN -1 "
        "ELSE CAST(ROUND((julianday(s.end_time) - julianday(s.start_time)) * 86400) AS INTEGER) END, "
        "s.result, s.escalation_role, s.notes, s.path "
        "FROM diagnostic_sessions s "
        "LEFT JOIN procedures p ON p.id = s.procedure_id "
        "WHERE (? = '' OR s.alarm_code LIKE '%' || ? || '%') "
        "ORDER BY s.id DESC");
    if(!stmt) return rows;
    sqlite3_bind_text(stmt, 1, codeFilter.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, codeFilter.c_str(), -1, SQLITE_TRANSIENT);
    while(sqlite3_step(stmt) == SQLITE_ROW){
        SessionRow r;
        r.id = sqlite3_column_int(stmt, 0);
        r.alarmCode = getColumnString(stmt, 1);
        r.operatorName = getColumnString(stmt, 2);
        r.procedureName = getColumnString(stmt, 3);
        r.startTime = getColumnString(stmt, 4);
        r.endTime = getColumnString(stmt, 5);
        r.duration = formatDuration(sqlite3_column_int(stmt, 6));
        r.result = getColumnString(stmt, 7);
        r.escalationRole = getColumnString(stmt, 8);
        r.notes = getColumnString(stmt, 9);
        r.path = getColumnString(stmt, 10);
        rows.push_back(r);
    }
    sqlite3_finalize(stmt);
    return rows;
}


/********************************************************
******************* UTENTI E ACCESSI *********************
*********************************************************/

std::string roleLabel(const std::string& role)
{
    return role == "addestratore" ? "Addestratore" : "Operatore";
}

/* Utenti, password e registro accessi passano dal servizio credenziali (Credentials.h), che usa
   l'archivio scelto in Impostazioni (database locale, file SQLite esterno, ODBC, server) e, se l'archivio
   non risponde, la cache locale per lavorare offline. */

AppSettings appSettings;            // impostazioni lette all'avvio (TroubleshootingEngine.ini)
CredentialService credentials;      // archivio credenziali in uso
tesync::SyncServer syncServer;      // modalita' server
tesync::SyncClient syncClient;      // modalita' client

std::vector<User> listUsers() { return credentials.listUsers(); }

User findUserById(int id)
{
    User u;
    if (id <= 0 || !credentials.findUserById(id, u)) { u = User(); u.id = 0; }
    return u;
}

/** @brief utente dal nome (senza distinzione maiuscole/minuscole); id = 0 se non esiste */
User findUserByName(const std::string& username)
{
    User u;
    if (!credentials.findUserByName(username, u)) { u = User(); u.id = 0; }
    return u;
}

/** @brief numero di addestratori attivi; -1 se l'archivio non risponde e non c'e' cache */
int countActiveTrainers() { return credentials.countActiveTrainers(); }

bool createUser(User& user, const std::string& password) { return credentials.createUser(user, password); }
bool updateUser(const User& user) { return credentials.updateUser(user); }
bool setUserPassword(int userId, const std::string& password) { return credentials.setPassword(userId, password); }

/** @brief registra un evento di accesso: LOGIN, LOGIN_FALLITO, LOGIN_OFFLINE, LOGOUT, LOGIN_OSPITE */
void logAccess(int userId, const std::string& username, const std::string& event)
{
    credentials.logAccess(userId, username, event);
}

std::vector<AccessEvent> listAccessLog(int limit) { return credentials.listAccessLog(limit); }

/** @brief ultimo errore dell'archivio credenziali (per i messaggi all'utente) */
const char* credError() { return credentials.lastError.c_str(); }


/********************************************************
***************** SCHEMA E MIGRAZIONI *********************
*********************************************************/

int getUserVersion(sqlite3* db)
{
    return queryInt(db, "PRAGMA user_version");
}

/** @brief Migrazioni dello schema (PRAGMA user_version)
*
* v1: alarms senza FOREIGN KEY su severity (CHECK 0..4); role con PRIMARY KEY e senza righe vuote;
*     passi rinumerati 1..n con indice unico (procedure_id, step_order); indice unico su alarm_procedure
* v2: diagnostic_sessions con operatore, procedura, ultimo passo, ruolo di escalation e note
* v3: utenti con login (users), registro accessi (access_log), utente della sessione diagnostica
* v4: rami dei passi (step_branches) per l'albero decisionale, percorso seguito nella sessione
* v5: domanda posta all'operatore in ogni passo (procedure_steps.question)
* v6: sincronizzazione client/server (te_sync, uuid e sync_pending in diagnostic_sessions e access_log),
*     cache degli account per l'accesso offline (cached_users)
*/
bool EnsureSyncTriggers(sqlite3* db);
bool MigrateDatabase(sqlite3* db)
{
    int version = getUserVersion(db);

    if(version < 1){
        const char* migrationV1 =
        R"(
        BEGIN TRANSACTION;

        CREATE TABLE alarms_v1
        (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            code TEXT UNIQUE NOT NULL,
            title TEXT NOT NULL,
            description TEXT,
            severity INTEGER CHECK(severity >= 0 AND severity <= 4)
        );
        INSERT INTO alarms_v1 (id, code, title, description, severity)
            SELECT id, code, title, description,
                   CASE WHEN severity BETWEEN 0 AND 4 THEN severity ELSE NULL END
            FROM alarms;
        DROP TABLE alarms;
        ALTER TABLE alarms_v1 RENAME TO alarms;

        CREATE TABLE role_v1
        (
            user_role TEXT PRIMARY KEY NOT NULL,
            department TEXT
        );
        INSERT OR IGNORE INTO role_v1 (user_role, department)
            SELECT TRIM(user_role), department FROM role
            WHERE user_role IS NOT NULL AND TRIM(user_role) <> '';
        DROP TABLE role;
        ALTER TABLE role_v1 RENAME TO role;

        CREATE TEMP TABLE step_map AS
            SELECT id, ROW_NUMBER() OVER (PARTITION BY procedure_id ORDER BY step_order, id) AS new_order
            FROM procedure_steps;
        UPDATE procedure_steps
            SET step_order = (SELECT new_order FROM step_map WHERE step_map.id = procedure_steps.id);
        DROP TABLE step_map;
        CREATE UNIQUE INDEX IF NOT EXISTS ux_procedure_steps_order
            ON procedure_steps(procedure_id, step_order);

        DELETE FROM alarm_procedure
            WHERE rowid NOT IN (SELECT MIN(rowid) FROM alarm_procedure GROUP BY alarm_id, procedure_id);
        CREATE UNIQUE INDEX IF NOT EXISTS ux_alarm_procedure
            ON alarm_procedure(alarm_id, procedure_id);

        PRAGMA user_version = 1;

        COMMIT;
        )";

        if(!executeSQL(db, migrationV1)){
            executeSQL(db, "ROLLBACK;");
            std::cout << "Migrazione database alla versione 1 fallita\n";
            return false;
        }
        std::cout << "Database migrato alla versione 1\n";
    }

    if(getUserVersion(db) < 2){
        const char* migrationV2 =
        R"(
        BEGIN TRANSACTION;
        ALTER TABLE diagnostic_sessions ADD COLUMN operator_name TEXT;
        ALTER TABLE diagnostic_sessions ADD COLUMN procedure_id INTEGER;
        ALTER TABLE diagnostic_sessions ADD COLUMN step_order INTEGER;
        ALTER TABLE diagnostic_sessions ADD COLUMN escalation_role TEXT;
        ALTER TABLE diagnostic_sessions ADD COLUMN notes TEXT;
        PRAGMA user_version = 2;
        COMMIT;
        )";

        if(!executeSQL(db, migrationV2)){
            executeSQL(db, "ROLLBACK;");
            std::cout << "Migrazione database alla versione 2 fallita\n";
            return false;
        }
        std::cout << "Database migrato alla versione 2\n";
    }

    if(getUserVersion(db) < 3){
        const char* migrationV3 =
        R"(
        BEGIN TRANSACTION;
        CREATE TABLE IF NOT EXISTS users
        (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            username TEXT NOT NULL UNIQUE COLLATE NOCASE,
            full_name TEXT,
            role TEXT NOT NULL CHECK(role IN ('operatore', 'addestratore')),
            password_hash TEXT NOT NULL,
            active INTEGER NOT NULL DEFAULT 1,
            created_at DATETIME,
            last_login DATETIME
        );
        CREATE TABLE IF NOT EXISTS access_log
        (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            user_id INTEGER,
            username TEXT,
            event TEXT NOT NULL,
            timestamp DATETIME,
            FOREIGN KEY(user_id) REFERENCES users(id)
        );
        ALTER TABLE diagnostic_sessions ADD COLUMN user_id INTEGER;
        PRAGMA user_version = 3;
        COMMIT;
        )";

        if(!executeSQL(db, migrationV3)){
            executeSQL(db, "ROLLBACK;");
            std::cout << "Migrazione database alla versione 3 fallita\n";
            return false;
        }
        std::cout << "Database migrato alla versione 3\n";
    }

    if(getUserVersion(db) < 4){
        const char* migrationV4 =
        R"(
        BEGIN TRANSACTION;
        CREATE TABLE IF NOT EXISTS step_branches
        (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            step_id INTEGER NOT NULL,
            label TEXT NOT NULL,
            next_step_id INTEGER,
            outcome TEXT CHECK(outcome IS NULL OR outcome IN ('RISOLTO', 'ESCALATION')),
            sort_order INTEGER NOT NULL DEFAULT 0,
            CHECK((next_step_id IS NULL) <> (outcome IS NULL)),
            FOREIGN KEY(step_id) REFERENCES procedure_steps(id),
            FOREIGN KEY(next_step_id) REFERENCES procedure_steps(id)
        );
        CREATE INDEX IF NOT EXISTS ix_step_branches_step ON step_branches(step_id);
        ALTER TABLE diagnostic_sessions ADD COLUMN path TEXT;
        PRAGMA user_version = 4;
        COMMIT;
        )";

        if(!executeSQL(db, migrationV4)){
            executeSQL(db, "ROLLBACK;");
            std::cout << "Migrazione database alla versione 4 fallita\n";
            return false;
        }
        std::cout << "Database migrato alla versione 4\n";
    }

    if(getUserVersion(db) < 5){
        const char* migrationV5 =
        R"(
        BEGIN TRANSACTION;
        ALTER TABLE procedure_steps ADD COLUMN question TEXT;
        PRAGMA user_version = 5;
        COMMIT;
        )";

        if(!executeSQL(db, migrationV5)){
            executeSQL(db, "ROLLBACK;");
            std::cout << "Migrazione database alla versione 5 fallita\n";
            return false;
        }
        std::cout << "Database migrato alla versione 5\n";
    }

    if(getUserVersion(db) < 6){
        const char* migrationV6 =
        R"(
        BEGIN TRANSACTION;
        CREATE TABLE IF NOT EXISTS te_sync
        (
            key TEXT PRIMARY KEY,
            value INTEGER NOT NULL
        );
        INSERT OR IGNORE INTO te_sync (key, value) VALUES
            ('change_seq', 0), ('applying', 0), ('published_seq', 0), ('base_revision', -1),
            ('session_seq', 0), ('server_session_seq', -1);
        ALTER TABLE diagnostic_sessions ADD COLUMN uuid TEXT;
        ALTER TABLE diagnostic_sessions ADD COLUMN sync_pending INTEGER NOT NULL DEFAULT 0;
        UPDATE diagnostic_sessions SET uuid = lower(hex(randomblob(16))) WHERE uuid IS NULL;
        CREATE UNIQUE INDEX IF NOT EXISTS ux_diagnostic_sessions_uuid ON diagnostic_sessions(uuid);
        ALTER TABLE access_log ADD COLUMN uuid TEXT;
        ALTER TABLE access_log ADD COLUMN sync_pending INTEGER NOT NULL DEFAULT 0;
        UPDATE access_log SET uuid = lower(hex(randomblob(16))) WHERE uuid IS NULL;
        CREATE INDEX IF NOT EXISTS ix_access_log_uuid ON access_log(uuid);
        CREATE TABLE IF NOT EXISTS cached_users
        (
            backend_key TEXT NOT NULL,
            id INTEGER NOT NULL,
            username TEXT NOT NULL,
            full_name TEXT,
            role TEXT NOT NULL,
            active INTEGER NOT NULL DEFAULT 1,
            last_login TEXT,
            verifier TEXT,
            PRIMARY KEY(backend_key, id)
        );
        PRAGMA user_version = 6;
        COMMIT;
        )";

        if(!executeSQL(db, migrationV6)){
            executeSQL(db, "ROLLBACK;");
            std::cout << "Migrazione database alla versione 6 fallita\n";
            return false;
        }
        std::cout << "Database migrato alla versione 6\n";
    }

    return EnsureSyncTriggers(db);
}

/** @brief trigger per la sincronizzazione client/server (creati se mancano)
*
* - ogni modifica ai dati dell'addestratore incrementa te_sync.change_seq (revisione dei dati);
* - ogni sessione diagnostica riceve un uuid; se creata o modificata localmente viene marcata da inviare
*   (sync_pending) e incrementa te_sync.session_seq;
* - durante l'applicazione di dati ricevuti (te_sync.applying = 1) i contatori non cambiano.
*/
bool EnsureSyncTriggers(sqlite3* db)
{
    std::string sql = "BEGIN TRANSACTION;\n";
    for (const std::string& t : tesync::masterTables()) {
        const char* ops[] = { "INSERT", "UPDATE", "DELETE" };
        for (const char* op : ops) {
            sql += std::string("CREATE TRIGGER IF NOT EXISTS te_change_") + t + "_" + op + " AFTER " + op + " ON " + t +
                   " WHEN (SELECT value FROM te_sync WHERE key = 'applying') = 0"
                   " BEGIN UPDATE te_sync SET value = value + 1 WHERE key = 'change_seq'; END;\n";
        }
    }
    sql += R"(
    CREATE TRIGGER IF NOT EXISTS te_session_insert AFTER INSERT ON diagnostic_sessions
    BEGIN
        UPDATE diagnostic_sessions
            SET uuid = COALESCE(NEW.uuid, lower(hex(randomblob(16)))),
                sync_pending = CASE WHEN (SELECT value FROM te_sync WHERE key = 'applying') = 0
                                    THEN sync_pending + 1 ELSE sync_pending END
            WHERE id = NEW.id;
        UPDATE te_sync SET value = value + 1 WHERE key = 'session_seq';
    END;
    CREATE TRIGGER IF NOT EXISTS te_session_update
        AFTER UPDATE OF alarm_code, operator_name, procedure_id, step_order, start_time, end_time, result,
                        escalation_role, notes, user_id, path ON diagnostic_sessions
    BEGIN
        UPDATE diagnostic_sessions
            SET sync_pending = CASE WHEN (SELECT value FROM te_sync WHERE key = 'applying') = 0
                                    THEN sync_pending + 1 ELSE sync_pending END
            WHERE id = NEW.id;
        UPDATE te_sync SET value = value + 1 WHERE key = 'session_seq';
    END;
    CREATE TRIGGER IF NOT EXISTS te_access_insert AFTER INSERT ON access_log WHEN NEW.uuid IS NULL
    BEGIN
        UPDATE access_log SET uuid = lower(hex(randomblob(16))) WHERE id = NEW.id;
    END;
    COMMIT;
    )";
    if (!executeSQL(db, sql.c_str())) {
        executeSQL(db, "ROLLBACK;");
        std::cout << "Creazione dei trigger di sincronizzazione non riuscita\n";
        return false;
    }
    return true;
}

/** @brief crea le tabelle mancanti (database nuovo) e applica le migrazioni */
bool InitDatabase()
{
    const char* createTables =
    R"(
    CREATE TABLE IF NOT EXISTS alarms
    (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        code TEXT UNIQUE NOT NULL,
        title TEXT NOT NULL,
        description TEXT,
        severity INTEGER CHECK(severity >= 0 AND severity <= 4)
    );

    CREATE TABLE IF NOT EXISTS severity
    (
        id INTEGER PRIMARY KEY CHECK(id >= 0 AND id <= 4),
        description TEXT
    );

    CREATE TABLE IF NOT EXISTS procedures
    (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        name TEXT NOT NULL
    );

    CREATE TABLE IF NOT EXISTS procedure_steps
    (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        procedure_id INTEGER NOT NULL,
        step_order INTEGER NOT NULL,
        title TEXT,
        instruction TEXT,
        expected_result TEXT,
        escalation_required INTEGER DEFAULT 0,
        escalation_role TEXT,
        FOREIGN KEY(escalation_role) REFERENCES role(user_role),
        FOREIGN KEY(procedure_id) REFERENCES procedures(id)
    );

    CREATE TABLE IF NOT EXISTS alarm_procedure
    (
        alarm_id INTEGER NOT NULL,
        procedure_id INTEGER NOT NULL,
        FOREIGN KEY(alarm_id) REFERENCES alarms(id),
        FOREIGN KEY(procedure_id) REFERENCES procedures(id)
    );

    CREATE TABLE IF NOT EXISTS diagnostic_sessions
    (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        alarm_code TEXT,
        start_time DATETIME,
        end_time DATETIME,
        result TEXT
    );

    CREATE TABLE IF NOT EXISTS role
    (
        user_role TEXT PRIMARY KEY NOT NULL,
        department TEXT
    );
    )";

    if(!executeSQL(database, createTables))
        return false;

    return MigrateDatabase(database);
}


/********************************************************
************************* TEMA ****************************
*********************************************************/

void applyTheme()
{
    Fl::scheme("gleam");
    Fl::background(0xF2, 0xF4, 0xF7);
    Fl::background2(0xFF, 0xFF, 0xFF);
    Fl::foreground(0x21, 0x25, 0x29);
    Fl::set_color(FL_SELECTION_COLOR, 0x15, 0x65, 0xC0);
    FL_NORMAL_SIZE = 15;
}


#include "Ui.c"


/** @brief cartella dell'eseguibile (il database viene cercato li') */
std::filesystem::path GetExecutableDirectory()
{
#ifdef _WIN32
    wchar_t buffer[MAX_PATH];

    DWORD length = GetModuleFileNameW(NULL, buffer, MAX_PATH);

    if (length == 0 || length >= MAX_PATH)
        return std::filesystem::current_path();

    return std::filesystem::path(std::wstring(buffer, length)).parent_path();
#else
    char buffer[4096];
    ssize_t length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0)
        return std::filesystem::current_path();
    buffer[length] = '\0';
    return std::filesystem::path(buffer).parent_path();
#endif
}

/** @brief apre il database del programma; in modalita' client e' la copia locale replica.sqlite */
bool OpenDatabase(const std::string& path)
{
    if(sqlite3_open(path.c_str(), &database) != SQLITE_OK)
    {
        std::cout << "Errore apertura database\n";
        fl_alert("Impossibile aprire il database:\n%s", path.c_str());
        return false;
    }
    sqlite3_busy_timeout(database, 10000);      // server e sincronizzazione usano connessioni proprie
    if(!appSettings.isClient() && !appSettings.isServer())
        return true;
    executeSQL(database, "PRAGMA journal_mode=WAL;");   // letture e scritture contemporanee di piu' connessioni
    return true;
}

/** @brief imposta l'archivio credenziali secondo le impostazioni (usato all'avvio e da Impostazioni) */
bool ConfigureCredentials(const AppSettings& s, std::string& error)
{
    if(s.isClient()){
        credentials.configure(std::unique_ptr<CredentialBackend>(
                                  new tesync::RemoteCredentialBackend(syncClient.remote, s.serverHost + ":" + std::to_string(s.port))),
                              false, s.credentialKey(), database);
        return true;
    }
    std::unique_ptr<CredentialBackend> backend = makeCredentialBackend(s, databasePath, error);
    if(!backend) return false;
    credentials.configure(std::move(backend), s.credBackend == CRED_LOCAL, s.credentialKey(), database);
    return true;
}

#include "UiSettings.c"

int main(int argc, char *argv[])
{
    applyTheme();
    Fl::lock();     // abilita Fl::awake() dai thread di rete

    std::string warning;
    loadSettings(appSettings, warning);

    /* database nella cartella dell'eseguibile:
    *  - modalita' locale e server: database.sqlite
    *  - modalita' client: replica.sqlite, copia locale sincronizzata con il server (lavoro offline) */
    databasePath = (GetExecutableDirectory() / (appSettings.isClient() ? "replica.sqlite" : "database.sqlite")).string();

    if(!OpenDatabase(databasePath))
        return -1;

    if(!InitDatabase())
        fl_alert("Aggiornamento dello schema del database non riuscito.\nControllare la console per i dettagli.");

    std::string error;
    if(appSettings.isClient()){
        if(!syncClient.start(appSettings, databasePath, NotifySyncChange, error))
            warning += "Modalita' client non avviata: " + error + "\n";
    }
    if(!ConfigureCredentials(appSettings, error)){
        warning += "Archivio credenziali non disponibile (" + error + "): uso del database locale.\n";
        AppSettings fallback = appSettings;
        fallback.credBackend = CRED_LOCAL;
        ConfigureCredentials(fallback, error);
    }
    if(appSettings.isServer()){
        if(!syncServer.start(appSettings, databasePath, error))
            warning += "Server non avviato: " + error + "\n";
    }

    make_window();
    make_escalation_window();
    make_login_window();
    make_setup_window();

    InitUi();
    InitSettingsUi();

    if(!warning.empty())
        fl_alert("%s", warning.c_str());

    // all'avvio: primo account addestratore se l'archivio non ne ha nessuno, altrimenti login
    int trainers = countActiveTrainers();
    if(trainers == 0 && !appSettings.isClient())
        ShowSetup();
    else
        ShowLogin();

    int ret = Fl::run();

    // Chiude un'eventuale diagnostica lasciata aperta e registra l'uscita
    closeActiveSession("INTERROTTA");
    if(currentUser.loggedIn())
        logAccess(currentUser.id, currentUser.username, "LOGOUT");

    syncServer.stop();
    syncClient.remote.clearSession();
    syncClient.syncNow();           // ultimo invio di sessioni ed eventi, se il server risponde
    syncClient.stop();
    sqlite3_close(database);

    return ret;
}
