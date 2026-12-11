# TroubleshootingEngine – Impostazioni, archivio credenziali esterno, client/server (11/12/2026)

Basato su ABregoli/TroubleshootingEngine, commit 68d3b33 (letto con Graphify).

## Cosa fa

### Menu Impostazioni (solo addestratori)
Il pulsante **Impostazioni** compare nella barra in alto solo per gli addestratori. Ogni azione ricontrolla il ruolo nel codice.

**Scheda "Credenziali e accessi"**: decide dove stanno utenti, password e registro accessi.
- Database locale (come prima).
- File SQLite esterno, anche su una cartella di rete.
- Database ODBC: SQL Server, MySQL/MariaDB, PostgreSQL, Access… Si inseriscono stringa di connessione, utente e password.

Le tabelle `<prefisso>users` e `<prefisso>access_log` (prefisso predefinito `te_`) vengono create se mancano.

Pulsanti:
- **Prova connessione**.
- **Copia gli utenti locali nell'archivio**: copia gli utenti con le loro password e salta quelli già presenti.

Al salvataggio:
- il programma controlla che il nuovo archivio risponda e contenga almeno un addestratore attivo;
- registra l'evento IMPOSTAZIONI;
- applica subito il nuovo archivio e chiede di accedere di nuovo.

**Scheda "Rete (client/server)"**:
- **Solo locale**: nessuna rete.
- **Server**: condivide il suo database sulla porta TCP indicata (predefinita 8765).
- **Client**: lavora su `replica.sqlite`, una copia locale sincronizzata con il server ogni N secondi.

Altri comandi:
- **Chiave di rete**: va generata sul server e copiata uguale su ogni client.
- **Sincronizza ora**, **Pubblica modifiche**, **Scarica dal server**, **Sovrascrivi server**.

La modalità di rete si applica al riavvio. In basso a destra c'è sempre lo stato: ONLINE/OFFLINE, ora dell'ultima sincronizzazione, elementi in coda, eventuale conflitto.

### Lavoro offline
**Accesso.** Se l'archivio credenziali o il server non rispondono, possono entrare solo gli account che hanno già fatto almeno un accesso su quel PC. Per loro esiste una copia protetta della password in `cached_users`. La gestione utenti resta bloccata fino al ritorno della connessione.

**Coda.** Accessi (evento LOGIN_OFFLINE) e sessioni diagnostiche finiscono in coda e vengono inviati appena il server torna raggiungibile, senza duplicati.

**Modifiche ai dati.** Un addestratore sul client può modificare allarmi e procedure anche offline. Alla prima occasione le modifiche vengono pubblicate, ma serve un accesso online da addestratore: se l'accesso è stato offline il programma chiede la password.

**Conflitti.** Se nel frattempo il server è cambiato, la pubblicazione viene rifiutata e compare un avviso. Si sceglie tra:
- **Scarica dal server**: si perdono le modifiche locali.
- **Sovrascrivi server**: viene registrato l'evento PUBBLICAZIONE_FORZATA.

### Sicurezza
- Ogni richiesta e risposta è firmata (HMAC-SHA256) con la chiave di rete.
- Le richieste ripetute vengono rifiutate, così come gli orologi che differiscono di più di 5 minuti.
- Il login è a sfida: la password non viaggia mai in rete.
- Le nuove password inviate al server sono cifrate (ChaCha20 + HMAC).
- Le operazioni riservate agli addestratori richiedono una sessione firmata.
- Dopo 5 tentativi errati l'account è bloccato per 5 minuti.
- Password ODBC e chiave di rete nel file `.ini` sono protette con DPAPI.

**Limite:** il contenuto dei dati (allarmi, procedure, storico) non è cifrato in rete. Usare il programma in LAN o via VPN e proteggere con permessi NTFS la cartella del programma, il file `.ini` e il file SQLite esterno.

## File
Nuovi:
- `Crypto.h`: ChaCha20, HMAC, numeri casuali.
- `Settings.h`: file `.ini` e DPAPI.
- `Net.h`: HTTP minimale e firme.
- `Credentials.h`: archivi locale, SQLite e ODBC, cache offline e coda accessi.
- `Sync.h`: server, client, replica e conflitti.
- `UiSettings.c`: finestra Impostazioni e barra di stato.

Modificati:
- `Main.cpp`: migrazione schema v6 (uuid, sync_pending, te_sync, cached_users, trigger) e nuovo `main`.
- `Ui.c`: login, gestione utenti, ruoli.
- `SqlObj.h`, `CMakeLists.txt`, `Makefile.gnu`, `.vcxproj`/`.filters` (aggiunto C++20 anche in Release), `README_BUILD.md`.

## Collaudo (Linux, FLTK 1.4.2)
**Banco di prova automatico: 81 controlli, tutti superati.** Copre:
- crittografia (vettore RFC 8439);
- login a sfida, chiave errata, richiesta ripetuta, operatore senza permessi;
- nuovo utente con nome Unicode;
- pubblicazione, conflitto e "Scarica dal server";
- sessioni inviate e scaricate senza duplicati;
- server spento: accesso dalla cache, coda, ritorno del server con svuotamento della coda e pubblicazione delle modifiche fatte offline;
- archivio SQLite esterno;
- ODBC (driver SQLite3 ODBC) con testo Unicode e cache offline;
- salvataggio delle impostazioni senza segreti in chiaro.

Durante il collaudo è stato trovato e corretto un errore nel login via server.

**Prove dell'interfaccia (Xvfb):**
- primo avvio e accesso;
- Impostazioni, passaggio a un file SQLite esterno e copia degli utenti;
- avvio come server e come client;
- accesso offline e ritorno online, con l'accesso offline arrivato nell'archivio esterno.

**Windows:** compilazione verificata solo con MinGW (nessun errore). Non è stato provato con MSVC né eseguito su Windows: DPAPI e il driver ODBC di SQL Server sono da provare sul PC.
