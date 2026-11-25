#pragma once

#include <FL/Fl_Table_Row.H>
#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <vector>
#include <string>

#include "SqlObj.h"

/// Riga dello storico diagnostiche
struct SessionRow
{
    int id = 0;
    std::string alarmCode;
    std::string operatorName;
    std::string procedureName;
    std::string startTime;
    std::string endTime;
    std::string duration;
    std::string result;
    std::string escalationRole;
    std::string notes;
    std::string path;            // percorso seguito nell'albero decisionale
};

/// Tabella base: intestazione, righe alternate, riga selezionata evidenziata
class BaseTable : public Fl_Table_Row
{
protected:
    std::vector<std::string> m_headers;
    std::vector<int> m_weights;   // larghezze relative delle colonne

    BaseTable(int X, int Y, int W, int H, const char* L) : Fl_Table_Row(X, Y, W, H, L)
    {
        type(SELECT_SINGLE);
        col_header(1);
        row_header(0);
        col_header_height(32);
        row_height_all(30);
        col_resize(1);
        when(FL_WHEN_RELEASE);
        end();
    }

    void setColumns(const std::vector<std::string>& headers, const std::vector<int>& weights)
    {
        m_headers = headers;
        m_weights = weights;
        cols(static_cast<int>(headers.size()));
        fitColumns();
    }

    /// distribuisce la larghezza disponibile secondo i pesi delle colonne
    void fitColumns()
    {
        int total = 0;
        for (int wt : m_weights) total += wt;
        if (total <= 0) return;

        int avail = w() - 20;   // lascia spazio alla barra di scorrimento verticale
        int used = 0;
        int n = static_cast<int>(m_weights.size());
        for (int c = 0; c < n; c++) {
            int cw = (c == n - 1) ? avail - used : avail * m_weights[c] / total;
            col_width(c, cw > 20 ? cw : 20);
            used += cw;
        }
    }

    virtual std::string cellText(int row, int col) const = 0;
    virtual Fl_Color cellColor(int /*row*/, int /*col*/) const { return FL_BLACK; }

    void draw_cell(TableContext context, int row, int col, int x, int y, int w, int h) override
    {
        switch (context) {
        case CONTEXT_STARTPAGE:
            fl_font(FL_HELVETICA, 14);
            break;
        case CONTEXT_COL_HEADER:
            fl_push_clip(x, y, w, h);
            fl_draw_box(FL_FLAT_BOX, x, y, w, h, fl_rgb_color(0xE1, 0xE6, 0xEE));
            fl_color(fl_rgb_color(0x1F, 0x38, 0x64));
            fl_font(FL_HELVETICA_BOLD, 14);
            if (col < static_cast<int>(m_headers.size()))
                fl_draw(m_headers[col].c_str(), x + 6, y, w - 12, h, FL_ALIGN_LEFT);
            fl_font(FL_HELVETICA, 14);
            fl_pop_clip();
            break;
        case CONTEXT_CELL: {
            fl_push_clip(x, y, w, h);
            Fl_Color bg = row_selected(row) ? fl_rgb_color(0xCF, 0xE0, 0xF7)
                                            : (row % 2 ? fl_rgb_color(0xF7, 0xF8, 0xFA) : (Fl_Color)FL_WHITE);
            fl_color(bg);
            fl_rectf(x, y, w, h);
            fl_color(fl_rgb_color(0xDD, 0xE1, 0xE6));
            fl_line(x, y + h - 1, x + w, y + h - 1);
            fl_color(cellColor(row, col));
            std::string text = cellText(row, col);
            fl_draw(text.c_str(), x + 6, y, w - 12, h, FL_ALIGN_LEFT);
            fl_pop_clip();
            break;
        }
        default:
            break;
        }
    }

public:
    void resize(int X, int Y, int W, int H) override
    {
        Fl_Table_Row::resize(X, Y, W, H);
        fitColumns();
    }

    /// indice della riga selezionata o -1
    int selectedRow()
    {
        for (int r = 0; r < rows(); r++)
            if (row_selected(r)) return r;
        return -1;
    }

    void selectOnly(int row)
    {
        select_all_rows(0);
        if (row >= 0 && row < rows()) {
            select_row(row, 1);
            row_position(row);
        }
        redraw();
    }
};

