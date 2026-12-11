// Ui.c - logica dell'interfaccia FLTK (callback e aggiornamento delle pagine).
// NOTA: questo file NON e' compilato da solo: viene incluso in fondo a Main.cpp
// (#include "Ui.c") ed e' escluso dalla build in tutte le configurazioni del .vcxproj.

#include <sqlite3.h>
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <cctype>

/********************************************************
************************ STATO ***************************
*********************************************************/

// definiti in UiSettings.c (incluso dopo questo file)
extern Fl_Button* settingsButton;
void HideSettingsWindow();
void UpdateNetworkStatus();

// diagnostica in corso (pagina Diagnostica)
int currentProcedureId = 0;
int currentStep = 1;
int currentStepCount = 0;
std::string currentAlarmCode;
std::string currentProcedureName;
std::string currentEscalationRole;
int diagnosticSessionId = 0;        // 0 = nessuna sessione attiva

// utente collegato (id = 0: nessuno)
User currentUser;
int selectedUserId = 0;             // 0 = nuovo utente

// selezioni nelle pagine di gestione
int selectedAdminAlarmId = 0;       // 0 = nuovo allarme
int selectedAdminProcedureId = 0;   // 0 = nuova procedura
int selectedStepId = 0;             // 0 = nuovo passo

std::vector<LinkInfo> linkRows;     // righe di linkExistingBrowser
std::map<int, std::string> severityNames;
bool escalationConfirmed = false;

// colori
const Fl_Color COLOR_GREEN_BG = fl_rgb_color(0xE3, 0xF1, 0xE4);
const Fl_Color COLOR_GREEN = fl_rgb_color(0x2E, 0x7D, 0x32);
const Fl_Color COLOR_RED = fl_rgb_color(0xC6, 0x28, 0x28);
const Fl_Color COLOR_OPERATOR_BAR = fl_rgb_color(0x1F, 0x38, 0x64);      // blu: utente finale
const Fl_Color COLOR_OPERATOR_SEL = fl_rgb_color(0x2B, 0x4C, 0x7E);
const Fl_Color COLOR_TRAINER_BAR = fl_rgb_color(0x4A, 0x2C, 0x6F);       // viola: addestramento
const Fl_Color COLOR_TRAINER_SEL = fl_rgb_color(0x6A, 0x4A, 0x94);

/********************************************************
*********************** UTILITA' *************************
*********************************************************/

/// messaggio nella barra di stato in basso
void setStatus(const char* fmt, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    statusBox->copy_label((std::string("  ") + buffer).c_str());
}

