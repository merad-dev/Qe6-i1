// Qe5 I1 لويندوز: خادم محلي صغير (127.0.0.1) + واجهة ويب تفتح كنافذة تطبيق.
// كل شيء يعمل على الجهاز، ولا يوجد أي اتصال بالإنترنت.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "engine.h"
#include "resource.h"
#include "version.h"

namespace {

const int PORT_FIRST = 18511;
const int PORT_LAST = 18520;
const char* CHANNEL_URL = "https://t.me/ZeroCode_DR";
const size_t MAX_BODY = 16u * 1024u * 1024u;
const ULONGLONG IDLE_QUIT_MS = 30ull * 60ull * 1000ull;   // أمان: إغلاق بعد 30 دقيقة بلا أي اتصال
const ULONGLONG BYE_GRACE_MS = 3000;                       // مهلة بعد إغلاق النافذة (لإعادة التحميل F5)

std::wstring g_dataDir, g_modelsDir, g_profileDir, g_logPath;
int g_port = 0;
SOCKET g_listen = INVALID_SOCKET;
HANDLE g_quit = nullptr;
std::string g_ui;

Engine g_engine;
std::mutex g_mx;   // يحمي النصوص أدناه
std::string g_status = "idle", g_error, g_active;
EngineInfo g_info;
std::atomic<bool> g_loading{false}, g_generating{false};
std::atomic<ULONGLONG> g_byeAt{0}, g_lastActive{0};

// ---------- أدوات نصوص ----------
std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring toWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string js(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += static_cast<char>(c);
        }
    }
    return o + "\"";
}

std::string urlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') o += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            o += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else o += s[i];
    }
    return o;
}

bool sameText(const std::string& a, const std::string& b) {
    return _wcsicmp(toWide(a).c_str(), toWide(b).c_str()) == 0;
}

// ---------- مجلدات وسجل ----------
void initDirs() {
    wchar_t buf[MAX_PATH] = {0};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, 0, buf))) {
        GetTempPathW(MAX_PATH, buf);
    }
    g_dataDir = std::wstring(buf) + L"\\Qe5I1";
    wchar_t over[MAX_PATH] = {0};
    if (GetEnvironmentVariableW(L"QE5_DATA_DIR", over, MAX_PATH) > 0) g_dataDir = over;   // للاختبار
    g_modelsDir = g_dataDir + L"\\models";
    g_profileDir = g_dataDir + L"\\profile";
    g_logPath = g_dataDir + L"\\log.txt";
    CreateDirectoryW(g_dataDir.c_str(), nullptr);
    CreateDirectoryW(g_modelsDir.c_str(), nullptr);
    // سجل لا يتجاوز 1MB
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow > (1u << 20)) DeleteFileW(g_logPath.c_str());
}

}  // namespace

void logLine(const std::string& line) {
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    if (g_logPath.empty()) return;
    FILE* f = _wfopen(g_logPath.c_str(), L"ab");
    if (!f) return;
    std::fwrite(line.data(), 1, line.size(), f);
    if (line.empty() || line.back() != '\n') std::fputc('\n', f);
    std::fclose(f);
}

