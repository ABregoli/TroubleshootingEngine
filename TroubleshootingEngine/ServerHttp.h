#pragma once

#include <WinSock2.h>
#include <string>
#include <thread>
#include <atomic>

// Struttura per gestire le richieste HTTP di troubleshooting
struct HttpCallback {
    // Callback per ottenere il corpo della risposta HTTP
    std::function<std::pair<std::string, int>(const std::string& path)> handler;
    
    // Callback per ricevere lo stato finale del troubleshooting (risolto/non risolto)
    std::function<void(int procedureId, const std::string& status)> onStatusUpdate = nullptr;
};

// Classe ServerHttp - Gestisce le richieste HTTP per il troubleshooting server
class ServerHttp {
public:
    // Crea istanza del server con callback personalizzati
    static std::shared_ptr<ServerHttp> Create(int port, const HttpCallback& callback) {
        return std::make_shared<ServerHttp>(port, callback);
    }
    
    // Avvia il server in thread separato
    void Start() {
        m_running = true;
        
        // Crea socket listener
        WSADATA wsaData;
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            return;
        }
        
        m_listenerSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (m_listenerSocket == INVALID_SOCKET) {
            m_running = false;
            return;
        }
        
        // Imposta l'indirizzo di ascolto
        sockaddr_in serverAddr = {};
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(m_port);
        INADDR_ANY addrAny = inet_addr("0.0.0.0");
        serverAddr.sin_addr.s_addr = addrAny;
        
        int bindResult = bind(m_listenerSocket, (sockaddr*)&serverAddr, sizeof(serverAddr));
        if (bindResult == SOCKET_ERROR) {
            closesocket(m_listenerSocket);
            WSACleanup();
            return;
        }
        
        listen(m_listenerSocket, SOMAXCONN);
        
        // Thread principale per accettare connessioni
        m_acceptThread = std::thread(&ServerHttp::AcceptLoop, this);
    }
    
    // Ferma il server
    void Stop() {
        if (!m_running) return;
        
        m_running = false;
        m_shutdown.store(true);
        
        if (m_listenerSocket != INVALID_SOCKET) {
            closesocket(m_listenerSocket);
            m_listenerSocket = INVALID_SOCKET;
        }
        
        if (m_acceptThread.joinable()) {
            m_acceptThread.join();
        }
        
        WSACleanup();
    }
    
    int GetPort() const { return m_port; }
    bool IsRunning() const { return m_running && m_shutdown.load() == false; }

private:
    ServerHttp(int port, const HttpCallback& callback) 
        : m_port(port), m_callback(callback) {}
    
    std::thread m_acceptThread;
    SOCKET m_listenerSocket = INVALID_SOCKET;
    int m_port = 8080;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_shutdown{false};
    
    void AcceptLoop() {
        while (m_running && !m_shutdown.load()) {
            sockaddr_in clientAddr = {};
            socklen_t clientLen = sizeof(clientAddr);
            
            SOCKET clientSocket = accept(m_listenerSocket, 
                reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
            
            if (clientSocket == INVALID_SOCKET) {
                continue;
            }
            
            // Gestisci ogni connessione in un thread separato
            std::thread clientHandler([this, clientSocket]() {
                HandleConnection(clientSocket);
            });
            
            clientHandler.detach();
        }
    }
    
    void HandleConnection(SOCKET clientSocket) {
        char buffer[4096];
        socklen_t clientLen = sizeof(sockaddr_in);
        sockaddr_in peerAddr = {};
        
        // Ottieni indirizzo cliente (per logging)
        getpeername(clientSocket, 
            reinterpret_cast<sockaddr*>(&peerAddr), &clientLen);
        
        // Leggi dati dal client
        int bytesRead = recv(clientSocket, buffer, sizeof(buffer) - 1, 0);
        if (bytesRead <= 0) {
            closesocket(clientSocket);
            return;
        }
        
        buffer[bytesRead] = '\0';
        
        // Parza la richiesta HTTP
        std::string path = ExtractPath(buffer);
        
        // Chama il callback appropriato per gestire la richiesta
        auto response = m_callback.handler(path);
        
        // Invia risposta HTTP
        SendResponse(clientSocket, response.first, response.second);
        
        closesocket(clientSocket);
    }
    
    std::string ExtractPath(const std::string& request) {
        size_t firstSpace = request.find(' ');
        if (firstSpace != std::string::npos) {
            return request.substr(firstSpace + 1, 
                request.find('\r', firstSpace) - firstSpace - 1);
        }
        return "";
    }
    
    void SendResponse(SOCKET clientSocket, const std::string& body, int statusCode = 200) {
        std::ostringstream oss;
        oss << "HTTP/1.1 " << (statusCode >= 300 ? " " << (statusCode - 300 + 400)) 
            << " OK\r\n";
        oss << "Content-Type: text/html; charset=utf-8\r\n";
        oss << "Content-Length: " << body.length() << "\r\n";
        oss << "Connection: close\r\n\r\n";
        oss << body;
        
        send(clientSocket, oss.str().c_str(), oss.str().length(), 0);
    }

};
