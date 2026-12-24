#pragma once

// Unified native custom CEffect registration & block/plain parsing engine for
// EDG Expand Core. Hooks `effect_read_member` (0x5DEC50) exactly once via Anvil's
// hook chain so all modules (edg_special_units, edg_script_ext, edg_power_rules,
// and any future module) register custom EU4 effects through a single dispatcher
// with per-module suspension support.

#include "core/game_bridge.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace edg::core {

inline constexpr std::size_t kEffectObjectSize = 0x38;
inline constexpr std::size_t kEffectVtableSlots = 19;
inline constexpr std::size_t kSlotDeletingDtor = 0;
inline constexpr std::size_t kSlotReadBlock = 3;
inline constexpr std::size_t kSlotReadMember = 4;
inline constexpr std::size_t kSlotGetDesc = 13;
inline constexpr std::size_t kSlotExecute = 15;

inline constexpr int kUnknownToken = 0xF;
inline constexpr int kOpenBraceToken = 3;
inline constexpr std::size_t kMaxBlockMembers = 64;
inline constexpr std::size_t kMaxSubBlocks = 16;
inline constexpr std::size_t kMaxPlainValueLen = 511;

struct RawMember {
    std::string name;
    std::string value;
    alignas(8) std::uint8_t rhs_token[kTokenBytes]{};
};

struct RawSubBlock {
    std::string name;
    std::vector<RawMember> members;
};

struct RawBlock {
    std::string key;
    bool is_block = false;
    std::string plain_value;
    std::vector<RawMember> members;
    std::vector<RawSubBlock> sub_blocks;
};

struct EffectSpec {
    std::string key;  // lower-case effect name
    bool accepts_block = true;
    bool accepts_plain = false;

    // Optional per-module suspension flag (if non-null and true, skips execute/describe).
    const std::atomic<bool>* module_suspended = nullptr;

    // Called once at script parse time to compile RawBlock -> opaque compiled state.
    void* (*compile)(const RawBlock& block) = nullptr;
    // Called when the game executes the effect.
    void (*execute)(void* compiled, void* scope) = nullptr;
    // Called when the game builds a tooltip; returns game-encoded/UTF-8 string (empty = no line).
    std::string (*describe)(void* compiled, void* scope) = nullptr;
    // Called when the effect object is destroyed.
    void (*destroy)(void* compiled) = nullptr;
};

class EffectEngine {
public:
    static EffectEngine& instance() noexcept;

    bool register_effect(EffectSpec spec);
    bool install(anvil::Host& host);

    void set_suspended(bool s) noexcept { suspended_.store(s, std::memory_order_release); }
    bool is_suspended() const noexcept { return suspended_.load(std::memory_order_acquire); }

    std::size_t registered_count() const noexcept { return specs_.size(); }
    std::uint64_t parsed_count() const noexcept { return parsed_total_.load(std::memory_order_relaxed); }

private:
    struct CustomEffect {
        std::uint8_t base[kEffectObjectSize];
        std::uint32_t spec_index;
        void* compiled;
        RawBlock* parsing_block;
        RawSubBlock* parsing_subblock;
    };

    using GetDescFn = void* (*)(void* effect, void* out, void* scope, void* prefix, int indent, bool flag);

    std::vector<EffectSpec> specs_;
    std::atomic<bool> closed_{false};
    std::atomic<bool> suspended_{false};
    std::atomic<std::uint64_t> parsed_total_{0};
    std::atomic<std::uint32_t> warn_budget_{64};
    bool installed_ = false;

    void* plain_vtable_[kEffectVtableSlots]{};
    void* block_vtable_[kEffectVtableSlots]{};
    GetDescFn base_get_desc_ = nullptr;
    anvil::HookOf<sym::effect_read_member> read_member_hook_;

    bool is_spec_suspended(const EffectSpec& spec) const noexcept;
    int find_spec(const char* raw_key) const noexcept;
    void warn_limited(const std::string& msg) noexcept;

    static void* slot_deleting_dtor(void* self, unsigned flags) noexcept;
    static bool slot_assign(void* self, const void* token) noexcept;
    static void slot_block_member(void* self, void* reader, int) noexcept;
    static void slot_execute(void* self, void* scope, int) noexcept;
    static void* slot_get_desc(void* self, void* out, void* scope, void* prefix, int indent, bool flag) noexcept;
    static void detour_read_member(void* self, void* reader, int token) noexcept;
};

}  // namespace edg::core
