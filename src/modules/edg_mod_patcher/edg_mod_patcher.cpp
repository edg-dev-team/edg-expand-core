#include "modules/edg_mod_patcher/module.hpp"

// EDG Mod Patcher (edg-mod-patcher): Anvil API 2 early plugin for EU4 1.37.5.
// Hooks init_vfs_and_mods (0x0873BE0) as a post-hook right after EU4 finishes
// mounting all DLCs, enabled mods, replace_path entries, and userdir, and right
// before checksum calculation and database loading.

#include "clausewitz_ast.hpp"
#include "core/text_utils.hpp"
#include "patch_engine.hpp"
#include "store_zip.hpp"

#include <anvil/anvil.hpp>

#include "settings.gen.hpp"
#include "symbols.gen.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using namespace edg_patcher;

// ---- Hook & PhysFS function pointers ----
anvil::HookOf<sym::init_vfs_and_mods> g_hook_init_vfs;
void** g_search_path_cache = nullptr;  // points to eu4.exe [0x2357B38] (char**)

decltype(sym::physfs_mount_memory)::Pointer g_physfs_mount_memory = nullptr;
decltype(sym::physfs_unmount)::Pointer g_physfs_unmount = nullptr;
decltype(sym::physfs_open_read)::Pointer g_physfs_open_read = nullptr;
decltype(sym::physfs_file_length)::Pointer g_physfs_file_length = nullptr;
decltype(sym::physfs_read_bytes)::Pointer g_physfs_read_bytes = nullptr;
decltype(sym::physfs_close)::Pointer g_physfs_close = nullptr;
decltype(sym::physfs_enumerate_files)::Pointer g_physfs_enumerate_files = nullptr;
decltype(sym::physfs_free_list)::Pointer g_physfs_free_list = nullptr;
decltype(sym::physfs_get_search_path)::Pointer g_physfs_get_search_path = nullptr;
decltype(sym::physfs_get_write_dir)::Pointer g_physfs_get_write_dir = nullptr;
decltype(sym::physfs_get_real_dir)::Pointer g_physfs_get_real_dir = nullptr;
decltype(sym::physfs_get_last_error)::Pointer g_physfs_get_last_error = nullptr;

// Process-lifetime mounted STORE-ZIP buffer (kept alive while mounted in PhysFS).
std::vector<std::uint8_t> g_mounted_zip;
std::atomic<bool> g_patch_pipeline_ran{false};
std::filesystem::path g_data_dir;

constexpr const char* kVirtualMountName = "__anvil_patcher__.zip";

// ---- UTF-8 & Path Helpers (delegated to edg::core::text_utils) ----
std::string to_lower_ascii(std::string_view sv) {
    return edg::core::ascii_lower(sv);
}

std::string normalize_slashes(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c == '\\') c = '/';
    }
    while (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

std::string normalize_path_key(std::string_view sv) {
    return to_lower_ascii(normalize_slashes(sv));
}

std::string utf8_from_path(const std::filesystem::path& p) {
    return edg::core::utf8_from_path(p, false);
}

std::filesystem::path path_from_utf8(std::string_view sv) {
    return edg::core::path_from_utf8(sv);
}

bool read_disk_file(const std::filesystem::path& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    ifs.seekg(0, std::ios::end);
    const std::streamoff sz = ifs.tellg();
    if (sz < 0) return false;
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        ifs.read(out.data(), sz);
        if (!ifs) return false;
    }
    return true;
}

bool read_physfs_file(const char* vpath, std::string& out) {
    if (g_physfs_open_read == nullptr || g_physfs_file_length == nullptr ||
        g_physfs_read_bytes == nullptr || g_physfs_close == nullptr) {
        return false;
    }
    void* fh = g_physfs_open_read(vpath);
    if (fh == nullptr) return false;
    const std::int64_t len = g_physfs_file_length(fh);
    if (len < 0) {
        g_physfs_close(fh);
        return false;
    }
    out.resize(static_cast<std::size_t>(len));
    bool ok = true;
    if (len > 0) {
        const std::int64_t got = g_physfs_read_bytes(fh, out.data(), static_cast<std::uint64_t>(len));
        ok = (got == len);
    }
    g_physfs_close(fh);
    return ok;
}

