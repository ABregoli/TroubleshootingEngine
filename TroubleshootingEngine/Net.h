#pragma once
// Net.h - rete minima per la modalita' client/server: HTTP/1.1 su socket (WinSock o POSIX),
// messaggi a record (una riga per record, campi chiave=valore codificati come negli URL)
// e firma HMAC di richieste e risposte con la chiave di rete condivisa.

#include <string>
#include <vector>
#include <map>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>
#include <deque>
#include <ctime>
#include <cctype>
#include <cstring>
#include <cstdlib>

#include "Crypto.h"

#ifdef _WIN32
#include <WinSock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
typedef SOCKET net_socket;
#define NET_INVALID INVALID_SOCKET
inline void netClose(net_socket s) { closesocket(s); }
inline int netLastError() { return WSAGetLastError(); }
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <signal.h>
typedef int net_socket;
#define NET_INVALID (-1)
inline void netClose(net_socket s) { close(s); }
inline int netLastError() { return errno; }
#endif

namespace net {

const size_t MAX_HEADER = 16 * 1024;
const size_t MAX_BODY = 64 * 1024 * 1024;
const int CLOCK_TOLERANCE_SEC = 300;    // differenza massima tra gli orologi di client e server

inline bool init()
{
    static bool done = false, ok = false;
    if (done) return ok;
    done = true;
#ifdef _WIN32
    WSADATA wsa;
    ok = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
    signal(SIGPIPE, SIG_IGN);      // una connessione chiusa dall'altra parte non deve terminare il programma
    ok = true;
#endif
    return ok;
}

/********************** codifica dei messaggi **********************/

typedef std::vector<std::pair<std::string, std::string>> Record;

inline std::string urlEncode(const std::string& s)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == ':') out += char(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}

inline std::string urlDecode(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            crypto::Bytes b = auth::fromHex(s.substr(i + 1, 2));
            if (b.size() == 1) { out += char(b[0]); i += 2; continue; }
        }
        out += s[i] == '+' ? ' ' : s[i];
    }
    return out;
}

inline std::string encodeRecord(const Record& r)
{
    std::string line;
    for (const auto& kv : r) {
        if (!line.empty()) line += '&';
        line += urlEncode(kv.first) + "=" + urlEncode(kv.second);
    }
    return line;
}

inline Record decodeRecord(const std::string& line)
{
    Record r;
    size_t start = 0;
    while (start <= line.size()) {
        size_t amp = line.find('&', start);
        std::string part = line.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        if (!part.empty()) {
            size_t eq = part.find('=');
            if (eq == std::string::npos) r.push_back({ urlDecode(part), "" });
            else r.push_back({ urlDecode(part.substr(0, eq)), urlDecode(part.substr(eq + 1)) });
        }
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
    return r;
}

inline std::string encodeRecords(const std::vector<Record>& records)
{
    std::string out;
    for (const Record& r : records) { out += encodeRecord(r); out += '\n'; }
    return out;
}

inline std::vector<Record> decodeRecords(const std::string& text)
{
    std::vector<Record> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t nl = text.find('\n', start);
        std::string line = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(decodeRecord(line));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return out;
}

inline std::string field(const Record& r, const std::string& key, const std::string& def = "")
{
    for (const auto& kv : r) if (kv.first == key) return kv.second;
    return def;
}

inline bool hasField(const Record& r, const std::string& key)
{
    for (const auto& kv : r) if (kv.first == key) return true;
    return false;
}

inline int fieldInt(const Record& r, const std::string& key, int def = 0)
{
    std::string v = field(r, key);
    return v.empty() ? def : std::atoi(v.c_str());
}

inline long long fieldInt64(const Record& r, const std::string& key, long long def = 0)
{
    std::string v = field(r, key);
    return v.empty() ? def : std::atoll(v.c_str());
}

/********************** HTTP **********************/

struct Request
{
    std::string method;
    std::string path;                               // senza query string
    std::map<std::string, std::string> query;
    std::map<std::string, std::string> headers;     // nomi in minuscolo
    std::string body;
    std::string peer;                               // indirizzo del client
};

struct Response
{
    int status = 200;
    std::string body;
    std::map<std::string, std::string> headers;
};

inline std::string lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline const char* statusText(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Status";
    }
}

inline void setTimeouts(net_socket s, int ms)
{
#ifdef _WIN32
    DWORD t = ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&t, sizeof(t));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&t, sizeof(t));
#else
    timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

