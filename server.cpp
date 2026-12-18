#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "page.h"
#include "server.h"
#include "text.h"

namespace {

struct Request {
    std::string method;
    std::string path;
    std::map<std::string, std::string> query;
    std::uint64_t contentLength = 0;
    bool hasContentLength = false;
    std::string leftover;
};

std::mutex g_lock;
std::vector<SharedItem> g_items;
int g_nextId = 1;
std::wstring g_receiveFolder;
std::string g_token;
HWND g_notify = nullptr;
SOCKET g_listen = INVALID_SOCKET;
std::atomic<bool> g_running{false};
std::thread g_acceptThread;

void Log(const std::wstring& text) {
    if (g_notify != nullptr) {
        PostMessageW(g_notify, WM_LOG, 0, reinterpret_cast<LPARAM>(new std::wstring(text)));
    }
}

int HexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string PercentDecode(const std::string& text) {
    std::string result;
    result.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && HexValue(text[i + 1]) >= 0 && HexValue(text[i + 2]) >= 0) {
            result.push_back(static_cast<char>(HexValue(text[i + 1]) * 16 + HexValue(text[i + 2])));
            i += 2;
        } else {
            result.push_back(text[i]);
        }
    }
    return result;
}

std::string PercentEncode(const std::string& text) {
    static const char digits[] = "0123456789ABCDEF";
    std::string result;
    for (unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
            result.push_back(static_cast<char>(c));
        } else {
            result.push_back('%');
            result.push_back(digits[c >> 4]);
            result.push_back(digits[c & 15]);
        }
    }
    return result;
}

std::string AsciiFallback(const std::string& text) {
    std::string result;
    for (unsigned char c : text) {
        if (c < 32 || c > 126 || c == '"' || c == '\\' || c == '%') {
            result.push_back('_');
        } else {
            result.push_back(static_cast<char>(c));
        }
    }
    return result;
}

std::string JsonString(const std::string& text) {
    std::string result = "\"";
    for (unsigned char c : text) {
        if (c == '"') {
            result += "\\\"";
        } else if (c == '\\') {
            result += "\\\\";
        } else if (c < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
            result += buffer;
        } else {
            result.push_back(static_cast<char>(c));
        }
    }
    result.push_back('"');
    return result;
}

bool TokenMatches(const std::string& given) {
    if (given.size() != g_token.size()) {
        return false;
    }
    unsigned char difference = 0;
    for (size_t i = 0; i < given.size(); ++i) {
        difference |= static_cast<unsigned char>(given[i] ^ g_token[i]);
    }
    return difference == 0;
}

bool IsLocalClient(const sockaddr_in& address) {
    const unsigned b1 = address.sin_addr.S_un.S_un_b.s_b1;
    const unsigned b2 = address.sin_addr.S_un.S_un_b.s_b2;
    if (b1 == 10 || b1 == 127) {
        return true;
    }
    if (b1 == 192 && b2 == 168) {
        return true;
    }
    if (b1 == 172 && b2 >= 16 && b2 <= 31) {
        return true;
    }
    if (b1 == 169 && b2 == 254) {
        return true;
    }
    if (b1 == 100 && b2 >= 64 && b2 <= 127) {
        return true;
    }
    return false;
}

bool SendAll(SOCKET socket, const char* data, size_t length) {
    while (length > 0) {
        const int chunk = static_cast<int>(std::min<size_t>(length, 1U << 20));
        const int sent = send(socket, data, chunk, 0);
        if (sent <= 0) {
            return false;
        }
        data += sent;
        length -= static_cast<size_t>(sent);
    }
    return true;
}

bool SendHeader(SOCKET socket, int status, const char* statusText, const char* contentType, std::uint64_t length, const std::string& extra = std::string()) {
    std::string header = "HTTP/1.1 " + std::to_string(status) + " " + statusText + "\r\n";
    header += std::string("Content-Type: ") + contentType + "\r\n";
    header += "Content-Length: " + std::to_string(length) + "\r\n";
    header += "Cache-Control: no-store\r\n";
    header += "Connection: close\r\n";
    header += extra;
    header += "\r\n";
    return SendAll(socket, header.data(), header.size());
}

void SendBody(SOCKET socket, int status, const char* statusText, const char* contentType, const std::string& body) {
    if (SendHeader(socket, status, statusText, contentType, body.size())) {
        SendAll(socket, body.data(), body.size());
    }
}

