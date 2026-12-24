#pragma once

#define NOMINMAX
#include <windows.h>

#include <cstdint>
#include <cstring>

namespace edg_map {

struct DevClicksLayout {
    std::uintptr_t* root = nullptr;
    std::uint32_t provinces = 0;
    std::uint32_t stride = 0;
    std::uint32_t own_id = 0;
    std::uint32_t owner = 0;
    std::uint32_t improved_data = 0;
    std::uint32_t improved_size = 0;
};

struct DevClicksResult {
    std::int32_t total = 0;
    std::int32_t by_owner = 0;
    bool valid = false;
};

// Pure POD SEH-isolated memory reader (no C++ objects with destructors).
// Mirrors EU4 1.37.5 num_of_times_improved (0xBE7102) and
// num_of_times_improved_by_owner (0xD1F750):
//   CProvince + improved_data -> CArray<struct { uint64_t tag; int32_t count; }> (12 bytes/entry)
//   CProvince + improved_size -> int32_t element count
inline bool read_province_dev_clicks_raw(const DevClicksLayout* layout, std::int32_t province_id,
                                         DevClicksResult* out) noexcept {
    if (layout == nullptr || out == nullptr || layout->root == nullptr || layout->stride == 0 || province_id <= 0) {
        return false;
    }
    out->total = 0;
    out->by_owner = 0;
    out->valid = false;

    __try {
        const std::uintptr_t root = *layout->root;
        if (root < 0x10000) return false;

        std::uintptr_t prov_base = 0;
        std::memcpy(&prov_base, reinterpret_cast<const void*>(root + layout->provinces), sizeof(prov_base));
        if (prov_base < 0x10000) return false;

        const std::uintptr_t prov = prov_base + static_cast<std::size_t>(province_id) * layout->stride;
        std::int32_t own_id = 0;
        std::memcpy(&own_id, reinterpret_cast<const void*>(prov + layout->own_id), sizeof(own_id));
        if (own_id != province_id) return false;

        std::uint64_t owner_tag = 0;
        std::memcpy(&owner_tag, reinterpret_cast<const void*>(prov + layout->owner), sizeof(owner_tag));
        const bool has_owner = (owner_tag & 0x00FFFFFFULL) != 0x002D2D2DULL && (owner_tag & 0x00FFFFFFULL) != 0ULL;
        const std::uint16_t owner_idx = static_cast<std::uint16_t>(owner_tag >> 32);

        std::uintptr_t data_ptr = 0;
        std::int32_t count = 0;
        std::memcpy(&data_ptr, reinterpret_cast<const void*>(prov + layout->improved_data), sizeof(data_ptr));
        std::memcpy(&count, reinterpret_cast<const void*>(prov + layout->improved_size), sizeof(count));

        if (count < 0 || count > 4096) return false;
        if (count > 0 && data_ptr < 0x10000) return false;

        std::int32_t total = 0;
        std::int32_t by_owner = 0;
        for (std::int32_t i = 0; i < count; ++i) {
            const std::uintptr_t entry = data_ptr + static_cast<std::size_t>(i) * 12u;
            std::uint64_t entry_tag = 0;
            std::int32_t entry_clicks = 0;
            std::memcpy(&entry_tag, reinterpret_cast<const void*>(entry), sizeof(entry_tag));
            std::memcpy(&entry_clicks, reinterpret_cast<const void*>(entry + 8u), sizeof(entry_clicks));
            total += entry_clicks;
            if (has_owner && static_cast<std::uint16_t>(entry_tag >> 32) == owner_idx) {
                by_owner = entry_clicks;
            }
        }

        out->total = total;
        out->by_owner = by_owner;
        out->valid = true;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out->total = 0;
        out->by_owner = 0;
        out->valid = false;
        return false;
    }
}

}  // namespace edg_map