// Parse "enabled_mods": [ "mod/a.mod", ... ] from dlc_load.json.
std::vector<std::string> parse_enabled_mods_json(std::string_view json) {
    std::vector<std::string> out;
    const std::size_t key_pos = json.find("\"enabled_mods\"");
    if (key_pos == std::string_view::npos) return out;
    const std::size_t lb = json.find('[', key_pos);
    if (lb == std::string_view::npos) return out;

    std::size_t i = lb + 1;
    while (i < json.size()) {
        while (i < json.size() &&
               (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n' || json[i] == ',')) {
            ++i;
        }
        if (i >= json.size() || json[i] == ']') break;
        if (json[i] != '"') {
            ++i;
            continue;
        }
        ++i;
        std::string item;
        while (i < json.size()) {
            const char c = json[i++];
            if (c == '\\' && i < json.size()) {
                const char esc = json[i++];
                switch (esc) {
                    case '"': item.push_back('"'); break;
                    case '\\': item.push_back('\\'); break;
                    case '/': item.push_back('/'); break;
                    case 'n': item.push_back('\n'); break;
                    case 'r': item.push_back('\r'); break;
                    case 't': item.push_back('\t'); break;
                    default: item.push_back(esc); break;
                }
            } else if (c == '"') {
                break;
            } else {
                item.push_back(c);
            }
        }
        if (!item.empty()) {
            out.push_back(std::move(item));
        }
    }
    return out;
}

struct ModInfo {
    std::string descriptor_rel;
    std::string name;
    std::string workshop_id;
    std::filesystem::path folder;
    std::string mount_key;  // normalized lowercase mount path for replace_path matching
    bool is_archive = false;
    std::vector<std::string> replace_paths;
};

std::vector<ModInfo> load_enabled_mods(const std::filesystem::path& user_dir) {
    std::vector<ModInfo> mods;
    std::string dlc_json;
    if (!read_disk_file(user_dir / L"dlc_load.json", dlc_json)) {
        return mods;
    }

    const auto descriptors = parse_enabled_mods_json(dlc_json);
    for (const auto& desc_rel : descriptors) {
        const std::filesystem::path desc_path = user_dir / path_from_utf8(desc_rel);
        std::string mod_text;
        if (!read_disk_file(desc_path, mod_text)) {
            anvil::Host{}.warn("edg-mod-patcher: could not read descriptor '{}'", desc_rel);
            continue;
        }

        const Document doc = Document::parse(std::move(mod_text));
        ModInfo info;
        info.descriptor_rel = desc_rel;

        std::string raw_path;
        std::string raw_archive;
        for (const auto& n : doc.roots) {
            if (n.kind != NodeKind::Statement || n.is_block) continue;
            const std::string_view k = doc.key_text(n);
            const std::string_view v = doc.val_text(n);
            if (k == "name") {
                info.name = std::string(v);
            } else if (k == "path") {
                raw_path = std::string(v);
            } else if (k == "archive") {
                raw_archive = std::string(v);
            } else if (k == "remote_file_id") {
                info.workshop_id = std::string(v);
            } else if (k == "replace_path") {
                info.replace_paths.push_back(normalize_path_key(v));
            }
        }

        if (!raw_path.empty()) {
            std::filesystem::path p = path_from_utf8(raw_path);
            if (p.is_relative()) p = user_dir / p;
            info.folder = p.lexically_normal();
            info.mount_key = normalize_path_key(utf8_from_path(info.folder));
        } else if (!raw_archive.empty()) {
            info.is_archive = true;
            std::filesystem::path p = path_from_utf8(raw_archive);
            if (p.is_relative()) p = user_dir / p;
            info.mount_key = normalize_path_key(utf8_from_path(p.lexically_normal()));
        }

        if (info.name.empty()) info.name = desc_rel;
        mods.push_back(std::move(info));
    }

    return mods;
}

bool ends_with_ci(std::string_view s, std::string_view suffix) noexcept {
    if (s.size() < suffix.size()) return false;
    const std::size_t off = s.size() - suffix.size();
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool is_supported_domain_dir(std::string_view domain_dir) noexcept {
    if (domain_dir == "missions" || domain_dir == "events" || domain_dir == "decisions") {
        return true;
    }
    if (domain_dir.rfind("common/", 0) == 0 && domain_dir.size() > 7) {
        return true;
    }
    return false;
}

struct SearchPathEntry {
    std::string raw;
    std::string key_lower;
    std::filesystem::path disk_dir;
    bool is_disk_dir = false;
};

std::vector<SearchPathEntry> snapshot_search_paths() {
    std::vector<SearchPathEntry> out;
    if (g_physfs_get_search_path == nullptr || g_physfs_free_list == nullptr) return out;
    char** list = g_physfs_get_search_path();
    if (list == nullptr) return out;
    std::error_code ec;
    for (char** p = list; *p != nullptr; ++p) {
        SearchPathEntry e;
        e.raw = *p;
        e.key_lower = normalize_path_key(*p);
        e.disk_dir = path_from_utf8(e.raw);
        e.is_disk_dir = std::filesystem::is_directory(e.disk_dir, ec);
        ec.clear();
        out.push_back(std::move(e));
    }
    g_physfs_free_list(list);
    return out;
}

std::size_t compute_replace_path_cutoff(
    std::string_view domain_dir,
    const std::vector<ModInfo>& mods,
    const std::vector<SearchPathEntry>& search_paths) {
    const std::string dom_lower = normalize_path_key(domain_dir);
    std::size_t cutoff = search_paths.size();

    for (const auto& m : mods) {
        if (m.mount_key.empty() || m.replace_paths.empty()) continue;
        bool matches = false;
        for (const auto& rp : m.replace_paths) {
            if (rp == dom_lower) {
                matches = true;
                break;
            }
            if (!rp.empty() && dom_lower.size() > rp.size() &&
                dom_lower.rfind(rp, 0) == 0 && dom_lower[rp.size()] == '/') {
                matches = true;
                break;
            }
        }
        if (!matches) continue;

        for (std::size_t i = 0; i < search_paths.size(); ++i) {
            if (search_paths[i].key_lower == m.mount_key) {
                if (i < cutoff) cutoff = i;
                break;
            }
        }
    }
    return cutoff;
}

bool is_file_allowed_by_replace_path(
    const char* vpath,
    std::size_t cutoff,
    const std::vector<SearchPathEntry>& search_paths) {
    if (cutoff >= search_paths.size()) return true;
    if (g_physfs_get_real_dir == nullptr) return true;
    const char* real_dir = g_physfs_get_real_dir(vpath);
    if (real_dir == nullptr) return false;
    const std::string rd_key = normalize_path_key(real_dir);
    for (std::size_t i = 0; i <= cutoff && i < search_paths.size(); ++i) {
        if (search_paths[i].key_lower == rd_key) return true;
    }
    return false;
}

// Refresh EU4's cached global [0x2357B38] search path list after PHYSFS_mountMemory
// (mirrors eu4.exe 0x170F910 exactly).
void refresh_eu4_search_path_cache() noexcept {
    if (g_search_path_cache == nullptr || g_physfs_free_list == nullptr || g_physfs_get_search_path == nullptr) {
        return;
    }
    void* old_list = *g_search_path_cache;
    if (old_list != nullptr) {
        g_physfs_free_list(old_list);
        *g_search_path_cache = nullptr;
    }
    char** fresh = g_physfs_get_search_path();
    *g_search_path_cache = fresh;
    if (fresh != nullptr) {
        for (char** p = fresh; *p != nullptr; ++p) {
            for (char* s = *p; *s != '\0'; ++s) {
                if (*s == '\\') *s = '/';
            }
        }
    }
}

struct AssignedOp {
    DomainKind domain = DomainKind::Common;
    const PatchDirective* directive = nullptr;
    std::string patch_source;
    bool allow_create_on_inject = false;
};

struct TargetWorkItem {
    std::string vpath;
    std::string original_bytes;
    bool is_new_file = false;
    std::vector<AssignedOp> ops;
};

struct TargetWorkResult {
    std::string vpath;
    std::string patched_bytes;
    std::uint32_t crc32 = 0;
    bool modified = false;
    ApplyReport report;
};

void run_patch_pipeline() {
    if (g_patch_pipeline_ran.exchange(true)) return;

    const auto t0 = std::chrono::steady_clock::now();
    anvil::Host host;

    // Module on/off is enforced natively by Anvil [[modules]] (edg_mod_patcher).

    const std::string patch_dir_name = normalize_slashes(cfg::mod_patcher_dir.get());
    if (patch_dir_name.empty()) {
        host.info("edg-mod-patcher: patch_dir is empty; skipping");
        return;
    }

    const bool verbose = cfg::mod_patcher_verbose_log.get();
    const bool dump_patched = cfg::mod_patcher_dump_patched.get();

    const char* write_dir_cstr = (g_physfs_get_write_dir != nullptr) ? g_physfs_get_write_dir() : nullptr;
    if (write_dir_cstr == nullptr || *write_dir_cstr == '\0') {
        host.warn("edg-mod-patcher: PHYSFS_getWriteDir returned empty; skipping");
        return;
    }
    const std::filesystem::path user_dir = path_from_utf8(write_dir_cstr);
    const std::vector<ModInfo> mods = load_enabled_mods(user_dir);
    if (mods.empty()) {
        if (verbose) host.info("edg-mod-patcher: no enabled mods in dlc_load.json");
        return;
    }

    // Build active mod lookup sets for @if_mod / @if_workshop guards.
    std::unordered_set<std::string> active_mod_names;
    std::unordered_set<std::string> active_workshops;
    for (const auto& m : mods) {
        if (!m.name.empty()) active_mod_names.insert(m.name);
        if (!m.workshop_id.empty()) active_workshops.insert(m.workshop_id);
    }

    // ---- Stage 1: Scan and parse edg_anvil_patches/**/*.txt across enabled mods ----
    std::vector<PatchFile> patch_files;
    std::size_t parse_error_count = 0;
    std::size_t skipped_guard_files = 0;

    for (const auto& mod : mods) {
        if (mod.is_archive || mod.folder.empty()) continue;
        const std::filesystem::path patch_root = mod.folder / path_from_utf8(patch_dir_name);
        std::error_code ec;
        if (!std::filesystem::is_directory(patch_root, ec)) continue;

        std::vector<std::filesystem::path> found;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(patch_root, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;
            const std::string fname = utf8_from_path(entry.path().filename());
            if (!ends_with_ci(fname, ".txt")) continue;
            found.push_back(entry.path());
        }

        // Deterministic ASCII ordering by relative path within each mod.
        std::sort(found.begin(), found.end(), [&](const auto& a, const auto& b) {
            return normalize_slashes(utf8_from_path(std::filesystem::relative(a, patch_root))) <
                   normalize_slashes(utf8_from_path(std::filesystem::relative(b, patch_root)));
        });

        for (const auto& abs_path : found) {
            const std::string rel = normalize_slashes(utf8_from_path(std::filesystem::relative(abs_path, patch_root)));
            const std::size_t slash = rel.rfind('/');
            if (slash == std::string::npos) {
                host.warn("edg-mod-patcher: ignoring top-level file '{}/{}' (place inside missions/, events/, decisions/, or common/<sub/>)",
                          patch_dir_name, rel);
                continue;
            }
            const std::string domain_dir = rel.substr(0, slash);
            if (!is_supported_domain_dir(domain_dir)) {
                host.warn("edg-mod-patcher: domain '{}' in '{}/{}' is not supported in Phase 1; skipped",
                          domain_dir, patch_dir_name, rel);
                continue;
            }

            std::string raw;
            if (!read_disk_file(abs_path, raw)) {
                host.warn("edg-mod-patcher: failed to read '{}'", utf8_from_path(abs_path));
                continue;
            }

            const std::string display_src = "[" + mod.name + "] " + patch_dir_name + "/" + rel;
            PatchFile pf = parse_patch_file(std::move(raw), mod.name, display_src, domain_dir);

            for (const auto& err : pf.parse_errors) {
                ++parse_error_count;
                host.warn("edg-mod-patcher: {}: {}", pf.source_path, err);
            }

            // Evaluate optional @if_mod / @if_workshop guards.
            bool guard_ok = true;
            for (const auto& req_mod : pf.require_mods) {
                if (!active_mod_names.contains(req_mod)) {
                    guard_ok = false;
                    break;
                }
            }
            if (guard_ok) {
                for (const auto& req_ws : pf.require_workshops) {
                    if (!active_workshops.contains(req_ws)) {
                        guard_ok = false;
                        break;
                    }
                }
            }
            if (!guard_ok) {
                ++skipped_guard_files;
                if (verbose) host.info("edg-mod-patcher: skipped '{}' (@if_mod/@if_workshop not satisfied)", pf.source_path);
                continue;
            }

            if (!pf.directives.empty()) {
                if (verbose) {
                    host.info("edg-mod-patcher: loaded {} directive(s) from '{}'", pf.directives.size(), pf.source_path);
                }
                patch_files.push_back(std::move(pf));
            }
        }
    }

    if (patch_files.empty()) {
        if (verbose) {
            host.info("edg-mod-patcher: no active patches found across {} enabled mod(s)", mods.size());
        }
        return;
    }

    // ---- Stage 2 & 3: Direct-disk domain resolution + parallel pre-filter ----
    const auto t_scan_start = std::chrono::steady_clock::now();
    const std::vector<SearchPathEntry> search_paths = snapshot_search_paths();

    // Group patch file indices by domain_dir (preserving mod/file order).
    std::unordered_map<std::string, std::vector<std::size_t>> patches_by_domain;
    std::vector<std::string> domain_order;
    for (std::size_t i = 0; i < patch_files.size(); ++i) {
        auto& vec = patches_by_domain[patch_files[i].domain_dir];
        if (vec.empty()) domain_order.push_back(patch_files[i].domain_dir);
        vec.push_back(i);
    }

    // Target file map: normalized vpath -> TargetWorkItem
    std::unordered_map<std::string, std::size_t> work_index;
    std::vector<TargetWorkItem> work_items;
    std::size_t unresolved_warnings = 0;
    std::size_t unresolved_try_skips = 0;

    auto get_or_add_work_item = [&](const std::string& vpath, std::string&& bytes, bool is_new) -> TargetWorkItem& {
        const std::string key = normalize_path_key(vpath);
        const auto it = work_index.find(key);
        if (it != work_index.end()) return work_items[it->second];
        const std::size_t idx = work_items.size();
        work_index.emplace(key, idx);
        TargetWorkItem item;
        item.vpath = vpath;
        item.original_bytes = std::move(bytes);
        item.is_new_file = is_new;
        work_items.push_back(std::move(item));
        return work_items.back();
    };

    for (const auto& domain_dir : domain_order) {
        const DomainKind dkind = classify_domain(domain_dir);
        const auto& pf_indices = patches_by_domain[domain_dir];

        // Collect all root lookup keys needed for global discovery (or glob fan-out) in this domain.
        std::unordered_set<std::string> needed_keys;
        for (const std::size_t idx : pf_indices) {
            const PatchFile& pf = patch_files[idx];
            for (const auto& dir : pf.directives) {
                const std::string eff = effective_directive_target(pf, dir);
                const bool needs_scan =
                    (!eff.empty() && is_glob_pattern(eff)) ||
                    (eff.empty() && dkind != DomainKind::OnActions);
                if (!needs_scan) continue;
                std::string rk = extract_root_lookup_key(dkind, dir.selector);
                if (!rk.empty()) needed_keys.insert(std::move(rk));
            }
        }

        // Key -> all resolved active vpaths in deterministic alphabetical order.
        std::unordered_map<std::string, std::vector<std::string>> key_to_vpaths;
        std::unordered_map<std::string, std::string> loaded_file_bytes;

        if (!needed_keys.empty()) {
            const std::size_t cutoff = compute_replace_path_cutoff(domain_dir, mods, search_paths);
            const std::size_t max_idx = (cutoff < search_paths.size()) ? cutoff : (search_paths.empty() ? 0 : search_paths.size() - 1);

            struct CandidateFile {
                std::string vpath;
                std::filesystem::path disk_path;
                std::size_t mount_index = 0;
                bool is_from_disk = false;
            };

            // Fast direct-disk directory walk in exact PhysFS priority order (highest first).
            // Bypasses PhysFS's global lock and per-file multi-layer search-path probing!
            std::unordered_map<std::string, std::size_t> seen_lower;
            std::vector<CandidateFile> candidates;
            std::size_t first_archive_idx = search_paths.size();
            const std::filesystem::path domain_rel_path = path_from_utf8(domain_dir);
            std::error_code ec;

            // Build set of enabled zipped-mod mount keys (skip cosmetic Steam DLC .zips
            // which sit above vanilla in search_paths and never hold script domains).
            std::unordered_set<std::string> mod_archive_keys;
            for (const auto& m : mods) {
                if (m.is_archive && !m.mount_key.empty()) {
                    mod_archive_keys.insert(m.mount_key);
                }
            }

            if (!search_paths.empty()) {
                for (std::size_t sp_idx = 0; sp_idx <= max_idx; ++sp_idx) {
                    const auto& sp = search_paths[sp_idx];
                    if (!sp.is_disk_dir) {
                        if (mod_archive_keys.contains(sp.key_lower) && first_archive_idx == search_paths.size()) {
                            first_archive_idx = sp_idx;
                        }
                        continue;
                    }
                    const std::filesystem::path sub = sp.disk_dir / domain_rel_path;
                    if (!std::filesystem::is_directory(sub, ec)) {
                        ec.clear();
                        continue;
                    }
                    for (const auto& entry : std::filesystem::directory_iterator(sub, ec)) {
                        if (ec) {
                            ec.clear();
                            break;
                        }
                        if (!entry.is_regular_file(ec)) {
                            ec.clear();
                            continue;
                        }
                        const std::string fname = utf8_from_path(entry.path().filename());
                        if (!ends_with_ci(fname, ".txt")) continue;
                        const std::string fl = to_lower_ascii(fname);
                        if (seen_lower.contains(fl)) continue;
                        seen_lower.emplace(fl, candidates.size());
                        candidates.push_back(CandidateFile{
                            domain_dir + "/" + fname,
                            entry.path(),
                            sp_idx,
                            true,
                        });
                    }
                }
            }

            // If any .zip / .pdx archive exists within cutoff, merge archive-only files
            // and handle the rare case where a higher-priority archive shadows a lower disk file.
            if (first_archive_idx <= max_idx && g_physfs_enumerate_files != nullptr && g_physfs_free_list != nullptr) {
                char** files = g_physfs_enumerate_files(domain_dir.c_str());
                if (files != nullptr) {
                    for (char** p = files; *p != nullptr; ++p) {
                        const std::string_view fname(*p);
                        if (!ends_with_ci(fname, ".txt")) continue;
                        const std::string fl = to_lower_ascii(fname);
                        const auto it = seen_lower.find(fl);
                        if (it == seen_lower.end()) {
                            std::string vpath = domain_dir + "/" + std::string(fname);
                            if (!is_file_allowed_by_replace_path(vpath.c_str(), cutoff, search_paths)) continue;
                            seen_lower.emplace(fl, candidates.size());
                            candidates.push_back(CandidateFile{std::move(vpath), {}, first_archive_idx, false});
                        } else if (candidates[it->second].mount_index > first_archive_idx && g_physfs_get_real_dir != nullptr) {
                            // Check if the archive actually shadows this lower-priority disk file.
                            const char* rd = g_physfs_get_real_dir(candidates[it->second].vpath.c_str());
                            if (rd != nullptr) {
                                const std::string rd_key = normalize_path_key(rd);
                                if (rd_key != search_paths[candidates[it->second].mount_index].key_lower) {
                                    candidates[it->second].is_from_disk = false;
                                }
                            }
                        }
                    }
                    g_physfs_free_list(files);
                }
            }

            std::sort(candidates.begin(), candidates.end(), [](const CandidateFile& a, const CandidateFile& b) {
                return a.vpath < b.vpath;
            });

            // Parallel direct-disk read + byte substring pre-filter + AST key confirmation!
            struct ScanOutcome {
                std::string bytes;
                std::vector<std::string> confirmed_keys;
            };
            std::vector<ScanOutcome> outcomes(candidates.size());
            std::vector<std::string> needed_vec(needed_keys.begin(), needed_keys.end());
            std::mutex physfs_mtx;

            auto scan_range = [&](std::size_t begin, std::size_t end) {
                std::string buf;
                std::vector<std::string_view> hits;
                hits.reserve(needed_vec.size());

                for (std::size_t i = begin; i < end; ++i) {
                    const CandidateFile& cand = candidates[i];
                    buf.clear();
                    bool ok = false;
                    if (cand.is_from_disk) {
                        ok = read_disk_file(cand.disk_path, buf);
                    } else {
                        std::lock_guard lock(physfs_mtx);
                        ok = read_physfs_file(cand.vpath.c_str(), buf);
                    }
                    if (!ok || buf.empty()) continue;

                    hits.clear();
                    for (const auto& k : needed_vec) {
                        if (buf.find(k) != std::string::npos) {
                            hits.push_back(k);
                        }
                    }
                    if (hits.empty()) continue;

                    Document doc = Document::parse(buf);
                    std::vector<std::string> confirmed;
                    for (const std::string_view k : hits) {
                        if (document_contains_key(doc, dkind, k)) {
                            confirmed.emplace_back(k);
                        }
                    }
                    if (!confirmed.empty()) {
                        outcomes[i].confirmed_keys = std::move(confirmed);
                        outcomes[i].bytes = std::move(buf);
                    }
                }
            };

            const std::size_t hw = std::thread::hardware_concurrency();
            const std::size_t num_threads = (candidates.size() >= 8 && hw > 1)
                                                ? std::min<std::size_t>({hw, 8, candidates.size()})
                                                : 1;
            if (num_threads <= 1) {
                scan_range(0, candidates.size());
            } else {
                std::vector<std::thread> threads;
                threads.reserve(num_threads);
                const std::size_t chunk = (candidates.size() + num_threads - 1) / num_threads;
                for (std::size_t t = 0; t < num_threads; ++t) {
                    const std::size_t b = t * chunk;
                    const std::size_t e = std::min(candidates.size(), b + chunk);
                    if (b < e) threads.emplace_back(scan_range, b, e);
                }
                for (auto& th : threads) th.join();
            }

            // Build key -> vpaths map in deterministic alphabetical file order.
            for (std::size_t i = 0; i < candidates.size(); ++i) {
                if (outcomes[i].confirmed_keys.empty()) continue;
                for (const auto& k : outcomes[i].confirmed_keys) {
                    key_to_vpaths[k].push_back(candidates[i].vpath);
                }
                loaded_file_bytes.emplace(candidates[i].vpath, std::move(outcomes[i].bytes));
            }
        }

        // Assign each directive in this domain to its resolved target file(s).
        for (const std::size_t idx : pf_indices) {
            const PatchFile& pf = patch_files[idx];
            for (const auto& dir : pf.directives) {
                const TargetRouteResult route =
                    resolve_directive_targets(dkind, domain_dir, pf, dir, key_to_vpaths);

                if (route.status == TargetRouteStatus::MissingTargetRequired) {
                    if (is_try_op(dir.op)) {
                        ++unresolved_try_skips;
                        if (verbose) {
                            host.info(
                                "edg-mod-patcher: {}:{}: skipped on_actions directive '{}' (requires explicit [file=...] or @target)",
                                pf.source_path, dir.line, dir.selector);
                        }
                    } else {
                        ++unresolved_warnings;
                        host.warn(
                            "edg-mod-patcher: {}:{}: on_actions directive '{}' requires an explicit target file ([file=<name>.txt], [file=*], or @target); skipped",
                            pf.source_path, dir.line, dir.selector);
                    }
                    continue;
                }

                if (route.status != TargetRouteStatus::Resolved || route.vpaths.empty()) {
                    if (is_try_op(dir.op)) {
                        ++unresolved_try_skips;
                    } else {
                        ++unresolved_warnings;
                        host.warn("edg-mod-patcher: {}:{}: target '{}' not found in domain '{}'",
                                  pf.source_path, dir.line, dir.selector, domain_dir);
                    }
                    continue;
                }

                for (const auto& resolved_vpath : route.vpaths) {
                    bool is_new = route.is_new_file;
                    // Ensure we have original bytes loaded for resolved_vpath.
                    const std::string norm_key = normalize_path_key(resolved_vpath);
                    if (!work_index.contains(norm_key)) {
                        std::string orig;
                        if (!is_new) {
                            const auto cached = loaded_file_bytes.find(resolved_vpath);
                            if (cached != loaded_file_bytes.end()) {
                                orig = std::move(cached->second);
                                loaded_file_bytes.erase(cached);
                            } else if (!read_physfs_file(resolved_vpath.c_str(), orig)) {
                                if (dir.op == PatchOpKind::ReplaceOrCreate) {
                                    is_new = true;
                                } else if (is_try_op(dir.op)) {
                                    ++unresolved_try_skips;
                                    continue;
                                } else {
                                    ++unresolved_warnings;
                                    host.warn("edg-mod-patcher: {}:{}: target file '{}' could not be opened",
                                              pf.source_path, dir.line, resolved_vpath);
                                    continue;
                                }
                            }
                        }
                        get_or_add_work_item(resolved_vpath, std::move(orig), is_new);
                    }

                    auto& item = work_items[work_index[norm_key]];
                    item.ops.push_back(AssignedOp{dkind, &dir, pf.source_path, route.allow_create_on_inject});
                }
            }
        }
    }

    if (work_items.empty()) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        host.info("edg-mod-patcher: scanned {} patch file(s) in {} ms; 0 target files modified ({} try-skipped, {} warnings)",
                  patch_files.size(), ms, unresolved_try_skips, unresolved_warnings + parse_error_count);
        return;
    }

    // ---- Stage 4: Multi-threaded single-pass AST patching + CRC32 ----
    const auto t_patch_start = std::chrono::steady_clock::now();
    std::vector<TargetWorkResult> results(work_items.size());
    auto process_range = [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            TargetWorkItem& item = work_items[i];
            TargetWorkResult& res = results[i];
            res.vpath = item.vpath;

            Document doc = Document::parse(std::move(item.original_bytes));
            for (const auto& aop : item.ops) {
                if (PatchApplier::apply_directive(
                        doc, aop.domain, *aop.directive, aop.patch_source, res.report, aop.allow_create_on_inject)) {
                    res.modified = true;
                }
            }
            if (res.modified) {
                res.patched_bytes = doc.serialize();
                res.crc32 = StoreZipBuilder::compute_crc32(res.patched_bytes);
            }
        }
    };

    const std::size_t hw = std::thread::hardware_concurrency();
    const std::size_t worker_count = (work_items.size() >= 4 && hw > 1)
                                         ? std::min<std::size_t>({hw, 8, work_items.size()})
                                         : 1;
    if (worker_count <= 1) {
        process_range(0, work_items.size());
    } else {
        std::vector<std::thread> threads;
        threads.reserve(worker_count);
        const std::size_t chunk = (work_items.size() + worker_count - 1) / worker_count;
        for (std::size_t t = 0; t < worker_count; ++t) {
            const std::size_t b = t * chunk;
            const std::size_t e = std::min(work_items.size(), b + chunk);
            if (b < e) threads.emplace_back(process_range, b, e);
        }
        for (auto& th : threads) th.join();
    }

    // ---- Stage 5: Assemble in-memory STORE-ZIP, mount at PhysFS index 0, refresh cache ----
    std::vector<StoreZipBuilder::Entry> zip_entries;
    std::size_t total_applied = 0;
    std::size_t total_try_skipped = unresolved_try_skips;
    std::size_t total_warnings = unresolved_warnings + parse_error_count;

    for (auto& res : results) {
        total_applied += res.report.applied_ops;
        total_try_skipped += res.report.skipped_try_ops;
        total_warnings += res.report.warnings;
        for (const auto& entry : res.report.logs) {
            if (entry.is_warning) {
                host.warn("edg-mod-patcher: {}", entry.message);
            } else if (verbose) {
                host.info("edg-mod-patcher: {}", entry.message);
            }
        }
        if (!res.modified) continue;

        if (verbose) {
            host.info("edg-mod-patcher: patched '{}' ({} bytes, {} ops)",
                      res.vpath, res.patched_bytes.size(), res.report.applied_ops);
        }

        if (dump_patched && !g_data_dir.empty()) {
            std::error_code ec;
            const std::filesystem::path dst = g_data_dir / L"mod_patcher" / L"dump" / path_from_utf8(res.vpath);
            std::filesystem::create_directories(dst.parent_path(), ec);
            std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                ofs.write(res.patched_bytes.data(), static_cast<std::streamsize>(res.patched_bytes.size()));
            }
        }

        zip_entries.push_back(StoreZipBuilder::Entry{
            std::move(res.vpath),
            std::move(res.patched_bytes),
            res.crc32,
        });
    }

    if (zip_entries.empty()) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        host.info("edg-mod-patcher: finished in {} ms; 0 files modified ({} try-skipped, {} warnings)",
                  ms, total_try_skipped, total_warnings);
        return;
    }

    const auto t_mount_start = std::chrono::steady_clock::now();
    const std::size_t patched_file_count = zip_entries.size();
    g_mounted_zip = StoreZipBuilder::build(std::move(zip_entries));

    if (g_physfs_mount_memory == nullptr) {
        host.error("edg-mod-patcher: PHYSFS_mountMemory symbol is null");
        return;
    }

    // Mount at the FRONT of PhysFS search path (append_to_path = 0) so our
    // patched virtual files override vanilla and all mods cleanly.
    // Verified 6-arg PhysFS 3.x ABI at 0x19F7E10: (buf, len, del, newDir, mountPoint, appendToPath).
    const std::int32_t ok = g_physfs_mount_memory(
        g_mounted_zip.data(),
        static_cast<std::uint64_t>(g_mounted_zip.size()),
        nullptr,
        kVirtualMountName,
        nullptr,
        0);

    if (ok == 0) {
        const char* err = (g_physfs_get_last_error != nullptr) ? g_physfs_get_last_error() : "unknown";
        host.error("edg-mod-patcher: PHYSFS_mountMemory failed: {}", err ? err : "unknown");
        return;
    }

    refresh_eu4_search_path_cache();

    const auto t_end = std::chrono::steady_clock::now();
    const auto ms_total = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t0).count();
    const auto ms_scan = std::chrono::duration_cast<std::chrono::milliseconds>(t_patch_start - t_scan_start).count();
    const auto ms_patch = std::chrono::duration_cast<std::chrono::milliseconds>(t_mount_start - t_patch_start).count();
    const auto ms_mount = std::chrono::duration_cast<std::chrono::milliseconds>(t_end - t_mount_start).count();
    host.info("edg-mod-patcher: mounted {} patched file(s) ({} KB STORE-ZIP) in {} ms (scan={} ms, patch={} ms, mount={} ms) | {} patch file(s), {} ops applied, {} try-skipped, {} guard-skipped, {} warnings",
              patched_file_count,
              (g_mounted_zip.size() + 1023) / 1024,
              ms_total,
              ms_scan,
              ms_patch,
              ms_mount,
              patch_files.size(),
              total_applied,
              total_try_skipped,
              skipped_guard_files,
              total_warnings);
}