std::string trim(const std::string& text)
{
    size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

/// testo sicuro per le voci di Fl_Choice ('/' crea sottomenu, '&' scorciatoie, '_' separatori)
std::string menuSafe(const std::string& text)
{
    std::string out;
    for (char c : text) {
        if (c == '/' || c == '\\' || c == '&' || c == '_') out += '\\';
        out += c;
    }
    return out;
}

int browserSelectedId(Fl_Hold_Browser* browser)
{
    int line = browser->value();
    if (line <= 0) return 0;
    return static_cast<int>(reinterpret_cast<intptr_t>(browser->data(line)));
}

void browserAdd(Fl_Hold_Browser* browser, const std::string& text, int id)
{
    browser->add(text.c_str(), reinterpret_cast<void*>(static_cast<intptr_t>(id)));
}

void browserSelectId(Fl_Hold_Browser* browser, int id)
{
    for (int line = 1; line <= browser->size(); line++) {
        if (static_cast<int>(reinterpret_cast<intptr_t>(browser->data(line))) == id) {
            browser->value(line);
            browser->middleline(line);
            return;
        }
    }
    browser->value(0);
}

void fillRoleChoice(Fl_Choice* choiceWidget, const std::string& selected)
{
    choiceWidget->clear();
    std::vector<std::string> roles = listRoles(database);
    int index = -1;
    for (size_t i = 0; i < roles.size(); i++) {
        choiceWidget->add(menuSafe(roles[i]).c_str());
        if (roles[i] == selected) index = static_cast<int>(i);
    }
    if (choiceWidget->size() > 0)
        choiceWidget->value(index >= 0 ? index : 0);
}

std::string choiceText(Fl_Choice* choiceWidget)
{
    const char* t = choiceWidget->text();
    return t ? t : "";
}

std::string severityLabel(int severity)
{
    std::string text = "Gravita' " + std::to_string(severity);
    auto it = severityNames.find(severity);
    if (it != severityNames.end() && !it->second.empty())
        text += " - " + it->second;
    return text;
}

Fl_Color severityColor(int severity)
{
    switch (severity) {
    case 0: return fl_rgb_color(0xE3, 0xF1, 0xE4);
    case 1: return fl_rgb_color(0xFF, 0xF4, 0xC9);
    case 2: return fl_rgb_color(0xFF, 0xE0, 0xB2);
    case 3: return fl_rgb_color(0xFF, 0xCD, 0xD2);
    default: return fl_rgb_color(0xEF, 0x9A, 0x9A);
    }
}

std::string alarmLine(const Alarm& a)
{
    return a.code + "   " + a.title;
}

/********************************************************
********************* NAVIGAZIONE ************************
*********************************************************/

void refreshDiagnosticAlarmList();
void refreshHistory();
void refreshAlarmsAdmin(int selectId);
void refreshProcedureAdmin(int selectId);
void refreshLinks();
void refreshUsers(int selectId);

void showPage(Fl_Group* page, Fl_Button* navButton)
{
    // l'utente finale vede solo la diagnostica guidata
    if (!currentUser.isTrainer() && page != pageDiagnostica) return;

    Fl_Group* pages[] = { pageDiagnostica, pageStorico, pageAllarmi, pageProcedure, pageCollegamenti, pageUtenti };
    Fl_Button* navs[] = { navDiagnostica, navStorico, navAllarmi, navProcedure, navCollegamenti, navUtenti };
    for (Fl_Group* p : pages) {
        if (p == page) p->show(); else p->hide();
    }
    for (Fl_Button* b : navs) b->value(b == navButton ? 1 : 0);
    operatorWindow->redraw();
}

extern void OnNavDiagnostica(Fl_Button*, void*)
{
    refreshDiagnosticAlarmList();
    showPage(pageDiagnostica, navDiagnostica);
}

extern void OnNavStorico(Fl_Button*, void*)
{
    refreshHistory();
    showPage(pageStorico, navStorico);
}

extern void OnNavAllarmi(Fl_Button*, void*)
{
    refreshAlarmsAdmin(selectedAdminAlarmId);
    showPage(pageAllarmi, navAllarmi);
}

extern void OnNavProcedure(Fl_Button*, void*)
{
    refreshProcedureAdmin(selectedAdminProcedureId);
    showPage(pageProcedure, navProcedure);
}

extern void OnNavCollegamenti(Fl_Button*, void*)
{
    refreshLinks();
    showPage(pageCollegamenti, navCollegamenti);
}

extern void OnNavUtenti(Fl_Button*, void*)
{
    refreshUsers(selectedUserId);
    showPage(pageUtenti, navUtenti);
}

/********************************************************
******************* PAGINA DIAGNOSTICA *******************
*********************************************************/

// albero della procedura in corso
std::vector<TreeNode> currentTree;
std::vector<int> pathSteps;            // passi visitati, dal primo al corrente
std::vector<std::string> pathLabels;   // risposta scelta per arrivare a ogni passo (vuota = prosecuzione)
int currentStepId = 0;

void setDiagnosticButtonsActive(bool active)
{
    Fl_Button* buttons[] = { previousButton, nextButton, solvedButton, notSolvedButton };
    for (Fl_Button* b : buttons) {
        if (active) b->activate(); else b->deactivate();
    }
}

const TreeNode* treeNode(int stepId)
{
    for (const TreeNode& n : currentTree)
        if (n.stepId == stepId) return &n;
    return nullptr;
}

/// percorso in forma leggibile, es. "1 [SI] 2 [NO] 4"
std::string pathText()
{
    std::string text;
    for (size_t i = 0; i < pathSteps.size(); i++) {
        const TreeNode* n = treeNode(pathSteps[i]);
        if (i > 0 && !pathLabels[i].empty()) text += " [" + pathLabels[i] + "]";
        if (!text.empty()) text += " ";
        text += n ? std::to_string(n->order) : "?";
    }
    return text;
}

/// albero di una procedura. Le procedure SENZA alcun ramo proseguono da un passo al successivo
/// (compatibilita' con le procedure lineari); con diramazioni ogni collegamento e' esplicito.
std::vector<TreeNode> buildTree(const std::vector<ProcedureStep>& steps,
                                const std::map<int, std::vector<StepBranch>>& branches)
{
    bool linear = true;
    for (const auto& kv : branches)
        if (!kv.second.empty()) linear = false;

    std::vector<TreeNode> nodes;
    for (size_t i = 0; i < steps.size(); i++) {
        const ProcedureStep& s = steps[i];
        TreeNode n;
        n.stepId = s.id;
        n.order = s.order;
        n.title = s.title;
        n.escalation = s.escalationRequired;

        auto it = branches.find(s.id);
        if (it != branches.end()) {
            for (const StepBranch& b : it->second) {
                TreeEdge e;
                e.branchId = b.id;
                e.label = b.label;
                e.targetStepId = b.nextStepId;
                e.outcome = b.outcome;
                n.edges.push_back(e);
            }
        }
        else if (linear && i + 1 < steps.size()) {
            TreeEdge e;
            e.targetStepId = steps[i + 1].id;
            n.edges.push_back(e);
        }
        nodes.push_back(n);
    }
    return nodes;
}

/// ramo "prosegui": prosecuzione implicita o unica risposta "Continua"/"Avanti" verso un passo
bool isContinueEdge(const TreeEdge& e)
{
    if (e.targetStepId <= 0) return false;
    if (e.branchId == 0 || e.label.empty()) return true;
    std::string l = e.label;
    for (char& c : l) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return l == "continua" || l == "avanti" || l == "prosegui";
}

bool isLinearStep(const TreeNode* n)
{
    return n && n->edges.size() == 1 && isContinueEdge(n->edges.front());
}

std::string currentQuestion;

extern void OnBranchButton(Fl_Widget*, void* data);

/// rimuove i pulsanti delle risposte; la cancellazione e' differita perche' puo' avvenire
/// dentro il callback di uno di questi pulsanti
void clearBranchButtons()
{
    while (branchGroup->children() > 0) {
        Fl_Widget* child = branchGroup->child(0);
        branchGroup->remove(child);
        Fl::delete_widget(child);
    }
}

/// crea i pulsanti delle risposte del passo corrente (fino a 3 per riga, 2 righe)
void rebuildBranchButtons()
{
    clearBranchButtons();
    branchGroup->begin();

    const TreeNode* n = treeNode(currentStepId);

    if (n && !n->edges.empty() && !isLinearStep(n)) {
        const int maxButtons = 6, perRow = 3, gap = 8;
        int count = (std::min)(static_cast<int>(n->edges.size()), maxButtons);
        int cols = (std::min)(count, perRow);
        int bw = (branchGroup->w() - 16 - gap * (cols - 1)) / cols;
        int bh = count > perRow ? 34 : 44;

        for (int i = 0; i < count; i++) {
            const TreeEdge& e = n->edges[i];
            std::string label = e.label.empty() ? std::string("Prosegui") : e.label;
            // con pochi pulsanti si scrive l'esito; con 3 o piu' basta il colore (verde/rosso)
            if (e.targetStepId == 0 && cols <= 2)
                label += e.outcome == "RISOLTO" ? "  (risolto)" : "  (escalation)";
            int row = i / perRow, col = i % perRow;
            Fl_Button* b = new Fl_Button(branchGroup->x() + 8 + col * (bw + gap),
                                         branchGroup->y() + 28 + row * (bh + 6), bw, bh);
            b->copy_label(label.c_str());
            b->box(FL_UP_BOX);
            b->labelfont(FL_HELVETICA_BOLD);
            // carattere ridotto se il testo non entra nel pulsante
            int size = count > perRow ? 14 : 16;
            fl_font(FL_HELVETICA_BOLD, size);
            while (size > 11 && fl_width(label.c_str()) > bw - 10)
                fl_font(FL_HELVETICA_BOLD, --size);
            b->labelsize(size);
            b->align(FL_ALIGN_CENTER | FL_ALIGN_CLIP);
            if (e.outcome == "RISOLTO") b->color(COLOR_GREEN);
            else if (e.outcome == "ESCALATION") b->color(COLOR_RED);
            else b->color(fl_rgb_color(0x15, 0x65, 0xC0));
            b->labelcolor(FL_WHITE);
            b->callback(OnBranchButton, reinterpret_cast<void*>(static_cast<intptr_t>(i)));
        }

        std::string q = currentQuestion.empty() ? std::string("Scegli la risposta") : currentQuestion;
        if (static_cast<int>(n->edges.size()) > maxButtons) q += "  (altre risposte nell'albero)";
        branchGroup->copy_label(q.c_str());
        branchGroup->show();
        nextButton->deactivate();
    }
    else {
        branchGroup->hide();
        if (isLinearStep(n)) nextButton->activate(); else nextButton->deactivate();
    }

    branchGroup->end();
    procedureCard->redraw();
}

void clearStepView()
{
    procedureNameBox->copy_label("");
    stepNumberBox->copy_label("");
    stepProgress->value(0);
    stepTitleBox->copy_label("");
    stepInstructionOutput->value("");
    escalationBanner->hide();
    clearBranchButtons();
    branchGroup->hide();
    currentEscalationRole.clear();
    currentTree.clear();
    pathSteps.clear();
    pathLabels.clear();
    currentStepId = 0;
    decisionTree->clearTree("L'albero della procedura compare quando inizi una diagnostica");
    setDiagnosticButtonsActive(false);
}

void clearDiagnosticView()
{
    alarmCodeBox->copy_label("");
    alarmTitleBox->copy_label("Cerca un allarme per iniziare");
    alarmDescBox->copy_label("");
    severityBox->hide();
    clearStepView();
    pageDiagnostica->redraw();
}

void showAlarm(const Alarm& alarm)
{
    alarmCodeBox->copy_label(alarm.code.c_str());
    alarmTitleBox->copy_label(alarm.title.c_str());
    alarmDescBox->copy_label(alarm.description.c_str());
    severityBox->copy_label(severityLabel(alarm.severity).c_str());
    severityBox->color(severityColor(alarm.severity));
    severityBox->show();
    alarmCard->redraw();
}

void refreshDiagnosticAlarmList()
{
    int selected = browserSelectedId(alarmListBrowser);
    alarmListBrowser->clear();
    for (const Alarm& a : listAlarms(database))
        browserAdd(alarmListBrowser, alarmLine(a), a.id);
    browserSelectId(alarmListBrowser, selected);
}

/// mostra il passo indicato (per id); false se non esiste
bool showStep(int stepId)
{
    sqlite3_stmt* stmt = prepare(database,
        "SELECT title, instruction, escalation_required, escalation_role, step_order, question "
        "FROM procedure_steps WHERE id=? AND procedure_id=?");
    if (!stmt) return false;

    sqlite3_bind_int(stmt, 1, stepId);
    sqlite3_bind_int(stmt, 2, currentProcedureId);

    bool found = false;

    if (sqlite3_step(stmt) == SQLITE_ROW)
    {
        found = true;
        currentStepId = stepId;
        currentStep = sqlite3_column_int(stmt, 4);
        currentQuestion = getColumnString(stmt, 5);

        std::string number = "Passo " + std::to_string(currentStep) + " di " + std::to_string(currentStepCount);
        stepNumberBox->copy_label(number.c_str());
        stepProgress->minimum(0);
        stepProgress->maximum(static_cast<float>(currentStepCount));
        stepProgress->value(static_cast<float>(currentStep));

        stepTitleBox->copy_label(getColumnString(stmt, 0).c_str());
        stepInstructionOutput->value(getColumnString(stmt, 1).c_str());

        bool escalation = sqlite3_column_int(stmt, 2) != 0;
        currentEscalationRole = getColumnString(stmt, 3);

        if (escalation) {
            std::string text = "  ESCALATION RICHIESTA";
            if (!currentEscalationRole.empty()) text += ": chiamare " + currentEscalationRole;
            escalationBanner->copy_label(text.c_str());
            escalationBanner->color(COLOR_RED);
            escalationBanner->labelcolor(FL_WHITE);
        }
        else {
            escalationBanner->copy_label("  Escalation non richiesta: procedi con i controlli");
            escalationBanner->color(COLOR_GREEN_BG);
            escalationBanner->labelcolor(COLOR_GREEN);
        }
        escalationBanner->show();

        if (pathSteps.size() > 1) previousButton->activate(); else previousButton->deactivate();

        decisionTree->setState(currentStepId, pathSteps);
        rebuildBranchButtons();

        if (diagnosticSessionId > 0)
            updateSessionStep(database, diagnosticSessionId, currentStep, pathText());
    }

    sqlite3_finalize(stmt);
    procedureCard->redraw();

    return found;
}

/// chiude la sessione attiva (se presente)
void closeActiveSession(const std::string& result)
{
    if (diagnosticSessionId > 0)
        closeDiagnosticSession(database, diagnosticSessionId, result);

    diagnosticSessionId = 0;
}

void resetWorkflow()
{
    currentProcedureId = 0;
    currentStep = 1;
    currentStepCount = 0;
    currentAlarmCode.clear();
    currentProcedureName.clear();
    clearStepView();
}

void startDiagnostic(const std::string& rawCode)
{
    std::string code = trim(rawCode);

    if (code.empty()) {
        fl_alert("Inserire un codice allarme e riprovare");
        return;
    }

    std::string operatorName = currentUser.displayName();

    // una nuova ricerca interrompe la diagnostica precedente non conclusa
    if (diagnosticSessionId > 0) {
        if (fl_choice("C'e' una diagnostica in corso (allarme %s).\nInterromperla e iniziare quella nuova?",
                      "No", "Si", nullptr, currentAlarmCode.c_str()) != 1)
            return;
        closeActiveSession("INTERROTTA");
    }

    resetWorkflow();
    clearDiagnosticView();

    Alarm alarm = findByCode(database, code);

    if (alarm.id == 0) {
        alarmTitleBox->copy_label("Allarme non trovato");
        setStatus("Allarme %s non presente nel database", code.c_str());
        fl_alert("Allarme %s non presente nel database", code.c_str());
        return;
    }

    alarmCodeInput->value(alarm.code.c_str());
    browserSelectId(alarmListBrowser, alarm.id);
    showAlarm(alarm);

    Procedure procedure = loadFromAlarmId(database, alarm.id);

    if (procedure.id == 0 || procedure.steps.empty()) {
        stepTitleBox->copy_label("Nessuna procedura disponibile");
        stepInstructionOutput->value("Per questo allarme non e' stata definita una procedura.\nContattare il manutentore.");
        decisionTree->clearTree("Nessuna procedura collegata a questo allarme");
        setStatus("Allarme %s senza procedura collegata", alarm.code.c_str());
        procedureCard->redraw();
        return;
    }

    currentAlarmCode = alarm.code;
    currentProcedureId = procedure.id;
    currentProcedureName = procedure.name;
    currentStepCount = static_cast<int>(procedure.steps.size());

    currentTree = buildTree(procedure.steps, loadProcedureBranches(database, procedure.id));
    decisionTree->setTree(currentTree);

    procedureNameBox->copy_label(("Procedura: " + procedure.name).c_str());

    int sessionId = startDiagnosticSession(database, alarm.code, operatorName, procedure.id, currentUser.id);
    diagnosticSessionId = sessionId > 0 ? sessionId : 0;

    setDiagnosticButtonsActive(true);
    pathSteps.assign(1, procedure.steps.front().id);
    pathLabels.assign(1, "");
    showStep(procedure.steps.front().id);

    if (diagnosticSessionId > 0)
        setStatus("Diagnostica n. %d in corso - allarme %s - operatore %s", diagnosticSessionId,
                  alarm.code.c_str(), operatorName.c_str());
    else
        setStatus("Attenzione: sessione diagnostica non registrata (%s)", sqlite3_errmsg(database));
}

extern void OnSearchButton(Fl_Button*, void*)
{
    startDiagnostic(alarmCodeInput->value());
}

extern void OnAlarmCodeEnter(Fl_Input*, void*)
{
    startDiagnostic(alarmCodeInput->value());
}

extern void OnAlarmListSelect(Fl_Hold_Browser*, void*)
{
    int id = browserSelectedId(alarmListBrowser);
    if (id <= 0) return;

    Alarm alarm = findAlarmById(database, id);
    if (alarm.id == 0) return;

    alarmCodeInput->value(alarm.code.c_str());

    // doppio clic: avvia direttamente la diagnostica
    if (Fl::event_clicks() > 0)
        startDiagnostic(alarm.code);
}

/// registra l'esito della diagnostica in corso
void endDiagnostic(const std::string& result, const std::string& escalationRole, const std::string& notes)
{
    int sessionId = diagnosticSessionId;

    if (!closeDiagnosticSession(database, sessionId, result, escalationRole, notes)) {
        fl_alert("Errore nel salvataggio dell'esito: %s", sqlite3_errmsg(database));
        return;
    }

    diagnosticSessionId = 0;
    std::string code = currentAlarmCode;

    resetWorkflow();
    clearDiagnosticView();
    alarmCodeInput->value("");

    if (escalationRole.empty())
        setStatus("Diagnostica n. %d chiusa: %s (allarme %s)", sessionId, result.c_str(), code.c_str());
    else
        setStatus("Diagnostica n. %d chiusa: %s - escalation verso %s (allarme %s)", sessionId, result.c_str(),
                  escalationRole.c_str(), code.c_str());
}

bool checkDiagnosticInProgress()
{
    if (currentProcedureId == 0 || diagnosticSessionId == 0) {
        fl_alert("Nessuna diagnostica in corso.\nCercare prima un allarme.");
        return false;
    }
    return true;
}

void askResolved()
{
    if (fl_choice("Confermi che il problema e' risolto?", "No", "Si", nullptr) != 1) return;
    endDiagnostic("RISOLTO", "", "");
}

/// finestra di escalation; se confermata chiude la sessione come NON RISOLTO
void askEscalation()
{
    std::string info = "Allarme " + currentAlarmCode + " - " + currentProcedureName +
                       " - passo " + std::to_string(currentStep) + " di " + std::to_string(currentStepCount) +
                       "\nPercorso: " + pathText();
    escalationInfoBox->copy_label(info.c_str());
    fillRoleChoice(escalationRoleChoice, currentEscalationRole);
    escalationNotesInput->value("");
    escalationConfirmed = false;

    // centra la finestra di escalation su quella principale
    escalationWindow->position(operatorWindow->x() + (operatorWindow->w() - escalationWindow->w()) / 2,
                               operatorWindow->y() + (operatorWindow->h() - escalationWindow->h()) / 2);
    escalationWindow->show();
    while (escalationWindow->shown())
        Fl::wait();

    if (!escalationConfirmed) return;

    endDiagnostic("NON RISOLTO", choiceText(escalationRoleChoice), trim(escalationNotesInput->value()));
}

/// segue il ramo edgeIndex del passo corrente
void followEdge(int edgeIndex)
{
    const TreeNode* n = treeNode(currentStepId);
    if (!n || edgeIndex < 0 || edgeIndex >= static_cast<int>(n->edges.size())) return;

    TreeEdge edge = n->edges[edgeIndex];

    if (edge.targetStepId > 0) {
        pathSteps.push_back(edge.targetStepId);
        pathLabels.push_back(edge.label);
        if (!showStep(edge.targetStepId)) {
            pathSteps.pop_back();
            pathLabels.pop_back();
        }
    }
    else if (edge.outcome == "RISOLTO") {
        askResolved();
    }
    else if (edge.outcome == "ESCALATION") {
        askEscalation();
    }
}

extern void OnBranchButton(Fl_Widget*, void* data)
{
    followEdge(static_cast<int>(reinterpret_cast<intptr_t>(data)));
}

extern void OnDecisionTreeClick(DecisionTreeView*, void*)
{
    if (currentProcedureId == 0) return;

    const TreeBox* box = decisionTree->clickedBox();
    if (!box) return;

    const TreeNode* current = treeNode(currentStepId);

    if (box->terminal) {
        if (box->fromStepId == currentStepId) followEdge(box->edgeIndex);
        else setStatus("Questa uscita appartiene a un altro passo");
        return;
    }

    if (box->stepId == currentStepId) return;

    // ramo dal passo corrente verso il nodo cliccato
    if (current) {
        for (size_t i = 0; i < current->edges.size(); i++) {
            if (current->edges[i].targetStepId == box->stepId) {
                followEdge(static_cast<int>(i));
                return;
            }
        }
    }

    // nodo gia' visitato: si torna a quel punto del percorso
    for (size_t i = 0; i < pathSteps.size(); i++) {
        if (pathSteps[i] == box->stepId) {
            pathSteps.resize(i + 1);
            pathLabels.resize(i + 1);
            showStep(box->stepId);
            setStatus("Tornato al passo %d", currentStep);
            return;
        }
    }

    setStatus("Il passo selezionato non e' raggiungibile dal passo corrente");
}

extern void OnAzionePrecedente(Fl_Button*, void*)
{
    if (currentProcedureId == 0 || pathSteps.size() < 2) return;

    pathSteps.pop_back();
    pathLabels.pop_back();
    showStep(pathSteps.back());
}

extern void OnAzioneSuccessiva(Fl_Button*, void*)
{
    if (currentProcedureId == 0) return;

    const TreeNode* n = treeNode(currentStepId);
    if (!n || n->edges.empty()) {
        fl_message("Ultimo passo della procedura.\nIndicare l'esito: Risolto oppure Non risolto.");
        return;
    }
    if (!isLinearStep(n)) {
        fl_message("Questo passo prevede una scelta: usa i pulsanti della risposta o clicca sul ramo nell'albero.");
        return;
    }
    followEdge(0);
}

extern void OnAzioneRisolto(Fl_Button*, void*)
{
    if (!checkDiagnosticInProgress()) return;
    askResolved();
}

extern void OnAzioneNonRisolto(Fl_Button*, void*)
{
    if (!checkDiagnosticInProgress()) return;
    askEscalation();
}

extern void OnEscalationConfirm(Fl_Button*, void*)
{
    // senza ruoli nel database l'escalation si registra comunque, senza destinatario
    if (escalationRoleChoice->size() > 0 && escalationRoleChoice->value() < 0) {
        fl_alert("Selezionare il ruolo a cui inoltrare il problema");
        return;
    }
    escalationConfirmed = true;
    escalationWindow->hide();
}

extern void OnEscalationCancel(Fl_Button*, void*)
{
    escalationConfirmed = false;
    escalationWindow->hide();
}

/********************************************************
********************* PAGINA STORICO *********************
*********************************************************/

void refreshHistory()
{
    std::vector<SessionRow> all = listSessions(database, trim(historySearchInput->value()));

    int nRisolte = 0, nNonRisolte = 0, nInterrotte = 0, nAperte = 0;
    std::vector<SessionRow> filtered;
    int filter = historyFilterChoice->value();   // 0 tutti, 1 in corso, 2 risolto, 3 non risolto, 4 interrotta

    for (const SessionRow& r : all) {
        if (r.result == "RISOLTO") nRisolte++;
        else if (r.result == "NON RISOLTO") nNonRisolte++;
        else if (r.result == "INTERROTTA") nInterrotte++;
        else nAperte++;

        bool keep = filter <= 0 ||
                    (filter == 1 && r.result.empty()) ||
                    (filter == 2 && r.result == "RISOLTO") ||
                    (filter == 3 && r.result == "NON RISOLTO") ||
                    (filter == 4 && r.result == "INTERROTTA");
        if (keep) filtered.push_back(r);
    }

    historyTable->setRows(filtered);

    char summary[200];
    snprintf(summary, sizeof(summary), "Totale %d  -  Risolte %d  -  Non risolte %d  -  Interrotte %d  -  In corso %d",
             static_cast<int>(all.size()), nRisolte, nNonRisolte, nInterrotte, nAperte);
    historySummaryBox->copy_label(summary);
    historyToolbar->redraw();
}

extern void OnHistoryFilterChoice(Fl_Choice*, void*) { refreshHistory(); }
extern void OnHistorySearchEnter(Fl_Input*, void*) { refreshHistory(); }
extern void OnHistoryRefresh(Fl_Button*, void*) { refreshHistory(); }

/********************************************************
********************* PAGINA ALLARMI *********************
*********************************************************/

void fillSeverityChoice(int selected)
{
    alarmEditSeverity->clear();
    for (int s = 0; s <= 4; s++)
        alarmEditSeverity->add(menuSafe(severityLabel(s)).c_str());
    alarmEditSeverity->value(selected >= 0 && selected <= 4 ? selected : 0);
}

void showAlarmForm(const Alarm& alarm)
{
    selectedAdminAlarmId = alarm.id;
    alarmEditCode->value(alarm.code.c_str());
    alarmEditTitle->value(alarm.title.c_str());
    alarmEditDescription->value(alarm.description.c_str());
    fillSeverityChoice(alarm.severity);

    if (alarm.id > 0) {
        char info[160];
        snprintf(info, sizeof(info), "Procedure collegate: %d  -  Diagnostiche registrate: %d",
                 countLinksForAlarm(database, alarm.id), countSessionsForAlarm(database, alarm.code));
        alarmEditInfo->copy_label(info);
        alarmDeleteButton->activate();
    }
    else {
        alarmEditInfo->copy_label("Nuovo allarme: compilare i campi e premere Salva");
        alarmDeleteButton->deactivate();
    }
    alarmForm->redraw();
}

void refreshAlarmsAdmin(int selectId)
{
    alarmsAdminBrowser->clear();
    for (const Alarm& a : listAlarms(database))
        browserAdd(alarmsAdminBrowser, alarmLine(a), a.id);

    Alarm alarm = selectId > 0 ? findAlarmById(database, selectId) : Alarm();
    browserSelectId(alarmsAdminBrowser, alarm.id);
    showAlarmForm(alarm);
}

extern void OnAlarmsAdminSelect(Fl_Hold_Browser*, void*)
{
    int id = browserSelectedId(alarmsAdminBrowser);
    if (id <= 0) return;
    showAlarmForm(findAlarmById(database, id));
}

extern void OnAlarmNew(Fl_Button*, void*)
{
    alarmsAdminBrowser->value(0);
    showAlarmForm(Alarm());
    alarmEditCode->take_focus();
}

extern void OnAlarmSave(Fl_Button*, void*)
{
    Alarm alarm;
    alarm.id = selectedAdminAlarmId;
    alarm.code = trim(alarmEditCode->value());
    alarm.title = trim(alarmEditTitle->value());
    alarm.description = trim(alarmEditDescription->value());
    alarm.severity = alarmEditSeverity->value() >= 0 ? alarmEditSeverity->value() : 0;

    if (alarm.code.empty() || alarm.title.empty()) {
        fl_alert("Codice e titolo dell'allarme sono obbligatori");
        return;
    }

    Alarm existing = findByCode(database, alarm.code);
    if (existing.id != 0 && existing.id != alarm.id) {
        fl_alert("Il codice %s e' gia' usato da un altro allarme", alarm.code.c_str());
        return;
    }

    bool ok;
    if (alarm.id == 0)
        ok = insertAlarm(database, alarm, &alarm.id);
    else
        ok = updateAlarm(database, alarm);

    if (!ok) {
        fl_alert("Errore nel salvataggio dell'allarme: %s", sqlite3_errmsg(database));
        return;
    }

    refreshAlarmsAdmin(alarm.id);
    setStatus("Allarme %s salvato", alarm.code.c_str());
}

extern void OnAlarmDelete(Fl_Button*, void*)
{
    if (selectedAdminAlarmId <= 0) return;

    Alarm alarm = findAlarmById(database, selectedAdminAlarmId);
    if (fl_choice("Eliminare l'allarme %s?\nVerranno rimossi anche i collegamenti alle procedure.\n"
                  "Lo storico delle diagnostiche resta invariato.", "Annulla", "Elimina", nullptr,
                  alarm.code.c_str()) != 1)
        return;

    if (!deleteAlarm(database, alarm.id)) {
        fl_alert("Errore nell'eliminazione: %s", sqlite3_errmsg(database));
        return;
    }

    refreshAlarmsAdmin(0);
    setStatus("Allarme %s eliminato", alarm.code.c_str());
}

/********************************************************
******************** PAGINA PROCEDURE ********************
*********************************************************/
// Editor ad albero: al centro l'albero della procedura (clic su un nodo = selezione),
// a destra il passo selezionato e le risposte dell'operatore con le azioni rapide.

std::vector<ProcedureStep> editorSteps;                   // passi della procedura in modifica
std::vector<StepBranch> editorBranches;                   // risposte del passo selezionato
std::vector<std::pair<int, std::string>> branchTargets;   // voci di branchTargetChoice: (stepId, esito)
int selectedBranchId = 0;

void refreshBranchEditor(int selectBranchId);

const ProcedureStep* editorStep(int stepId)
{
    for (const ProcedureStep& s : editorSteps)
        if (s.id == stepId) return &s;
    return nullptr;
}

void setProcedureEditing(bool enabled)
{
    if (enabled) { editorTreePanel->activate(); stepNewRootButton->activate(); }
    else { editorTreePanel->deactivate(); stepNewRootButton->deactivate(); }
}

/// mostra il passo nell'ispettore; nullptr = nessun passo selezionato
void showStepForm(const ProcedureStep* step)
{
    if (!step) {
        selectedStepId = 0;
        stepEditOrder->value(1);
        stepEditTitle->value("");
        stepEditInstruction->value("");
        stepEditQuestion->value("");
        stepEditEscalation->value(0);
        fillRoleChoice(stepEditRole, "");
        stepForm->copy_label("Passo selezionato: clic su un nodo dell'albero");
        stepForm->deactivate();
    }
    else {
        selectedStepId = step->id;
        stepEditOrder->value(step->order);
        stepEditTitle->value(step->title.c_str());
        stepEditInstruction->value(step->instruction.c_str());
        stepEditQuestion->value(step->question.c_str());
        stepEditEscalation->value(step->escalationRequired ? 1 : 0);
        fillRoleChoice(stepEditRole, step->escalationRole);
        std::string label = "Passo " + std::to_string(step->order) + ": " + step->title;
        stepForm->copy_label(label.c_str());
        stepForm->activate();
    }
    stepForm->redraw();
    editTree->setState(selectedStepId, std::vector<int>());
    refreshBranchEditor(0);
}

/// ricarica albero e ispettore della procedura selezionata
void refreshEditor(int selectStepId)
{
    editorSteps.clear();
    std::map<int, std::vector<StepBranch>> branches;
    if (selectedAdminProcedureId > 0) {
        editorSteps = loadProcedureSteps(database, selectedAdminProcedureId);
        branches = loadProcedureBranches(database, selectedAdminProcedureId);
    }

    std::vector<TreeNode> tree = buildTree(editorSteps, branches);
    if (tree.empty())
        editTree->clearTree(selectedAdminProcedureId > 0
            ? "Procedura vuota: premi '+ Nuovo passo' per creare il primo passo"
            : "Seleziona una procedura a sinistra oppure creane una nuova");
    else
        editTree->setTree(tree);

    showStepForm(editorStep(selectStepId));
}

void refreshProcedureAdmin(int selectId)
{
    procedureAdminBrowser->clear();
    bool found = false;
    for (const ProcedureInfo& p : listProcedures(database)) {
        std::string line = p.name + "   (" + std::to_string(p.stepCount) + " passi, " +
                           std::to_string(p.alarmCount) + " allarmi)";
        browserAdd(procedureAdminBrowser, line, p.id);
        if (p.id == selectId) {
            found = true;
            procedureNameInput->value(p.name.c_str());
        }
    }

    selectedAdminProcedureId = found ? selectId : 0;
    browserSelectId(procedureAdminBrowser, selectedAdminProcedureId);

    if (!found) procedureNameInput->value("");
    if (selectedAdminProcedureId > 0) procedureDeleteButton->activate(); else procedureDeleteButton->deactivate();

    setProcedureEditing(selectedAdminProcedureId > 0);
    refreshEditor(selectedStepId);
}

extern void OnProcedureAdminSelect(Fl_Hold_Browser*, void*)
{
    int id = browserSelectedId(procedureAdminBrowser);
    if (id <= 0) return;
    selectedStepId = 0;
    refreshProcedureAdmin(id);
}

extern void OnProcedureNew(Fl_Button*, void*)
{
    selectedStepId = 0;
    refreshProcedureAdmin(0);
    procedureNameInput->take_focus();
    setStatus("Nuova procedura: inserire il nome e premere Salva");
}

extern void OnProcedureSave(Fl_Button*, void*)
{
    std::string name = trim(procedureNameInput->value());
    if (name.empty()) {
        fl_alert("Inserire il nome della procedura");
        return;
    }

    int existing = findProcedureByName(database, name);
    if (existing != 0 && existing != selectedAdminProcedureId) {
        fl_alert("Esiste gia' una procedura con il nome \"%s\"", name.c_str());
        return;
    }

    bool isNew = selectedAdminProcedureId == 0;
    int id = selectedAdminProcedureId;
    bool ok = isNew ? insertProcedure(database, name, id) : renameProcedure(database, id, name);

    if (!ok) {
        fl_alert("Errore nel salvataggio della procedura: %s", sqlite3_errmsg(database));
        return;
    }

    refreshProcedureAdmin(id);
    setStatus(isNew ? "Procedura \"%s\" creata: aggiungi il primo passo con '+ Nuovo passo'"
                    : "Procedura \"%s\" salvata", name.c_str());
}

extern void OnProcedureDelete(Fl_Button*, void*)
{
    if (selectedAdminProcedureId <= 0) return;

    std::string name = trim(procedureNameInput->value());
    if (fl_choice("Eliminare la procedura \"%s\"?\nVerranno eliminati anche tutti i passi, le risposte e i collegamenti agli allarmi.",
                  "Annulla", "Elimina", nullptr, name.c_str()) != 1)
        return;

    if (!deleteProcedure(database, selectedAdminProcedureId)) {
        fl_alert("Errore nell'eliminazione: %s", sqlite3_errmsg(database));
        return;
    }

    selectedStepId = 0;
    refreshProcedureAdmin(0);
    setStatus("Procedura \"%s\" eliminata", name.c_str());
}

/// clic nell'albero: un passo lo seleziona; una fine (Risolto/Escalation) seleziona quella risposta
extern void OnEditTreeClick(DecisionTreeView*, void*)
{
    const TreeBox* box = editTree->clickedBox();
    if (!box) return;

    if (box->terminal) {
        int fromStep = box->fromStepId, edgeIndex = box->edgeIndex;
        showStepForm(editorStep(fromStep));
        if (edgeIndex >= 0 && edgeIndex < static_cast<int>(editorBranches.size()))
            refreshBranchEditor(editorBranches[edgeIndex].id);
        return;
    }
    showStepForm(editorStep(box->stepId));
}

/// chiede un testo con una finestra; false se annullato o vuoto
bool askText(const char* question, std::string& out, const char* defaultValue = "")
{
    const char* r = fl_input("%s", defaultValue, question);
    if (!r) return false;
    out = trim(r);
    return !out.empty();
}

/// crea un passo in fondo alla procedura; restituisce il suo id (0 se errore)
int createStepAtEnd(const std::string& title)
{
    ProcedureStep step;
    step.title = title;
    int order = countSteps(database, selectedAdminProcedureId) + 1;
    int newId = 0;
    if (!insertStepAt(database, selectedAdminProcedureId, order, step, &newId)) {
        fl_alert("Errore nella creazione del passo: %s", sqlite3_errmsg(database));
        return 0;
    }
    return newId;
}

extern void OnStepNewRoot(Fl_Button*, void*)
{
    if (selectedAdminProcedureId <= 0) {
        fl_alert("Selezionare o salvare prima una procedura");
        return;
    }
    std::string title;
    if (!askText("Titolo del nuovo passo:", title)) return;

    int newId = createStepAtEnd(title);
    if (newId == 0) return;

    selectedStepId = newId;
    refreshProcedureAdmin(selectedAdminProcedureId);
    stepEditInstruction->take_focus();
    setStatus("Passo \"%s\" creato: scrivi istruzione e domanda, poi Salva passo", title.c_str());
}

extern void OnStepSave(Fl_Button*, void*)
{
    if (selectedAdminProcedureId <= 0 || selectedStepId <= 0) return;

    ProcedureStep step;
    step.id = selectedStepId;
    step.order = static_cast<int>(stepEditOrder->value());
    step.title = trim(stepEditTitle->value());
    step.instruction = trim(stepEditInstruction->value());
    step.question = trim(stepEditQuestion->value());
    step.escalationRequired = stepEditEscalation->value() != 0;
    step.escalationRole = choiceText(stepEditRole);

    if (step.title.empty() || step.instruction.empty()) {
        fl_alert("Titolo e istruzione del passo sono obbligatori");
        return;
    }
    if (step.escalationRequired && step.escalationRole.empty()) {
        fl_alert("Selezionare il ruolo di escalation");
        return;
    }

    if (!updateStep(database, step) || !moveStepTo(database, step.id, step.order)) {
        fl_alert("Errore nel salvataggio del passo: %s", sqlite3_errmsg(database));
        return;
    }

    refreshProcedureAdmin(selectedAdminProcedureId);
    setStatus("Passo \"%s\" salvato", step.title.c_str());
}

extern void OnStepDelete(Fl_Button*, void*)
{
    if (selectedStepId <= 0) return;

    if (fl_choice("Eliminare il passo selezionato?\nVerranno tolte anche le risposte che partono da questo passo\n"
                  "o che portano a questo passo. I passi successivi verranno rinumerati.",
                  "Annulla", "Elimina", nullptr) != 1)
        return;

    if (!deleteStep(database, selectedStepId)) {
        fl_alert("Errore nell'eliminazione del passo: %s", sqlite3_errmsg(database));
        return;
    }

    selectedStepId = 0;
    refreshProcedureAdmin(selectedAdminProcedureId);
    setStatus("Passo eliminato");
}

/********************************************************
************ RISPOSTE DEL PASSO (pagina Procedure) *******
*********************************************************/

std::string branchTargetText(const StepBranch& b)
{
    if (b.nextStepId == 0)
        return b.outcome == "RISOLTO" ? "Risolto" : "Escalation";
    if (const ProcedureStep* s = editorStep(b.nextStepId))
        return "Passo " + std::to_string(s->order) + " - " + s->title;
    return "Passo ?";
}

void fillBranchTargets(int excludeStepId)
{
    branchTargetChoice->clear();
    branchTargets.clear();
    for (const ProcedureStep& s : editorSteps) {
        if (s.id == excludeStepId) continue;
        branchTargetChoice->add(menuSafe("Passo " + std::to_string(s.order) + " - " + s.title).c_str());
        branchTargets.push_back({ s.id, "" });
    }
    branchTargetChoice->add("Fine: problema risolto");
    branchTargets.push_back({ 0, "RISOLTO" });
    branchTargetChoice->add("Fine: escalation");
    branchTargets.push_back({ 0, "ESCALATION" });
    branchTargetChoice->value(0);
}

void selectBranchTarget(const StepBranch& b)
{
    for (size_t i = 0; i < branchTargets.size(); i++) {
        if ((b.nextStepId > 0 && branchTargets[i].first == b.nextStepId) ||
            (b.nextStepId == 0 && branchTargets[i].first == 0 && branchTargets[i].second == b.outcome)) {
            branchTargetChoice->value(static_cast<int>(i));
            return;
        }
    }
}

/// ricarica le risposte del passo selezionato; senza passo selezionato il riquadro e' disattivato
void refreshBranchEditor(int selectBranchId)
{
    branchesBrowser->clear();
    editorBranches.clear();
    selectedBranchId = 0;
    branchLabelInput->value("");

    if (selectedStepId <= 0) {
        branchTargetChoice->clear();
        branchPanel->deactivate();
        branchPanel->redraw();
        return;
    }

    branchPanel->activate();
    fillBranchTargets(selectedStepId);

    editorBranches = loadBranches(database, selectedStepId);
    for (const StepBranch& b : editorBranches) {
        browserAdd(branchesBrowser, b.label + "   ->   " + branchTargetText(b), b.id);
        if (b.id == selectBranchId) {
            selectedBranchId = b.id;
            branchLabelInput->value(b.label.c_str());
            selectBranchTarget(b);
        }
    }
    if (editorBranches.empty())
        branchesBrowser->add(procedureHasBranches(database, selectedAdminProcedureId)
            ? "(nessuna risposta: il passo e' una foglia)"
            : "(procedura lineare: prosegue al passo successivo)");
    browserSelectId(branchesBrowser, selectedBranchId);

    if (selectedBranchId > 0) { branchUpdateButton->activate(); branchDeleteButton->activate(); }
    else { branchUpdateButton->deactivate(); branchDeleteButton->deactivate(); }
    branchPanel->redraw();
}

extern void OnBranchSelect(Fl_Hold_Browser*, void*)
{
    int id = browserSelectedId(branchesBrowser);
    if (id > 0) refreshBranchEditor(id);
}

/// true se il passo selezionato ha gia' una risposta con questa etichetta (esclusa excludeId)
bool branchLabelUsed(const std::string& label, int excludeId)
{
    for (const StepBranch& other : editorBranches)
        if (other.id != excludeId && other.label == label) return true;
    return false;
}

/// legge etichetta e destinazione dal form; false se non validi
bool readBranchForm(StepBranch& b)
{
    b.stepId = selectedStepId;
    b.label = trim(branchLabelInput->value());
    if (b.label.empty()) {
        fl_alert("Scrivere la risposta (es. SI, NO, Presente, Assente)");
        return false;
    }
    int idx = branchTargetChoice->value();
    if (idx < 0 || idx >= static_cast<int>(branchTargets.size())) {
        fl_alert("Scegliere dove porta la risposta");
        return false;
    }
    b.nextStepId = branchTargets[idx].first;
    b.outcome = branchTargets[idx].second;

    if (branchLabelUsed(b.label, b.id)) {
        fl_alert("Il passo ha gia' la risposta \"%s\"", b.label.c_str());
        return false;
    }
    return true;
}

/// prima diramazione in una procedura lineare: i collegamenti impliciti "al passo successivo"
/// diventano risposte esplicite "Continua", cosi' la sequenza esistente non si perde
void ensureExplicitBranches()
{
    if (selectedAdminProcedureId <= 0 || procedureHasBranches(database, selectedAdminProcedureId)) return;
    for (size_t i = 0; i + 1 < editorSteps.size(); i++) {
        StepBranch b;
        b.stepId = editorSteps[i].id;
        b.label = "Continua";
        b.nextStepId = editorSteps[i + 1].id;
        insertBranch(database, b);
    }
    editorBranches = loadBranches(database, selectedStepId);
}

void afterBranchChange(int selectStep, int branchId, const std::string& message)
{
    selectedStepId = selectStep;
    refreshProcedureAdmin(selectedAdminProcedureId);
    refreshBranchEditor(branchId);
    setStatus("%s", message.c_str());
}

bool saveNewBranch(StepBranch& b)
{
    ensureExplicitBranches();
    if (branchLabelUsed(b.label, 0)) {
        fl_alert("Il passo ha gia' la risposta \"%s\"", b.label.c_str());
        return false;
    }
    if (!insertBranch(database, b)) {
        fl_alert("Errore nel salvataggio della risposta: %s", sqlite3_errmsg(database));
        return false;
    }
    return true;
}

extern void OnBranchAdd(Fl_Button*, void*)
{
    if (selectedStepId <= 0) return;
    StepBranch b;
    if (!readBranchForm(b) || !saveNewBranch(b)) return;
    afterBranchChange(selectedStepId, 0, "Risposta \"" + b.label + "\" aggiunta");
}

extern void OnBranchUpdate(Fl_Button*, void*)
{
    if (selectedBranchId <= 0) return;
    StepBranch b;
    b.id = selectedBranchId;
    if (!readBranchForm(b)) return;
    if (!updateBranch(database, b)) {
        fl_alert("Errore nel salvataggio della risposta: %s", sqlite3_errmsg(database));
        return;
    }
    afterBranchChange(selectedStepId, b.id, "Risposta \"" + b.label + "\" modificata");
}

extern void OnBranchDelete(Fl_Button*, void*)
{
    if (selectedBranchId <= 0) return;
    if (!deleteBranch(database, selectedBranchId)) {
        fl_alert("Errore nella rimozione della risposta: %s", sqlite3_errmsg(database));
        return;
    }
    afterBranchChange(selectedStepId, 0, "Risposta rimossa");
}

/// azione rapida: risposta che crea e collega un nuovo passo (che diventa il selezionato)
extern void OnAddAnswerNewStep(Fl_Button*, void*)
{
    if (selectedStepId <= 0) return;
    int parentId = selectedStepId;

    std::string label, title;
    if (!askText("Risposta dell'operatore (es. SI, NO):", label)) return;
    if (branchLabelUsed(label, 0)) {
        fl_alert("Il passo ha gia' la risposta \"%s\"", label.c_str());
        return;
    }
    if (!askText("Titolo del nuovo passo a cui porta questa risposta:", title)) return;

    ensureExplicitBranches();
    if (branchLabelUsed(label, 0)) {
        fl_alert("Il passo ha gia' la risposta \"%s\"", label.c_str());
        afterBranchChange(parentId, 0, "Procedura convertita con risposte esplicite \"Continua\"");
        return;
    }
    int newId = createStepAtEnd(title);
    if (newId == 0) return;

    StepBranch b;
    b.stepId = parentId;
    b.label = label;
    b.nextStepId = newId;
    if (!insertBranch(database, b)) {
        fl_alert("Errore nel salvataggio della risposta: %s", sqlite3_errmsg(database));
        deleteStep(database, newId);
        afterBranchChange(parentId, 0, "Creazione annullata");
        return;
    }

    afterBranchChange(newId, 0, "Risposta \"" + label + "\" -> nuovo passo \"" + title +
                                "\": completa istruzione e domanda, poi Salva passo");
    stepEditInstruction->take_focus();
}

void addTerminalAnswer(const char* outcome, const char* defaultLabel)
{
    if (selectedStepId <= 0) return;
    std::string label;
    if (!askText("Risposta dell'operatore che chiude la diagnostica:", label, defaultLabel)) return;

    StepBranch b;
    b.stepId = selectedStepId;
    b.label = label;
    b.outcome = outcome;
    if (!saveNewBranch(b)) return;
    afterBranchChange(selectedStepId, b.id, "Risposta \"" + label + "\" -> " +
                      (std::string(outcome) == "RISOLTO" ? "Risolto" : "Escalation"));
}

extern void OnAddAnswerResolved(Fl_Button*, void*) { addTerminalAnswer("RISOLTO", "SI"); }
extern void OnAddAnswerEscalation(Fl_Button*, void*) { addTerminalAnswer("ESCALATION", "NO"); }

/********************************************************
****************** PAGINA COLLEGAMENTI *******************
*********************************************************/

void refreshLinks()
{
    int alarmSel = browserSelectedId(linkAlarmBrowser);
    int procSel = browserSelectedId(linkProcedureBrowser);

    linkAlarmBrowser->clear();
    for (const Alarm& a : listAlarms(database))
        browserAdd(linkAlarmBrowser, alarmLine(a), a.id);
    browserSelectId(linkAlarmBrowser, alarmSel);

    linkProcedureBrowser->clear();
    for (const ProcedureInfo& p : listProcedures(database))
        browserAdd(linkProcedureBrowser, p.name + "   (" + std::to_string(p.stepCount) + " passi)", p.id);
    browserSelectId(linkProcedureBrowser, procSel);

    linkRows = listLinks(database);
    linkExistingBrowser->clear();
    for (size_t i = 0; i < linkRows.size(); i++) {
        const LinkInfo& l = linkRows[i];
        browserAdd(linkExistingBrowser, l.alarmCode + "  " + l.alarmTitle + "   ->   " + l.procedureName,
                   static_cast<int>(i) + 1);
    }
}

extern void OnLinkCollega(Fl_Button*, void*)
{
    int alarmId = browserSelectedId(linkAlarmBrowser);
    int procedureId = browserSelectedId(linkProcedureBrowser);

    if (alarmId <= 0 || procedureId <= 0) {
        fl_alert("Selezionare un allarme e una procedura");
        return;
    }

    if (!linkAlarmProcedure(database, alarmId, procedureId)) {
        fl_alert("Errore nel collegamento: %s", sqlite3_errmsg(database));
        return;
    }

    if (sqlite3_changes(database) == 0)
        setStatus("Allarme e procedura erano gia' collegati");
    else
        setStatus("Collegamento salvato");

    refreshLinks();
}

extern void OnLinkScollega(Fl_Button*, void*)
{
    int index = browserSelectedId(linkExistingBrowser) - 1;
    if (index < 0 || index >= static_cast<int>(linkRows.size())) {
        fl_alert("Selezionare un collegamento nell'elenco a destra");
        return;
    }

    LinkInfo link = linkRows[index];
    if (!unlinkAlarmProcedure(database, link.alarmId, link.procedureId)) {
        fl_alert("Errore nello scollegamento: %s", sqlite3_errmsg(database));
        return;
    }

    setStatus("Scollegato: %s -> %s", link.alarmCode.c_str(), link.procedureName.c_str());
    refreshLinks();
}

/********************************************************
******************* INIZIALIZZAZIONE *********************
*********************************************************/

/// da chiamare dopo make_window() e make_escalation_window()
void InitUi()
{
    severityNames = loadSeverities(database);

    // il primo carattere '@' nei browser e' un comando di formato: disattivato per i testi del database
    Fl_Hold_Browser* browsers[] = { alarmListBrowser, alarmsAdminBrowser, procedureAdminBrowser,
                                    linkAlarmBrowser, linkProcedureBrowser, linkExistingBrowser };
    for (Fl_Hold_Browser* b : browsers) b->format_char(0);

    const char* filters[] = { "Tutti", "In corso", "Risolto", "Non risolto", "Interrotta" };
    historyFilterChoice->clear();
    for (const char* f : filters) historyFilterChoice->add(f);
    historyFilterChoice->value(0);

    fillRoleChoice(stepEditRole, "");
    fillSeverityChoice(0);

    clearDiagnosticView();
    refreshDiagnosticAlarmList();

    static const int logColumns[] = { 180, 150, 0 };
    accessLogBrowser->column_widths(logColumns);
    accessLogBrowser->format_char(0);
    usersBrowser->format_char(0);
    loginAccountBrowser->format_char(0);
    branchesBrowser->format_char(0);
    editorHintBox->copy_label("Blu = passo selezionato; bordo blu = dove portano le sue risposte");

    userEditRole->clear();
    userEditRole->add("Operatore");
    userEditRole->add("Addestratore");
    userEditRole->value(0);
}

/********************************************************
****************** PAGINA UTENTI *************************
*********************************************************/

const char* accessEventLabel(const std::string& event)
{
    if (event == "LOGIN") return "Accesso";
    if (event == "LOGOUT") return "Uscita";
    if (event == "LOGIN_FALLITO") return "Accesso fallito";
    if (event == "LOGIN_OSPITE") return "Accesso ospite";
    if (event == "LOGIN_OFFLINE") return "Accesso offline";
    if (event == "PUBBLICAZIONE") return "Pubblicazione dati";
    if (event == "PUBBLICAZIONE_FORZATA") return "Pubblicazione forzata";
    if (event == "IMPOSTAZIONI") return "Impostazioni modificate";
    return event.c_str();
}

void showUserForm(const User& user)
{
    selectedUserId = user.id;
    userEditUsername->value(user.username.c_str());
    userEditFullName->value(user.fullName.c_str());
    userEditRole->value(user.isTrainer() ? 1 : 0);
    userEditActive->value(user.active ? 1 : 0);
    userEditPassword->value("");
    userEditConfirm->value("");

    std::string info;
    if (user.id == 0)
        info = "Nuovo utente: la password e' obbligatoria (almeno 6 caratteri)";
    else
        info = "Lasciare vuota la password per non cambiarla  -  Ultimo accesso: " +
               (user.lastLogin.empty() ? std::string("mai") : user.lastLogin);
    userEditInfo->copy_label(info.c_str());
    userForm->copy_label(user.id == 0 ? "Nuovo utente" : "Dettaglio utente");
    userForm->redraw();
}

void refreshUsers(int selectId)
{
    // la gestione degli utenti richiede l'archivio credenziali raggiungibile
    bool canManage = credentials.canManage();
    if (canManage) userForm->activate(); else userForm->deactivate();
    usersBrowser->clear();
    User selected; selected.id = 0;
    for (const User& u : listUsers()) {
        std::string line = u.username + "   -   " + u.displayName() + "   [" + roleLabel(u.role) + "]";
        if (!u.active) line += "  (disattivato)";
        browserAdd(usersBrowser, line, u.id);
        if (u.id == selectId) selected = u;
    }
    browserSelectId(usersBrowser, selected.id);
    showUserForm(selected);

    if (!canManage) {
        std::string info = "Archivio credenziali non raggiungibile (" + credentials.describe() +
                           "): elenco dalla cache locale, modifiche non disponibili";
        userEditInfo->copy_label(info.c_str());
    }

    accessLogBrowser->clear();
    for (const AccessEvent& e : listAccessLog(200)) {
        std::string who = e.username;
        if (!e.fullName.empty()) who += " - " + e.fullName;
        std::string line = e.timestamp + "\t" + accessEventLabel(e.event) + "\t" + who;
        accessLogBrowser->add(line.c_str());
    }
}

extern void OnUsersSelect(Fl_Hold_Browser*, void*)
{
    int id = browserSelectedId(usersBrowser);
    if (id <= 0) return;
    showUserForm(findUserById(id));
}

extern void OnUserNew(Fl_Button*, void*)
{
    usersBrowser->value(0);
    User blank; blank.id = 0;
    showUserForm(blank);
    userEditUsername->take_focus();
}

extern void OnUserSave(Fl_Button*, void*)
{
    User user;
    user.id = selectedUserId;
    user.username = trim(userEditUsername->value());
    user.fullName = trim(userEditFullName->value());
    user.role = userEditRole->value() == 1 ? ROLE_ADDESTRATORE : ROLE_OPERATORE;
    user.active = userEditActive->value() != 0;
    std::string password = userEditPassword->value();
    std::string confirm = userEditConfirm->value();

    if (user.username.empty() || user.username.find(' ') != std::string::npos) {
        fl_alert("Il nome utente e' obbligatorio e non deve contenere spazi");
        return;
    }

    User existing = findUserByName(user.username);
    if (existing.id != 0 && existing.id != user.id) {
        fl_alert("Il nome utente %s e' gia' in uso", user.username.c_str());
        return;
    }

    if (user.id == 0 || !password.empty()) {
        if (password.size() < 6) {
            fl_alert("La password deve avere almeno 6 caratteri");
            return;
        }
        if (password != confirm) {
            fl_alert("Le due password non coincidono");
            return;
        }
    }

    if (user.id != 0) {
        User before = findUserById(user.id);
        bool wasActiveTrainer = before.active && before.isTrainer();
        bool staysActiveTrainer = user.active && user.isTrainer();

        if (user.id == currentUser.id && !staysActiveTrainer) {
            fl_alert("Non puoi disattivare il tuo account ne' togliergli il ruolo di addestratore");
            return;
        }
        if (wasActiveTrainer && !staysActiveTrainer && countActiveTrainers() <= 1) {
            fl_alert("Deve restare almeno un addestratore attivo");
            return;
        }
    }

    bool ok;
    if (user.id == 0)
        ok = createUser(user, password);
    else
        ok = updateUser(user) && (password.empty() || setUserPassword(user.id, password));

    if (!ok) {
        fl_alert("Errore nel salvataggio dell'utente: %s", credError());
        return;
    }

    if (user.id == currentUser.id) {
        currentUser.username = user.username;
        currentUser.fullName = user.fullName;
        std::string who = currentUser.displayName() + "\n" + roleLabel(currentUser.role);
        userBox->copy_label(who.c_str());
    }

    refreshUsers(user.id);
    setStatus("Utente %s salvato", user.username.c_str());
}

/********************************************************
************* LOGIN, PRIMO AVVIO, USCITA *****************
*********************************************************/

void centerOnScreen(Fl_Window* window)
{
    window->position((Fl::w() - window->w()) / 2, (Fl::h() - window->h()) / 2);
}

/// adatta barra superiore e pagine al ruolo dell'utente collegato
void applyRoleUi()
{
    bool trainer = currentUser.isTrainer();
    Fl_Color bar = trainer ? COLOR_TRAINER_BAR : COLOR_OPERATOR_BAR;
    Fl_Color sel = trainer ? COLOR_TRAINER_SEL : COLOR_OPERATOR_SEL;

    headerBar->color(bar);
    logoutButton->color(sel);
    appTitleBox->copy_label(trainer ? "Addestramento" : "Assistente diagnostica");

    Fl_Button* navs[] = { navDiagnostica, navStorico, navAllarmi, navProcedure, navCollegamenti, navUtenti };
    for (Fl_Button* b : navs) {
        b->color(bar);
        b->selection_color(sel);
        if (trainer) b->show(); else b->hide();
    }

    if (trainer) settingsButton->show(); else settingsButton->hide();
    settingsButton->color(bar);

    std::string who = currentUser.displayName() + "\n" + (currentUser.guest ? std::string("Ospite") : roleLabel(currentUser.role));
    userBox->copy_label(who.c_str());

    std::string op = (currentUser.guest ? "  " : "  Operatore: ") + currentUser.displayName();
    operatorNameBox->copy_label(op.c_str());

    clearDiagnosticView();
    alarmCodeInput->value("");
    refreshDiagnosticAlarmList();

    if (trainer) {
        selectedAdminAlarmId = 0;
        refreshAlarmsAdmin(0);
        showPage(pageAllarmi, navAllarmi);
        setStatus("Modalita' addestramento - %s - database: %s - credenziali: %s", currentUser.displayName().c_str(),
                  databasePath.c_str(), credentials.describe().c_str());
    }
    else {
        showPage(pageDiagnostica, navDiagnostica);
        setStatus("Benvenuto %s: cerca il codice dell'allarme per iniziare", currentUser.displayName().c_str());
        alarmCodeInput->take_focus();
    }
    operatorWindow->redraw();
}

std::string loginRole = "operatore";   // ruolo selezionato nella finestra di login
int loginPreselectUserId = 0;          // account da riproporre (ultimo utente o account appena creato)

void updateLoginRoleButtons()
{
    bool trainer = loginRole == ROLE_ADDESTRATORE;
    loginRoleOperatorButton->value(trainer ? 0 : 1);
    loginRoleTrainerButton->value(trainer ? 1 : 0);
    loginRoleOperatorButton->labelcolor(trainer ? FL_BLACK : FL_WHITE);
    loginRoleTrainerButton->labelcolor(trainer ? FL_WHITE : FL_BLACK);
    loginHeader->color(trainer ? COLOR_TRAINER_BAR : COLOR_OPERATOR_BAR);
    loginButton->color(trainer ? COLOR_TRAINER_BAR : fl_rgb_color(0x15, 0x65, 0xC0));
    loginWindow->redraw();
}

/// elenca gli account attivi del ruolo selezionato
void fillLoginAccounts(int selectId)
{
    loginAccountBrowser->clear();
    int count = 0;
    for (const User& u : listUsers()) {
        if (!u.active || u.role != loginRole) continue;
        std::string line = u.displayName();
        if (!u.fullName.empty()) line += "   (" + u.username + ")";
        browserAdd(loginAccountBrowser, line, u.id);
        count++;
    }
    browserSelectId(loginAccountBrowser, selectId);
    if (loginAccountBrowser->value() == 0 && count == 1)
        loginAccountBrowser->value(1);    // un solo account: gia' selezionato

    if (count > 0)
        loginMessageBox->copy_label("");
    else if (!credentials.online())
        loginMessageBox->copy_label(appSettings.isClient() ? "Server non raggiungibile e nessun account usato su questo PC"
                                                           : "Archivio credenziali non raggiungibile");
    else
        loginMessageBox->copy_label("Nessun account attivo con questo ruolo");
}

void setLoginRole(const std::string& role, int selectId)
{
    loginRole = role;
    updateLoginRoleButtons();
    fillLoginAccounts(selectId);
    loginPasswordInput->value("");
}

extern void OnLoginRoleOperator(Fl_Button*, void*)
{
    setLoginRole(ROLE_OPERATORE, 0);
    loginAccountBrowser->take_focus();
}

extern void OnLoginRoleTrainer(Fl_Button*, void*)
{
    setLoginRole(ROLE_ADDESTRATORE, 0);
    loginAccountBrowser->take_focus();
}

extern void OnLoginAccountSelect(Fl_Hold_Browser*, void*)
{
    if (browserSelectedId(loginAccountBrowser) <= 0) return;
    loginMessageBox->copy_label("");
    loginPasswordInput->value("");
    loginPasswordInput->take_focus();
    loginWindow->redraw();
}

void ShowLogin()
{
    // ripropone ruolo e account dell'ultimo utente, se ancora attivo
    User last; last.id = 0;
    if (loginPreselectUserId > 0) last = findUserById(loginPreselectUserId);
    std::string role = (last.id > 0 && last.active) ? last.role : loginRole;

    setLoginRole(role, last.active ? last.id : 0);
    centerOnScreen(loginWindow);
    loginWindow->show();

    if (browserSelectedId(loginAccountBrowser) > 0)
        loginPasswordInput->take_focus();
    else
        loginAccountBrowser->take_focus();
}

void ShowSetup()
{
    centerOnScreen(setupWindow);
    setupWindow->show();
    setupUserInput->take_focus();
}

void doLogin()
{
    int accountId = browserSelectedId(loginAccountBrowser);
    std::string password = loginPasswordInput->value();

    if (accountId <= 0) {
        loginMessageBox->copy_label("Selezionare il proprio account nell'elenco");
        loginWindow->redraw();
        return;
    }
    if (password.empty()) {
        loginMessageBox->copy_label("Inserire la password");
        loginPasswordInput->take_focus();
        loginWindow->redraw();
        return;
    }

    User selected = findUserById(accountId);

    User user;
    std::string message;
    bool offlineLogin = false;
    if (selected.id == 0 || !credentials.verifyLogin(selected.username, password, user, message, offlineLogin)) {
        loginMessageBox->copy_label(message.empty() ? "Account non trovato" : message.c_str());
        loginPasswordInput->value("");
        loginPasswordInput->take_focus();
        loginWindow->redraw();
        return;
    }

    // il ruolo dell'account deve corrispondere a quello scelto
    if (user.role != loginRole) {
        logAccess(user.id, user.username, "LOGOUT");
        loginMessageBox->copy_label("Il ruolo dell'account non corrisponde a quello selezionato");
        fillLoginAccounts(0);
        loginWindow->redraw();
        return;
    }

    currentUser = user;
    loginPreselectUserId = user.id;
    loginPasswordInput->value("");
    loginMessageBox->copy_label("");

    applyRoleUi();
    if (!operatorWindow->shown()) operatorWindow->show();
    loginWindow->hide();

    if (offlineLogin)
        setStatus("Accesso offline (%s non raggiungibile): gestione utenti non disponibile fino al ritorno della connessione",
                  credentials.describe().c_str());
    if (appSettings.isClient()) syncClient.syncNow();
    credentials.flushAccessQueue();
    UpdateNetworkStatus();
}

extern void OnLoginButton(Fl_Button*, void*) { doLogin(); }

/// accesso ospite: nessuna password, solo diagnostica; nome facoltativo per lo storico
extern void OnLoginGuest(Fl_Button*, void*)
{
    const char* r = fl_input("Accesso ospite: solo diagnostica guidata.\nNome (facoltativo, compare nello storico):", "");
    if (!r) return;     // annullato
    std::string name = trim(r);

    User guest;
    guest.id = 0;
    guest.guest = true;
    guest.role = ROLE_OPERATORE;
    guest.username = name.empty() ? "ospite" : "ospite (" + name + ")";
    guest.fullName = name.empty() ? "Ospite" : "Ospite - " + name;

    logAccess(0, guest.username, "LOGIN_OSPITE");

    currentUser = guest;
    loginPreselectUserId = 0;
    loginPasswordInput->value("");
    loginMessageBox->copy_label("");

    applyRoleUi();
    if (!operatorWindow->shown()) operatorWindow->show();
    loginWindow->hide();
}
extern void OnLoginPasswordEnter(Fl_Secret_Input*, void*) { doLogin(); }

extern void OnLoginExit(Fl_Button*, void*)
{
    loginWindow->hide();          // nessuna finestra aperta: il programma termina
}

extern void OnLoginWindowClose(Fl_Double_Window*, void*)
{
    if (Fl::event() == FL_SHORTCUT && Fl::event_key() == FL_Escape) return;   // Esc non chiude
    loginWindow->hide();
}

extern void OnSetupCreate(Fl_Button*, void*)
{
    User user;
    user.username = trim(setupUserInput->value());
    user.fullName = trim(setupFullNameInput->value());
    user.role = ROLE_ADDESTRATORE;
    user.active = true;
    std::string password = setupPasswordInput->value();

    if (user.username.empty() || user.username.find(' ') != std::string::npos) {
        fl_alert("Il nome utente e' obbligatorio e non deve contenere spazi");
        return;
    }
    if (password.size() < 6) {
        fl_alert("La password deve avere almeno 6 caratteri");
        return;
    }
    if (password != setupConfirmInput->value()) {
        fl_alert("Le due password non coincidono");
        return;
    }

    User existing = findUserByName(user.username);
    bool ok;
    if (existing.id != 0) {
        // l'account esiste ma non e' un addestratore attivo: viene promosso e riattivato
        user.id = existing.id;
        ok = updateUser(user) && setUserPassword(user.id, password);
    }
    else {
        ok = createUser(user, password);
    }

    if (!ok) {
        fl_alert("Errore nella creazione dell'account: %s", credError());
        return;
    }

    setupPasswordInput->value("");
    setupConfirmInput->value("");
    loginPreselectUserId = user.id;
    ShowLogin();
    loginMessageBox->copy_label("Account creato: inserisci la password per accedere");
    setupWindow->hide();
}

extern void OnSetupExit(Fl_Button*, void*)
{
    setupWindow->hide();
}

extern void OnSetupWindowClose(Fl_Double_Window*, void*)
{
    if (Fl::event() == FL_SHORTCUT && Fl::event_key() == FL_Escape) return;
    setupWindow->hide();
}

/// chiede conferma se c'e' una diagnostica in corso; false se l'utente annulla
bool confirmLeaveDiagnostic()
{
    if (diagnosticSessionId <= 0) return true;
    if (fl_choice("C'e' una diagnostica in corso (allarme %s).\nVerra' registrata come INTERROTTA. Continuare?",
                  "Annulla", "Continua", nullptr, currentAlarmCode.c_str()) != 1)
        return false;
    closeActiveSession("INTERROTTA");
    resetWorkflow();
    return true;
}

void endUserSession()
{
    if (currentUser.loggedIn())
        logAccess(currentUser.id, currentUser.username, "LOGOUT");
    currentUser = User();
    currentUser.id = 0;
    HideSettingsWindow();
    if (appSettings.isClient()) {
        if (syncClient.remote.reachable) syncClient.remote.logout();
        else syncClient.remote.clearSession();
        syncClient.syncNow();
    }
}

extern void OnLogout(Fl_Button*, void*)
{
    if (!confirmLeaveDiagnostic()) return;

    loginPreselectUserId = currentUser.id;
    endUserSession();

    ShowLogin();              // prima si mostra il login, poi si nasconde la finestra principale
    operatorWindow->hide();
}

extern void OnMainWindowClose(Fl_Double_Window*, void*)
{
    if (Fl::event() == FL_SHORTCUT && Fl::event_key() == FL_Escape) return;   // Esc non chiude il programma
    if (!confirmLeaveDiagnostic()) return;

    endUserSession();
    escalationWindow->hide();
    operatorWindow->hide();
}