inline bool sendAll(net_socket s, const std::string& data)
{
    size_t sent = 0;
    while (sent < data.size()) {
        size_t chunk = data.size() - sent;
        if (chunk > 1 << 20) chunk = 1 << 20;
        int n = send(s, data.data() + sent, static_cast<int>(chunk), 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

/// legge intestazioni e corpo (Content-Length); first = riga iniziale
inline bool readMessage(net_socket s, std::string& first, std::map<std::string, std::string>& headers,
                        std::string& body, std::string& error)
{
    std::string data;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) { error = "connessione interrotta"; return false; }
        data.append(buf, static_cast<size_t>(n));
        headerEnd = data.find("\r\n\r\n");
        if (headerEnd == std::string::npos && data.size() > MAX_HEADER) { error = "intestazione troppo lunga"; return false; }
    }

    std::string head = data.substr(0, headerEnd);
    body = data.substr(headerEnd + 4);
    size_t pos = head.find("\r\n");
    first = head.substr(0, pos);
    headers.clear();
    while (pos != std::string::npos) {
        size_t next = head.find("\r\n", pos + 2);
        std::string line = head.substr(pos + 2, next == std::string::npos ? std::string::npos : next - pos - 2);
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string value = line.substr(colon + 1);
            while (!value.empty() && value[0] == ' ') value.erase(0, 1);
            headers[lower(line.substr(0, colon))] = value;
        }
        pos = next;
    }

    size_t length = 0;
    auto it = headers.find("content-length");
    if (it != headers.end()) {
        long long v = std::atoll(it->second.c_str());
        if (v < 0 || static_cast<size_t>(v) > MAX_BODY) { error = "corpo troppo grande"; return false; }
        length = static_cast<size_t>(v);
    }
    if (body.size() > length) body.resize(length);
    while (body.size() < length) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) { error = "connessione interrotta durante la lettura"; return false; }
        body.append(buf, static_cast<size_t>(n));
    }
    if (body.size() > length) body.resize(length);
    return true;
}

/// client HTTP: una richiesta per connessione
inline bool httpRequest(const std::string& host, int port, const std::string& method, const std::string& target,
                        const std::map<std::string, std::string>& headers, const std::string& body,
                        Response& response, std::string& error, int timeoutMs = 8000)
{
    if (!init()) { error = "rete non disponibile"; return false; }

    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    std::string portText = std::to_string(port);
    if (getaddrinfo(host.c_str(), portText.c_str(), &hints, &list) != 0 || !list) {
        error = "indirizzo del server non valido: " + host;
        return false;
    }

    net_socket s = NET_INVALID;
    for (addrinfo* a = list; a && s == NET_INVALID; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == NET_INVALID) continue;

        // connessione non bloccante con tempo massimo
#ifdef _WIN32
        u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
#else
        int flags = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
        int rc = connect(s, a->ai_addr, static_cast<int>(a->ai_addrlen));
        bool connected = rc == 0;
        if (!connected) {
            fd_set wfds, efds;
            FD_ZERO(&wfds); FD_SET(s, &wfds);
            FD_ZERO(&efds); FD_SET(s, &efds);
            timeval tv;
            int connectMs = timeoutMs < 3000 ? timeoutMs : 3000;
            tv.tv_sec = connectMs / 1000;
            tv.tv_usec = (connectMs % 1000) * 1000;
            if (select(static_cast<int>(s + 1), nullptr, &wfds, &efds, &tv) > 0 && FD_ISSET(s, &wfds)) {
                int soErr = 0;
                socklen_t len = sizeof(soErr);
                getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soErr, &len);
                connected = soErr == 0;
            }
        }
        if (!connected) { netClose(s); s = NET_INVALID; continue; }
#ifdef _WIN32
        nb = 0; ioctlsocket(s, FIONBIO, &nb);
#else
        fcntl(s, F_SETFL, flags);
#endif
    }
    freeaddrinfo(list);
    if (s == NET_INVALID) { error = "server non raggiungibile (" + host + ":" + portText + ")"; return false; }

    setTimeouts(s, timeoutMs);
    std::string req = method + " " + target + " HTTP/1.1\r\nHost: " + host + ":" + portText +
                      "\r\nConnection: close\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " +
                      std::to_string(body.size()) + "\r\n";
    for (const auto& h : headers) req += h.first + ": " + h.second + "\r\n";
    req += "\r\n";
    req += body;

    bool ok = sendAll(s, req);
    std::string first;
    std::map<std::string, std::string> respHeaders;
    if (ok) ok = readMessage(s, first, respHeaders, response.body, error);
    else error = "invio della richiesta non riuscito";
    netClose(s);
    if (!ok) return false;

    // "HTTP/1.1 200 OK"
    size_t sp = first.find(' ');
    response.status = sp == std::string::npos ? 0 : std::atoi(first.c_str() + sp + 1);
    response.headers = respHeaders;
    return true;
}

/// server HTTP: un thread che accetta le connessioni e le serve una alla volta
class HttpServer
{
public:
    typedef std::function<Response(const Request&)> Handler;

    ~HttpServer() { stop(); }