/// Passi di una procedura (pagina Procedure)
class ProcedureTable : public BaseTable
{
    std::vector<ProcedureStep> m_steps;

public:
    ProcedureTable(int X, int Y, int W, int H, const char* L = 0) : BaseTable(X, Y, W, H, L)
    {
        setColumns({ "N.", "Titolo", "Istruzione", "Rami", "Escalation", "Ruolo" }, { 5, 19, 36, 20, 9, 11 });
    }

    void setSteps(const std::vector<ProcedureStep>& steps)
    {
        m_steps = steps;
        select_all_rows(0);
        rows(static_cast<int>(steps.size()));
        redraw();
    }

    const std::vector<ProcedureStep>& steps() const { return m_steps; }

    const ProcedureStep* stepAt(int row) const
    {
        if (row < 0 || row >= static_cast<int>(m_steps.size())) return nullptr;
        return &m_steps[row];
    }

    int rowOfStep(int stepId) const
    {
        for (int r = 0; r < static_cast<int>(m_steps.size()); r++)
            if (m_steps[r].id == stepId) return r;
        return -1;
    }

protected:
    std::string cellText(int row, int col) const override
    {
        if (row < 0 || row >= static_cast<int>(m_steps.size())) return "";
        const ProcedureStep& s = m_steps[row];
        switch (col) {
        case 0: return std::to_string(s.order);
        case 1: return s.title;
        case 2: return s.instruction;
        case 3: return s.branchSummary.empty() ? "-> passo successivo" : s.branchSummary;
        case 4: return s.escalationRequired ? "SI" : "no";
        case 5: return s.escalationRole;
        }
        return "";
    }

    Fl_Color cellColor(int row, int col) const override
    {
        if (col == 3 && row >= 0 && row < static_cast<int>(m_steps.size()) && m_steps[row].branchSummary.empty())
            return fl_rgb_color(0x8A, 0x8F, 0x96);
        if (col == 4 && row >= 0 && row < static_cast<int>(m_steps.size()) && m_steps[row].escalationRequired)
            return fl_rgb_color(0xC6, 0x28, 0x28);
        return FL_BLACK;
    }
};

/// Storico delle sessioni diagnostiche (pagina Storico)
class SessionTable : public BaseTable
{
    std::vector<SessionRow> m_rows;

public:
    SessionTable(int X, int Y, int W, int H, const char* L = 0) : BaseTable(X, Y, W, H, L)
    {
        setColumns({ "N.", "Allarme", "Operatore", "Procedura", "Inizio", "Fine", "Durata", "Esito", "Escalation verso", "Percorso", "Note" },
                   { 4, 7, 10, 14, 12, 12, 6, 10, 10, 9, 10 });
    }

    void setRows(const std::vector<SessionRow>& rowsData)
    {
        m_rows = rowsData;
        select_all_rows(0);
        rows(static_cast<int>(m_rows.size()));
        redraw();
    }

protected:
    std::string cellText(int row, int col) const override
    {
        if (row < 0 || row >= static_cast<int>(m_rows.size())) return "";
        const SessionRow& s = m_rows[row];
        switch (col) {
        case 0: return std::to_string(s.id);
        case 1: return s.alarmCode;
        case 2: return s.operatorName;
        case 3: return s.procedureName;
        case 4: return s.startTime;
        case 5: return s.endTime;
        case 6: return s.duration;
        case 7: return s.result.empty() ? "In corso" : s.result;
        case 8: return s.escalationRole;
        case 9: return s.path;
        case 10: return s.notes;
        }
        return "";
    }

    Fl_Color cellColor(int row, int col) const override
    {
        if (col != 7 || row < 0 || row >= static_cast<int>(m_rows.size())) return FL_BLACK;
        const std::string& r = m_rows[row].result;
        if (r == "RISOLTO") return fl_rgb_color(0x2E, 0x7D, 0x32);
        if (r == "NON RISOLTO") return fl_rgb_color(0xC6, 0x28, 0x28);
        if (r == "INTERROTTA") return fl_rgb_color(0xB2, 0x6A, 0x00);
        return fl_rgb_color(0x15, 0x65, 0xC0);
    }
};
