#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "qrcode.h"
#include "resource.h"
#include "server.h"
#include "text.h"

namespace {

constexpr int kCopyId = 1001;
constexpr int kSwitchId = 1002;
constexpr int kAddId = 1003;
constexpr int kRemoveId = 1004;
constexpr int kOpenId = 1005;
constexpr int kFolderId = 1006;
constexpr UINT_PTR kNetworkTimer = 1;
constexpr UINT_PTR kCopyTimer = 2;
constexpr int kMaxLogLines = 300;

struct Adapter {
    std::wstring name;
    std::wstring ip;
    bool hasGateway = false;
};

HWND g_hint = nullptr;
HWND g_urlEdit = nullptr;
HWND g_adapterLabel = nullptr;
HWND g_copyButton = nullptr;
HWND g_switchButton = nullptr;
HWND g_sendTitle = nullptr;
HWND g_sendList = nullptr;
HWND g_addButton = nullptr;
HWND g_removeButton = nullptr;
HWND g_logTitle = nullptr;
HWND g_logList = nullptr;
HWND g_openButton = nullptr;
HWND g_folderButton = nullptr;
HFONT g_font = nullptr;
HFONT g_boldFont = nullptr;

std::vector<Adapter> g_adapters;
size_t g_selected = 0;
std::string g_token;
int g_port = 0;
std::string g_url;
QrCode g_qr;
std::wstring g_folder;
std::vector<int> g_sendIds;
RECT g_qrRect{};

int Scale(HWND window, int value) {
    UINT dpi = GetDpiForWindow(window);
    if (dpi == 0) {
        dpi = 96;
    }
    return MulDiv(value, static_cast<int>(dpi), 96);
}

std::filesystem::path DataFolder() {
    PWSTR raw = nullptr;
    std::filesystem::path folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw))) {
        folder = std::filesystem::path(raw) / L"Fwoomp";
        std::error_code error;
        std::filesystem::create_directories(folder, error);
    }
    CoTaskMemFree(raw);
    return folder;
}

std::wstring DefaultReceiveFolder() {
    PWSTR raw = nullptr;
    std::filesystem::path folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &raw))) {
        folder = std::filesystem::path(raw) / L"Fwoomp";
    }
    CoTaskMemFree(raw);
    if (folder.empty()) {
        folder = DataFolder() / L"Received";
    }
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    return folder.wstring();
}