    bool start(int port, Handler handler, std::string& error)
    {
        if (!init()) { error = "rete non disponibile"; return false; }
        m_handler = handler;

        m_listen = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
        bool v6 = m_listen != NET_INVALID;
        if (v6) {
            int off = 0;   // IPv4 e IPv6 sulla stessa porta
            setsockopt(m_listen, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&off, sizeof(off));
        }
        else {
            m_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        }
        if (m_listen == NET_INVALID) { error = "impossibile creare il socket"; return false; }

#ifndef _WIN32
        int yes = 1;
        setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif
        int rc;
        if (v6) {
            sockaddr_in6 addr;
            std::memset(&addr, 0, sizeof(addr));
            addr.sin6_family = AF_INET6;
            addr.sin6_addr = in6addr_any;
            addr.sin6_port = htons(static_cast<unsigned short>(port));
            rc = bind(m_listen, (sockaddr*)&addr, sizeof(addr));
        }
        else {
            sockaddr_in addr;
            std::memset(&addr, 0, sizeof(addr));
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            addr.sin_port = htons(static_cast<unsigned short>(port));
            rc = bind(m_listen, (sockaddr*)&addr, sizeof(addr));
        }
        if (rc != 0 || listen(m_listen, 16) != 0) {
            error = "porta " + std::to_string(port) + " gia' in uso o non disponibile (errore " +
                    std::to_string(netLastError()) + ")";
            netClose(m_listen);
            m_listen = NET_INVALID;
            return false;
        }

        m_running = true;
        m_thread = std::thread(&HttpServer::loop, this);
        return true;
    }

    void stop()
    {
        if (!m_running) return;
        m_running = false;
        if (m_thread.joinable()) m_thread.join();
        if (m_listen != NET_INVALID) { netClose(m_listen); m_listen = NET_INVALID; }
    }

    bool running() const { return m_running; }

private:
    net_socket m_listen = NET_INVALID;
    std::thread m_thread;
    std::atomic<bool> m_running{ false };
    Handler m_handler;

    void loop()
    {
        while (m_running) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(m_listen, &rfds);
            timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 300000;   // controlla m_running 3 volte al secondo
            if (select(static_cast<int>(m_listen + 1), &rfds, nullptr, nullptr, &tv) <= 0) continue;

            sockaddr_storage peer;
            socklen_t peerLen = sizeof(peer);
            net_socket c = accept(m_listen, (sockaddr*)&peer, &peerLen);
            if (c == NET_INVALID) continue;
            setTimeouts(c, 10000);

            char host[NI_MAXHOST] = "";
            getnameinfo((sockaddr*)&peer, peerLen, host, sizeof(host), nullptr, 0, NI_NUMERICHOST);
            serve(c, host);
            netClose(c);
        }
    }

    void serve(net_socket c, const std::string& peer)
    {
        Request req;
        std::string first, error;
        Response resp;
        if (!readMessage(c, first, req.headers, req.body, error)) {
            resp.status = error.find("grande") != std::string::npos ? 413 : 400;
            resp.body = error;
        }
        else {
            // "POST /api/login?x=1 HTTP/1.1"
            size_t a = first.find(' ');
            size_t b = first.find(' ', a + 1);
            req.method = first.substr(0, a);
            std::string target = a == std::string::npos ? "" : first.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
            size_t q = target.find('?');
            req.path = target.substr(0, q);
            if (q != std::string::npos)
                for (const auto& kv : decodeRecord(target.substr(q + 1))) req.query[kv.first] = kv.second;
            req.peer = peer;
            try {
                resp = m_handler(req);
            }
            catch (...) {
                resp.status = 500;
                resp.body = "errore interno";
            }
        }

        std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " " + statusText(resp.status) +
                          "\r\nConnection: close\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " +
                          std::to_string(resp.body.size()) + "\r\n";
        for (const auto& h : resp.headers) out += h.first + ": " + h.second + "\r\n";
        out += "\r\n";
        out += resp.body;
        sendAll(c, out);
    }
};

/********************** firma con la chiave di rete **********************/

/// chiave usata per le firme, ricavata dalla chiave di rete scritta nelle impostazioni
inline crypto::Bytes networkKeyBytes(const std::string& networkKey)
{
    return crypto::sha256("troubleshootingengine-net|" + networkKey);
}

inline std::string canonicalRequest(const std::string& method, const std::string& target, const std::string& time,
                                    const std::string& nonce, const std::string& session, const std::string& body)
{
    return method + "\n" + target + "\n" + time + "\n" + nonce + "\n" + session + "\n" + crypto::sha256Hex(body);
}

inline std::string canonicalResponse(int status, const std::string& requestNonce, const std::string& body)
{
    return "risposta\n" + std::to_string(status) + "\n" + requestNonce + "\n" + crypto::sha256Hex(body);
}

/// ricorda i nonce gia' visti per rifiutare le richieste ripetute (replay)
class NonceCache
{
public:
    bool useOnce(const std::string& nonce)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        time_t now = std::time(nullptr);
        while (!m_order.empty() && m_order.front().first < now - 2 * CLOCK_TOLERANCE_SEC) {
            m_seen.erase(m_order.front().second);
            m_order.pop_front();
        }
        if (nonce.size() < 16 || m_seen.count(nonce)) return false;
        m_seen[nonce] = now;
        m_order.push_back({ now, nonce });
        return true;
    }
private:
    std::mutex m_mutex;
    std::map<std::string, time_t> m_seen;
    std::deque<std::pair<time_t, std::string>> m_order;
};

} // namespace net
