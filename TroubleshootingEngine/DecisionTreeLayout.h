#pragma once
// DecisionTreeLayout.h - modello e calcolo della disposizione dell'albero decisionale.
// Non dipende da FLTK: il disegno e' in DecisionTree.h.

#include <vector>
#include <string>
#include <map>
#include <set>
#include <deque>
#include <algorithm>

/// ramo uscente da un passo: verso un altro passo (targetStepId) o verso una fine (outcome)
struct TreeEdge
{
    int branchId = 0;           // 0 = prosecuzione implicita al passo successivo
    std::string label;          // es. "SI", "NO"; vuoto per la prosecuzione implicita
    int targetStepId = 0;       // 0 = fine
    std::string outcome;        // "RISOLTO" o "ESCALATION" quando targetStepId = 0
};

struct TreeNode
{
    int stepId = 0;
    int order = 0;
    std::string title;
    bool escalation = false;
    std::vector<TreeEdge> edges;
};

/// rettangolo di un nodo: un passo (stepId > 0) oppure una fine (terminal)
struct TreeBox
{
    int x = 0, y = 0, w = 0, h = 0;
    int level = 0;
    bool terminal = false;
    int stepId = 0;             // passo (se non terminal)
    int fromStepId = 0;         // per le fini: passo di provenienza
    int edgeIndex = -1;         // per le fini: indice del ramo nel passo di provenienza
    std::string outcome;

    bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

struct TreeLayout
{
    std::vector<TreeBox> boxes;
    std::map<int, int> boxOfStep;                    // stepId -> indice in boxes
    std::map<std::pair<int, int>, int> boxOfTerminal; // (fromStepId, edgeIndex) -> indice in boxes
    int levels = 0;
    int fontSize = 13;

    const TreeBox* stepBox(int stepId) const
    {
        auto it = boxOfStep.find(stepId);
        return it == boxOfStep.end() ? nullptr : &boxes[it->second];
    }
    const TreeBox* terminalBox(int fromStepId, int edgeIndex) const
    {
        auto it = boxOfTerminal.find({ fromStepId, edgeIndex });
        return it == boxOfTerminal.end() ? nullptr : &boxes[it->second];
    }
    /// indice del box che contiene il punto, -1 se nessuno
    int hit(int px, int py) const
    {
        for (size_t i = 0; i < boxes.size(); i++)
            if (boxes[i].contains(px, py)) return static_cast<int>(i);
        return -1;
    }
};

/// dispone l'albero a livelli (visita in ampiezza dal primo passo) nell'area x, y, w, h
inline TreeLayout layoutTree(const std::vector<TreeNode>& nodes, int X, int Y, int W, int H)
{
    TreeLayout layout;
    if (nodes.empty() || W < 40 || H < 40) return layout;

    std::map<int, const TreeNode*> byId;
    for (const TreeNode& n : nodes) byId[n.stepId] = &n;

    // elementi per livello: passi e fini, nell'ordine in cui vengono scoperti
    struct Item { bool terminal; int stepId; int fromStepId; int edgeIndex; std::string outcome; };
    std::vector<std::vector<Item>> levelItems;
    std::set<int> placed;

    auto place = [&](int level, const Item& item) {
        if (static_cast<int>(levelItems.size()) <= level) levelItems.resize(level + 1);
        levelItems[level].push_back(item);
    };

    // radice: passo con ordine minimo; i passi non raggiungibili vengono aggiunti in coda
    std::vector<const TreeNode*> sorted;
    for (const TreeNode& n : nodes) sorted.push_back(&n);
    std::sort(sorted.begin(), sorted.end(), [](const TreeNode* a, const TreeNode* b) { return a->order < b->order; });

    for (const TreeNode* start : sorted) {
        if (placed.count(start->stepId)) continue;
        int startLevel = static_cast<int>(levelItems.size());
        std::deque<std::pair<int, int>> queue;   // (stepId, livello)
        queue.push_back({ start->stepId, startLevel });
        placed.insert(start->stepId);
        place(startLevel, { false, start->stepId, 0, -1, "" });

        while (!queue.empty()) {
            auto [stepId, level] = queue.front();
            queue.pop_front();
            const TreeNode* node = byId[stepId];
            for (size_t e = 0; e < node->edges.size(); e++) {
                const TreeEdge& edge = node->edges[e];
                if (edge.targetStepId > 0) {
                    if (byId.count(edge.targetStepId) && !placed.count(edge.targetStepId)) {
                        placed.insert(edge.targetStepId);
                        place(level + 1, { false, edge.targetStepId, 0, -1, "" });
                        queue.push_back({ edge.targetStepId, level + 1 });
                    }
                }
                else if (!edge.outcome.empty()) {
                    place(level + 1, { true, 0, stepId, static_cast<int>(e), edge.outcome });
                }
            }
        }
    }

    layout.levels = static_cast<int>(levelItems.size());
    int levelH = H / (std::max)(1, layout.levels);
    int boxH = (std::min)(36, (std::max)(18, levelH - 22));     // spazio tra livelli per linee ed etichette
    layout.fontSize = (std::max)(9, (std::min)(14, boxH * 2 / 5 + 1));

    for (int level = 0; level < layout.levels; level++) {
        const std::vector<Item>& items = levelItems[level];
        int count = static_cast<int>(items.size());
        int slotW = W / (std::max)(1, count);
        int boxW = (std::min)(190, (std::max)(24, slotW - 10));
        int y = Y + level * levelH + (levelH - boxH) / 2;

        for (int i = 0; i < count; i++) {
            const Item& it = items[i];
            TreeBox box;
            box.terminal = it.terminal;
            int w = it.terminal ? (std::min)(boxW, 110) : boxW;
            box.w = w;
            box.h = it.terminal ? (std::max)(16, boxH - 6) : boxH;
            box.x = X + i * slotW + (slotW - w) / 2;
            box.y = it.terminal ? y + 3 : y;
            box.level = level;
            box.stepId = it.stepId;
            box.fromStepId = it.fromStepId;
            box.edgeIndex = it.edgeIndex;
            box.outcome = it.outcome;

            int index = static_cast<int>(layout.boxes.size());
            layout.boxes.push_back(box);
            if (it.terminal) layout.boxOfTerminal[{ it.fromStepId, it.edgeIndex }] = index;
            else layout.boxOfStep[it.stepId] = index;
        }
    }
    return layout;
}