void SendText(SOCKET socket, int status, const char* statusText, const std::string& message) {
    SendBody(socket, status, statusText, "text/plain; charset=utf-8", message);
}

bool ReadRequest(SOCKET socket, Request& request) {
    std::string buffer;
    char chunk[4096];
    size_t headerEnd = std::string::npos;
    while ((headerEnd = buffer.find("\r\n\r\n")) == std::string::npos) {
        if (buffer.size() > 16384) {
            return false;
        }
        const int received = recv(socket, chunk, sizeof(chunk), 0);
        if (received <= 0) {
            return false;
        }
        buffer.append(chunk, static_cast<size_t>(received));
    }

    const std::string head = buffer.substr(0, headerEnd);
    request.leftover = buffer.substr(headerEnd + 4);

    const size_t firstEnd = head.find("\r\n");
    const std::string first = head.substr(0, firstEnd);
    const size_t space1 = first.find(' ');
    if (space1 == std::string::npos) {
        return false;
    }
    const size_t space2 = first.find(' ', space1 + 1);
    request.method = first.substr(0, space1);
    const std::string target = space2 == std::string::npos ? first.substr(space1 + 1) : first.substr(space1 + 1, space2 - space1 - 1);

    const size_t questionMark = target.find('?');
    request.path = target.substr(0, questionMark);
    if (questionMark != std::string::npos) {
        const std::string queryText = target.substr(questionMark + 1);
        size_t start = 0;
        while (start <= queryText.size()) {
            size_t end = queryText.find('&', start);
            if (end == std::string::npos) {
                end = queryText.size();
            }
            const std::string pair = queryText.substr(start, end - start);
            if (!pair.empty()) {
                const size_t equals = pair.find('=');
                if (equals == std::string::npos) {
                    request.query[PercentDecode(pair)] = std::string();
                } else {
                    request.query[PercentDecode(pair.substr(0, equals))] = PercentDecode(pair.substr(equals + 1));
                }
            }
            start = end + 1;
        }
    }

    size_t lineStart = firstEnd == std::string::npos ? head.size() : firstEnd + 2;
    while (lineStart < head.size()) {
        size_t lineEnd = head.find("\r\n", lineStart);
        if (lineEnd == std::string::npos) {
            lineEnd = head.size();
        }
        const std::string line = head.substr(lineStart, lineEnd - lineStart);
        const size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string name = line.substr(0, colon);
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (name == "content-length") {
                request.contentLength = std::strtoull(line.c_str() + colon + 1, nullptr, 10);
                request.hasContentLength = true;
            }
        }
        lineStart = lineEnd + 2;
    }
    return true;
}

std::wstring SafeFileName(const std::wstring& input) {
    const size_t slash = input.find_last_of(L"/\\");
    std::wstring name = slash == std::wstring::npos ? input : input.substr(slash + 1);
    for (wchar_t& c : name) {
        if (c < 32 || std::wcschr(L"<>:\"/\\|?*", c) != nullptr) {
            c = L'_';
        }
    }
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) {
        name.pop_back();
    }
    while (!name.empty() && name.front() == L' ') {
        name.erase(name.begin());
    }
    if (name.empty()) {
        name = L"file";
    }
    if (name.size() > 150) {
        const size_t dot = name.find_last_of(L'.');
        const std::wstring extension = (dot != std::wstring::npos && name.size() - dot <= 16) ? name.substr(dot) : std::wstring();
        name = name.substr(0, 120) + extension;
    }
    const std::wstring stem = name.substr(0, name.find(L'.'));
    static const wchar_t* const reserved[] = {L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5",
                                              L"COM6", L"COM7", L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4",
                                              L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"};
    for (const wchar_t* word : reserved) {
        if (_wcsicmp(stem.c_str(), word) == 0) {
            name = L"_" + name;
            break;
        }
    }
    return name;
}

bool OpenUnique(const std::wstring& folder, const std::wstring& name, std::wstring& finalPath, std::wstring& partPath, HANDLE& file) {
    const std::filesystem::path base(name);
    const std::wstring stem = base.stem().wstring();
    const std::wstring extension = base.extension().wstring();
    for (int i = 0; i < 1000; ++i) {
        const std::wstring candidate = i == 0 ? name : stem + L" (" + std::to_wstring(i) + L")" + extension;
        const std::wstring full = folder + L"\\" + candidate;
        if (GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        const std::wstring part = full + L".part";
        HANDLE handle = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) {
                continue;
            }
            return false;
        }
        finalPath = full;
        partPath = part;
        file = handle;
        return true;
    }
    return false;
}

