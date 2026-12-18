#include "qrcode.h"

#include <algorithm>
#include <cstdlib>

namespace {

constexpr int kMaxVersion = 10;
constexpr int kEccPerBlock[kMaxVersion + 1] = {0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26};
constexpr int kBlockCount[kMaxVersion + 1] = {0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5};

int RawModules(int version) {
    int result = (16 * version + 128) * version + 64;
    if (version >= 2) {
        const int align = version / 7 + 2;
        result -= (25 * align - 10) * align - 55;
        if (version >= 7) {
            result -= 36;
        }
    }
    return result;
}

int DataCodewords(int version) {
    return RawModules(version) / 8 - kEccPerBlock[version] * kBlockCount[version];
}

void AppendBits(std::vector<bool>& bits, unsigned value, int count) {
    for (int i = count - 1; i >= 0; --i) {
        bits.push_back(((value >> i) & 1U) != 0);
    }
}

std::uint8_t GfMultiply(std::uint8_t x, std::uint8_t y) {
    int z = 0;
    for (int i = 7; i >= 0; --i) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return static_cast<std::uint8_t>(z);
}

std::vector<std::uint8_t> ReedSolomonDivisor(int degree) {
    std::vector<std::uint8_t> result(static_cast<size_t>(degree), 0);
    result[static_cast<size_t>(degree - 1)] = 1;
    std::uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            result[static_cast<size_t>(j)] = GfMultiply(result[static_cast<size_t>(j)], root);
            if (j + 1 < degree) {
                result[static_cast<size_t>(j)] ^= result[static_cast<size_t>(j + 1)];
            }
        }
        root = GfMultiply(root, 0x02);
    }
    return result;
}

std::vector<std::uint8_t> ReedSolomonRemainder(const std::vector<std::uint8_t>& data, const std::vector<std::uint8_t>& divisor) {
    std::vector<std::uint8_t> result(divisor.size(), 0);
    for (std::uint8_t b : data) {
        const std::uint8_t factor = b ^ result[0];
        result.erase(result.begin());
        result.push_back(0);
        for (size_t i = 0; i < result.size(); ++i) {
            result[i] ^= GfMultiply(divisor[i], factor);
        }
    }
    return result;
}

std::vector<std::uint8_t> AddEccAndInterleave(const std::vector<std::uint8_t>& data, int version) {
    const int blocks = kBlockCount[version];
    const int eccLength = kEccPerBlock[version];
    const int rawCodewords = RawModules(version) / 8;
    const int shortBlocks = blocks - rawCodewords % blocks;
    const int shortBlockLength = rawCodewords / blocks;

    std::vector<std::vector<std::uint8_t>> split;
    const std::vector<std::uint8_t> divisor = ReedSolomonDivisor(eccLength);
    size_t offset = 0;
    for (int i = 0; i < blocks; ++i) {
        const size_t length = static_cast<size_t>(shortBlockLength - eccLength + (i < shortBlocks ? 0 : 1));
        std::vector<std::uint8_t> block(data.begin() + static_cast<std::ptrdiff_t>(offset),
                                        data.begin() + static_cast<std::ptrdiff_t>(offset + length));
        offset += length;
        const std::vector<std::uint8_t> ecc = ReedSolomonRemainder(block, divisor);
        if (i < shortBlocks) {
            block.push_back(0);
        }
        block.insert(block.end(), ecc.begin(), ecc.end());
        split.push_back(std::move(block));
    }

    std::vector<std::uint8_t> result;
    for (size_t i = 0; i < split[0].size(); ++i) {
        for (size_t j = 0; j < split.size(); ++j) {
            if (i != static_cast<size_t>(shortBlockLength - eccLength) || j >= static_cast<size_t>(shortBlocks)) {
                result.push_back(split[j][i]);
            }
        }
    }
    return result;
}

