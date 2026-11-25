#pragma once

#include <FL/Fl_Window.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Group.H>
#include <vector>
#include <string>

/* Prototipi delle funzioni per creare le componenti FLTK */
extern Fl_Double_Window* make_TribootServerWindow();
extern void OnTribootMenu(Fl_Menu_*, void*);

/* Struttur per gestire una richiesta HTTP di troubleshooting */
struct HttpCallback {
    std::function<std::pair<std::string, int>(const std::string& path)> handler;
};