bool WriteAll(HANDLE file, const char* data, size_t length) {
    while (length > 0) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(length, 1U << 20));
        if (!WriteFile(file, data, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        data += written;
        length -= written;
    }
    return true;
}

void HandleUpload(SOCKET socket, Request& request) {
    if (!request.hasContentLength) {
        SendText(socket, 411, "Length Required", "Content-Length is required");
        return;
    }

    const auto nameIterator = request.query.find("n");
    const std::wstring name = SafeFileName(ToWide(nameIterator == request.query.end() ? std::string() : nameIterator->second));

    std::wstring folder;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        folder = g_receiveFolder;
    }
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) {
        folder.pop_back();
    }

    std::wstring finalPath;
    std::wstring partPath;
    HANDLE file = INVALID_HANDLE_VALUE;
    if (folder.empty() || !OpenUnique(folder, name, finalPath, partPath, file)) {
        SendText(socket, 500, "Internal Server Error", "Could not create the file on the PC");
        Log(L"Failed: could not create " + name);
        return;
    }

    std::uint64_t remaining = request.contentLength;
    bool ok = true;
    const size_t fromHeader = static_cast<size_t>(std::min<std::uint64_t>(request.leftover.size(), remaining));
    if (fromHeader > 0) {
        ok = WriteAll(file, request.leftover.data(), fromHeader);
        remaining -= fromHeader;
    }

    std::vector<char> buffer(1U << 16);
    while (ok && remaining > 0) {
        const int want = static_cast<int>(std::min<std::uint64_t>(remaining, buffer.size()));
        const int received = recv(socket, buffer.data(), want, 0);
        if (received <= 0) {
            ok = false;
            break;
        }
        ok = WriteAll(file, buffer.data(), static_cast<size_t>(received));
        remaining -= static_cast<std::uint64_t>(received);
    }
    CloseHandle(file);

    if (ok) {
        ok = MoveFileExW(partPath.c_str(), finalPath.c_str(), 0) != 0;
    }
    const std::wstring leaf = std::filesystem::path(finalPath).filename().wstring();
    if (!ok) {
        DeleteFileW(partPath.c_str());
        SendText(socket, 500, "Internal Server Error", "Upload failed");
        Log(L"Failed: " + leaf);
        return;
    }
    SendText(socket, 200, "OK", "ok");
    Log(L"Received: " + leaf + L"  (" + FormatSize(request.contentLength) + L")");
}

void HandleDownload(SOCKET socket, const Request& request) {
    const int id = std::atoi(request.path.c_str() + 4);
    SharedItem item;
    bool found = false;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        for (const SharedItem& candidate : g_items) {
            if (candidate.id == id) {
                item = candidate;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        SendText(socket, 404, "Not Found", "This file is no longer shared");
        return;
    }

    HANDLE file = CreateFileW(item.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    LARGE_INTEGER size{};
    if (file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &size)) {
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
        }
        SendText(socket, 404, "Not Found", "This file is not available on the PC anymore");
        return;
    }

    const std::string extra = "Content-Disposition: attachment; filename=\"" + AsciiFallback(item.nameUtf8) +
                              "\"; filename*=UTF-8''" + PercentEncode(item.nameUtf8) + "\r\n";
    bool ok = SendHeader(socket, 200, "OK", "application/octet-stream", static_cast<std::uint64_t>(size.QuadPart), extra);

    std::vector<char> buffer(1U << 16);
    std::uint64_t remaining = static_cast<std::uint64_t>(size.QuadPart);
    while (ok && remaining > 0) {
        DWORD read = 0;
        const DWORD want = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
        if (!ReadFile(file, buffer.data(), want, &read, nullptr) || read == 0) {
            ok = false;
            break;
        }
        ok = SendAll(socket, buffer.data(), read);
        remaining -= read;
    }
    CloseHandle(file);

    if (ok && remaining == 0) {
        Log(L"Sent: " + item.name + L"  (" + FormatSize(static_cast<std::uint64_t>(size.QuadPart)) + L")");
    } else {
        Log(L"Cancelled: " + item.name);
    }
}