namespace {

// ---------- النماذج ----------
struct ModelItem {
    std::string id;     // المسار الكامل (UTF-8)
    std::string name;   // اسم الملف
    std::string kind;   // local = داخل مجلد النماذج، linked = مرتبط بمكانه الأصلي
    uint64_t size = 0;
};

std::wstring linkedFile() { return g_dataDir + L"\\linked.txt"; }

std::vector<std::string> readLinked() {
    std::vector<std::string> out;
    std::ifstream in(linkedFile(), std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

void writeLinked(const std::vector<std::string>& v) {
    std::ofstream out(linkedFile(), std::ios::binary | std::ios::trunc);
    for (const auto& s : v) out << s << "\n";
}

bool fileSize(const std::wstring& path, uint64_t& size) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return false;
    if (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    size = (static_cast<uint64_t>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
    return true;
}

std::string baseName(const std::string& path) {
    size_t p = path.find_last_of("\\/");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::vector<ModelItem> listModels() {
    std::vector<ModelItem> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_modelsDir + L"\\*.gguf").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            ModelItem m;
            m.id = toUtf8(g_modelsDir + L"\\" + fd.cFileName);
            m.name = toUtf8(fd.cFileName);
            m.kind = "local";
            m.size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            out.push_back(m);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    for (const std::string& p : readLinked()) {
        uint64_t size = 0;
        if (!fileSize(toWide(p), size)) continue;   // اختفى الملف
        bool dup = false;
        for (const auto& m : out) if (sameText(m.id, p)) { dup = true; break; }
        if (dup) continue;
        ModelItem m;
        m.id = p;
        m.name = baseName(p);
        m.kind = "linked";
        m.size = size;
        out.push_back(m);
    }
    return out;
}

bool findModel(const std::string& id, ModelItem& found) {
    for (const auto& m : listModels()) {
        if (sameText(m.id, id)) { found = m; return true; }
    }
    return false;
}

bool isGguf(const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    char magic[4] = {0};
    size_t n = std::fread(magic, 1, 4, f);
    std::fclose(f);
    return n == 4 && magic[0] == 'G' && magic[1] == 'G' && magic[2] == 'U' && magic[3] == 'F';
}

// ---------- JSON ----------
std::string stateJson() {
    std::string status, error, active;
    EngineInfo info;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        status = g_status; error = g_error; active = g_active; info = g_info;
    }
    std::string o = "{\"status\":" + js(status) + ",\"error\":" + js(error) + ",\"active\":" + js(active);
    o += ",\"generating\":" + std::string(g_generating ? "true" : "false");
    o += ",\"info\":{\"desc\":" + js(info.desc) + ",\"params\":" + std::to_string(info.params) +
         ",\"size\":" + std::to_string(info.size) + ",\"nctx\":" + std::to_string(info.nctx) + "}";
    o += ",\"models\":[";
    bool first = true;
    for (const auto& m : listModels()) {
        if (!first) o += ",";
        first = false;
        o += "{\"id\":" + js(m.id) + ",\"name\":" + js(m.name) + ",\"kind\":" + js(m.kind) + ",\"size\":" + std::to_string(m.size) + "}";
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    o += "],\"dir\":" + js(toUtf8(g_modelsDir)) + ",\"cores\":" + std::to_string(si.dwNumberOfProcessors) +
         ",\"version\":" + js(QE5_VERSION) + "}";
    return o;
}

// ---------- HTTP ----------
struct Request {
    std::string method, path, body;
    std::map<std::string, std::string> query, headers;
    std::string header(const std::string& k) const {
        auto it = headers.find(k);
        return it == headers.end() ? std::string() : it->second;
    }
    std::string q(const std::string& k) const {
        auto it = query.find(k);
        return it == query.end() ? std::string() : it->second;
    }
};

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool sendAll(SOCKET s, const std::string& data) {
    size_t off = 0;
    while (off < data.size()) {
        int n = send(s, data.data() + off, static_cast<int>(std::min<size_t>(data.size() - off, 1u << 20)), 0);
        if (n <= 0) return false;
        off += static_cast<size_t>(n);
    }
    return true;
}

const char* reason(int code) {
    switch (code) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 409: return "Conflict";
        default: return "Error";
    }
}

void reply(SOCKET s, int code, const std::string& type, const std::string& body) {
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + reason(code) + "\r\nContent-Type: " + type +
                    "\r\nContent-Length: " + std::to_string(body.size()) +
                    "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n";
    sendAll(s, h + body);
}

void replyJson(SOCKET s, int code, const std::string& body) { reply(s, code, "application/json; charset=utf-8", body); }

bool readRequest(SOCKET s, Request& r) {
    std::string buf;
    char tmp[8192];
    size_t end;
    while ((end = buf.find("\r\n\r\n")) == std::string::npos) {
        int n = recv(s, tmp, sizeof tmp, 0);
        if (n <= 0) return false;
        buf.append(tmp, static_cast<size_t>(n));
        if (buf.size() > 65536) return false;
    }
    std::string head = buf.substr(0, end);
    r.body = buf.substr(end + 4);

    size_t eol = head.find("\r\n");
    std::string line = head.substr(0, eol == std::string::npos ? head.size() : eol);
    size_t a = line.find(' '), b = line.rfind(' ');
    if (a == std::string::npos || b == a) return false;
    r.method = line.substr(0, a);
    std::string target = line.substr(a + 1, b - a - 1);
    size_t qm = target.find('?');
    r.path = target.substr(0, qm);
    if (qm != std::string::npos) {
        std::string qs = target.substr(qm + 1);
        size_t pos = 0;
        while (pos <= qs.size()) {
            size_t amp = qs.find('&', pos);
            if (amp == std::string::npos) amp = qs.size();
            std::string kv = qs.substr(pos, amp - pos);
            size_t eq = kv.find('=');
            if (!kv.empty()) {
                if (eq == std::string::npos) r.query[urlDecode(kv)] = "";
                else r.query[urlDecode(kv.substr(0, eq))] = urlDecode(kv.substr(eq + 1));
            }
            pos = amp + 1;
        }
    }
    size_t pos = eol == std::string::npos ? head.size() : eol + 2;
    while (pos < head.size()) {
        size_t e2 = head.find("\r\n", pos);
        if (e2 == std::string::npos) e2 = head.size();
        std::string h = head.substr(pos, e2 - pos);
        size_t c = h.find(':');
        if (c != std::string::npos) {
            std::string v = h.substr(c + 1);
            size_t st = v.find_first_not_of(" \t");
            r.headers[lower(h.substr(0, c))] = st == std::string::npos ? "" : v.substr(st);
        }
        pos = e2 + 2;
    }
    size_t want = 0;
    std::string cl = r.header("content-length");
    if (!cl.empty()) want = static_cast<size_t>(std::strtoull(cl.c_str(), nullptr, 10));
    if (want > MAX_BODY) return false;
    while (r.body.size() < want) {
        int n = recv(s, tmp, sizeof tmp, 0);
        if (n <= 0) return false;
        r.body.append(tmp, static_cast<size_t>(n));
    }
    if (r.body.size() > want) r.body.resize(want);
    return true;
}

// يرفض الطلبات القادمة من مواقع أخرى (حماية من DNS rebinding / CSRF)
bool trusted(const Request& r) {
    std::string p = std::to_string(g_port);
    std::string host = r.header("host");
    if (host != "127.0.0.1:" + p && host != "localhost:" + p) return false;
    std::string origin = r.header("origin");
    if (!origin.empty() && origin != "http://127.0.0.1:" + p && origin != "http://localhost:" + p) return false;
    return true;
}

// ---------- أوامر ----------
void startLoad(const ModelItem& m, int ctx, int threads) {
    {
        std::lock_guard<std::mutex> lock(g_mx);
        g_status = "loading";
        g_error.clear();
        g_active = m.id;
        g_info = EngineInfo();
    }
    std::thread([m, ctx, threads] {
        std::string err;
        bool ok = g_engine.load(m.id, ctx, threads, err);
        {
            std::lock_guard<std::mutex> lock(g_mx);
            if (ok) { g_status = "ready"; g_info = g_engine.describe(); }
            else { g_status = "error"; g_error = err; g_info = EngineInfo(); }
        }
        g_loading = false;
    }).detach();
}

void handleLoad(SOCKET s, const Request& r) {
    ModelItem m;
    if (!findModel(r.q("model"), m)) { replyJson(s, 404, "{\"error\":\"model_not_found\"}"); return; }
    int ctx = std::max(512, std::min(131072, std::atoi(r.q("ctx").c_str())));
    int threads = std::max(1, std::min(64, std::atoi(r.q("threads").c_str())));
    if (g_loading.exchange(true)) { replyJson(s, 409, "{\"error\":\"busy\"}"); return; }
    if (g_generating) { g_loading = false; replyJson(s, 409, "{\"error\":\"busy\"}"); return; }
    startLoad(m, ctx, threads);
    replyJson(s, 200, "{\"ok\":true}");
}

void handleChat(SOCKET s, const Request& r) {
    if (g_generating.exchange(true)) { replyJson(s, 409, "{\"error\":\"busy\"}"); return; }
    bool ready;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        ready = g_status == "ready";
    }
    if (g_loading || !ready || !g_engine.loaded()) {
        g_generating = false;
        replyJson(s, 409, "{\"error\":\"not_ready\"}");
        return;
    }
    float temp = static_cast<float>(std::atof(r.q("temp").c_str()));
    float topp = static_cast<float>(std::atof(r.q("topp").c_str()));
    int topk = std::atoi(r.q("topk").c_str());
    float repeat = static_cast<float>(std::atof(r.q("repeat").c_str()));
    int maxNew = std::max(16, std::min(32768, std::atoi(r.q("max").c_str())));
    if (topp <= 0.0f) topp = 0.9f;
    std::vector<ChatMsg> msgs = parseMessages(r.body);

    sendAll(s, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nCache-Control: no-cache\r\n"
               "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n");
    int n = g_engine.chat(msgs, temp, topp, topk, repeat, maxNew, [&](const std::string& piece) {
        return sendAll(s, "data: {\"t\":" + js(piece) + "}\n\n");
    });
    std::string err = n == -2 ? "ctx" : n < 0 ? "gen" : "";
    sendAll(s, "data: {\"done\":true,\"n\":" + std::to_string(n < 0 ? 0 : n) + ",\"err\":" + js(err) + "}\n\n");
    g_generating = false;
}

void handleImport(SOCKET s) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<wchar_t> file(32768, 0);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetForegroundWindow();
    ofn.lpstrFilter = L"GGUF models (*.gguf)\0*.gguf\0All files (*.*)\0*.*\0\0";
    ofn.lpstrFile = file.data();
    ofn.nMaxFile = static_cast<DWORD>(file.size());
    ofn.lpstrTitle = L"اختر ملف نموذج GGUF";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    BOOL ok = GetOpenFileNameW(&ofn);
    CoUninitialize();
    if (!ok) { replyJson(s, 200, "{\"ok\":false,\"error\":\"cancel\"}"); return; }
    std::wstring path = file.data();
    if (!isGguf(path)) { replyJson(s, 200, "{\"ok\":false,\"error\":\"not_gguf\"}"); return; }
    std::string id = toUtf8(path);
    ModelItem known;
    if (!findModel(id, known)) {
        std::vector<std::string> links = readLinked();
        links.push_back(id);
        writeLinked(links);
        known.id = id;
    }
    replyJson(s, 200, "{\"ok\":true,\"id\":" + js(known.id) + "}");
}

void handleRemove(SOCKET s, const Request& r) {
    ModelItem m;
    if (!findModel(r.q("model"), m)) { replyJson(s, 404, "{\"error\":\"model_not_found\"}"); return; }
    if (g_loading.exchange(true)) { replyJson(s, 409, "{\"error\":\"busy\"}"); return; }
    if (g_generating) { g_loading = false; replyJson(s, 409, "{\"error\":\"busy\"}"); return; }
    bool wasActive;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        wasActive = sameText(g_active, m.id);
    }
    if (wasActive) {
        g_engine.unload();   // ويندوز لا يسمح بحذف ملف مفتوح
        std::lock_guard<std::mutex> lock(g_mx);
        g_status = "idle"; g_active.clear(); g_info = EngineInfo(); g_error.clear();
    }
    bool ok = true;
    if (m.kind == "local") {
        ok = DeleteFileW(toWide(m.id).c_str()) != 0;
    } else {
        std::vector<std::string> keep;
        for (const auto& p : readLinked()) if (!sameText(p, m.id)) keep.push_back(p);
        writeLinked(keep);
    }
    g_loading = false;
    replyJson(s, 200, std::string("{\"ok\":") + (ok ? "true" : "false") + "}");
}