std::wstring LoadReceiveFolder() {
    std::wstring folder;
    std::ifstream input(DataFolder() / L"folder.txt", std::ios::binary);
    std::string line;
    if (input && std::getline(input, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        folder = ToWide(line);
    }
    std::error_code error;
    if (!folder.empty()) {
        std::filesystem::create_directories(folder, error);
        if (!std::filesystem::is_directory(folder, error)) {
            folder.clear();
        }
    }
    if (folder.empty()) {
        folder = DefaultReceiveFolder();
    }
    return folder;
}

void SaveReceiveFolder(const std::wstring& folder) {
    std::ofstream output(DataFolder() / L"folder.txt", std::ios::binary | std::ios::trunc);
    output << ToUtf8(folder);
}

std::string MakeToken() {
    static const char alphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
    unsigned char raw[10] = {};
    const NTSTATUS status = BCryptGenRandom(nullptr, raw, sizeof(raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (status < 0) {
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        unsigned long long seed = static_cast<unsigned long long>(counter.QuadPart) ^ GetTickCount64() ^ GetCurrentProcessId();
        for (unsigned char& value : raw) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            value = static_cast<unsigned char>(seed >> 33);
        }
    }
    std::string token;
    for (unsigned char value : raw) {
        token.push_back(alphabet[value % 32]);
    }
    return token;
}

std::vector<Adapter> FindAdapters() {
    std::vector<Adapter> result;
    ULONG size = 15000;
    std::vector<unsigned char> buffer;
    ULONG status = ERROR_BUFFER_OVERFLOW;
    const ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    for (int attempt = 0; attempt < 3 && status == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.assign(size, 0);
        status = GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (status != NO_ERROR) {
        return result;
    }

    for (IP_ADAPTER_ADDRESSES* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter != nullptr; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        for (IP_ADAPTER_UNICAST_ADDRESS* unicast = adapter->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
            if (unicast->Address.lpSockaddr == nullptr || unicast->Address.lpSockaddr->sa_family != AF_INET) {
                continue;
            }
            const sockaddr_in* address = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
            const unsigned b1 = address->sin_addr.S_un.S_un_b.s_b1;
            const unsigned b2 = address->sin_addr.S_un.S_un_b.s_b2;
            const unsigned b3 = address->sin_addr.S_un.S_un_b.s_b3;
            const unsigned b4 = address->sin_addr.S_un.S_un_b.s_b4;
            if (b1 == 127 || (b1 == 169 && b2 == 254)) {
                continue;
            }
            wchar_t text[32];
            swprintf(text, 32, L"%u.%u.%u.%u", b1, b2, b3, b4);
            Adapter item;
            item.name = adapter->FriendlyName != nullptr ? adapter->FriendlyName : L"Network";
            item.ip = text;
            item.hasGateway = adapter->FirstGatewayAddress != nullptr;
            result.push_back(item);
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const Adapter& a, const Adapter& b) { return a.hasGateway && !b.hasGateway; });
    return result;
}

void UpdateAddress(HWND window) {
    if (g_adapters.empty()) {
        g_url.clear();
        g_qr = QrCode();
        SetWindowTextW(g_urlEdit, L"No network found");
        SetWindowTextW(g_adapterLabel, L"Connect to WiFi or turn on Mobile hotspot");
        EnableWindow(g_copyButton, FALSE);
        EnableWindow(g_switchButton, FALSE);
    } else {
        const Adapter& adapter = g_adapters[g_selected];
        g_url = "http://" + ToUtf8(adapter.ip) + ":" + std::to_string(g_port) + "/?k=" + g_token;
        if (!EncodeQr(g_url, g_qr)) {
            g_qr = QrCode();
        }
        SetWindowTextW(g_urlEdit, ToWide(g_url).c_str());
        SetWindowTextW(g_adapterLabel, (adapter.name + L"  -  " + adapter.ip).c_str());
        EnableWindow(g_copyButton, TRUE);
        EnableWindow(g_switchButton, g_adapters.size() > 1 ? TRUE : FALSE);
    }
    InvalidateRect(window, &g_qrRect, FALSE);
}

void RefreshNetwork(HWND window, bool force) {
    const std::vector<Adapter> found = FindAdapters();
    std::wstring previous;
    if (g_selected < g_adapters.size()) {
        previous = g_adapters[g_selected].ip;
    }

    bool same = found.size() == g_adapters.size();
    for (size_t i = 0; same && i < found.size(); ++i) {
        same = found[i].ip == g_adapters[i].ip;
    }
    if (same && !force) {
        return;
    }

    g_adapters = found;
    g_selected = 0;
    for (size_t i = 0; i < g_adapters.size(); ++i) {
        if (g_adapters[i].ip == previous) {
            g_selected = i;
            break;
        }
    }
    UpdateAddress(window);
}

void AddLog(const std::wstring& message) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t stamp[16];
    swprintf(stamp, 16, L"%02u:%02u   ", now.wHour, now.wMinute);
    SendMessageW(g_logList, LB_INSERTSTRING, 0, reinterpret_cast<LPARAM>((std::wstring(stamp) + message).c_str()));
    while (SendMessageW(g_logList, LB_GETCOUNT, 0, 0) > kMaxLogLines) {
        SendMessageW(g_logList, LB_DELETESTRING, kMaxLogLines, 0);
    }
}

void RefreshSendList() {
    const std::vector<SharedItem> items = server::Items();
    SendMessageW(g_sendList, LB_RESETCONTENT, 0, 0);
    g_sendIds.clear();
    for (const SharedItem& item : items) {
        const std::wstring text = item.name + L"   (" + FormatSize(item.size) + L")";
        SendMessageW(g_sendList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        g_sendIds.push_back(item.id);
    }
}

void AddFiles(const std::vector<std::wstring>& paths) {
    int added = 0;
    for (const std::wstring& path : paths) {
        if (server::AddItem(path) != 0) {
            ++added;
        }
    }
    RefreshSendList();
    if (added > 0) {
        AddLog(L"Ready to send to phone: " + std::to_wstring(added) + (added == 1 ? L" file" : L" files"));
    }
}

void RemoveSelected() {
    const int count = static_cast<int>(SendMessageW(g_sendList, LB_GETSELCOUNT, 0, 0));
    if (count <= 0) {
        return;
    }
    std::vector<int> indexes(static_cast<size_t>(count));
    SendMessageW(g_sendList, LB_GETSELITEMS, static_cast<WPARAM>(count), reinterpret_cast<LPARAM>(indexes.data()));
    for (int index : indexes) {
        if (index >= 0 && static_cast<size_t>(index) < g_sendIds.size()) {
            server::RemoveItem(g_sendIds[static_cast<size_t>(index)]);
        }
    }
    RefreshSendList();
}

std::vector<std::wstring> PickFiles(HWND window) {
    std::vector<std::wstring> result;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return result;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(dialog->Show(window))) {
        IShellItemArray* items = nullptr;
        if (SUCCEEDED(dialog->GetResults(&items))) {
            DWORD count = 0;
            items->GetCount(&count);
            for (DWORD i = 0; i < count; ++i) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(items->GetItemAt(i, &item))) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                        result.push_back(path);
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            items->Release();
        }
    }
    dialog->Release();
    return result;
}

void PickFolder(HWND window) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(dialog->Show(window))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                g_folder = path;
                CoTaskMemFree(path);
                SaveReceiveFolder(g_folder);
                server::SetReceiveFolder(g_folder);
                AddLog(L"Receive folder: " + g_folder);
            }
            item->Release();
        }
    }
    dialog->Release();
}

