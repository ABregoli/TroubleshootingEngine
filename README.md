# TroubleshootingEngine

Assistente di diagnostica guidata per operatori bordo macchina: dato un codice allarme, guida l'operatore
lungo un albero decisionale di passi e risposte fino alla soluzione o all'escalation.
Applicazione desktop in C++20 con interfaccia FLTK 1.4 e database SQLite.

- **Operatore**: diagnostica guidata con albero decisionale grafico (accesso anche come ospite).
- **Addestratore**: gestione di allarmi, procedure, passi e rami, collegamenti, utenti e storico delle sessioni.

Compilazione (CMake, Visual Studio 2022 o GNU make): vedi [TroubleshootingEngine/README_BUILD.md](TroubleshootingEngine/README_BUILD.md).

Il repository non contiene dati: al primo avvio il programma crea un `database.sqlite` vuoto accanto
all'eseguibile e chiede di creare l'account addestratore.
