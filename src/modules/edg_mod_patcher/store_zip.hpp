#pragma once
// Minimal pure C++20 in-memory uncompressed (STORE mode) PKZIP 2.0 builder.
// Designed for zero-overhead mounting via PHYSFS_mountMemory(..., "/", 0).

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace edg_patcher {

class StoreZipBuilder {
public:
    struct Entry {
        std::string path;   // Forward-slash virtual path, e.g. "missions/00EDG_BOHMissions.txt"
        std::string data;   // Raw file bytes
        std::uint32_t crc32 = 0;
    };

    [[nodiscard]] static std::uint32_t compute_crc32(std::string_view data) noexcept {
        static const auto table = make_crc32_table();
        std::uint32_t crc = 0xFFFFFFFFu;
        for (const unsigned char b : data) {
            crc = table[(crc ^ b) & 0xFFu] ^ (crc >> 8);
        }
        return crc ^ 0xFFFFFFFFu;
    }

    // Build a valid PKZIP 2.0 STORE-mode archive in memory.
    // Pre-computed `crc32` on entries is respected if nonzero (or if data is empty).
    [[nodiscard]] static std::vector<std::uint8_t> build(std::vector<Entry> entries) {
        std::size_t total_est = 64;
        for (auto& e : entries) {
            // Normalize path separators and strip any leading '/'.
            for (char& c : e.path) {
                if (c == '\\') c = '/';
            }
            while (!e.path.empty() && e.path.front() == '/') {
                e.path.erase(e.path.begin());
            }
            if (e.crc32 == 0 && !e.data.empty()) {
                e.crc32 = compute_crc32(e.data);
            }
            total_est += 30 + e.path.size() + e.data.size() + 46 + e.path.size();
        }

        std::vector<std::uint8_t> zip;
        zip.reserve(total_est);

        struct CdRecord {
            std::uint32_t local_offset = 0;
            std::uint32_t crc32 = 0;
            std::uint32_t size = 0;
            const std::string* path = nullptr;
        };
        std::vector<CdRecord> cd;
        cd.reserve(entries.size());

        // 1. Local File Headers + raw uncompressed payloads
        for (const auto& e : entries) {
            const auto offset = static_cast<std::uint32_t>(zip.size());
            const auto fsize = static_cast<std::uint32_t>(e.data.size());
            const auto nlen = static_cast<std::uint16_t>(e.path.size());

            write_u32(zip, 0x04034B50u);  // Local file header signature
            write_u16(zip, 20u);          // Version needed to extract (2.0)
            write_u16(zip, 0x0800u);      // UTF-8 filename flag (EFS bit 11)
            write_u16(zip, 0u);           // Compression method: 0 = STORE
            write_u16(zip, 0u);           // Mod time
            write_u16(zip, 0x5421u);      // Mod date (2022-01-01)
            write_u32(zip, e.crc32);      // CRC-32
            write_u32(zip, fsize);        // Compressed size
            write_u32(zip, fsize);        // Uncompressed size
            write_u16(zip, nlen);         // File name length
            write_u16(zip, 0u);           // Extra field length
            write_bytes(zip, e.path);
            write_bytes(zip, e.data);

            cd.push_back(CdRecord{offset, e.crc32, fsize, &e.path});
        }

        // 2. Central Directory
        const auto cd_offset = static_cast<std::uint32_t>(zip.size());
        for (const auto& r : cd) {
            const auto nlen = static_cast<std::uint16_t>(r.path->size());
            write_u32(zip, 0x02014B50u);  // Central file header signature
            write_u16(zip, 20u);          // Version made by
            write_u16(zip, 20u);          // Version needed to extract
            write_u16(zip, 0x0800u);      // UTF-8 filename flag
            write_u16(zip, 0u);           // Method: STORE
            write_u16(zip, 0u);           // Mod time
            write_u16(zip, 0x5421u);      // Mod date
            write_u32(zip, r.crc32);      // CRC-32
            write_u32(zip, r.size);       // Compressed size
            write_u32(zip, r.size);       // Uncompressed size
            write_u16(zip, nlen);         // File name length
            write_u16(zip, 0u);           // Extra field length
            write_u16(zip, 0u);           // File comment length
            write_u16(zip, 0u);           // Disk number start
            write_u16(zip, 0u);           // Internal file attributes
            write_u32(zip, 0u);           // External file attributes
            write_u32(zip, r.local_offset);
            write_bytes(zip, *r.path);
        }
        const auto cd_size = static_cast<std::uint32_t>(zip.size() - cd_offset);

        // 3. End of Central Directory Record
        const auto count = static_cast<std::uint16_t>(cd.size());
        write_u32(zip, 0x06054B50u);  // EOCD signature
        write_u16(zip, 0u);           // Number of this disk
        write_u16(zip, 0u);           // Disk where CD starts
        write_u16(zip, count);        // Total entries on this disk
        write_u16(zip, count);        // Total entries in CD
        write_u32(zip, cd_size);      // Size of CD
        write_u32(zip, cd_offset);    // Offset of CD
        write_u16(zip, 0u);           // Comment length

        return zip;
    }

private:
    static constexpr std::array<std::uint32_t, 256> make_crc32_table() noexcept {
        std::array<std::uint32_t, 256> tbl{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            tbl[i] = c;
        }
        return tbl;
    }

    static void write_u16(std::vector<std::uint8_t>& out, std::uint16_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
    }

    static void write_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFFu));
        out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFFu));
        out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFFu));
    }

    static void write_bytes(std::vector<std::uint8_t>& out, std::string_view sv) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(sv.data());
        out.insert(out.end(), p, p + sv.size());
    }
};

}  // namespace edg_patcher
