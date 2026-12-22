#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "DLCManager.h"
#include "platform/storage/IPlatformStorage.h"

namespace dlc_reader {

struct Entry {
    std::uint32_t type;
    std::uint32_t size;
    std::string path;
    std::vector<std::pair<std::string, std::string>> params;
    std::uint8_t* data = nullptr;
    std::vector<Entry> children;
};

class DlcReader {
public:
    DlcReader(std::uint8_t* data, std::size_t size, bool bigEndian)
        : cursor(data), remaining(size), bigEndian(bigEndian) {}

    std::uint8_t* take(std::size_t size) {
        if (size > remaining) return nullptr;
        auto* result = cursor;
        cursor += size;
        remaining -= size;
        return result;
    }

    bool readUInt(std::uint32_t& value) {
        const auto* bytes = take(4);
        if (!bytes) return false;
        value = 0;
        for (int i = 0; i < 4; ++i)
            value = (value << 8) | bytes[bigEndian ? i : 3 - i];
        return true;
    }

    bool readString(std::size_t padding, std::string& value) {
        std::uint32_t count;
        if (!readUInt(count) || padding > remaining ||
            count > (remaining - padding) / 2)
            return false;

        const std::size_t size = padding + count * 2;
        const auto* bytes = take(size);
        std::u16string chars;

        for (std::size_t i = 0; i + 1 < size; i += 2) {
            const auto ch =
                static_cast<char16_t>((bytes[i + (bigEndian ? 0 : 1)] << 8) |
                                      bytes[i + (bigEndian ? 1 : 0)]);

            if (ch == 0) {
                value = dlc_read_wstring(chars.c_str());
                return true;
            }
            chars.push_back(ch);
        }
        return false;
    }

    std::size_t bytesRemaining() const { return remaining; }

private:
    std::uint8_t* cursor;
    std::size_t remaining;
    bool bigEndian;
};

inline bool read(std::uint8_t* data, std::size_t size,
                 std::uint32_t versionExpected, std::uint32_t typeLimit,
                 std::uint32_t nestedType, std::vector<Entry>& entries,
                 unsigned depth = 0) {
    if (size < 8 || depth >= 16) return false;

    DlcReader reader(data, size, data[0] == 0);
    std::uint32_t version, count;

    if (!reader.readUInt(version) || version != versionExpected ||
        !reader.readUInt(count))
        return false;

    constexpr auto paramPadding =
        sizeof(IPlatformStorage::DLC_FILE_PARAM) -
        offsetof(IPlatformStorage::DLC_FILE_PARAM, wchData);
    constexpr auto detailPadding =
        sizeof(IPlatformStorage::DLC_FILE_DETAILS) -
        offsetof(IPlatformStorage::DLC_FILE_DETAILS, wchFile);

    std::unordered_map<std::uint32_t, std::string> mapping;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t type;
        std::string name;

        if (!reader.readUInt(type) || !reader.readString(paramPadding, name))
            return false;

        mapping[type] = std::move(name);
    }

    if (!reader.readUInt(count) ||
        count > reader.bytesRemaining() /
                    sizeof(IPlatformStorage::DLC_FILE_DETAILS))
        return false;

    entries.resize(count);

    for (auto& entry : entries) {
        if (!reader.readUInt(entry.size) || !reader.readUInt(entry.type) ||
            entry.type >= typeLimit ||
            !reader.readString(detailPadding, entry.path))
            return false;
    }

    for (auto& entry : entries) {
        if (!reader.readUInt(count)) return false;

        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint32_t type;
            std::string value;

            if (!reader.readUInt(type) ||
                !reader.readString(paramPadding, value))
                return false;

            const auto it = mapping.find(type);
            if (it != mapping.end())
                entry.params.emplace_back(it->second, std::move(value));
        }

        entry.data = reader.take(entry.size);
        if (!entry.data) return false;

        if (entry.type == nestedType &&
            !read(entry.data, entry.size, versionExpected, typeLimit,
                  nestedType, entry.children, depth + 1))
            return false;
    }

    return true;
}

}  // namespace dlc_reader
