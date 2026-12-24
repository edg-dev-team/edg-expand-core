#include "modules/edg_special_units/definitions.hpp"

#include "modules/edg_special_units/state.hpp"

#include <ShlObj.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>

#pragma comment(lib, "Shell32.lib")
#pragma comment(lib, "Ole32.lib")

namespace edg::special_units::detail {

// ---- definition parser (multi-unit, branches = { ... }, merge-by-id) ----
void push_unique(std::vector<std::string>& vec, const std::string& item) {
    if (item.empty()) return;
    if (std::find(vec.begin(), vec.end(), item) == vec.end()) vec.push_back(item);
}

void merge_unit_block(std::vector<UnitDefinition>& units, const ParsedUnitBlock& blk, const std::string& source) {
    if (!blk.has_any_field()) return;
    UnitDefinition* target = nullptr;
    for (UnitDefinition& u : units) {
        if (u.id == blk.id) {
            target = &u;
            break;
        }
    }
    if (target == nullptr) {
        units.push_back(UnitDefinition{});
        target = &units.back();
        target->id = blk.id;
    }
    if (blk.has_unit_types) target->unit_types = blk.unit_types;
    if (blk.has_branches) {
        target->branches = blk.branches;
        target->branches_mask = 0;
        for (const std::string& b : target->branches) {
            const std::int32_t bid = branch_id(b);
            if (bid >= 0 && bid < 7) target->branches_mask |= (1u << static_cast<std::uint32_t>(bid));
        }
    }
    if (blk.has_static_modifier) target->static_modifier = blk.static_modifier;
    if (blk.has_modifier_flag) target->modifier_flag = blk.modifier_flag;
    if (blk.has_band) {
        target->band = blk.band;
        target->band_id = category_id(target->band);
    }
    if (blk.has_army_band_gfx) target->army_band_gfx = blk.army_band_gfx;
    if (blk.has_reorg_band_gfx) target->reorg_band_gfx = blk.reorg_band_gfx;
    if (blk.has_title_key) target->title_key = blk.title_key;
    if (blk.has_macro_name_key) target->macro_name_key = blk.macro_name_key;
    if (blk.has_affects_only_key) target->affects_only_key = blk.affects_only_key;
    if (blk.has_unlock_modifier) target->unlock_modifier = blk.unlock_modifier;
    if (blk.has_allow_country_modifier) target->allow_country_modifier = blk.allow_country_modifier;
    if (blk.has_allow_province_modifier) target->allow_province_modifier = blk.allow_province_modifier;
    if (blk.has_capacity_modifier) target->capacity_modifier = blk.capacity_modifier;
    if (blk.has_force_limit_fraction_modifier) target->force_limit_fraction_modifier = blk.force_limit_fraction_modifier;
    if (blk.has_macro_recruit) target->macro_recruit = blk.macro_recruit;
    if (blk.has_recruit_zero_ducats) target->recruit_zero_ducats = blk.recruit_zero_ducats;
    if (blk.has_recruit_costs) target->recruit_costs = blk.recruit_costs;
    target->source = source;
}

// Parses one or more top-level named unit blocks (`id = { ... }` or `id { ... }`).
// Supports:
//   branches = { infantry cavalry ... }  (or `branch = infantry`)
//   unit_types = { type1 type2 ... }     (optional custom model list)
//   static_modifier, modifier_flag, band, title_key, affects_only_key, unlock_modifier
bool parse_definitions_text(const std::string& text, const std::string& source, std::vector<UnitDefinition>& out) {
    const std::size_t n = text.size();
    std::size_t i = n >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
                            static_cast<unsigned char>(text[2]) == 0xBF
                        ? 3
                        : 0;
    const auto is_space = [](char c) { return static_cast<unsigned char>(c) <= ' '; };
    const auto skip = [&] {
        while (i < n) {
            if (text[i] == '#') {
                while (i < n && text[i] != '\n') ++i;
            } else if (is_space(text[i])) {
                ++i;
            } else {
                break;
            }
        }
    };
    const auto next_token = [&](std::string& t) -> bool {
        t.clear();
        skip();
        if (i >= n) return false;
        const char c = text[i];
        if (c == '=' || c == '{' || c == '}') {
            t.assign(1, c);
            ++i;
            return true;
        }
        if (c == '"') {
            ++i;
            while (i < n && text[i] != '"') t.push_back(text[i++]);
            if (i < n) ++i;
            return true;
        }
        while (i < n) {
            const char k = text[i];
            if (is_space(k) || k == '=' || k == '{' || k == '}' || k == '#' || k == '"') break;
            t.push_back(k);
            ++i;
        }
        return !t.empty();
    };
    const auto skip_block = [&] {
        std::string tmp;
        int nested = 1;
        while (nested > 0 && next_token(tmp)) {
            if (tmp == "{") ++nested;
            else if (tmp == "}") --nested;
        }
    };
    const auto read_string_list = [&](std::vector<std::string>& dest) {
        std::string item;
        while (next_token(item)) {
            if (item == "}") break;
            if (item == "{") {
                skip_block();
                continue;
            }
            if (item == "=") continue;
            push_unique(dest, item);
        }
    };
    const auto read_recruit_costs_block = [&](std::vector<RecruitCostEntry>& dest) {
        dest.clear();
        std::string ck, cop, cval;
        while (next_token(ck)) {
            if (ck == "}") break;
            if (!next_token(cop)) break;
            if (cop == "{") {
                skip_block();
                continue;
            }
            if (cop != "=") continue;
            if (!next_token(cval)) break;
            if (cval == "{") {
                skip_block();
                continue;
            }
            RecruitResourceKind kind{};
            std::string canonical;
            std::int32_t milli = 0;
            if (parse_recruit_cost_key(ck, kind, canonical) && parse_positive_milli(cval, milli)) {
                bool replaced = false;
                for (RecruitCostEntry& e : dest) {
                    if (e.kind == kind && e.key == canonical) {
                        e.amount_milli = milli;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) dest.push_back(RecruitCostEntry{kind, std::move(canonical), milli});
            }
        }
    };

    int merged_blocks = 0;
    std::string tok, second, value;
    while (next_token(tok)) {
        if (tok == "}" || tok == "{" || tok == "=") continue;
        if (!next_token(second)) break;

        bool opens_block = false;
        if (second == "{") {
            opens_block = true;
        } else if (second == "=") {
            if (!next_token(value)) break;
            if (value == "{") opens_block = true;
        }
        if (!opens_block) continue;

        ParsedUnitBlock blk;
        blk.id = tok;
        std::string key, op, val;
        while (next_token(key)) {
            if (key == "}") break;
            if (!next_token(op)) break;

            if (op == "{") {
                if (key == "unit_types") {
                    blk.has_unit_types = true;
                    read_string_list(blk.unit_types);
                } else if (key == "branches") {
                    blk.has_branches = true;
                    read_string_list(blk.branches);
                } else if (key == "recruit_costs") {
                    blk.has_recruit_costs = true;
                    read_recruit_costs_block(blk.recruit_costs);
                } else {
                    skip_block();
                }
                continue;
            }
            if (op != "=") continue;
            if (!next_token(val)) break;

            if (val == "{") {
                if (key == "unit_types") {
                    blk.has_unit_types = true;
                    read_string_list(blk.unit_types);
                } else if (key == "branches") {
                    blk.has_branches = true;
                    read_string_list(blk.branches);
                } else if (key == "recruit_costs") {
                    blk.has_recruit_costs = true;
                    read_recruit_costs_block(blk.recruit_costs);
                } else {
                    skip_block();
                }
                continue;
            }

            if (key == "unit_type") {
                blk.has_unit_types = true;
                push_unique(blk.unit_types, val);
            } else if (key == "branch") {
                blk.has_branches = true;
                push_unique(blk.branches, val);
            } else if (key == "static_modifier") {
                blk.has_static_modifier = true;
                blk.static_modifier = val;
            } else if (key == "modifier_flag") {
                blk.has_modifier_flag = true;
                blk.modifier_flag = val;
            } else if (key == "band") {
                blk.has_band = true;
                blk.band = val;
            } else if (key == "army_band_gfx") {
                blk.has_army_band_gfx = true;
                blk.army_band_gfx = val;
            } else if (key == "reorg_band_gfx") {
                blk.has_reorg_band_gfx = true;
                blk.reorg_band_gfx = val;
            } else if (key == "title_key") {
                blk.has_title_key = true;
                blk.title_key = val;
            } else if (key == "macro_name_key") {
                blk.has_macro_name_key = true;
                blk.macro_name_key = val;
            } else if (key == "affects_only_key") {
                blk.has_affects_only_key = true;
                blk.affects_only_key = val;
            } else if (key == "unlock_modifier") {
                blk.has_unlock_modifier = true;
                blk.unlock_modifier = val;
            } else if (key == "allow_country_modifier") {
                blk.has_allow_country_modifier = true;
                blk.allow_country_modifier = val;
            } else if (key == "allow_province_modifier") {
                blk.has_allow_province_modifier = true;
                blk.allow_province_modifier = val;
            } else if (key == "capacity_modifier") {
                blk.has_capacity_modifier = true;
                blk.capacity_modifier = val;
            } else if (key == "force_limit_fraction_modifier") {
                blk.has_force_limit_fraction_modifier = true;
                blk.force_limit_fraction_modifier = val;
            } else if (key == "macro_recruit") {
                blk.has_macro_recruit = true;
                blk.macro_recruit = parse_bool_yes(val);
            } else if (key == "recruit_zero_ducats") {
                blk.has_recruit_zero_ducats = true;
                blk.recruit_zero_ducats = parse_bool_yes(val);
            } else if (key == "recruit_military_power") {
                std::int32_t milli = 0;
                if (parse_positive_milli(val, milli)) {
                    blk.has_recruit_costs = true;
                    bool replaced = false;
                    for (RecruitCostEntry& e : blk.recruit_costs) {
                        if (e.kind == RecruitResourceKind::MilPower) {
                            e.amount_milli = milli;
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) blk.recruit_costs.push_back(RecruitCostEntry{RecruitResourceKind::MilPower, "mil_power", milli});
                }
            }
        }

        if (blk.has_any_field()) {
            merge_unit_block(out, blk, source);
            ++merged_blocks;
        }
    }
    return merged_blocks > 0;
}

// ---- file system helpers (VFS with guaranteed close + disk fallback) ----
bool open_game_file_safe(const char* path, void** out_file, std::int64_t* out_len) noexcept {
    *out_file = nullptr;
    *out_len = 0;
    if (g_file_open == nullptr || g_file_length == nullptr || g_file_read == nullptr || g_file_close == nullptr) return false;
    __try {
        void* file = g_file_open(path);
        if (file == nullptr) return false;
        const std::int64_t len = g_file_length(file);
        if (len <= 0 || len >= static_cast<std::int64_t>(kMaxDefinitionFileBytes)) {
            g_file_close(file);
            return false;
        }
        *out_file = file;
        *out_len = len;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (*out_file != nullptr) {
            __try {
                g_file_close(*out_file);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            *out_file = nullptr;
        }
        *out_len = 0;
        return false;
    }
}

void close_game_file_safe(void* file) noexcept {
    if (file == nullptr || g_file_close == nullptr) return;
    __try {
        g_file_close(file);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool read_and_close_game_file_safe(void* file, void* buffer, std::uint64_t length) noexcept {
    bool ok = false;
    __try {
        __try {
            ok = g_file_read(file, buffer, length) == static_cast<std::int64_t>(length);
        } __finally {
            g_file_close(file);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

bool read_game_file(const char* path, std::string& out) {
    out.clear();
    void* file = nullptr;
    std::int64_t length = 0;
    if (!open_game_file_safe(path, &file, &length)) return false;
    try {
        out.resize(static_cast<std::size_t>(length));
    } catch (...) {
        close_game_file_safe(file);
        out.clear();
        return false;
    }
    const bool ok = read_and_close_game_file_safe(file, out.data(), static_cast<std::uint64_t>(length));
    if (!ok) out.clear();
    return ok;
}

bool read_disk_file(const std::filesystem::path& path, std::string& out) {
    out.clear();
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0 || sz >= kMaxDefinitionFileBytes) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.read(out.data(), static_cast<std::streamsize>(sz));
    if (!in || static_cast<std::size_t>(in.gcount()) != static_cast<std::size_t>(sz)) {
        out.clear();
        return false;
    }
    return true;
}

// ---- userdir, dlc_load.json, and .mod scanning ----
void append_utf8_codepoint(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool parse_json_string(const std::string& s, std::size_t& i, std::string& out) {
    out.clear();
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= s.size()) return false;
            const char e = s[i++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (i + 4 > s.size()) return false;
                std::uint32_t cp = 0;
                for (int k = 0; k < 4; ++k) {
                    const char h = s[i++];
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= static_cast<std::uint32_t>(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= static_cast<std::uint32_t>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= static_cast<std::uint32_t>(h - 'A' + 10);
                    else return false;
                }
                append_utf8_codepoint(out, cp);
                break;
            }
            default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

std::vector<std::string> extract_enabled_mods(const std::string& json) {
    std::vector<std::string> mods;
    const std::size_t n = json.size();
    std::size_t i = n >= 3 && static_cast<unsigned char>(json[0]) == 0xEF && static_cast<unsigned char>(json[1]) == 0xBB &&
                            static_cast<unsigned char>(json[2]) == 0xBF
                        ? 3
                        : 0;
    const auto skip_ws = [&] {
        while (i < n && static_cast<unsigned char>(json[i]) <= ' ') ++i;
    };

    std::string str;
    while (i < n) {
        skip_ws();
        if (i >= n) break;
        if (json[i] == '"') {
            if (!parse_json_string(json, i, str)) break;
            if (str == "enabled_mods") {
                skip_ws();
                if (i < n && json[i] == ':') {
                    ++i;
                    skip_ws();
                    if (i < n && json[i] == '[') {
                        ++i;
                        while (i < n) {
                            skip_ws();
                            if (i >= n || json[i] == ']') break;
                            if (json[i] == ',') {
                                ++i;
                                continue;
                            }
                            if (json[i] == '"') {
                                std::string mod_entry;
                                if (!parse_json_string(json, i, mod_entry)) break;
                                if (!mod_entry.empty()) mods.push_back(std::move(mod_entry));
                            } else {
                                ++i;
                            }
                        }
                        break;
                    }
                }
            }
        } else {
            ++i;
        }
    }
    return mods;
}

std::string parse_mod_descriptor_path(const std::string& text) {
    const std::size_t n = text.size();
    std::size_t i = n >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
                            static_cast<unsigned char>(text[2]) == 0xBF
                        ? 3
                        : 0;
    const auto is_space = [](char c) { return static_cast<unsigned char>(c) <= ' '; };
    const auto skip = [&] {
        while (i < n) {
            if (text[i] == '#') {
                while (i < n && text[i] != '\n') ++i;
            } else if (is_space(text[i])) {
                ++i;
            } else {
                break;
            }
        }
    };
    const auto next_tok = [&](std::string& t) -> bool {
        t.clear();
        skip();
        if (i >= n) return false;
        const char c = text[i];
        if (c == '=' || c == '{' || c == '}') {
            t.assign(1, c);
            ++i;
            return true;
        }
        if (c == '"') {
            ++i;
            while (i < n && text[i] != '"') t.push_back(text[i++]);
            if (i < n) ++i;
            return true;
        }
        while (i < n) {
            const char k = text[i];
            if (is_space(k) || k == '=' || k == '{' || k == '}' || k == '#' || k == '"') break;
            t.push_back(k);
            ++i;
        }
        return !t.empty();
    };

    int depth = 0;
    std::string tok, eq, val;
    while (next_tok(tok)) {
        if (tok == "{") {
            ++depth;
            continue;
        }
        if (tok == "}") {
            if (depth > 0) --depth;
            continue;
        }
        if (depth != 0) continue;
        if (iequals_ascii(tok, "path")) {
            if (next_tok(eq) && eq == "=" && next_tok(val)) return val;
        }
    }
    return {};
}

std::filesystem::path resolve_user_dir() {
    try {
        const auto* game = anvil::Host{}.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
        if (game != nullptr && ANVIL_GAME_HAS(game, user_dir) && game->user_dir != nullptr) {
            const wchar_t* ud = game->user_dir();
            if (ud != nullptr && ud[0] != L'\0') return std::filesystem::path(ud);
        }
    } catch (...) {
    }

    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        std::filesystem::path found;
        for (int i = 1; i < argc; ++i) {
            const std::wstring_view arg(argv[i]);
            if (arg.size() > 9 && _wcsnicmp(argv[i], L"-userdir=", 9) == 0) {
                found = std::filesystem::path(arg.substr(9));
                break;
            }
            if (_wcsicmp(argv[i], L"-userdir") == 0 && i + 1 < argc) {
                found = std::filesystem::path(argv[i + 1]);
                break;
            }
        }
        LocalFree(argv);
        if (!found.empty()) return found;
    }

    std::wstring exe_buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, exe_buf.data(), static_cast<DWORD>(exe_buf.size()));
        if (len == 0) {
            exe_buf.clear();
            break;
        }
        if (len < exe_buf.size() - 1) {
            exe_buf.resize(len);
            break;
        }
        if (exe_buf.size() >= 32768) {
            exe_buf.clear();
            break;
        }
        exe_buf.resize(exe_buf.size() * 2);
    }
    if (!exe_buf.empty()) {
        const std::filesystem::path userdir_txt = std::filesystem::path(exe_buf).parent_path() / L"userdir.txt";
        std::string txt;
        if (read_disk_file(userdir_txt, txt)) {
            std::size_t start = txt.size() >= 3 && static_cast<unsigned char>(txt[0]) == 0xEF &&
                                        static_cast<unsigned char>(txt[1]) == 0xBB && static_cast<unsigned char>(txt[2]) == 0xBF
                                    ? 3
                                    : 0;
            while (start < txt.size()) {
                std::size_t nl = txt.find('\n', start);
                if (nl == std::string::npos) nl = txt.size();
                const std::string line = trim_ascii(std::string_view(txt).substr(start, nl - start));
                if (!line.empty()) return path_from_utf8(line);
                start = nl + 1;
            }
        }
    }

    PWSTR doc_path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &doc_path)) && doc_path != nullptr) {
        std::filesystem::path found = std::filesystem::path(doc_path) / L"Paradox Interactive" / L"Europa Universalis IV";
        CoTaskMemFree(doc_path);
        return found;
    }
    return {};
}

struct DiscoveredFile {
    std::string rel_path;
    std::filesystem::path disk_path;
};

void load_definitions() noexcept {
    try {
        const std::string norm_dir = normalize_rel_dir(g_definition_dir);
        if (norm_dir.empty()) {
            anvil::Host{}.info("edg-special-units: definition_dir is empty; scanning is disabled");
            return;
        }

        const std::filesystem::path user_dir = resolve_user_dir();
        if (user_dir.empty()) {
            anvil::Host{}.warn("edg-special-units: could not resolve EU4 user directory; no definitions loaded");
            return;
        }

        std::string dlc_json;
        const std::filesystem::path dlc_load_path = user_dir / L"dlc_load.json";
        if (!read_disk_file(dlc_load_path, dlc_json)) {
            anvil::Host{}.warn("edg-special-units: could not read \"{}\"; no definitions loaded", utf8_from_path(dlc_load_path));
            return;
        }

        const std::vector<std::string> enabled_mods = extract_enabled_mods(dlc_json);
        const std::filesystem::path rel_dir_path = path_from_utf8(norm_dir);
        std::map<std::string, DiscoveredFile> files;

        for (const std::string& mod_rel : enabled_mods) {
            std::filesystem::path mod_desc_path = path_from_utf8(mod_rel);
            if (mod_desc_path.is_relative()) mod_desc_path = user_dir / mod_desc_path;

            std::string mod_desc_text;
            if (!read_disk_file(mod_desc_path, mod_desc_text)) continue;

            const std::string mod_path_str = parse_mod_descriptor_path(mod_desc_text);
            if (mod_path_str.empty()) continue;

            std::filesystem::path mod_root = path_from_utf8(mod_path_str);
            if (mod_root.is_relative()) mod_root = user_dir / mod_root;

            const std::filesystem::path scan_dir = mod_root / rel_dir_path;
            std::error_code ec;
            if (!std::filesystem::is_directory(scan_dir, ec) || ec) continue;

            for (const auto& entry : std::filesystem::directory_iterator(scan_dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (ec) break;
                if (!entry.is_regular_file(ec) || ec) continue;
                const std::string ext = utf8_from_path(entry.path().extension());
                if (!iequals_ascii(ext, ".txt")) continue;
                const std::string filename = utf8_from_path(entry.path().filename());
                const std::string rel_path = norm_dir + "/" + filename;
                files[ascii_lower(rel_path)] = DiscoveredFile{rel_path, entry.path()};
            }
        }

        if (files.empty()) {
            anvil::Host{}.info("edg-special-units: no *.txt files found in \"{}\" across {} enabled mod(s)", norm_dir, enabled_mods.size());
            return;
        }

        std::vector<UnitDefinition> parsed;
        for (const auto& [lower_key, file] : files) {
            (void)lower_key;
            std::string text;
            const bool from_vfs = read_game_file(file.rel_path.c_str(), text);
            if (!from_vfs && !read_disk_file(file.disk_path, text)) {
                anvil::Host{}.warn("edg-special-units: could not read definition file \"{}\"", file.rel_path);
                continue;
            }
            const bool any = parse_definitions_text(text, file.rel_path, parsed);
            anvil::Host{}.info("edg-special-units: scanned \"{}\" ({} bytes, via {}): {}", file.rel_path, text.size(), from_vfs ? "VFS" : "disk",
                               any ? "parsed" : "no unit blocks");
        }

        std::vector<UnitDefinition> valid;
        for (UnitDefinition& u : parsed) {
            if (u.id.empty() || category_id(u.id) >= 0) {
                anvil::Host{}.warn("edg-special-units: unit id \"{}\" conflicts with a vanilla category or is empty; ignored", u.id);
                continue;
            }
            for (const std::string& b : u.branches) {
                if (branch_id(b) < 0) {
                    anvil::Host{}.warn("edg-special-units: unit \"{}\" has unknown branch \"{}\"", u.id, b);
                }
            }
            if (u.branches_mask == 0 && u.unit_types.empty()) {
                anvil::Host{}.warn("edg-special-units: unit \"{}\" (from \"{}\") declares neither valid branches nor unit_types; ignored", u.id,
                                   u.source);
                continue;
            }
            if (u.band.empty() && u.has_custom_band_gfx()) {
                u.band = "revolutionary_guard";
                u.band_id = category_id(u.band);
            } else if (!u.band.empty() && u.band_id < 0) {
                anvil::Host{}.warn("edg-special-units: unit \"{}\" has unknown band \"{}\"; no band will be shown", u.id, u.band);
            }
            valid.push_back(std::move(u));
        }

        g_units = std::move(valid);
        g_used_bands_mask = 0;
        g_max_flag_len = 0;
        g_id_to_unit.clear();
        g_type_name_to_unit.clear();
        g_flag_name_to_unit.clear();
        g_unit_static_defs = std::make_unique<std::atomic<std::uintptr_t>[]>(g_units.size());

        for (std::size_t idx = 0; idx < g_units.size(); ++idx) {
            g_unit_static_defs[idx].store(0, std::memory_order_relaxed);
            const UnitDefinition& u = g_units[idx];
            g_id_to_unit[u.id] = idx;
            if (u.band_id >= 0 && u.band_id < 23) g_used_bands_mask |= (1u << static_cast<std::uint32_t>(u.band_id));

            for (const std::string& ut : u.unit_types) {
                auto [it, inserted] = g_type_name_to_unit.emplace(ut, idx);
                if (!inserted && it->second != idx) {
                    anvil::Host{}.warn("edg-special-units: unit_type \"{}\" claimed by both \"{}\" and \"{}\"; keeping \"{}\"", ut,
                                       g_units[it->second].id, u.id, g_units[it->second].id);
                }
            }

            if (!u.modifier_flag.empty()) {
                if (u.modifier_flag.size() >= kMaxFlagKeyBytes) {
                    anvil::Host{}.warn("edg-special-units: unit \"{}\" modifier_flag \"{}\" exceeds {} bytes and is ignored", u.id,
                                       u.modifier_flag, kMaxFlagKeyBytes - 1);
                } else {
                    auto [it, inserted] = g_flag_name_to_unit.emplace(u.modifier_flag, idx);
                    if (!inserted && it->second != idx) {
                        anvil::Host{}.warn("edg-special-units: modifier_flag \"{}\" claimed by both \"{}\" and \"{}\"; keeping \"{}\"",
                                           u.modifier_flag, g_units[it->second].id, u.id, g_units[it->second].id);
                    } else {
                        g_max_flag_len = std::max(g_max_flag_len, u.modifier_flag.size());
                    }
                }
            }

            anvil::Host{}.info(
                "edg-special-units: loaded unit \"{}\" (branches_mask=0x{:x}, {} unit_type(s), static_modifier \"{}\", modifier_flag \"{}\", band \"{}\" ({}), army_gfx \"{}\", reorg_gfx \"{}\", cap_mod \"{}\", fl_frac_mod \"{}\", allow_c \"{}\", allow_p \"{}\", from \"{}\")",
                u.id, u.branches_mask, u.unit_types.size(), u.static_modifier, u.modifier_flag, u.band, u.band_id, u.army_band_gfx,
                u.reorg_band_gfx, u.capacity_modifier, u.force_limit_fraction_modifier, u.allow_country_modifier, u.allow_province_modifier,
                u.source);
        }
        anvil::Host{}.info("edg-special-units: total loaded special unit(s): {}", g_units.size());
    } catch (...) {
        // Nothing may unwind into the game.
    }
}

void ensure_definitions() noexcept {
    if (!g_defs_ready.load(std::memory_order_acquire)) {
        try {
            std::call_once(g_defs_once, load_definitions);
        } catch (...) {
        }
        g_defs_ready.store(true, std::memory_order_release);
    }
}

}  // namespace edg::special_units::detail
