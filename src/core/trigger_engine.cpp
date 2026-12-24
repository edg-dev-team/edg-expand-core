#include "core/trigger_engine.hpp"

#include <cctype>
#include <cstring>
#include <new>

namespace edg::core {

TriggerEngine& TriggerEngine::instance() noexcept {
    static TriggerEngine eng;
    return eng;
}

bool TriggerEngine::register_trigger(TriggerSpec spec) {
    if (closed_.load(std::memory_order_acquire)) return false;
    if (spec.key.empty() || !spec.compile || !spec.evaluate || !spec.destroy) return false;
    spec.key = ascii_lower(spec.key);
    for (const auto& existing : specs_) {
        if (existing.key == spec.key) return false;
    }
    specs_.push_back(std::move(spec));
    return true;
}

bool TriggerEngine::install(anvil::Host& host) {
    if (installed_) return true;
    if (specs_.empty()) return true;

    const std::uintptr_t vt_rva = static_cast<std::uintptr_t>(host.value(sym::trigger_vtable_site, "trigger_vtable"));
    const std::uintptr_t pvt_rva = static_cast<std::uintptr_t>(host.value(sym::trigger_vtable_site, "trigger_persistent_vtable"));
    void* const* base_vtable = reinterpret_cast<void* const*>(g_layout.image_base + vt_rva);
    void* const* base_persistent = reinterpret_cast<void* const*>(g_layout.image_base + pvt_rva);
    if (base_vtable == nullptr || base_persistent == nullptr) {
        host.error("edg-expand-core: trigger_vtable_site returned null");
        return false;
    }

    const void* expected_dtor = host.address(sym::trigger_deleting_dtor);
    const void* expected_read_block = host.address(sym::effect_read_block);
    const void* expected_read_member = host.address(sym::trigger_read_member_base);

    if (base_vtable[kTriggerSlotDeletingDtor] != expected_dtor ||
        base_persistent[kPersistentSlotReadBlock] != expected_read_block ||
        base_persistent[kPersistentSlotReadMember] != expected_read_member) {
        host.error("edg-expand-core: CTrigger base vtable slots did not match verified symbols; refusing to install trigger engine");
        return false;
    }

    std::memcpy(plain_vtable_, base_vtable, sizeof(plain_vtable_));
    plain_vtable_[kTriggerSlotDeletingDtor] = reinterpret_cast<void*>(&slot_deleting_dtor);
    plain_vtable_[kTriggerSlotEvaluate] = reinterpret_cast<void*>(&slot_evaluate);
    plain_vtable_[kTriggerSlotAssign] = reinterpret_cast<void*>(&slot_assign);
    plain_vtable_[kTriggerSlotIsSimple] = reinterpret_cast<void*>(&slot_is_simple_true);
    plain_vtable_[kTriggerSlotGetDesc] = reinterpret_cast<void*>(&slot_get_desc);

    std::memcpy(block_vtable_, plain_vtable_, sizeof(block_vtable_));
    block_vtable_[kTriggerSlotIsSimple] = reinterpret_cast<void*>(&slot_is_simple_false);

    std::memcpy(persistent_vtable_, base_persistent, sizeof(persistent_vtable_));
    persistent_vtable_[kPersistentSlotDeletingDtor] = reinterpret_cast<void*>(&slot_persistent_deleting_dtor);
    persistent_vtable_[kPersistentSlotReadMember] = reinterpret_cast<void*>(&slot_persistent_block_member);

    host.hook(read_trigger_hook_, sym::trigger_read_trigger, &detour_read_trigger);
    installed_ = true;
    return true;
}

bool TriggerEngine::is_spec_suspended(const TriggerSpec& spec) const noexcept {
    if (is_suspended()) return true;
    if (spec.module_suspended != nullptr && spec.module_suspended->load(std::memory_order_acquire)) {
        return true;
    }
    return false;
}

int TriggerEngine::find_spec(const char* raw_key) const noexcept {
    if (raw_key == nullptr || raw_key[0] == '\0') return -1;
    const std::size_t n = strnlen(raw_key, 128);
    if (n == 0 || n >= 128) return -1;
    for (std::size_t i = 0; i < specs_.size(); ++i) {
        const std::string& k = specs_[i].key;
        if (k.size() != n) continue;
        bool match = true;
        for (std::size_t j = 0; j < n; ++j) {
            if (static_cast<char>(std::tolower(static_cast<unsigned char>(raw_key[j]))) != k[j]) {
                match = false;
                break;
            }
        }
        if (match) return static_cast<int>(i);
    }
    return -1;
}

void TriggerEngine::warn_limited(const std::string& msg) noexcept {
    if (warn_budget_.load(std::memory_order_relaxed) == 0) return;
    const std::uint32_t prev = warn_budget_.fetch_sub(1, std::memory_order_relaxed);
    if (prev == 0 || prev > 64) return;
    try {
        anvil::Host{}.warn("{}", msg);
    } catch (...) {
    }
}

void* TriggerEngine::slot_deleting_dtor(void* self, unsigned flags) noexcept {
    auto* t = static_cast<CustomTrigger*>(self);
    auto& eng = instance();
    if (t->parsing_block != nullptr) {
        delete t->parsing_block;
        t->parsing_block = nullptr;
        t->parsing_subblock = nullptr;
    }
    if (t->compiled != nullptr && t->spec_index < eng.specs_.size()) {
        try {
            eng.specs_[t->spec_index].destroy(t->compiled);
        } catch (...) {
        }
        t->compiled = nullptr;
    }
    anvil::Host{}.call(sym::trigger_dtor, self);
    if (flags & 1u) {
        ::operator delete(self);
    }
    return self;
}

void* TriggerEngine::slot_persistent_deleting_dtor(void* persistent_self, unsigned flags) noexcept {
    auto* base = static_cast<std::uint8_t*>(persistent_self) - kTriggerPersistentOffset;
    return slot_deleting_dtor(base, flags);
}

bool TriggerEngine::slot_evaluate(void* self, void* scope) noexcept {
    auto* t = static_cast<CustomTrigger*>(self);
    auto& eng = instance();
    if (t->compiled == nullptr || t->spec_index >= eng.specs_.size()) return false;
    const TriggerSpec& spec = eng.specs_[t->spec_index];
    if (eng.is_spec_suspended(spec)) return false;
    try {
        return spec.evaluate(t->compiled, scope);
    } catch (...) {
        eng.warn_limited(spec.key + ": exception during evaluate");
        return false;
    }
}

bool TriggerEngine::slot_assign(void* self, const void* token) noexcept {
    auto* t = static_cast<CustomTrigger*>(self);
    if (t->parsing_block == nullptr || token == nullptr) return true;
    try {
        const char* text = static_cast<const char*>(token) + kTokenTextOffset;
        const std::size_t n = strnlen(text, kMaxPlainValueLen);
        t->parsing_block->plain_value.assign(text, n);
    } catch (...) {
    }
    return true;
}

bool TriggerEngine::slot_is_simple_true(void*) noexcept {
    return true;
}

bool TriggerEngine::slot_is_simple_false(void*) noexcept {
    return false;
}

void* TriggerEngine::slot_get_desc(void* self, void* out, void* scope, bool invert, int) noexcept {
    auto* t = static_cast<CustomTrigger*>(self);
    auto& eng = instance();
    std::string text;
    if (t->compiled != nullptr && t->spec_index < eng.specs_.size()) {
        const TriggerSpec& spec = eng.specs_[t->spec_index];
        if (!eng.is_spec_suspended(spec) && spec.describe != nullptr) {
            try {
                text = spec.describe(t->compiled, scope, invert);
            } catch (...) {
                eng.warn_limited(spec.key + ": exception during describe");
                text.clear();
            }
        }
    }
    // `out` is uninitialized caller-allocated EU4 std::string storage (RVO).
    anvil::Host{}.call(sym::cstring_from_text, out, text.c_str());
    return out;
}

void TriggerEngine::slot_persistent_block_member(void* persistent_self, void* reader, int) noexcept {
    auto* t = reinterpret_cast<CustomTrigger*>(
        static_cast<std::uint8_t*>(persistent_self) - kTriggerPersistentOffset);
    auto& eng = instance();
    if (t->parsing_block == nullptr || reader == nullptr) return;

    const char* name = static_cast<const char*>(reader) + g_layout.reader_lhs + kTokenTextOffset;
    const auto* rhs = static_cast<const std::uint8_t*>(reader) + g_layout.reader_rhs;
    std::int32_t rhs_id = 0;
    std::memcpy(&rhs_id, rhs, sizeof(rhs_id));

    if (rhs_id == kOpenBraceToken) {
        if (t->parsing_subblock != nullptr) {
            anvil::Host{}.call(sym::reader_skip_block, reader);
            eng.warn_limited(t->parsing_block->key + ": nested sub-block depth > 1 ('" + std::string(name) + "') skipped");
            return;
        }
        if (t->parsing_block->sub_blocks.size() >= kMaxSubBlocks) {
            anvil::Host{}.call(sym::reader_skip_block, reader);
            eng.warn_limited(t->parsing_block->key + ": exceeded max sub-blocks; '" + std::string(name) + "' skipped");
            return;
        }
        try {
            RawSubBlock sub;
            sub.name.assign(name, strnlen(name, 127));
            t->parsing_block->sub_blocks.push_back(std::move(sub));
            t->parsing_subblock = &t->parsing_block->sub_blocks.back();
            using ReadBlockFn = void (*)(void*, void*);
            reinterpret_cast<ReadBlockFn>(eng.persistent_vtable_[kPersistentSlotReadBlock])(persistent_self, reader);
            t->parsing_subblock = nullptr;
        } catch (...) {
            t->parsing_subblock = nullptr;
        }
        return;
    }

    auto& dest = (t->parsing_subblock != nullptr) ? t->parsing_subblock->members : t->parsing_block->members;
    if (dest.size() >= kMaxBlockMembers) {
        eng.warn_limited(t->parsing_block->key + ": exceeded 64 block members; extra member ignored");
        return;
    }

    const char* value = reinterpret_cast<const char*>(rhs + kTokenTextOffset);
    const std::size_t nlen = strnlen(name, 127);
    const std::size_t vlen = strnlen(value, kMaxPlainValueLen);
    try {
        RawMember m;
        m.name.assign(name, nlen);
        m.value.assign(value, vlen);
        std::memcpy(m.rhs_token, rhs, kTokenBytes);
        dest.push_back(std::move(m));
    } catch (...) {
    }
}

void** TriggerEngine::detour_read_trigger(void* parent, void** out_trigger, void* reader, int token) noexcept {
    auto& eng = instance();
    eng.closed_.store(true, std::memory_order_release);

    if (token != kUnknownToken || reader == nullptr || out_trigger == nullptr) {
        return eng.read_trigger_hook_.next(parent, out_trigger, reader, token);
    }

    const char* key = static_cast<const char*>(reader) + g_layout.reader_lhs + kTokenTextOffset;
    const int idx = eng.find_spec(key);
    if (idx < 0) {
        return eng.read_trigger_hook_.next(parent, out_trigger, reader, token);
    }

    const TriggerSpec& spec = eng.specs_[static_cast<std::size_t>(idx)];
    const auto* rhs = static_cast<const std::uint8_t*>(reader) + g_layout.reader_rhs;
    const char* rhs_text = reinterpret_cast<const char*>(rhs + kTokenTextOffset);
    std::int32_t rhs_id = 0;
    std::memcpy(&rhs_id, rhs, sizeof(rhs_id));

    const bool is_block = (rhs_text[0] == '{' && rhs_text[1] == '\0' && rhs_id == kOpenBraceToken);
    if (is_block && !spec.accepts_block) {
        eng.warn_limited(spec.key + ": does not accept a block");
        return eng.read_trigger_hook_.next(parent, out_trigger, reader, token);
    }
    if (!is_block && !spec.accepts_plain) {
        eng.warn_limited(spec.key + ": requires a { ... } block");
        return eng.read_trigger_hook_.next(parent, out_trigger, reader, token);
    }

    void* mem = ::operator new(sizeof(CustomTrigger), std::nothrow);
    RawBlock* raw = new (std::nothrow) RawBlock();
    if (!mem || !raw) {
        ::operator delete(mem);
        delete raw;
        return eng.read_trigger_hook_.next(parent, out_trigger, reader, token);
    }

    std::memset(mem, 0, sizeof(CustomTrigger));
    raw->key = spec.key;
    raw->is_block = is_block;

    anvil::Host host;
    host.call(sym::trigger_ctor, mem);
    auto* t = static_cast<CustomTrigger*>(mem);
    void** primary_vptr = is_block ? eng.block_vtable_ : eng.plain_vtable_;
    void** persistent_vptr = eng.persistent_vtable_;
    std::memcpy(t->base, &primary_vptr, sizeof(primary_vptr));
    std::memcpy(t->base + kTriggerPersistentOffset, &persistent_vptr, sizeof(persistent_vptr));
    t->spec_index = static_cast<std::uint32_t>(idx);
    t->compiled = nullptr;
    t->parsing_block = raw;
    t->parsing_subblock = nullptr;

    if (is_block) {
        using ReadBlockFn = void (*)(void*, void*);
        reinterpret_cast<ReadBlockFn>(eng.persistent_vtable_[kPersistentSlotReadBlock])(
            t->base + kTriggerPersistentOffset, reader);
    } else {
        using AssignFn = bool (*)(void*, const void*);
        reinterpret_cast<AssignFn>(eng.plain_vtable_[kTriggerSlotAssign])(t, rhs);
    }

    try {
        t->compiled = spec.compile(*raw);
    } catch (...) {
        eng.warn_limited(spec.key + ": exception while compiling parsed trigger block");
        t->compiled = nullptr;
    }
    delete t->parsing_block;
    t->parsing_block = nullptr;
    t->parsing_subblock = nullptr;

    std::memcpy(t->base + kTriggerTokenOffset, &token, sizeof(token));
    *out_trigger = t;
    eng.parsed_total_.fetch_add(1, std::memory_order_relaxed);
    return out_trigger;
}

}  // namespace edg::core
