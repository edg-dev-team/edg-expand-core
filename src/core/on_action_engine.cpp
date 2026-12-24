#include "core/on_action_engine.hpp"

namespace edg::core {

OnActionEngine& OnActionEngine::instance() noexcept {
    static OnActionEngine eng;
    return eng;
}

std::uint32_t OnActionEngine::register_on_action(std::string key, const std::atomic<bool>* module_suspended) {
    if (key.empty()) return kInvalidOnActionHandle;
    key = ascii_lower(trim_ascii_view(key));
    if (key.empty()) return kInvalidOnActionHandle;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].key == key) {
            return static_cast<std::uint32_t>(i);
        }
    }
    entries_.push_back(Entry{std::move(key), module_suspended});
    return static_cast<std::uint32_t>(entries_.size() - 1);
}

bool OnActionEngine::install(anvil::Host& host) {
    if (installed_) return true;
    if (entries_.empty()) return true;

    const std::uintptr_t db_rva = static_cast<std::uintptr_t>(
        host.value(sym::on_action_db_site, "on_action_db_ptr"));
    if (db_rva == 0) {
        host.error("edg-expand-core: on_action_db_site returned null RVA");
        return false;
    }
    db_slot_addr_ = g_layout.image_base + db_rva;
    installed_ = true;
    return true;
}

bool OnActionEngine::is_entry_suspended(const Entry& e) const noexcept {
    if (is_suspended()) return true;
    if (e.module_suspended != nullptr && e.module_suspended->load(std::memory_order_acquire)) {
        return true;
    }
    return false;
}

void* OnActionEngine::get_db_ptr() const noexcept {
    if (db_slot_addr_ < 0x10000) return nullptr;
    std::uintptr_t db = 0;
    if (!safe_read(db_slot_addr_, db) || db < 0x10000) return nullptr;
    return reinterpret_cast<void*>(db);
}

bool OnActionEngine::call_find_and_trigger_seh(void* db, const char* name, void* scope) noexcept {
    auto find_fn = anvil::Host{}.function<sym::Types::on_action_db_find>(sym::on_action_db_find);
    auto trig_fn = anvil::Host{}.function<sym::Types::on_action_db_trigger>(sym::on_action_db_trigger);
    if (!find_fn || !trig_fn || !db || !name || !scope) return false;
    __try {
        void* action = find_fn(db, name);
        if (!action) return false;
        trig_fn(db, action, scope);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool OnActionEngine::fire(std::uint32_t handle, void* scope) noexcept {
    if (!installed_ || scope == nullptr || handle >= entries_.size()) return false;
    const Entry& e = entries_[handle];
    if (is_entry_suspended(e)) return false;
    void* db = get_db_ptr();
    if (!db) return false;
    return call_find_and_trigger_seh(db, e.key.c_str(), scope);
}

bool OnActionEngine::fire_by_name(std::string_view key, void* scope) noexcept {
    if (!installed_ || scope == nullptr || key.empty() || is_suspended()) return false;
    void* db = get_db_ptr();
    if (!db) return false;
    std::string lower = ascii_lower(trim_ascii_view(key));
    return call_find_and_trigger_seh(db, lower.c_str(), scope);
}

}  // namespace edg::core
