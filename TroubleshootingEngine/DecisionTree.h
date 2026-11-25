#pragma once
// DecisionTree.h - widget FLTK che disegna l'albero decisionale della procedura
// e permette di selezionare un ramo cliccando sul nodo di destinazione.

#include <FL/Fl.H>
#include <FL/Fl_Widget.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>
#include <vector>
#include <string>
#include <set>
#include <cmath>

#include "DecisionTreeLayout.h"

class DecisionTreeView : public Fl_Widget
{
    std::vector<TreeNode> m_nodes;
    TreeLayout m_layout;
    bool m_layoutDirty = true;

    int m_currentStepId = 0;
    std::vector<int> m_path;        // passi visitati, dal primo al corrente
    std::string m_emptyText = "Nessuna procedura in corso";

    int m_clickedBox = -1;

    static Fl_Color rgb(int r, int g, int b) { return fl_rgb_color((uchar)r, (uchar)g, (uchar)b); }

    void ensureLayout()
    {
        if (!m_layoutDirty) return;
        m_layout = layoutTree(m_nodes, x() + 8, y() + 8, w() - 16, h() - 16);
        m_layoutDirty = false;
    }

    const TreeNode* node(int stepId) const
    {
        for (const TreeNode& n : m_nodes)
            if (n.stepId == stepId) return &n;
        return nullptr;
    }

    bool inPath(int stepId) const
    {
        for (int s : m_path) if (s == stepId) return true;
        return false;
    }

    /// true se il ramo from -> to e' stato percorso (passi consecutivi nel percorso)
    bool edgeInPath(int from, int to) const
    {
        for (size_t i = 0; i + 1 < m_path.size(); i++)
            if (m_path[i] == from && m_path[i + 1] == to) return true;
        return false;
    }

    std::string fit(const std::string& text, int maxW) const
    {
        if (fl_width(text.c_str()) <= maxW) return text;
        std::string t = text;
        while (!t.empty() && fl_width((t + "...").c_str()) > maxW) {
            t.pop_back();
            while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back(); // UTF-8
        }
        return t + "...";
    }

    struct EdgeLabel { std::string text; int x, y; Fl_Color color; bool back; int fromBottom; };
    std::vector<EdgeLabel> m_labels;    // etichette raccolte durante il disegno delle linee

    void drawArrowHead(int x1, int y1, int x2, int y2)
    {
        double dx = x2 - x1, dy = y2 - y1;
        double len = std::sqrt(dx * dx + dy * dy);
        if (len < 1) return;
        dx /= len; dy /= len;
        int bx = static_cast<int>(x2 - dx * 8), by = static_cast<int>(y2 - dy * 8);
        int px = static_cast<int>(-dy * 4), py = static_cast<int>(dx * 4);
        fl_polygon(x2, y2, bx + px, by + py, bx - px, by - py);
    }

    void drawEdge(const TreeBox& from, const TreeBox& to, const std::string& label, Fl_Color color, int width,
                  bool dashed)
    {
        fl_color(color);
        fl_line_style(dashed ? FL_DASH : FL_SOLID, width);

        if (to.level > from.level) {
            // ramo in avanti: linea diretta dal genitore al figlio, etichetta lungo la linea
            int x1 = from.x + from.w / 2, y1 = from.y + from.h;
            int x2 = to.x + to.w / 2, y2 = to.y;
            fl_line(x1, y1, x2, y2);
            fl_line_style(0);
            drawArrowHead(x1, y1, x2, y2);
            if (!label.empty())
                m_labels.push_back({ label, x1 + (x2 - x1) * 62 / 100, y1 + (y2 - y1) * 62 / 100, color, false, 0 });
        }
        else {
            // ramo di ritorno: scende sotto il passo, corre tra le righe fino al bordo destro,
            // sale e rientra nel passo di destinazione dall'alto: non attraversa nessun nodo
            int side = x() + w() - 6;
            int sx = from.x + from.w - 12, sy = from.y + from.h;
            int belowY = sy + 7;
            int tx = to.x + to.w - 12, ty = to.y;
            int aboveY = ty - 7;
            fl_line(sx, sy, sx, belowY);
            fl_line(sx, belowY, side, belowY);
            fl_line(side, belowY, side, aboveY);
            fl_line(side, aboveY, tx, aboveY);
            fl_line(tx, aboveY, tx, ty);
            fl_line_style(0);
            drawArrowHead(tx, aboveY, tx, ty);
            if (!label.empty())
                m_labels.push_back({ label, side, belowY, color, true, 0 });
        }
    }