std::string BuildList() {
    std::lock_guard<std::mutex> guard(g_lock);
    std::string result = "[";
    for (size_t i = 0; i < g_items.size(); ++i) {
        if (i > 0) {
            result.push_back(',');
        }
        result += "{\"id\":" + std::to_string(g_items[i].id) + ",\"name\":" + JsonString(g_items[i].nameUtf8) +
                  ",\"size\":" + std::to_string(g_items[i].size) + "}";
    }
    result.push_back(']');
    return result;
}

void HandleClient(SOCKET socket) {
    const DWORD timeout = 30000;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

    Request request;
    if (ReadRequest(socket, request)) {
        const auto key = request.query.find("k");
        const bool authorized = key != request.query.end() && TokenMatches(key->second);
        if (request.path == "/favicon.ico") {
            SendText(socket, 404, "Not Found", "");
        } else if (!authorized) {
            SendText(socket, 403, "Forbidden", "Scan the QR code in Fwoomp on your PC again.");
        } else if (request.method == "GET" && (request.path == "/" || request.path == "/index.html")) {
            SendBody(socket, 200, "OK", "text/html; charset=utf-8", kPage);
        } else if (request.method == "GET" && request.path == "/api/list") {
            SendBody(socket, 200, "OK", "application/json; charset=utf-8", BuildList());
        } else if (request.method == "GET" && request.path.rfind("/dl/", 0) == 0) {
            HandleDownload(socket, request);
        } else if (request.method == "POST" && request.path == "/up") {
            HandleUpload(socket, request);
        } else {
            SendText(socket, 404, "Not Found", "Not found");
        }
    }
    shutdown(socket, SD_SEND);
    closesocket(socket);
}

void AcceptLoop() {
    while (g_running) {
        sockaddr_in address{};
        int length = sizeof(address);
        const SOCKET client = accept(g_listen, reinterpret_cast<sockaddr*>(&address), &length);
        if (client == INVALID_SOCKET) {
            if (!g_running) {
                break;
            }
            Sleep(50);
            continue;
        }
        if (!IsLocalClient(address)) {
            closesocket(client);
            continue;
        }
        std::thread(HandleClient, client).detach();
    }
}

}

namespace server {

bool Start(HWND notifyWindow, const std::string& token, int& port) {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return false;
    }
    g_notify = notifyWindow;
    g_token = token;

    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen == INVALID_SOCKET) {
        WSACleanup();
        return false;
    }
    const int exclusive = 1;
    setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

    bool bound = false;
    for (int candidate = 8765; candidate < 8865; ++candidate) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(static_cast<u_short>(candidate));
        if (bind(g_listen, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
            port = candidate;
            bound = true;
            break;
        }
    }
    if (!bound || listen(g_listen, SOMAXCONN) != 0) {
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        WSACleanup();
        return false;
    }

    g_running = true;
    g_acceptThread = std::thread(AcceptLoop);
    return true;
}

void Stop() {
    g_running = false;
    if (g_listen != INVALID_SOCKET) {
        closesocket(g_listen);
    }
    if (g_acceptThread.joinable()) {
        g_acceptThread.join();
    }
    g_listen = INVALID_SOCKET;
    WSACleanup();
}

void SetReceiveFolder(const std::wstring& folder) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_receiveFolder = folder;
}

int AddItem(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return 0;
    }
    std::lock_guard<std::mutex> guard(g_lock);
    for (const SharedItem& existing : g_items) {
        if (_wcsicmp(existing.path.c_str(), path.c_str()) == 0) {
            return existing.id;
        }
    }
    SharedItem item;
    item.id = g_nextId++;
    item.path = path;
    item.name = std::filesystem::path(path).filename().wstring();
    item.nameUtf8 = ToUtf8(item.name);
    item.size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    g_items.push_back(item);
    return item.id;
}

void RemoveItem(int id) {
    std::lock_guard<std::mutex> guard(g_lock);
    g_items.erase(std::remove_if(g_items.begin(), g_items.end(), [id](const SharedItem& item) { return item.id == id; }), g_items.end());
}

std::vector<SharedItem> Items() {
    std::lock_guard<std::mutex> guard(g_lock);
    return g_items;
}

}
