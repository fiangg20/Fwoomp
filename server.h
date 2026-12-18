#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

constexpr UINT WM_LOG = WM_APP + 1;

struct SharedItem {
    int id = 0;
    std::wstring path;
    std::wstring name;
    std::string nameUtf8;
    std::uint64_t size = 0;
};

namespace server {

bool Start(HWND notifyWindow, const std::string& token, int& port);
void Stop();
void SetReceiveFolder(const std::wstring& folder);
int AddItem(const std::wstring& path);
void RemoveItem(int id);
std::vector<SharedItem> Items();

}