std::vector<int> AlignmentPositions(int version, int size) {
    if (version == 1) {
        return {};
    }
    const int count = version / 7 + 2;
    const int step = (version * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
    std::vector<int> result;
    int position = size - 7;
    for (int i = 0; i < count - 1; ++i) {
        result.insert(result.begin(), position);
        position -= step;
    }
    result.insert(result.begin(), 6);
    return result;
}

int Penalty(const std::vector<std::uint8_t>& modules, int n) {
    auto at = [&](int x, int y) { return modules[static_cast<size_t>(y) * static_cast<size_t>(n) + static_cast<size_t>(x)] != 0; };
    int result = 0;

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n; ++i) {
            int run = 1;
            for (int j = 1; j < n; ++j) {
                const bool current = pass == 0 ? at(j, i) : at(i, j);
                const bool previous = pass == 0 ? at(j - 1, i) : at(i, j - 1);
                if (current == previous) {
                    ++run;
                    if (run == 5) {
                        result += 3;
                    } else if (run > 5) {
                        ++result;
                    }
                } else {
                    run = 1;
                }
            }
        }
    }

    for (int y = 0; y < n - 1; ++y) {
        for (int x = 0; x < n - 1; ++x) {
            const bool c = at(x, y);
            if (c == at(x + 1, y) && c == at(x, y + 1) && c == at(x + 1, y + 1)) {
                result += 3;
            }
        }
    }

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < n; ++i) {
            int window = 0;
            for (int j = 0; j < n; ++j) {
                const bool bit = pass == 0 ? at(j, i) : at(i, j);
                window = ((window << 1) | (bit ? 1 : 0)) & 0x7FF;
                if (j >= 10 && (window == 0x5D0 || window == 0x05D)) {
                    result += 40;
                }
            }
        }
    }

    int dark = 0;
    for (std::uint8_t m : modules) {
        dark += m != 0 ? 1 : 0;
    }
    const int total = n * n;
    const int k = (std::abs(dark * 20 - total * 10) + total - 1) / total - 1;
    if (k > 0) {
        result += k * 10;
    }
    return result;
}

class Builder {
public:
    explicit Builder(int version)
        : version_(version), size_(version * 4 + 17),
          modules_(static_cast<size_t>(size_) * static_cast<size_t>(size_), 0),
          isFunction_(static_cast<size_t>(size_) * static_cast<size_t>(size_), 0) {}

    void Build(const std::vector<std::uint8_t>& data) {
        DrawFunctionPatterns();
        DrawCodewords(AddEccAndInterleave(data, version_));

        int bestMask = 0;
        int bestPenalty = 0x7FFFFFFF;
        for (int mask = 0; mask < 8; ++mask) {
            ApplyMask(mask);
            DrawFormatBits(mask);
            const int penalty = Penalty(modules_, size_);
            if (penalty < bestPenalty) {
                bestPenalty = penalty;
                bestMask = mask;
            }
            ApplyMask(mask);
        }
        ApplyMask(bestMask);
        DrawFormatBits(bestMask);
    }

    int Size() const { return size_; }
    const std::vector<std::uint8_t>& Modules() const { return modules_; }

private:
    size_t Index(int x, int y) const { return static_cast<size_t>(y) * static_cast<size_t>(size_) + static_cast<size_t>(x); }

    void SetFunction(int x, int y, bool dark) {
        modules_[Index(x, y)] = dark ? 1 : 0;
        isFunction_[Index(x, y)] = 1;
    }

    static bool GetBit(long value, int index) { return ((value >> index) & 1) != 0; }