void CopyText(HWND window, const std::wstring& text) {
    if (!OpenClipboard(window)) {
        return;
    }
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory != nullptr) {
        void* target = GlobalLock(memory);
        if (target != nullptr) {
            memcpy(target, text.c_str(), bytes);
            GlobalUnlock(memory);
            if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
                GlobalFree(memory);
            }
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

HWND MakeControl(HWND parent, const wchar_t* className, const wchar_t* text, DWORD style, int id = 0, DWORD exStyle = 0) {
    return CreateWindowExW(exStyle, className, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
}

void ApplyFonts(HWND window) {
    if (g_font != nullptr) {
        DeleteObject(g_font);
    }
    if (g_boldFont != nullptr) {
        DeleteObject(g_boldFont);
    }
    g_font = CreateFontW(-Scale(window, 15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    g_boldFont = CreateFontW(-Scale(window, 15), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    const HWND normal[] = {g_hint, g_urlEdit, g_adapterLabel, g_copyButton, g_switchButton, g_sendList,
                           g_addButton, g_removeButton, g_logList, g_openButton, g_folderButton};
    for (HWND control : normal) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    }
    SendMessageW(g_sendTitle, WM_SETFONT, reinterpret_cast<WPARAM>(g_boldFont), TRUE);
    SendMessageW(g_logTitle, WM_SETFONT, reinterpret_cast<WPARAM>(g_boldFont), TRUE);
}

void Layout(HWND window) {
    RECT area{};
    GetClientRect(window, &area);
    const int width = area.right - area.left;
    const int height = area.bottom - area.top;
    const int margin = Scale(window, 20);
    const int column = Scale(window, 300);

    g_qrRect = {margin, margin, margin + column, margin + column};
    int y = margin + column + Scale(window, 10);
    MoveWindow(g_hint, margin, y, column, Scale(window, 44), TRUE);
    y += Scale(window, 50);
    MoveWindow(g_urlEdit, margin, y, column, Scale(window, 28), TRUE);
    y += Scale(window, 34);
    MoveWindow(g_adapterLabel, margin, y, column, Scale(window, 20), TRUE);
    y += Scale(window, 30);
    const int gap = Scale(window, 8);
    const int half = (column - gap) / 2;
    MoveWindow(g_copyButton, margin, y, half, Scale(window, 34), TRUE);
    MoveWindow(g_switchButton, margin + half + gap, y, half, Scale(window, 34), TRUE);

    const int rightX = margin + column + margin;
    const int rightWidth = std::max(width - rightX - margin, Scale(window, 200));
    const int title = Scale(window, 22);
    const int buttonHeight = Scale(window, 34);
    const int smallSpacing = Scale(window, 6);
    const int overhead = title + smallSpacing + gap + buttonHeight;
    const int sectionGap = Scale(window, 16);
    const int listHeight = std::max((height - 2 * margin - 2 * overhead - sectionGap) / 2, Scale(window, 60));
    const int buttonWidth = (rightWidth - gap) / 2;

    int top = margin;
    MoveWindow(g_sendTitle, rightX, top, rightWidth, title, TRUE);
    top += title + smallSpacing;
    MoveWindow(g_sendList, rightX, top, rightWidth, listHeight, TRUE);
    top += listHeight + gap;
    MoveWindow(g_addButton, rightX, top, buttonWidth, buttonHeight, TRUE);
    MoveWindow(g_removeButton, rightX + buttonWidth + gap, top, buttonWidth, buttonHeight, TRUE);
    top += buttonHeight + sectionGap;

    MoveWindow(g_logTitle, rightX, top, rightWidth, title, TRUE);
    top += title + smallSpacing;
    MoveWindow(g_logList, rightX, top, rightWidth, listHeight, TRUE);
    top += listHeight + gap;
    MoveWindow(g_openButton, rightX, top, buttonWidth, buttonHeight, TRUE);
    MoveWindow(g_folderButton, rightX + buttonWidth + gap, top, buttonWidth, buttonHeight, TRUE);

    InvalidateRect(window, nullptr, TRUE);
}

void PaintQr(HDC dc) {
    FillRect(dc, &g_qrRect, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    FrameRect(dc, &g_qrRect, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
    if (g_qr.size == 0) {
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_font);
        RECT text = g_qrRect;
        DrawTextW(dc, L"No network", -1, &text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const int total = g_qr.size + 8;
    const int width = g_qrRect.right - g_qrRect.left;
    const int height = g_qrRect.bottom - g_qrRect.top;
    const int module = std::max(1, std::min(width, height) / total);
    const int used = module * total;
    const int originX = g_qrRect.left + (width - used) / 2 + module * 4;
    const int originY = g_qrRect.top + (height - used) / 2 + module * 4;
    HBRUSH black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    for (int row = 0; row < g_qr.size; ++row) {
        for (int col = 0; col < g_qr.size; ++col) {
            if (g_qr.Get(col, row)) {
                RECT cell{originX + col * module, originY + row * module, originX + (col + 1) * module, originY + (row + 1) * module};
                FillRect(dc, &cell, black);
            }
        }
    }
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        g_hint = MakeControl(window, L"STATIC", L"Scan with your phone camera. Both devices must be on the same WiFi.", SS_CENTER);
        g_urlEdit = MakeControl(window, L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL | WS_TABSTOP, 0, WS_EX_CLIENTEDGE);
        g_adapterLabel = MakeControl(window, L"STATIC", L"", SS_CENTER | SS_ENDELLIPSIS);
        g_copyButton = MakeControl(window, L"BUTTON", L"Copy link", WS_TABSTOP | BS_PUSHBUTTON, kCopyId);
        g_switchButton = MakeControl(window, L"BUTTON", L"Switch network", WS_TABSTOP | BS_PUSHBUTTON, kSwitchId);
        g_sendTitle = MakeControl(window, L"STATIC", L"Send to phone  (drag files into this window)", 0);
        g_sendList = MakeControl(window, L"LISTBOX", L"", WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_EXTENDEDSEL | LBS_NOINTEGRALHEIGHT, 0, WS_EX_CLIENTEDGE);
        g_addButton = MakeControl(window, L"BUTTON", L"Add files...", WS_TABSTOP | BS_PUSHBUTTON, kAddId);
        g_removeButton = MakeControl(window, L"BUTTON", L"Remove selected", WS_TABSTOP | BS_PUSHBUTTON, kRemoveId);
        g_logTitle = MakeControl(window, L"STATIC", L"Activity", 0);
        g_logList = MakeControl(window, L"LISTBOX", L"", WS_VSCROLL | WS_TABSTOP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 0, WS_EX_CLIENTEDGE);
        g_openButton = MakeControl(window, L"BUTTON", L"Open received folder", WS_TABSTOP | BS_PUSHBUTTON, kOpenId);
        g_folderButton = MakeControl(window, L"BUTTON", L"Change folder...", WS_TABSTOP | BS_PUSHBUTTON, kFolderId);
        ApplyFonts(window);
        Layout(window);

        if (!server::Start(window, g_token, g_port)) {
            MessageBoxW(window, L"Fwoomp could not start its transfer server. Another program may be using the network ports.",
                        L"Fwoomp", MB_ICONERROR | MB_OK);
            return -1;
        }
        server::SetReceiveFolder(g_folder);
        RefreshNetwork(window, true);
        AddLog(L"Receiving into: " + g_folder);
        SetTimer(window, kNetworkTimer, 4000, nullptr);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lParam);
        UINT dpi = GetDpiForWindow(window);
        if (dpi == 0) {
            dpi = 96;
        }
        RECT frame{0, 0, MulDiv(820, static_cast<int>(dpi), 96), MulDiv(560, static_cast<int>(dpi), 96)};
        AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_ACCEPTFILES, dpi);
        info->ptMinTrackSize.x = frame.right - frame.left;
        info->ptMinTrackSize.y = frame.bottom - frame.top;
        return 0;
    }
    case WM_SIZE:
        if (g_sendList != nullptr && wParam != SIZE_MINIMIZED) {
            Layout(window);
        }
        return 0;
    case WM_DPICHANGED: {
        const RECT* next = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window, nullptr, next->left, next->top, next->right - next->left, next->bottom - next->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        ApplyFonts(window);
        Layout(window);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        PaintQr(dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_TIMER:
        if (wParam == kNetworkTimer) {
            RefreshNetwork(window, false);
        } else if (wParam == kCopyTimer) {
            KillTimer(window, kCopyTimer);
            SetWindowTextW(g_copyButton, L"Copy link");
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kCopyId:
            if (!g_url.empty()) {
                CopyText(window, ToWide(g_url));
                SetWindowTextW(g_copyButton, L"Copied");
                SetTimer(window, kCopyTimer, 1500, nullptr);
            }
            break;
        case kSwitchId:
            if (!g_adapters.empty()) {
                g_selected = (g_selected + 1) % g_adapters.size();
                UpdateAddress(window);
            }
            break;
        case kAddId:
            AddFiles(PickFiles(window));
            break;
        case kRemoveId:
            RemoveSelected();
            break;
        case kOpenId:
            ShellExecuteW(window, L"open", g_folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case kFolderId:
            PickFolder(window);
            break;
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(wParam);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> paths;
        for (UINT i = 0; i < count; ++i) {
            const UINT length = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring path(length + 1, L'\0');
            DragQueryFileW(drop, i, path.data(), length + 1);
            path.resize(length);
            paths.push_back(path);
        }
        DragFinish(drop);
        AddFiles(paths);
        return 0;
    }
    case WM_LOG: {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
        AddLog(*text);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(window, kNetworkTimer);
        KillTimer(window, kCopyTimer);
        server::Stop();
        if (g_font != nullptr) {
            DeleteObject(g_font);
        }
        if (g_boldFont != nullptr) {
            DeleteObject(g_boldFont);
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);

    g_token = MakeToken();
    g_folder = LoadReceiveFolder();

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APPICON));
    windowClass.hIconSm = windowClass.hIcon;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    windowClass.lpszClassName = L"FwoompWindow";
    RegisterClassExW(&windowClass);

    HWND window = CreateWindowExW(WS_EX_ACCEPTFILES, windowClass.lpszClassName, L"Fwoomp", WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 900, 620, nullptr, nullptr, instance, nullptr);
    if (window == nullptr) {
        CoUninitialize();
        return 1;
    }

    RECT frame{0, 0, Scale(window, 860), Scale(window, 580)};
    AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_ACCEPTFILES, GetDpiForWindow(window));
    SetWindowPos(window, nullptr, 0, 0, frame.right - frame.left, frame.bottom - frame.top, SWP_NOMOVE | SWP_NOZORDER);
    ShowWindow(window, show);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    CoUninitialize();
    ExitProcess(static_cast<UINT>(message.wParam));
}
