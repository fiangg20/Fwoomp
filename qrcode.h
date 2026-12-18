#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct QrCode {
    int size = 0;
    std::vector<std::uint8_t> dark;

    bool Get(int x, int y) const {
        return dark[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] != 0;
    }
};

bool EncodeQr(const std::string& text, QrCode& out);