void openUrl(const std::string& url) {
    ShellExecuteW(nullptr, L"open", toWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void route(SOCKET s, const Request& r) {
    ULONGLONG now = GetTickCount64();
    g_lastActive = now;
    g_byeAt = 0;
    const std::string& p = r.path;

    if (r.method == "GET" && (p == "/" || p == "/index.html")) {
        reply(s, 200, "text/html; charset=utf-8", g_ui);
    } else if (r.method == "GET" && p == "/favicon.ico") {
        reply(s, 204, "image/x-icon", "");
    } else if (p == "/api/ping") {
        reply(s, 200, "text/plain; charset=utf-8", "qe5i1-ok");
    } else if (!trusted(r)) {
        reply(s, 403, "text/plain; charset=utf-8", "forbidden");
    } else if (p == "/api/state") {
        replyJson(s, 200, stateJson());
    } else if (r.method != "POST") {
        reply(s, 404, "text/plain; charset=utf-8", "not found");
    } else if (p == "/api/load") {
        handleLoad(s, r);
    } else if (p == "/api/chat") {
        handleChat(s, r);
    } else if (p == "/api/stop") {
        g_engine.requestStop();
        replyJson(s, 200, "{\"ok\":true}");
    } else if (p == "/api/import") {
        handleImport(s);
    } else if (p == "/api/remove") {
        handleRemove(s, r);
    } else if (p == "/api/folder") {
        ShellExecuteW(nullptr, L"open", g_modelsDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        replyJson(s, 200, "{\"ok\":true}");
    } else if (p == "/api/channel") {
        openUrl(CHANNEL_URL);
        replyJson(s, 200, "{\"ok\":true}");
    } else if (p == "/api/bye") {
        g_byeAt = GetTickCount64();
        replyJson(s, 200, "{\"ok\":true}");
    } else if (p == "/api/quit") {
        replyJson(s, 200, "{\"ok\":true}");
        SetEvent(g_quit);
    } else {
        reply(s, 404, "text/plain; charset=utf-8", "not found");
    }
}

void handleClient(SOCKET s) {
    DWORD timeout = 20000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    BOOL nodelay = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof nodelay);
    Request r;
    if (readRequest(s, r)) route(s, r);
    shutdown(s, SD_SEND);
    closesocket(s);
}

void serverLoop() {
    for (;;) {
        SOCKET c = accept(g_listen, nullptr, nullptr);
        if (c == INVALID_SOCKET) {
            if (WaitForSingleObject(g_quit, 0) == WAIT_OBJECT_0) return;
            Sleep(50);
            continue;
        }
        std::thread(handleClient, c).detach();
    }
}

void watchdog() {
    for (;;) {
        if (WaitForSingleObject(g_quit, 1000) == WAIT_OBJECT_0) return;
        ULONGLONG now = GetTickCount64();
        if (g_generating || g_loading) continue;
        ULONGLONG bye = g_byeAt;
        if (bye && now - bye > BYE_GRACE_MS) { SetEvent(g_quit); return; }
        if (now - g_lastActive > IDLE_QUIT_MS) { SetEvent(g_quit); return; }
    }
}

// ---------- تشغيل النافذة ----------
bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring expandEnv(const wchar_t* s) {
    wchar_t buf[MAX_PATH * 2] = {0};
    ExpandEnvironmentStringsW(s, buf, MAX_PATH * 2);
    return buf;
}

std::wstring registryPath(HKEY root, const wchar_t* exe) {
    std::wstring key = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exe;
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
        std::wstring p = buf;
        if (p.size() > 1 && p.front() == L'"') p = p.substr(1, p.find(L'"', 1) - 1);
        if (fileExists(p)) return p;
    }
    return {};
}

// نفضّل Edge (موجود في ويندوز 10)، ثم Chrome
std::wstring findBrowser() {
    for (const wchar_t* exe : {L"msedge.exe", L"chrome.exe"}) {
        std::wstring p = registryPath(HKEY_LOCAL_MACHINE, exe);
        if (p.empty()) p = registryPath(HKEY_CURRENT_USER, exe);
        if (!p.empty()) return p;
    }
    const wchar_t* fixed[] = {
        L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe",
        L"%ProgramFiles%\\Microsoft\\Edge\\Application\\msedge.exe",
        L"%ProgramFiles%\\Google\\Chrome\\Application\\chrome.exe",
        L"%ProgramFiles(x86)%\\Google\\Chrome\\Application\\chrome.exe",
        L"%LocalAppData%\\Google\\Chrome\\Application\\chrome.exe"};
    for (const wchar_t* f : fixed) {
        std::wstring p = expandEnv(f);
        if (fileExists(p)) return p;
    }
    return {};
}

void openWindow(int port) {
    wchar_t skip[8] = {0};
    if (GetEnvironmentVariableW(L"QE5_NO_UI", skip, 8) > 0) return;   // للاختبار الآلي
    std::wstring url = L"http://127.0.0.1:" + std::to_wstring(port) + L"/";
    std::wstring browser = findBrowser();
    if (!browser.empty()) {
        CreateDirectoryW(g_profileDir.c_str(), nullptr);
        std::wstring cmd = L"\"" + browser + L"\" --app=" + url + L" --user-data-dir=\"" + g_profileDir +
                           L"\" --window-size=1180,780 --no-first-run --no-default-browser-check";
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return;
        }
    }
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);   // المتصفح الافتراضي
}