void detour_init_vfs_and_mods(void* dlc_mgr, void* user_dir_arg, std::uint8_t flag) noexcept {
    // 1. Let EU4 finish mounting vanilla, eu4.pdx, all DLCs, all Mods, replace_path, and userdir.
    g_hook_init_vfs.next(dlc_mgr, user_dir_arg, flag);

    // 2. Run our patch pipeline and prepend the in-memory STORE-ZIP before checksum & DB load.
    try {
        run_patch_pipeline();
    } catch (const std::exception& e) {
        anvil::Host{}.error("edg-mod-patcher: unhandled exception in patch pipeline: {}", e.what());
    } catch (...) {
        anvil::Host{}.error("edg-mod-patcher: unknown exception in patch pipeline");
    }
}

}  // namespace

namespace edg::mod_patcher {

bool init(edg::core::ModuleContext& ctx) {
    auto mod = ctx.open_module("edg_mod_patcher");
    if (!mod) return false;

    anvil::Host& host = *mod;
    g_data_dir = host.data_dir();

    // Resolve EU4's cached PHYSFS_getSearchPath() global pointer (0x2357B38).
    g_search_path_cache = host.data(sym::cache);

    // Resolve native PhysFS exports.
    g_physfs_mount_memory = host.function(sym::physfs_mount_memory);
    g_physfs_unmount = host.function(sym::physfs_unmount);
    g_physfs_open_read = host.function(sym::physfs_open_read);
    g_physfs_file_length = host.function(sym::physfs_file_length);
    g_physfs_read_bytes = host.function(sym::physfs_read_bytes);
    g_physfs_close = host.function(sym::physfs_close);
    g_physfs_enumerate_files = host.function(sym::physfs_enumerate_files);
    g_physfs_free_list = host.function(sym::physfs_free_list);
    g_physfs_get_search_path = host.function(sym::physfs_get_search_path);
    g_physfs_get_write_dir = host.function(sym::physfs_get_write_dir);
    g_physfs_get_real_dir = host.function(sym::physfs_get_real_dir);
    g_physfs_get_last_error = host.function(sym::physfs_get_last_error);

    // Install the single bootstrap hook on the module handle.
    host.hook(g_hook_init_vfs, sym::init_vfs_and_mods, &detour_init_vfs_and_mods);
    host.info("edg-expand-core [edg_mod_patcher]: initialized (patch_dir='{}', dump_patched={})",
              cfg::mod_patcher_dir.get(), cfg::mod_patcher_dump_patched.get() ? "true" : "false");
    return true;
}

}  // namespace edg::mod_patcher
