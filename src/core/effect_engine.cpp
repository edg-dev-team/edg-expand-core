#include "core/effect_engine.hpp"

#include <cctype>
#include <cstring>
#include <new>

namespace edg::core {

EffectEngine& EffectEngine::instance() noexcept {
    static EffectEngine eng;
    return eng;
}

bool EffectEngine::register_effect(EffectSpec spec) {
    if (closed_.load(std::memory_order_acquire)) return false;
    if (spec.key.empty() || !spec.compile || !spec.execute || !spec.destroy) return false;
    spec.key = ascii_lower(spec.key);
    for (const auto& existing : specs_) {
        if (existing.key == spec.key) return false;
    }
    specs_.push_back(std::move(spec));
    return true;
}

bool EffectEngine::install(anvil::Host& host) {
    if (installed_) return true;
    if (specs_.empty()) return true;

    const std::uintptr_t vt_rva = static_cast<std::uintptr_t>(host.value(sym::effect_vtable_site, "vtable"));
    void* const* base_vtable = reinterpret_cast<void* const*>(g_layout.image_base + vt_rva);
    if (base_vtable == nullptr) {
        host.error("edg-expand-core: effect_vtable_site returned null");
        return false;
    }

    const void* expected_dtor = host.address(sym::effect_deleting_dtor);
    const void* expected_read_block = host.address(sym::effect_read_block);
    const void* expected_desc = host.address(sym::effect_describe_base);
    const void* expected_exec = host.address(sym::effect_execute);

    if (base_vtable[kSlotDeletingDtor] != expected_dtor ||
        base_vtable[kSlotReadBlock] != expected_read_block ||
        base_vtable[kSlotGetDesc] != expected_desc ||
        base_vtable[kSlotExecute] != expected_exec) {
        host.error("edg-expand-core: CEffect base vtable slots did not match verified symbols; refusing to install effect engine");
        return false;
    }

    std::memcpy(plain_vtable_, base_vtable, sizeof(plain_vtable_));
    plain_vtable_[kSlotDeletingDtor] = reinterpret_cast<void*>(&slot_deleting_dtor);
    plain_vtable_[g_layout.effect_assign_slot] = reinterpret_cast<void*>(&slot_assign);
    plain_vtable_[kSlotGetDesc] = reinterpret_cast<void*>(&slot_get_desc);
    plain_vtable_[kSlotExecute] = reinterpret_cast<void*>(&slot_execute);

    std::memcpy(block_vtable_, plain_vtable_, sizeof(block_vtable_));
    block_vtable_[kSlotReadMember] = reinterpret_cast<void*>(&slot_block_member);

    base_get_desc_ = reinterpret_cast<GetDescFn>(base_vtable[kSlotGetDesc]);

    host.hook(read_member_hook_, sym::effect_read_member, &detour_read_member);
    installed_ = true;
    return true;
}

bool EffectEngine::is_spec_suspended(const EffectSpec& spec) const noexcept {
    if (is_suspended()) return true;
    if (spec.module_suspended != nullptr && spec.module_suspended->load(std::memory_order_acquire)) {
        return true;
    }
    return false;
}

int EffectEngine::find_spec(const char* raw_key) const noexcept {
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

void EffectEngine::warn_limited(const std::string& msg) noexcept {
    if (warn_budget_.load(std::memory_order_relaxed) == 0) return;
    const std::uint32_t prev = warn_budget_.fetch_sub(1, std::memory_order_relaxed);
    if (prev == 0 || prev > 64) return;
    try {
        anvil::Host{}.warn("{}", msg);
    } catch (...) {
    }
}

void* EffectEngine::slot_deleting_dtor(void* self, unsigned flags) noexcept {
    auto* e = static_cast<CustomEffect*>(self);
    auto& eng = instance();
    if (e->parsing_block != nullptr) {
        delete e->parsing_block;
        e->parsing_block = nullptr;
    }
    if (e->compiled != nullptr && e->spec_index < eng.specs_.size()) {
        try {
            eng.specs_[e->spec_index].destroy(e->compiled);
        } catch (...) {
        }
        e->compiled = nullptr;
    }
    anvil::Host{}.call(sym::effect_dtor, self);
    if (flags & 1u) {
        ::operator delete(self);
    }
    return self;
}

bool EffectEngine::slot_assign(void* self, const void* token) noexcept {
    auto* e = static_cast<CustomEffect*>(self);
    if (e->parsing_block == nullptr || token == nullptr) return true;
    try {
        const char* text = static_cast<const char*>(token) + kTokenTextOffset;
        const std::size_t n = strnlen(text, kMaxPlainValueLen);
        e->parsing_block->plain_value.assign(text, n);
    } catch (...) {
    }
    return true;
}

void EffectEngine::slot_block_member(void* self, void* reader, int) noexcept {
    auto* e = static_cast<CustomEffect*>(self);
    auto& eng = instance();
    if (e->parsing_block == nullptr || reader == nullptr) return;

    const char* name = static_cast<const char*>(reader) + g_layout.reader_lhs + kTokenTextOffset;
    const auto* rhs = static_cast<const std::uint8_t*>(reader) + g_layout.reader_rhs;
    std::int32_t rhs_id = 0;
    std::memcpy(&rhs_id, rhs, sizeof(rhs_id));

    if (rhs_id == kOpenBraceToken) {
        if (e->parsing_subblock != nullptr) {
            anvil::Host{}.call(sym::reader_skip_block, reader);
            eng.warn_limited(e->parsing_block->key + ": nested sub-block depth > 1 ('" + std::string(name) + "') skipped");
            return;
        }
        if (e->parsing_block->sub_blocks.size() >= kMaxSubBlocks) {
            anvil::Host{}.call(sym::reader_skip_block, reader);
            eng.warn_limited(e->parsing_block->key + ": exceeded max sub-blocks; '" + std::string(name) + "' skipped");
            return;
        }
        try {
            RawSubBlock sub;
            sub.name.assign(name, strnlen(name, 127));
            e->parsing_block->sub_blocks.push_back(std::move(sub));
            e->parsing_subblock = &e->parsing_block->sub_blocks.back();
            using ReadBlockFn = void (*)(void*, void*);
            reinterpret_cast<ReadBlockFn>(eng.block_vtable_[kSlotReadBlock])(e, reader);
            e->parsing_subblock = nullptr;
        } catch (...) {
            e->parsing_subblock = nullptr;
        }
        return;
    }

    auto& dest = (e->parsing_subblock != nullptr) ? e->parsing_subblock->members : e->parsing_block->members;
    if (dest.size() >= kMaxBlockMembers) {
        eng.warn_limited(e->parsing_block->key + ": exceeded 64 block members; extra member ignored");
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

void EffectEngine::slot_execute(void* self, void* scope, int) noexcept {
    auto* e = static_cast<CustomEffect*>(self);
    auto& eng = instance();
    if (e->compiled == nullptr || e->spec_index >= eng.specs_.size()) return;
    const EffectSpec& spec = eng.specs_[e->spec_index];
    if (eng.is_spec_suspended(spec)) return;
    try {
        spec.execute(e->compiled, scope);
    } catch (...) {
        eng.warn_limited(spec.key + ": exception during execute");
    }
}

void* EffectEngine::slot_get_desc(void* self, void* out, void* scope, void* prefix, int indent, bool flag) noexcept {
    auto& eng = instance();
    // Base frees prefix (by-value callee-owned) and initializes `out` to empty string.
    eng.base_get_desc_(self, out, scope, prefix, indent, flag);
    auto* e = static_cast<CustomEffect*>(self);
    if (e->compiled == nullptr || e->spec_index >= eng.specs_.size()) return out;
    const EffectSpec& spec = eng.specs_[e->spec_index];
    if (eng.is_spec_suspended(spec) || spec.describe == nullptr) return out;
    try {
        std::string text = spec.describe(e->compiled, scope);
        if (!text.empty()) {
            if (text.back() != '\n') text.push_back('\n');
            anvil::Host{}.call(sym::cstring_from_text, out, text.c_str());
        }
    } catch (...) {
        eng.warn_limited(spec.key + ": exception during describe");
    }
    return out;
}

void EffectEngine::detour_read_member(void* self, void* reader, int token) noexcept {
    auto& eng = instance();
    eng.closed_.store(true, std::memory_order_release);

    if (token != kUnknownToken || reader == nullptr) {
        return eng.read_member_hook_.next(self, reader, token);
    }

    const char* key = static_cast<const char*>(reader) + g_layout.reader_lhs + kTokenTextOffset;
    const int idx = eng.find_spec(key);
    if (idx < 0) {
        return eng.read_member_hook_.next(self, reader, token);
    }

    const EffectSpec& spec = eng.specs_[static_cast<std::size_t>(idx)];
    const auto* rhs = static_cast<const std::uint8_t*>(reader) + g_layout.reader_rhs;
    const char* rhs_text = reinterpret_cast<const char*>(rhs + kTokenTextOffset);
    std::int32_t rhs_id = 0;
    std::memcpy(&rhs_id, rhs, sizeof(rhs_id));

    const bool is_block = (rhs_text[0] == '{' && rhs_text[1] == '\0' && rhs_id == kOpenBraceToken);
    if (is_block && !spec.accepts_block) {
        eng.warn_limited(spec.key + ": does not accept a block");
        return eng.read_member_hook_.next(self, reader, token);
    }
    if (!is_block && !spec.accepts_plain) {
        eng.warn_limited(spec.key + ": requires a { ... } block");
        return eng.read_member_hook_.next(self, reader, token);
    }

    void* mem = ::operator new(sizeof(CustomEffect), std::nothrow);
    RawBlock* raw = new (std::nothrow) RawBlock();
    if (!mem || !raw) {
        ::operator delete(mem);
        delete raw;
        return eng.read_member_hook_.next(self, reader, token);
    }

    std::memset(mem, 0, sizeof(CustomEffect));
    raw->key = spec.key;
    raw->is_block = is_block;

    anvil::Host host;
    host.call(sym::effect_ctor, mem);
    auto* e = static_cast<CustomEffect*>(mem);
    void** vptr = is_block ? eng.block_vtable_ : eng.plain_vtable_;
    std::memcpy(e->base, &vptr, sizeof(vptr));
    e->spec_index = static_cast<std::uint32_t>(idx);
    e->compiled = nullptr;
    e->parsing_block = raw;
    e->parsing_subblock = nullptr;

    void* child = e;
    host.call(sym::array_append,
              static_cast<void*>(static_cast<std::uint8_t*>(self) + g_layout.effect_children),
              &child);
    std::memcpy(e->base + g_layout.effect_token, &token, sizeof(token));

    if (is_block) {
        using ReadBlockFn = void (*)(void*, void*);
        reinterpret_cast<ReadBlockFn>(eng.block_vtable_[kSlotReadBlock])(e, reader);
    } else {
        using AssignFn = bool (*)(void*, const void*);
        reinterpret_cast<AssignFn>(eng.plain_vtable_[g_layout.effect_assign_slot])(e, rhs);
    }

    try {
        e->compiled = spec.compile(*raw);
    } catch (...) {
        eng.warn_limited(spec.key + ": exception while compiling parsed block");
        e->compiled = nullptr;
    }
    delete e->parsing_block;
    e->parsing_block = nullptr;

    eng.parsed_total_.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace edg::core