    /// etichette dei rami, disegnate sopra linee e nodi; se si sovrappongono a un'etichetta
    /// gia' disegnata provano una riga sopra, una sotto, due sopra
    void drawLabels()
    {
        struct Rect { int x, y, w, h; };
        std::vector<Rect> placed;
        auto overlaps = [&](const Rect& r) {
            for (const Rect& p : placed)
                if (r.x < p.x + p.w && p.x < r.x + r.w && r.y < p.y + p.h && p.y < r.y + r.h) return true;
            return false;
        };

        fl_font(FL_HELVETICA_BOLD, (std::max)(9, m_layout.fontSize - 1));
        int th = fl_height();
        for (const EdgeLabel& l : m_labels) {
            std::string text = fit(l.text, (std::min)(130, (std::max)(30, w() - 20)));
            int tw = static_cast<int>(fl_width(text.c_str())) + 8;
            int lx = l.x, ly = l.y;
            if (l.back) {
                // ramo di ritorno: sotto la corsia orizzontale, allineata al bordo destro
                lx = l.x - tw / 2 - 4;
                ly = l.y + th / 2 + 2;
            }
            lx = (std::max)(x() + 2 + tw / 2, (std::min)(lx, x() + w() - 2 - tw / 2));

            Rect base{ lx - tw / 2, ly - th / 2, tw, th };
            Rect r = base;
            const int shifts[] = { 0, -(th + 1), th + 1, -2 * (th + 1) };
            for (int dy : shifts) {
                r = base;
                r.y += dy;
                if (!overlaps(r)) break;
            }
            placed.push_back(r);

            fl_color(FL_WHITE);
            fl_rectf(r.x, r.y, r.w, r.h);
            fl_color(l.color);
            fl_draw(text.c_str(), r.x, r.y, r.w, r.h, FL_ALIGN_CENTER);
        }
        m_labels.clear();
    }