// هل يعمل Qe5 على هذا المنفذ مسبقا؟
bool isOurs(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    DWORD timeout = 1500;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    bool ours = false;
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        std::string req = "GET /api/ping HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\nConnection: close\r\n\r\n";
        if (sendAll(s, req)) {
            char buf[512] = {0};
            int n = recv(s, buf, sizeof(buf) - 1, 0);
            ours = n > 0 && std::strstr(buf, "qe5i1-ok") != nullptr;
        }
    }
    closesocket(s);
    return ours;
}

SOCKET tryListen(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return s;
    BOOL excl = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof excl);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);   // محلي فقط، لا يُرى من الشبكة
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(s, 16) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

bool loadUi() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_INDEX), RT_RCDATA);
    if (!res) return false;
    HGLOBAL g = LoadResource(nullptr, res);
    DWORD size = SizeofResource(nullptr, res);
    const void* data = g ? LockResource(g) : nullptr;
    if (!data || !size) return false;
    g_ui.assign(static_cast<const char*>(data), size);
    return true;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // يستعمله المثبّت (AppMutex) ليعرف أن البرنامج يعمل
    CreateMutexW(nullptr, FALSE, L"Qe5I1_AppMutex");

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        MessageBoxW(nullptr, L"Winsock initialization failed.", L"Qe5 I1", MB_ICONERROR);
        return 1;
    }
    initDirs();
    if (!loadUi()) {
        MessageBoxW(nullptr, L"UI resource missing.", L"Qe5 I1", MB_ICONERROR);
        return 1;
    }

    for (int p = PORT_FIRST; p <= PORT_LAST && g_listen == INVALID_SOCKET; p++) {
        if (isOurs(p)) {   // نسخة تعمل مسبقا: نفتح نافذتها فقط
            openWindow(p);
            return 0;
        }
        g_listen = tryListen(p);
        if (g_listen != INVALID_SOCKET) g_port = p;
    }
    if (g_listen == INVALID_SOCKET) {
        MessageBoxW(nullptr, L"تعذر فتح منفذ محلي (18511-18520). أغلق البرنامج الذي يستعملها وأعد المحاولة.", L"Qe5 I1", MB_ICONERROR);
        return 1;
    }

    g_quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_lastActive = GetTickCount64();
    std::thread(serverLoop).detach();
    std::thread(watchdog).detach();
    openWindow(g_port);

    WaitForSingleObject(g_quit, INFINITE);

    g_engine.requestStop();
    for (int i = 0; i < 40 && g_generating; i++) Sleep(50);
    ExitProcess(0);   // بدون تفكيك بطيء للخيوط المعلقة
    return 0;
}