    void DrawFinder(int cx, int cy) {
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int distance = std::max(std::abs(dx), std::abs(dy));
                const int x = cx + dx;
                const int y = cy + dy;
                if (x >= 0 && x < size_ && y >= 0 && y < size_) {
                    SetFunction(x, y, distance != 2 && distance != 4);
                }
            }
        }
    }

    void DrawAlignment(int cx, int cy) {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -2; dx <= 2; ++dx) {
                SetFunction(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
            }
        }
    }

    void DrawFormatBits(int mask) {
        const int data = (0 << 3) | mask;
        int remainder = data;
        for (int i = 0; i < 10; ++i) {
            remainder = (remainder << 1) ^ ((remainder >> 9) * 0x537);
        }
        const long bits = ((static_cast<long>(data) << 10) | remainder) ^ 0x5412;

        for (int i = 0; i <= 5; ++i) {
            SetFunction(8, i, GetBit(bits, i));
        }
        SetFunction(8, 7, GetBit(bits, 6));
        SetFunction(8, 8, GetBit(bits, 7));
        SetFunction(7, 8, GetBit(bits, 8));
        for (int i = 9; i < 15; ++i) {
            SetFunction(14 - i, 8, GetBit(bits, i));
        }

        for (int i = 0; i < 8; ++i) {
            SetFunction(size_ - 1 - i, 8, GetBit(bits, i));
        }
        for (int i = 8; i < 15; ++i) {
            SetFunction(8, size_ - 15 + i, GetBit(bits, i));
        }
        SetFunction(8, size_ - 8, true);
    }

    void DrawVersion() {
        if (version_ < 7) {
            return;
        }
        int remainder = version_;
        for (int i = 0; i < 12; ++i) {
            remainder = (remainder << 1) ^ ((remainder >> 11) * 0x1F25);
        }
        const long bits = (static_cast<long>(version_) << 12) | remainder;
        for (int i = 0; i < 18; ++i) {
            const bool bit = GetBit(bits, i);
            const int a = size_ - 11 + i % 3;
            const int b = i / 3;
            SetFunction(a, b, bit);
            SetFunction(b, a, bit);
        }
    }

    void DrawFunctionPatterns() {
        for (int i = 0; i < size_; ++i) {
            SetFunction(6, i, i % 2 == 0);
            SetFunction(i, 6, i % 2 == 0);
        }
        DrawFinder(3, 3);
        DrawFinder(size_ - 4, 3);
        DrawFinder(3, size_ - 4);

        const std::vector<int> positions = AlignmentPositions(version_, size_);
        const size_t count = positions.size();
        for (size_t i = 0; i < count; ++i) {
            for (size_t j = 0; j < count; ++j) {
                const bool corner = (i == 0 && j == 0) || (i == 0 && j == count - 1) || (i == count - 1 && j == 0);
                if (!corner) {
                    DrawAlignment(positions[i], positions[j]);
                }
            }
        }
        DrawFormatBits(0);
        DrawVersion();
    }

    void DrawCodewords(const std::vector<std::uint8_t>& data) {
        size_t bitIndex = 0;
        for (int right = size_ - 1; right >= 1; right -= 2) {
            if (right == 6) {
                right = 5;
            }
            for (int vertical = 0; vertical < size_; ++vertical) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = ((right + 1) & 2) == 0;
                    const int y = upward ? size_ - 1 - vertical : vertical;
                    if (isFunction_[Index(x, y)] == 0 && bitIndex < data.size() * 8) {
                        modules_[Index(x, y)] = ((data[bitIndex >> 3] >> (7 - (bitIndex & 7))) & 1) != 0 ? 1 : 0;
                        ++bitIndex;
                    }
                }
            }
        }
    }

    void ApplyMask(int mask) {
        for (int y = 0; y < size_; ++y) {
            for (int x = 0; x < size_; ++x) {
                bool invert = false;
                switch (mask) {
                case 0: invert = (x + y) % 2 == 0; break;
                case 1: invert = y % 2 == 0; break;
                case 2: invert = x % 3 == 0; break;
                case 3: invert = (x + y) % 3 == 0; break;
                case 4: invert = (x / 3 + y / 2) % 2 == 0; break;
                case 5: invert = x * y % 2 + x * y % 3 == 0; break;
                case 6: invert = (x * y % 2 + x * y % 3) % 2 == 0; break;
                default: invert = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                if (invert && isFunction_[Index(x, y)] == 0) {
                    modules_[Index(x, y)] ^= 1;
                }
            }
        }
    }

    int version_;
    int size_;
    std::vector<std::uint8_t> modules_;
    std::vector<std::uint8_t> isFunction_;
};

}

bool EncodeQr(const std::string& text, QrCode& out) {
    int version = 0;
    for (int v = 1; v <= kMaxVersion; ++v) {
        const int countBits = v <= 9 ? 8 : 16;
        const size_t needed = 4 + static_cast<size_t>(countBits) + text.size() * 8;
        if (needed <= static_cast<size_t>(DataCodewords(v)) * 8) {
            version = v;
            break;
        }
    }
    if (version == 0) {
        return false;
    }

    std::vector<bool> bits;
    AppendBits(bits, 0x4, 4);
    AppendBits(bits, static_cast<unsigned>(text.size()), version <= 9 ? 8 : 16);
    for (unsigned char c : text) {
        AppendBits(bits, c, 8);
    }

    const size_t capacity = static_cast<size_t>(DataCodewords(version)) * 8;
    const size_t terminator = std::min<size_t>(4, capacity - bits.size());
    AppendBits(bits, 0, static_cast<int>(terminator));
    while (bits.size() % 8 != 0) {
        bits.push_back(false);
    }

    std::vector<std::uint8_t> data(bits.size() / 8, 0);
    for (size_t i = 0; i < bits.size(); ++i) {
        if (bits[i]) {
            data[i >> 3] |= static_cast<std::uint8_t>(1U << (7 - (i & 7)));
        }
    }
    for (std::uint8_t pad = 0xEC; data.size() < static_cast<size_t>(DataCodewords(version)); pad ^= 0xEC ^ 0x11) {
        data.push_back(pad);
    }

    Builder builder(version);
    builder.Build(data);
    out.size = builder.Size();
    out.dark = builder.Modules();
    return true;
}