    void drawBox(const TreeBox& b)
    {
        Fl_Color fill, border, text;
        int borderW = 1;
        std::string caption;

        if (b.terminal) {
            bool ok = b.outcome == "RISOLTO";
            fill = ok ? rgb(0xE3, 0xF1, 0xE4) : rgb(0xFF, 0xCD, 0xD2);
            text = ok ? rgb(0x2E, 0x7D, 0x32) : rgb(0xC6, 0x28, 0x28);
            border = text;
            caption = ok ? "Risolto" : "Escalation";
            if (b.fromStepId == m_currentStepId) borderW = 2;
        }
        else {
            const TreeNode* n = node(b.stepId);
            caption = n ? std::to_string(n->order) + ". " + n->title : "?";
            bool current = b.stepId == m_currentStepId;
            bool visited = inPath(b.stepId);
            bool reachable = false;
            if (const TreeNode* cur = node(m_currentStepId))
                for (const TreeEdge& e : cur->edges) if (e.targetStepId == b.stepId) reachable = true;

            if (current) { fill = rgb(0x15, 0x65, 0xC0); text = FL_WHITE; border = rgb(0x0D, 0x47, 0xA1); borderW = 2; }
            else if (visited) { fill = rgb(0xCF, 0xE0, 0xF7); text = rgb(0x1F, 0x38, 0x64); border = rgb(0x90, 0xB4, 0xE0); }
            else if (reachable) { fill = FL_WHITE; text = rgb(0x15, 0x65, 0xC0); border = rgb(0x15, 0x65, 0xC0); borderW = 2; }
            else { fill = rgb(0xF7, 0xF8, 0xFA); text = rgb(0x5F, 0x63, 0x68); border = rgb(0xC8, 0xCD, 0xD3); }

            if (n && n->escalation) {
                // segno rosso: il passo richiede escalation
                fl_color(rgb(0xC6, 0x28, 0x28));
                fl_rectf(b.x - 5, b.y, 4, b.h);
            }
        }

        fl_color(fill);
        fl_rectf(b.x, b.y, b.w, b.h);
        fl_color(border);
        fl_line_style(FL_SOLID, borderW);
        fl_rect(b.x, b.y, b.w, b.h);
        fl_line_style(0);

        fl_font(b.terminal ? FL_HELVETICA_BOLD : FL_HELVETICA, b.terminal ? m_layout.fontSize - 1 : m_layout.fontSize);
        fl_color(text);
        std::string t = fit(caption, b.w - 10);
        fl_draw(t.c_str(), b.x + 5, b.y, b.w - 10, b.h, b.terminal ? FL_ALIGN_CENTER : FL_ALIGN_LEFT);
    }

protected:
    void draw() override
    {
        draw_box();
        fl_push_clip(x(), y(), w(), h());
        ensureLayout();

        if (m_layout.boxes.empty()) {
            fl_font(FL_HELVETICA, 14);
            fl_color(rgb(0x8A, 0x8F, 0x96));
            fl_draw(m_emptyText.c_str(), x() + 10, y(), w() - 20, h(), FL_ALIGN_CENTER | FL_ALIGN_WRAP);
            fl_pop_clip();
            return;
        }

        // prima le linee, poi i nodi sopra
        for (const TreeNode& n : m_nodes) {
            const TreeBox* from = m_layout.stepBox(n.stepId);
            if (!from) continue;
            for (size_t e = 0; e < n.edges.size(); e++) {
                const TreeEdge& edge = n.edges[e];
                const TreeBox* to = edge.targetStepId > 0 ? m_layout.stepBox(edge.targetStepId)
                                                          : m_layout.terminalBox(n.stepId, static_cast<int>(e));
                if (!to) continue;

                Fl_Color color = rgb(0xB0, 0xB6, 0xBE);
                int width = 1;
                if (n.stepId == m_currentStepId) { color = rgb(0x15, 0x65, 0xC0); width = 2; }
                else if (edge.targetStepId > 0 && edgeInPath(n.stepId, edge.targetStepId)) { color = rgb(0x1F, 0x38, 0x64); width = 3; }

                bool dashed = edge.targetStepId > 0 && to->level <= from->level;
                drawEdge(*from, *to, edge.label, color, width, dashed);
            }
        }
        for (const TreeBox& b : m_layout.boxes) drawBox(b);
        drawLabels();

        fl_pop_clip();
    }

public:
    DecisionTreeView(int X, int Y, int W, int H, const char* L = 0) : Fl_Widget(X, Y, W, H, L)
    {
        box(FL_FLAT_BOX);
        color(FL_WHITE);
    }

    void setTree(const std::vector<TreeNode>& nodes)
    {
        m_nodes = nodes;
        m_layoutDirty = true;
        redraw();
    }

    void setState(int currentStepId, const std::vector<int>& path)
    {
        m_currentStepId = currentStepId;
        m_path = path;
        redraw();
    }

    void clearTree(const char* emptyText)
    {
        m_nodes.clear();
        m_path.clear();
        m_currentStepId = 0;
        m_emptyText = emptyText ? emptyText : "";
        m_layoutDirty = true;
        redraw();
    }

    /// ultimo nodo cliccato (valido nel callback)
    const TreeBox* clickedBox() const
    {
        if (m_clickedBox < 0 || m_clickedBox >= static_cast<int>(m_layout.boxes.size())) return nullptr;
        return &m_layout.boxes[m_clickedBox];
    }

    void resize(int X, int Y, int W, int H) override
    {
        Fl_Widget::resize(X, Y, W, H);
        m_layoutDirty = true;
    }

    int handle(int event) override
    {
        switch (event) {
        case FL_PUSH:
            ensureLayout();
            m_clickedBox = m_layout.hit(Fl::event_x(), Fl::event_y());
            if (m_clickedBox >= 0) do_callback();
            return 1;
        case FL_MOVE: {
            ensureLayout();
            int over = m_layout.hit(Fl::event_x(), Fl::event_y());
            window()->cursor(over >= 0 ? FL_CURSOR_HAND : FL_CURSOR_DEFAULT);
            return 1;
        }
        case FL_ENTER:
            return 1;
        case FL_LEAVE:
            window()->cursor(FL_CURSOR_DEFAULT);
            return 1;
        }
        return Fl_Widget::handle(event);
    }
};
