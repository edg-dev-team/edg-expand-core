#pragma once

// Unified native custom CTrigger registration & block/plain parsing engine for
// EDG Expand Core. Hooks `trigger_read_trigger` (0xB89F60) exactly once via
// Anvil's hook chain so all modules can register custom EU4 triggers through a
// single dispatcher with per-module suspension and NOT={} tooltip inversion.

#include "core/effect_engine.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace edg::core {

inline constexpr std::size_t kTriggerObjectSize = 0x68;
inline constexpr std::size_t kTriggerPersistentOffset = 0x38;
inline constexpr std::size_t kTriggerTokenOffset = 0x50;
inline constexpr std::size_t kTriggerVtableSlots = 16;
inline constexpr std::size_t kTriggerPersistentSlots = 8;

inline constexpr std::size_t kTriggerSlotDeletingDtor = 0;
inline constexpr std::size_t kTriggerSlotEvaluate = 6;
inline constexpr std::size_t kTriggerSlotAssign = 7;
inline constexpr std::size_t kTriggerSlotIsSimple = 8;
inline constexpr std::size_t kTriggerSlotGetDesc = 9;

inline constexpr std::size_t kPersistentSlotDeletingDtor = 0;
inline constexpr std::size_t kPersistentSlotReadBlock = 3;
inline constexpr std::size_t kPersistentSlotReadMember = 4;

struct TriggerSpec {
    std::string key;  // lower-case trigger name
    bool accepts_block = true;
    bool accepts_plain = false;

    // Optional per-module suspension flag (if non-null and true, evaluate returns false and describe returns empty).
    const std::atomic<bool>* module_suspended = nullptr;

    // Called once at script parse time to compile RawBlock -> opaque compiled state.
    void* (*compile)(const RawBlock& block) = nullptr;
    // Called when the game evaluates the trigger on `scope`.
    bool (*evaluate)(void* compiled, void* scope) = nullptr;
    // Called when the game builds a trigger tooltip; `invert` is true inside NOT = {}.
    std::string (*describe)(void* compiled, void* scope, bool invert) = nullptr;
    // Called when the trigger object is destroyed.
    void (*destroy)(void* compiled) = nullptr;
};

class TriggerEngine {
public:
    static TriggerEngine& instance() noexcept;

    bool register_trigger(TriggerSpec spec);
    bool install(anvil::Host& host);

    void set_suspended(bool s) noexcept { suspended_.store(s, std::memory_order_release); }
    bool is_suspended() const noexcept { return suspended_.load(std::memory_order_acquire); }

    std::size_t registered_count() const noexcept { return specs_.size(); }
    std::uint64_t parsed_count() const noexcept { return parsed_total_.load(std::memory_order_relaxed); }

private:
    struct CustomTrigger {
        std::uint8_t base[kTriggerObjectSize];
        std::uint32_t spec_index;
        void* compiled;
        RawBlock* parsing_block;
        RawSubBlock* parsing_subblock;
    };

    std::vector<TriggerSpec> specs_;
    std::atomic<bool> closed_{false};
    std::atomic<bool> suspended_{false};
    std::atomic<std::uint64_t> parsed_total_{0};
    std::atomic<std::uint32_t> warn_budget_{64};
    bool installed_ = false;

    void* plain_vtable_[kTriggerVtableSlots]{};
    void* block_vtable_[kTriggerVtableSlots]{};
    void* persistent_vtable_[kTriggerPersistentSlots]{};
    anvil::HookOf<sym::trigger_read_trigger> read_trigger_hook_;

    bool is_spec_suspended(const TriggerSpec& spec) const noexcept;
    int find_spec(const char* raw_key) const noexcept;
    void warn_limited(const std::string& msg) noexcept;

    static void* slot_deleting_dtor(void* self, unsigned flags) noexcept;
    static void* slot_persistent_deleting_dtor(void* persistent_self, unsigned flags) noexcept;
    static bool slot_evaluate(void* self, void* scope) noexcept;
    static bool slot_assign(void* self, const void* token) noexcept;
    static bool slot_is_simple_true(void* self) noexcept;
    static bool slot_is_simple_false(void* self) noexcept;
    static void* slot_get_desc(void* self, void* out, void* scope, bool invert, int mode) noexcept;
    static void slot_persistent_block_member(void* persistent_self, void* reader, int) noexcept;
    static void** detour_read_trigger(void* parent, void** out_trigger, void* reader, int token) noexcept;
};

}  // namespace edg::core
