#include "modules/edg_macro_actions/imgui_backend.hpp"
#include "modules/edg_macro_actions/shared_state.hpp"
#include "core/eu4dll_codec.hpp"
#include "core/ui_i18n.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace edg::macro_actions::detail {
namespace {

struct LocalUiState {
    std::string active_page_id;
    edg_macro::TableFilterState filter;
    edg_macro::TableSortState sort;
    std::unordered_set<std::int32_t> checked_provinces;
    bool sort_initialized = false;

    // Debounced hover tooltip request tracking
    std::string last_tip_page;
    std::string last_tip_action;
    std::string last_tip_tier;
    std::int32_t last_tip_prov = 0;

    // Pending batch confirmation when targeting large unfiltered set? Keep one-click smooth
    // with clear count badge on the button itself.
    bool default_pos_applied = false;
};

LocalUiState g_ui;

ImVec4 rgb_to_vec4(std::uint32_t rgb, float alpha = 1.0f) noexcept {
    const float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
    return ImVec4(r, g, b, alpha);
}

ImVec4 scale_color(ImVec4 c, float factor) noexcept {
    return ImVec4(std::clamp(c.x * factor, 0.0f, 1.0f),
                  std::clamp(c.y * factor, 0.0f, 1.0f),
                  std::clamp(c.z * factor, 0.0f, 1.0f),
                  c.w);
}

// Draws a single frame of an EU4 GFX sprite inline at `target_h` (preserving frame aspect ratio).
bool draw_ui_icon_inline(std::string_view sprite_name, float target_h, int frame = 0,
                         ImVec4 tint = ImVec4(1.0f, 1.0f, 1.0f, 1.0f)) {
    if (sprite_name.empty()) return false;
    const UiIconTexture ico = resolve_ui_icon_texture(sprite_name);
    if (!ico.ready || ico.tex_id == 0 || ico.width <= 0 || ico.height <= 0) return false;

    const int frames = std::max(1, ico.num_frames);
    const int f = std::clamp(frame, 0, frames - 1);
    const float u0 = static_cast<float>(f) / static_cast<float>(frames);
    const float u1 = static_cast<float>(f + 1) / static_cast<float>(frames);
    const float frame_w = static_cast<float>(ico.width) / static_cast<float>(frames);
    const float draw_h = std::max(8.0f, std::round(target_h));
    const float draw_w = std::max(8.0f, std::round(draw_h * (frame_w / static_cast<float>(ico.height))));

    ImGui::ImageWithBg(static_cast<ImTextureID>(ico.tex_id), ImVec2(draw_w, draw_h),
                       ImVec2(u0, 0.0f), ImVec2(u1, 1.0f), ImVec4(0.0f, 0.0f, 0.0f, 0.0f), tint);
    return true;
}

void draw_colored_text_wrapped(const std::string& text, bool zh) {
    if (text.empty()) return;
    const auto tokens = edg::core::parse_eu4_rich_text(text);
    const float line_h = ImGui::GetTextLineHeight();
    // Split tokens line-by-line so ImGui::SameLine(0, 0) renders inline colors and native icons cleanly.
    bool line_started = false;
    for (const auto& tok : tokens) {
        if (tok.is_icon) {
            const UiIconTexture ico = resolve_ui_icon_texture(tok.text);
            if (ico.ready && ico.tex_id != 0 && ico.width > 0 && ico.height > 0) {
                if (line_started) ImGui::SameLine(0.0f, 2.0f);
                const float frames = static_cast<float>(std::max(1, ico.num_frames));
                const float frame_w = static_cast<float>(ico.width) / frames;
                const float draw_h = std::max(10.0f, std::round(line_h));
                const float draw_w = std::max(8.0f, std::round(draw_h * (frame_w / static_cast<float>(ico.height))));
                ImGui::Image(static_cast<ImTextureID>(ico.tex_id), ImVec2(draw_w, draw_h),
                             ImVec2(0.0f, 0.0f), ImVec2(1.0f / frames, 1.0f));
                line_started = true;
            } else {
                std::uint32_t fb_rgb = edg::core::kDefaultTextRgb;
                bool has_col = false;
                const std::string label = edg::core::fallback_eu4_icon_label(tok.text, zh, fb_rgb, has_col);
                if (!label.empty()) {
                    if (line_started) ImGui::SameLine(0.0f, 1.0f);
                    const ImVec4 col = has_col ? rgb_to_vec4(fb_rgb)
                                               : (tok.is_default ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
                                                                 : rgb_to_vec4(tok.rgb));
                    ImGui::TextColored(col, "%s", label.c_str());
                    line_started = true;
                }
            }
            continue;
        }

        std::size_t pos = 0;
        while (pos < tok.text.size()) {
            const std::size_t nl = tok.text.find('\n', pos);
            const std::size_t end = (nl == std::string::npos) ? tok.text.size() : nl;
            const std::string_view part(tok.text.data() + pos, end - pos);
            if (!part.empty()) {
                if (line_started) ImGui::SameLine(0.0f, 0.0f);
                const ImVec4 col = tok.is_default ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : rgb_to_vec4(tok.rgb);
                ImGui::TextColored(col, "%.*s", static_cast<int>(part.size()), part.data());
                line_started = true;
            }
            if (nl != std::string::npos) {
                if (!line_started) ImGui::Spacing();
                line_started = false;
                pos = nl + 1;
            } else {
                break;
            }
        }
    }
}

void render_action_tooltip(const RenderSnapshot& snap, const UiPageMeta& page, const UiActionMeta& act,
                           std::int32_t province_id, edg_macro::ActionAvailability avail) {
    SharedState& s = shared();
    if (g_ui.last_tip_page != page.id || g_ui.last_tip_action != act.id ||
        g_ui.last_tip_tier != snap.selected_tier_id || g_ui.last_tip_prov != province_id) {
        g_ui.last_tip_page = page.id;
        g_ui.last_tip_action = act.id;
        g_ui.last_tip_tier = snap.selected_tier_id;
        g_ui.last_tip_prov = province_id;
        s.push_intent(UiIntent{UiIntentKind::RequestTooltip, page.id, act.id, snap.selected_tier_id, province_id, {}});
    }

    const UiTooltipData tip = s.load_tooltip();
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);

    const bool matched = tip.ready && tip.page_id == page.id && tip.action_id == act.id &&
                         tip.tier_id == snap.selected_tier_id && tip.province_id == province_id;
    const auto& t = snap.ui_text;
    const bool zh = snap.chinese_ui;

    if (matched && !tip.title.empty()) {
        draw_colored_text_wrapped(tip.title, zh);
    } else {
        ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.35f, 1.0f), "%s", act.label.c_str());
    }

    if (avail == edg_macro::ActionAvailability::Ready) {
        ImGui::TextColored(ImVec4(0.32f, 0.84f, 0.48f, 1.0f), "%s", t.status_ready.c_str());
    } else if (avail == edg_macro::ActionAvailability::Blocked) {
        ImGui::TextColored(ImVec4(0.94f, 0.40f, 0.36f, 1.0f), "%s", t.status_blocked.c_str());
    } else {
        ImGui::TextColored(ImVec4(0.65f, 0.62f, 0.56f, 1.0f), "%s", t.status_ineligible.c_str());
    }

    if (matched) {
        if (!tip.trigger_text.empty()) {
            ImGui::Separator();
            draw_colored_text_wrapped(tip.trigger_text, zh);
        }
        if (!tip.effect_text.empty()) {
            ImGui::Separator();
            draw_colored_text_wrapped(tip.effect_text, zh);
        }
    } else {
        ImGui::TextDisabled("%s", t.tooltip_loading.c_str());
    }

    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

void draw_floating_toggle_pill(const RenderSnapshot& snap) {
    SharedState& s = shared();
    if (s.window_open.load(std::memory_order_acquire)) return;
    if (!s.show_floating_toggle.load(std::memory_order_acquire)) return;
    if (snap.active_pages.empty()) return;

    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(14.0f, std::min(160.0f, io.DisplaySize.y * 0.22f)), ImGuiCond_FirstUseEver);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    if (ImGui::Begin("##edg_macro_toggle_pill", nullptr, flags)) {
        if (ImGui::Button(snap.ui_text.toggle_pill.c_str())) {
            s.window_open.store(true, std::memory_order_release);
            s.push_intent(UiIntent{UiIntentKind::ForceRefresh, {}, {}, {}, 0, {}});
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", snap.ui_text.toggle_pill_tooltip.c_str());
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void draw_map_paint_hud(const RenderSnapshot& snap) {
    if (!snap.map_paint_armed) return;
    SharedState& s = shared();
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 64.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleColor(ImGuiCol_Border, rgb_to_vec4(snap.map_paint_color, 1.0f));
    if (ImGui::Begin("##edg_macro_paint_hud", nullptr, flags)) {
        const auto& t = snap.ui_text;
        ImGui::TextColored(rgb_to_vec4(snap.map_paint_color), "%s", t.hud_paint_armed.c_str());
        ImGui::SameLine();
        if (!snap.map_paint_tier_label.empty()) {
            ImGui::Text("%s - %s (%s)", snap.map_paint_page_title.c_str(), snap.map_paint_action_label.c_str(),
                        snap.map_paint_tier_label.c_str());
        } else {
            ImGui::Text("%s - %s", snap.map_paint_page_title.c_str(), snap.map_paint_action_label.c_str());
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", t.hud_paint_hint.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(t.hud_paint_exit.c_str())) {
            s.push_intent(UiIntent{UiIntentKind::DisarmMapPaint, {}, {}, {}, 0, {}});
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

void draw_header_stats(const RenderSnapshot& snap, const edg_macro::PageSnapshot& pdata,
                       std::size_t filtered_count, std::size_t ready_count) {
    const float line_h = ImGui::GetTextLineHeight();
    if (!pdata.stats.empty()) {
        for (std::size_t i = 0; i < pdata.stats.size(); ++i) {
            const auto& st = pdata.stats[i];
            if (i > 0) ImGui::SameLine(0.0f, 10.0f);
            if (!st.icon.empty()) {
                const float y_off = (st.max_value > 0) ? (ImGui::GetStyle().FramePadding.y * 0.6f) : 0.0f;
                const float cur_y = ImGui::GetCursorPosY();
                if (y_off > 0.0f) ImGui::SetCursorPosY(cur_y + y_off);
                if (draw_ui_icon_inline(st.icon, line_h * 1.05f)) {
                    ImGui::SameLine(0.0f, 3.0f);
                }
                if (y_off > 0.0f) ImGui::SetCursorPosY(cur_y);
            }
            const double val = static_cast<double>(st.value_milli) / 1000.0;
            char val_buf[64]{};
            if (st.max_value > 0) {
                std::snprintf(val_buf, sizeof(val_buf), "%s: %.0f / %d", st.label.c_str(), val, st.max_value);
                const float frac = std::clamp(static_cast<float>(val) / static_cast<float>(st.max_value), 0.0f, 1.0f);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, rgb_to_vec4(st.color, 0.85f));
                ImGui::ProgressBar(frac, ImVec2(158.0f, 0.0f), val_buf);
                ImGui::PopStyleColor();
            } else {
                if (st.value_milli % 1000 == 0) {
                    std::snprintf(val_buf, sizeof(val_buf), "%s: %d", st.label.c_str(), st.value_milli / 1000);
                } else {
                    std::snprintf(val_buf, sizeof(val_buf), "%s: %.1f", st.label.c_str(), val);
                }
                ImGui::TextColored(rgb_to_vec4(st.color), "%s", val_buf);
            }
        }
    }
    const std::string tot_s = std::to_string(pdata.rows.size());
    const std::string flt_s = std::to_string(filtered_count);
    const std::string rdy_s = std::to_string(ready_count);
    const std::string summary = edg::core::format_i18n_template(
        snap.ui_text.stats_summary, {{"total", tot_s}, {"filtered", flt_s}, {"ready", rdy_s}});
    ImGui::TextDisabled("%s", summary.c_str());
}

void draw_macro_allocator(const RenderSnapshot& snap, const UiPageMeta& page,
                          const edg_macro::PageSnapshot& pdata,
                          const std::vector<std::size_t>& visible_indices) {
    SharedState& s = shared();
    const auto& txt = snap.ui_text;

    ImGui::BeginChild("##allocator_box", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

    // Row 1: Tier Selector + Toolbar Country Controls
    bool row1_has_item = false;
    if (!page.tiers.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(0.92f, 0.78f, 0.42f, 1.0f), "%s", txt.batch_tier_label.c_str());
        row1_has_item = true;
        for (const auto& t : page.tiers) {
            ImGui::SameLine();
            const bool active = (snap.selected_tier_id == t.id);
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.52f, 0.20f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.78f, 0.62f, 0.26f, 1.0f));
            }
            if (ImGui::Button((t.label + "##tier_" + t.id).c_str())) {
                s.push_intent(UiIntent{UiIntentKind::SelectTier, page.id, {}, t.id, 0, {}});
            }
            if (active) ImGui::PopStyleColor(2);
        }
    }

    if (!page.toolbar_actions.empty()) {
        if (row1_has_item) {
            ImGui::SameLine(0.0f, 18.0f);
            ImGui::TextDisabled("|");
        }
        for (const auto& tb : page.toolbar_actions) {
            if (row1_has_item) ImGui::SameLine();
            row1_has_item = true;
            ImGui::BeginDisabled(!tb.available);
            ImGui::PushStyleColor(ImGuiCol_Button, rgb_to_vec4(tb.color, 0.80f));
            if (ImGui::Button((tb.label + "##tb_" + tb.id).c_str())) {
                s.push_intent(UiIntent{UiIntentKind::ExecuteToolbarAction, page.id, tb.id, {}, 0, {}});
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
        }
    }

    // Row 2: World Map Left-Click Paint Arming Bar
    bool any_paintable = false;
    for (const auto& a : page.row_actions) {
        if (a.allow_map_paint) {
            any_paintable = true;
            break;
        }
    }
    if (any_paintable) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(0.92f, 0.78f, 0.42f, 1.0f), "%s", txt.map_paint_label.c_str());
        ImGui::SameLine();
        const bool is_off = !snap.map_paint_armed;
        if (is_off) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.45f, 0.36f, 0.22f, 1.0f));
        if (ImGui::Button((txt.map_paint_off + "##paint_off").c_str())) {
            s.push_intent(UiIntent{UiIntentKind::DisarmMapPaint, {}, {}, {}, 0, {}});
        }
        if (is_off) ImGui::PopStyleColor();

        std::string prev_paint_group;
        const float paint_ico_sz = std::clamp(std::round(ImGui::GetTextLineHeight() * 1.25f), 18.0f, 26.0f);
        for (const auto& a : page.row_actions) {
            if (!a.allow_map_paint) continue;
            if (!prev_paint_group.empty() && a.group != prev_paint_group) {
                ImGui::SameLine(0.0f, 10.0f);
            } else {
                ImGui::SameLine(0.0f, 4.0f);
            }
            prev_paint_group = a.group;

            const bool armed = snap.map_paint_armed && snap.map_paint_action_id == a.id;
            const UiIconTexture ico = !a.icon.empty() ? resolve_ui_icon_texture(a.icon) : UiIconTexture{};
            const bool use_icon = (ico.ready && ico.tex_id != 0 && ico.width > 0 && ico.height > 0);

            bool clicked = false;
            if (use_icon) {
                const ImVec4 btn_bg = armed ? rgb_to_vec4(a.color, 0.55f) : ImVec4(0.16f, 0.13f, 0.09f, 0.90f);
                const ImVec4 btn_hov = rgb_to_vec4(a.color, 0.45f);
                const ImVec4 tint = armed ? ImVec4(1.0f, 1.0f, 1.0f, 1.0f) : ImVec4(0.86f, 0.84f, 0.80f, 0.92f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 2.0f));
                ImGui::PushStyleColor(ImGuiCol_Button, btn_bg);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn_hov);
                if (armed) ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.90f, 0.45f, 1.0f));
                const float frames = static_cast<float>(std::max(1, ico.num_frames));
                clicked = ImGui::ImageButton(("##paint_" + a.id).c_str(), static_cast<ImTextureID>(ico.tex_id),
                                             ImVec2(paint_ico_sz, paint_ico_sz), ImVec2(0.0f, 0.0f),
                                             ImVec2(1.0f / frames, 1.0f), ImVec4(0.0f, 0.0f, 0.0f, 0.0f), tint);
                if (armed) ImGui::PopStyleColor();
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar();
            } else {
                const ImVec4 base_col = rgb_to_vec4(a.color, armed ? 1.0f : 0.48f);
                ImGui::PushStyleColor(ImGuiCol_Button, base_col);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, scale_color(rgb_to_vec4(a.color, 0.95f), 1.12f));
                if (armed) {
                    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.92f, 0.55f, 1.0f));
                }
                clicked = ImGui::Button((a.short_label + "##paint_" + a.id).c_str());
                if (armed) ImGui::PopStyleColor();
                ImGui::PopStyleColor(2);
            }

            if (clicked) {
                if (armed) {
                    s.push_intent(UiIntent{UiIntentKind::DisarmMapPaint, {}, {}, {}, 0, {}});
                } else {
                    s.push_intent(UiIntent{UiIntentKind::ArmMapPaint, page.id, a.id, snap.selected_tier_id, 0, {}});
                }
            }
            if (ImGui::IsItemHovered()) {
                const std::string tip =
                    edg::core::format_i18n_template(txt.map_paint_arm_tooltip, {{"action", a.label}});
                ImGui::SetTooltip("%s", tip.c_str());
            }
        }
    }

    // Row 3: One-Click Batch Execution Bar (acts on checked rows, or all filtered rows if none checked)
    bool any_batchable = false;
    for (const auto& a : page.row_actions) {
        if (a.allow_batch) {
            any_batchable = true;
            break;
        }
    }
    if (any_batchable) {
        ImGui::AlignTextToFramePadding();
        const bool using_checked = !g_ui.checked_provinces.empty();
        ImGui::TextColored(ImVec4(0.92f, 0.78f, 0.42f, 1.0f), "%s",
                           using_checked ? txt.batch_checked_label.c_str() : txt.batch_filtered_label.c_str());

        std::string prev_group;
        for (std::size_t ai = 0; ai < page.row_actions.size(); ++ai) {
            const auto& a = page.row_actions[ai];
            if (!a.allow_batch) continue;

            // Gather eligible target provinces in current visible order
            std::vector<std::int32_t> targets;
            targets.reserve(visible_indices.size());
            for (std::size_t ri : visible_indices) {
                const auto& r = pdata.rows[ri];
                if (using_checked && g_ui.checked_provinces.find(r.province_id) == g_ui.checked_provinces.end()) {
                    continue;
                }
                if (ai < r.action_states.size() && r.action_states[ai] == edg_macro::ActionAvailability::Ready) {
                    targets.push_back(r.province_id);
                }
            }

            if (!prev_group.empty() && a.group != prev_group) {
                ImGui::SameLine(0.0f, 12.0f);
            } else {
                ImGui::SameLine();
            }
            prev_group = a.group;

            const std::string cnt_s = std::to_string(targets.size());
            const std::string btn_text = a.short_label + " (" + cnt_s + ")##batch_" + a.id;

            ImGui::BeginDisabled(targets.empty() || snap.batch_pending > 0);
            ImGui::PushStyleColor(ImGuiCol_Button, rgb_to_vec4(a.color, targets.empty() ? 0.25f : 0.72f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, scale_color(rgb_to_vec4(a.color, 0.92f), 1.1f));
            if (ImGui::Button(btn_text.c_str())) {
                s.push_intent(UiIntent{UiIntentKind::ExecuteBatchAction, page.id, a.id, snap.selected_tier_id, 0,
                                       std::move(targets)});
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                const std::string tip = edg::core::format_i18n_template(
                    txt.batch_btn_tooltip, {{"count", cnt_s}, {"action", a.label}});
                ImGui::SetTooltip("%s", tip.c_str());
            }
        }
    }

    if (snap.batch_pending > 0) {
        const float frac = snap.batch_total > 0
                               ? static_cast<float>(snap.batch_processed) / static_cast<float>(snap.batch_total)
                               : 0.0f;
        const std::string done_s = std::to_string(snap.batch_processed);
        const std::string tot_s = std::to_string(snap.batch_total);
        const std::string ok_s = std::to_string(snap.batch_succeeded);
        const std::string prog = edg::core::format_i18n_template(
            txt.batch_progress, {{"done", done_s}, {"total", tot_s}, {"ok", ok_s}});
        ImGui::ProgressBar(frac, ImVec2(260.0f, 0.0f), prog.c_str());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.22f, 0.20f, 1.0f));
        if (ImGui::Button(txt.btn_stop_batch.c_str())) {
            s.push_intent(UiIntent{UiIntentKind::CancelBatch, {}, {}, {}, 0, {}});
        }
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
}

void draw_filter_bar(const RenderSnapshot& snap, const UiPageMeta& page,
                     const edg_macro::PageSnapshot& pdata,
                     const std::vector<std::size_t>& visible_indices) {
    const auto& txt = snap.ui_text;
    const float flt_ico_h = ImGui::GetTextLineHeight();

    ImGui::SetNextItemWidth(165.0f);
    ImGui::InputTextWithHint("##search_prov", txt.search_hint.c_str(), &g_ui.filter.search_text);

    ImGui::SameLine();
    ImGui::SetNextItemWidth(130.0f);
    const char* area_preview =
        g_ui.filter.selected_area.empty() ? txt.all_areas.c_str() : g_ui.filter.selected_area.c_str();
    if (ImGui::BeginCombo("##area_combo", area_preview)) {
        if (ImGui::Selectable(txt.all_areas.c_str(), g_ui.filter.selected_area.empty())) {
            g_ui.filter.selected_area.clear();
        }
        for (const auto& area : pdata.area_options) {
            const bool sel = (g_ui.filter.selected_area == area);
            if (ImGui::Selectable(area.c_str(), sel)) {
                g_ui.filter.selected_area = area;
            }
        }
        ImGui::EndCombo();
    }

    // Multi-select Trade Goods List Filter (with GFX_resource_icon_small icons & province counts)
    {
        const std::size_t sel_cnt = g_ui.filter.selected_trade_goods.size();
        std::string btn_label;
        std::string hover_list;
        int single_frame = -1;
        if (sel_cnt == 0) {
            btn_label = txt.all_goods;
        } else {
            for (const auto& opt : pdata.trade_good_options) {
                if (g_ui.filter.selected_trade_goods.find(opt.key) == g_ui.filter.selected_trade_goods.end()) continue;
                if (!hover_list.empty()) hover_list += ", ";
                hover_list += opt.name;
                if (sel_cnt == 1) {
                    btn_label = opt.name;
                    single_frame = opt.frame;
                }
            }
            if (btn_label.empty()) {
                const std::string cnt_s = std::to_string(sel_cnt);
                btn_label = edg::core::format_i18n_template(txt.goods_selected_summary, {{"count", cnt_s}});
            }
        }

        ImGui::SameLine(0.0f, 6.0f);
        {
            const float cur_y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(cur_y + ImGui::GetStyle().FramePadding.y * 0.65f);
            bool drew_ico = false;
            if (single_frame >= 0) {
                drew_ico = draw_ui_icon_inline("GFX_resource_icon_small", flt_ico_h * 1.10f, single_frame);
            } else {
                drew_ico = draw_ui_icon_inline("GFX_sort_goods", flt_ico_h * 1.05f);
            }
            if (drew_ico) ImGui::SameLine(0.0f, 3.0f);
            ImGui::SetCursorPosY(cur_y);
        }

        if (sel_cnt > 0) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.46f, 0.36f, 0.16f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.58f, 0.45f, 0.20f, 1.0f));
        }
        if (ImGui::Button((btn_label + " v##goods_filter_btn").c_str())) {
            ImGui::OpenPopup("##edg_goods_filter_popup");
        }
        if (sel_cnt > 0) ImGui::PopStyleColor(2);
        if (sel_cnt > 0 && !hover_list.empty() && ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", hover_list.c_str());
        }

        if (ImGui::BeginPopup("##edg_goods_filter_popup")) {
            if (ImGui::SmallButton(txt.goods_select_all.c_str())) {
                for (const auto& opt : pdata.trade_good_options) {
                    g_ui.filter.selected_trade_goods.insert(opt.key);
                }
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(txt.goods_clear.c_str())) {
                g_ui.filter.selected_trade_goods.clear();
            }
            ImGui::Separator();

            if (pdata.trade_good_options.empty()) {
                ImGui::TextDisabled("%s", txt.goods_empty.c_str());
            } else {
                const float list_h =
                    std::min(260.0f, static_cast<float>(pdata.trade_good_options.size()) * (flt_ico_h + 10.0f) + 8.0f);
                if (ImGui::BeginChild("##edg_goods_list", ImVec2(220.0f, list_h), ImGuiChildFlags_None)) {
                    for (const auto& opt : pdata.trade_good_options) {
                        ImGui::PushID(opt.key.c_str());
                        bool checked = g_ui.filter.selected_trade_goods.find(opt.key) !=
                                       g_ui.filter.selected_trade_goods.end();
                        bool toggled = ImGui::Checkbox("##gchk", &checked);
                        ImGui::SameLine(0.0f, 5.0f);
                        if (opt.frame >= 0) {
                            const float cy = ImGui::GetCursorPosY();
                            ImGui::SetCursorPosY(cy + ImGui::GetStyle().FramePadding.y * 0.5f);
                            if (draw_ui_icon_inline("GFX_resource_icon_small", flt_ico_h * 1.15f, opt.frame)) {
                                ImGui::SameLine(0.0f, 5.0f);
                            }
                            ImGui::SetCursorPosY(cy);
                        }
                        const std::string item_lbl = opt.name + " (" + std::to_string(opt.count) + ")##gsel";
                        if (ImGui::Selectable(item_lbl.c_str(), checked, ImGuiSelectableFlags_NoAutoClosePopups)) {
                            checked = !checked;
                            toggled = true;
                        }
                        if (toggled) {
                            if (checked) g_ui.filter.selected_trade_goods.insert(opt.key);
                            else g_ui.filter.selected_trade_goods.erase(opt.key);
                        }
                        ImGui::PopID();
                    }
                }
                ImGui::EndChild();
            }
            ImGui::EndPopup();
        }
    }

    auto draw_filter_icon_checkbox = [&](std::string_view icon_name, const std::string& label, const char* id_suffix,
                                         bool& value) {
        ImGui::SameLine(0.0f, 8.0f);
        if (!icon_name.empty()) {
            const float cur_y = ImGui::GetCursorPosY();
            ImGui::SetCursorPosY(cur_y + ImGui::GetStyle().FramePadding.y * 0.7f);
            if (draw_ui_icon_inline(icon_name, flt_ico_h)) {
                ImGui::SameLine(0.0f, 3.0f);
            }
            ImGui::SetCursorPosY(cur_y);
        }
        ImGui::Checkbox((label + id_suffix).c_str(), &value);
    };

    draw_filter_icon_checkbox("GFX_text_yes", txt.only_ready, "##only_ready", g_ui.filter.only_any_ready);

    if (g_ui.filter.quick_filter_on.size() != page.quick_filters.size()) {
        g_ui.filter.quick_filter_on.assign(page.quick_filters.size(), false);
        for (std::size_t i = 0; i < page.quick_filters.size(); ++i) {
            g_ui.filter.quick_filter_on[i] = page.quick_filters[i].default_on;
        }
    }
    for (std::size_t i = 0; i < page.quick_filters.size(); ++i) {
        bool v = g_ui.filter.quick_filter_on[i];
        const std::string id_sfx = "##qf_" + page.quick_filters[i].id;
        draw_filter_icon_checkbox(page.quick_filters[i].icon, page.quick_filters[i].label, id_sfx.c_str(), v);
        g_ui.filter.quick_filter_on[i] = v;
    }

    ImGui::SameLine(0.0f, 12.0f);
    if (ImGui::SmallButton(txt.btn_check_visible.c_str())) {
        for (std::size_t ri : visible_indices) g_ui.checked_provinces.insert(pdata.rows[ri].province_id);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(txt.btn_clear_checks.c_str())) {
        g_ui.checked_provinces.clear();
    }
    if (!g_ui.checked_provinces.empty()) {
        ImGui::SameLine();
        const std::string cnt_s = std::to_string(g_ui.checked_provinces.size());
        const std::string chk_lbl = edg::core::format_i18n_template(txt.checked_count, {{"count", cnt_s}});
        ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.36f, 1.0f), "%s", chk_lbl.c_str());
    }
}

void draw_province_table(const RenderSnapshot& snap, const UiPageMeta& page,
                         const edg_macro::PageSnapshot& pdata,
                         const std::vector<std::size_t>& visible_indices) {
    SharedState& s = shared();
    const auto& txt = snap.ui_text;

    const int total_cols = 1 + static_cast<int>(page.columns.size()) + 1;
    const ImGuiTableFlags tflags = ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable |
                                   ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                   ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY |
                                   ImGuiTableFlags_SizingFixedFit;

    if (!ImGui::BeginTable("##edg_macro_prov_table", total_cols, tflags, ImVec2(0.0f, 0.0f))) return;

    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##chk", ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_NoResize | ImGuiTableColumnFlags_WidthFixed, 26.0f);

    for (std::size_t ci = 0; ci < page.columns.size(); ++ci) {
        const auto& c = page.columns[ci];
        const std::string& hdr = (ci < page.column_headers.size() && !page.column_headers[ci].empty())
                                     ? page.column_headers[ci]
                                     : "Col";
        ImGuiTableColumnFlags cflags = ImGuiTableColumnFlags_None;
        float width = 56.0f;
        switch (c.kind) {
            case edg_macro::MacroColumnKind::Province: width = 124.0f; break;
            case edg_macro::MacroColumnKind::Area: width = 104.0f; break;
            case edg_macro::MacroColumnKind::TradeGood: width = 42.0f; break;
            case edg_macro::MacroColumnKind::Religion: width = 42.0f; break;
            case edg_macro::MacroColumnKind::Culture: width = 74.0f; break;
            case edg_macro::MacroColumnKind::BaseTax:
            case edg_macro::MacroColumnKind::BaseProduction:
            case edg_macro::MacroColumnKind::BaseManpower: width = 40.0f; break;
            case edg_macro::MacroColumnKind::Development: width = 52.0f; break;
            case edg_macro::MacroColumnKind::Autonomy:
            case edg_macro::MacroColumnKind::Devastation: width = 52.0f; break;
            case edg_macro::MacroColumnKind::Core: width = 48.0f; break;
            default: width = 62.0f; break;
        }
        if (c.kind == page.default_sort_col) {
            cflags |= ImGuiTableColumnFlags_DefaultSort;
            if (page.default_sort_desc) cflags |= ImGuiTableColumnFlags_PreferSortDescending;
        }
        ImGui::TableSetupColumn(hdr.c_str(), cflags | ImGuiTableColumnFlags_WidthFixed, width,
                                static_cast<ImGuiID>(ci + 1));
    }

    ImGui::TableSetupColumn(txt.col_actions.c_str(),
                            ImGuiTableColumnFlags_NoSort | ImGuiTableColumnFlags_WidthStretch);

    // Custom header row: renders native EU4 GFX_sort_* icons inside ImGui sortable headers
    // while keeping click-to-sort, sort triangles, resize, reorder, and right-click visibility intact.
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    if (ImGui::TableSetColumnIndex(0)) {
        ImGui::TableHeader("##chk_hdr");
    }

    const ImGuiTableSortSpecs* cur_specs = ImGui::TableGetSortSpecs();
    const ImGuiID sorted_col_uid =
        (cur_specs != nullptr && cur_specs->SpecsCount > 0) ? cur_specs->Specs[0].ColumnUserID : 0;

    for (std::size_t ci = 0; ci < page.columns.size(); ++ci) {
        if (!ImGui::TableSetColumnIndex(static_cast<int>(ci + 1))) continue;
        const std::string& hdr = (ci < page.column_headers.size() && !page.column_headers[ci].empty())
                                     ? page.column_headers[ci]
                                     : "Col";
        const std::string& ico_name = (ci < page.column_icons.size()) ? page.column_icons[ci] : std::string();
        const UiIconTexture ico = !ico_name.empty() ? resolve_ui_icon_texture(ico_name) : UiIconTexture{};
        if (ico.ready && ico.tex_id != 0 && ico.width > 0 && ico.height > 0) {
            ImGui::PushID(static_cast<int>(ci));
            ImGui::TableHeader("##ico_hdr");
            const ImVec2 rmin = ImGui::GetItemRectMin();
            const ImVec2 rmax = ImGui::GetItemRectMax();
            const bool is_sorted = (sorted_col_uid == static_cast<ImGuiID>(ci + 1));
            const float avail_w = std::max(8.0f, (rmax.x - rmin.x) - (is_sorted ? 12.0f : 2.0f));
            const float avail_h = std::max(12.0f, rmax.y - rmin.y);
            const float frames = static_cast<float>(std::max(1, ico.num_frames));
            const float frame_w = static_cast<float>(ico.width) / frames;
            const float frame_h = static_cast<float>(ico.height);
            const float scale = std::min(std::min(avail_w / frame_w, (avail_h + 2.0f) / frame_h), 1.0f);
            const float draw_w = std::round(frame_w * scale);
            const float draw_h = std::round(frame_h * scale);
            const float x0 = std::round(rmin.x + (avail_w - draw_w) * 0.5f);
            const float y0 = std::round(rmin.y + (avail_h - draw_h) * 0.5f);
            ImGui::GetWindowDrawList()->AddImage(static_cast<ImTextureID>(ico.tex_id), ImVec2(x0, y0),
                                                 ImVec2(x0 + draw_w, y0 + draw_h), ImVec2(0.0f, 0.0f),
                                                 ImVec2(1.0f / frames, 1.0f));
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", hdr.c_str());
            }
            ImGui::PopID();
        } else {
            ImGui::TableHeader(hdr.c_str());
        }
    }

    if (ImGui::TableSetColumnIndex(total_cols - 1)) {
        ImGui::TableHeader(txt.col_actions.c_str());
    }

    // Sync ImGui header click sort into local sort state
    if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs()) {
        if (specs->SpecsDirty && specs->SpecsCount > 0) {
            const auto& sp = specs->Specs[0];
            if (sp.ColumnUserID >= 1 && sp.ColumnUserID <= page.columns.size()) {
                const std::size_t col_idx = static_cast<std::size_t>(sp.ColumnUserID - 1);
                g_ui.sort.column = page.columns[col_idx].kind;
                g_ui.sort.descending = (sp.SortDirection == ImGuiSortDirection_Descending);
                // Count ProvinceVar ordinal if applicable
                std::size_t vord = 0;
                for (std::size_t k = 0; k < col_idx; ++k) {
                    if (page.columns[k].kind == edg_macro::MacroColumnKind::ProvinceVar) ++vord;
                }
                g_ui.sort.var_col_index = vord;
            }
            specs->SpecsDirty = false;
        }
    }

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(visible_indices.size()));
    while (clipper.Step()) {
        for (int vis_i = clipper.DisplayStart; vis_i < clipper.DisplayEnd; ++vis_i) {
            const auto& row = pdata.rows[visible_indices[static_cast<std::size_t>(vis_i)]];
            ImGui::TableNextRow();
            ImGui::PushID(row.province_id);

            // Column 0: Check
            ImGui::TableSetColumnIndex(0);
            bool chk = g_ui.checked_provinces.find(row.province_id) != g_ui.checked_provinces.end();
            if (ImGui::Checkbox("##c", &chk)) {
                if (chk) g_ui.checked_provinces.insert(row.province_id);
                else g_ui.checked_provinces.erase(row.province_id);
            }

            // Configured data columns
            const float row_line_h = ImGui::GetTextLineHeight();
            const float cell_icon_sz = std::clamp(std::round(row_line_h * 1.25f), 18.0f, 24.0f);
            std::size_t var_ord = 0;
            for (std::size_t ci = 0; ci < page.columns.size(); ++ci) {
                ImGui::TableSetColumnIndex(static_cast<int>(ci + 1));
                const auto& c = page.columns[ci];
                if (c.kind != edg_macro::MacroColumnKind::TradeGood &&
                    c.kind != edg_macro::MacroColumnKind::Religion) {
                    ImGui::AlignTextToFramePadding();
                }
                switch (c.kind) {
                    case edg_macro::MacroColumnKind::Province:
                        ImGui::TextUnformatted(row.name.c_str());
                        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                            s.push_intent(UiIntent{UiIntentKind::FocusProvince, {}, {}, {}, row.province_id, {}});
                        }
                        if (ImGui::IsItemHovered()) {
                            const std::string pid_s = std::to_string(row.province_id);
                            const std::string tip = edg::core::format_i18n_template(
                                txt.province_row_tooltip, {{"name", row.name}, {"id", pid_s}});
                            ImGui::SetTooltip("%s", tip.c_str());
                        }
                        break;
                    case edg_macro::MacroColumnKind::Area:
                        ImGui::TextUnformatted(row.area_name.c_str());
                        break;
                    case edg_macro::MacroColumnKind::TradeGood: {
                        const float col_w = ImGui::GetContentRegionAvail().x;
                        if (col_w > cell_icon_sz) {
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::round((col_w - cell_icon_sz) * 0.5f));
                        }
                        if (row.trade_good_frame >= 0 &&
                            draw_ui_icon_inline("GFX_resource_icon_small", cell_icon_sz, row.trade_good_frame)) {
                            if (ImGui::IsItemHovered() && !row.trade_good.empty()) {
                                ImGui::SetTooltip("%s", row.trade_good.c_str());
                            }
                        } else {
                            ImGui::AlignTextToFramePadding();
                            ImGui::TextUnformatted(row.trade_good.c_str());
                        }
                        break;
                    }
                    case edg_macro::MacroColumnKind::BaseTax:
                        ImGui::Text("%d", row.base_tax);
                        break;
                    case edg_macro::MacroColumnKind::BaseProduction:
                        ImGui::Text("%d", row.base_production);
                        break;
                    case edg_macro::MacroColumnKind::BaseManpower:
                        ImGui::Text("%d", row.base_manpower);
                        break;
                    case edg_macro::MacroColumnKind::Development:
                        ImGui::TextColored(ImVec4(0.95f, 0.84f, 0.48f, 1.0f), "%d", row.development);
                        break;
                    case edg_macro::MacroColumnKind::Autonomy:
                        ImGui::Text("%.0f%%", static_cast<double>(row.autonomy_milli) / 1000.0);
                        break;
                    case edg_macro::MacroColumnKind::Devastation:
                        ImGui::Text("%.0f%%", static_cast<double>(row.devastation_milli) / 1000.0);
                        break;
                    case edg_macro::MacroColumnKind::Core:
                        if (row.is_state_core) {
                            ImGui::TextColored(ImVec4(0.35f, 0.82f, 0.45f, 1.0f), "%s", txt.core_full.c_str());
                        } else if (row.is_core) {
                            ImGui::TextColored(ImVec4(0.65f, 0.85f, 0.45f, 1.0f), "%s", txt.core_terr.c_str());
                        } else {
                            ImGui::TextColored(ImVec4(0.88f, 0.45f, 0.40f, 1.0f), "%s", txt.core_none.c_str());
                        }
                        break;
                    case edg_macro::MacroColumnKind::Religion: {
                        const float col_w = ImGui::GetContentRegionAvail().x;
                        if (col_w > cell_icon_sz) {
                            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::round((col_w - cell_icon_sz) * 0.5f));
                        }
                        if (row.religion_frame >= 0 &&
                            draw_ui_icon_inline("GFX_icon_religion_small", cell_icon_sz, row.religion_frame)) {
                            if (ImGui::IsItemHovered() && !row.religion.empty()) {
                                ImGui::SetTooltip("%s", row.religion.c_str());
                            }
                        } else {
                            ImGui::AlignTextToFramePadding();
                            ImGui::TextUnformatted(row.religion.c_str());
                        }
                        break;
                    }
                    case edg_macro::MacroColumnKind::Culture:
                        ImGui::TextUnformatted(row.culture.c_str());
                        break;
                    case edg_macro::MacroColumnKind::Owner:
                        ImGui::TextUnformatted(row.owner_tag.c_str());
                        break;
                    case edg_macro::MacroColumnKind::ProvinceVar: {
                        const std::int32_t raw = var_ord < row.custom_var_milli.size() ? row.custom_var_milli[var_ord] : 0;
                        ++var_ord;
                        if (raw % 1000 == 0) ImGui::Text("%d", raw / 1000);
                        else ImGui::Text("%.1f", static_cast<double>(raw) / 1000.0);
                        break;
                    }
                }
            }

            // Final column: Action buttons (native icon buttons when `icon` is configured, text fallback otherwise)
            ImGui::TableSetColumnIndex(total_cols - 1);
            const float btn_ico_sz = std::clamp(std::round(row_line_h * 1.30f), 18.0f, 26.0f);
            std::string prev_group;
            for (std::size_t ai = 0; ai < page.row_actions.size(); ++ai) {
                const auto& act = page.row_actions[ai];
                const auto avail = ai < row.action_states.size() ? row.action_states[ai]
                                                                 : edg_macro::ActionAvailability::Ineligible;
                if (ai > 0) {
                    const float gap = (!prev_group.empty() && act.group == prev_group) ? 3.0f : 9.0f;
                    ImGui::SameLine(0.0f, gap);
                }
                prev_group = act.group;

                const bool is_ready = (avail == edg_macro::ActionAvailability::Ready);
                const bool is_blocked = (avail == edg_macro::ActionAvailability::Blocked);

                const UiIconTexture ico = !act.icon.empty() ? resolve_ui_icon_texture(act.icon) : UiIconTexture{};
                const bool use_icon = (ico.ready && ico.tex_id != 0 && ico.width > 0 && ico.height > 0);

                bool clicked = false;
                ImGui::PushID(static_cast<int>(ai));
                if (use_icon) {
                    const ImVec4 bg = is_ready ? ImVec4(0.18f, 0.14f, 0.10f, 0.90f)
                                               : ImVec4(0.10f, 0.08f, 0.06f, 0.65f);
                    const ImVec4 hov = is_ready ? rgb_to_vec4(act.color, 0.42f) : ImVec4(0.15f, 0.12f, 0.09f, 0.75f);
                    const ImVec4 act_col = is_ready ? rgb_to_vec4(act.color, 0.65f) : bg;
                    const ImVec4 tint = is_ready ? ImVec4(1.0f, 1.0f, 1.0f, 1.0f)
                                                 : (is_blocked ? ImVec4(0.42f, 0.40f, 0.38f, 0.72f)
                                                               : ImVec4(0.24f, 0.23f, 0.22f, 0.45f));
                    const float frames = static_cast<float>(std::max(1, ico.num_frames));
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 1.5f));
                    ImGui::PushStyleColor(ImGuiCol_Button, bg);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hov);
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, act_col);
                    clicked = ImGui::ImageButton("##act_ico", static_cast<ImTextureID>(ico.tex_id),
                                                 ImVec2(btn_ico_sz, btn_ico_sz), ImVec2(0.0f, 0.0f),
                                                 ImVec2(1.0f / frames, 1.0f), ImVec4(0.0f, 0.0f, 0.0f, 0.0f), tint);
                    ImGui::PopStyleColor(3);
                    ImGui::PopStyleVar();
                } else {
                    ImVec4 bg = rgb_to_vec4(act.color, is_ready ? 0.80f : (is_blocked ? 0.22f : 0.10f));
                    ImVec4 hov = scale_color(rgb_to_vec4(act.color, is_ready ? 0.96f : 0.28f), 1.12f);
                    ImVec4 act_col = scale_color(rgb_to_vec4(act.color, 1.0f), 0.90f);

                    ImGui::PushStyleColor(ImGuiCol_Button, bg);
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hov);
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, act_col);
                    if (!is_ready) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.52f, 0.46f, 0.80f));
                    }
                    clicked = ImGui::SmallButton(act.short_label.c_str());
                    if (!is_ready) ImGui::PopStyleColor();
                    ImGui::PopStyleColor(3);
                }
                ImGui::PopID();

                if (clicked && is_ready) {
                    s.push_intent(UiIntent{UiIntentKind::ExecuteRowAction, page.id, act.id, snap.selected_tier_id,
                                           row.province_id, {}});
                }
                if (ImGui::IsItemHovered()) {
                    render_action_tooltip(snap, page, act, row.province_id, avail);
                }
            }

            ImGui::PopID();
        }
    }

    ImGui::EndTable();
}

}  // namespace

void draw_macro_ui() {
    SharedState& s = shared();
    const auto snap = s.load_snapshot();
    if (!snap || !snap->in_session || snap->suspended) return;

    draw_map_paint_hud(*snap);
    draw_floating_toggle_pill(*snap);

    bool open = s.window_open.load(std::memory_order_acquire);
    if (!open) return;

    const ImGuiIO& io = ImGui::GetIO();
    if (!g_ui.default_pos_applied) {
        const float w = std::min(1020.0f, std::max(720.0f, io.DisplaySize.x * 0.62f));
        const float h = std::min(680.0f, std::max(460.0f, io.DisplaySize.y * 0.68f));
        ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2((io.DisplaySize.x - w) * 0.5f, (io.DisplaySize.y - h) * 0.5f),
                                ImGuiCond_FirstUseEver);
        g_ui.default_pos_applied = true;
    }

    const auto& txt = snap->ui_text;
    const std::string win_title = txt.window_title + "###edg_macro_main_win";

    if (ImGui::Begin(win_title.c_str(), &open, ImGuiWindowFlags_NoCollapse)) {
        // Top action strip: page tabs + reload/refresh
        if (snap->active_pages.empty()) {
            if (snap->total_loaded_pages == 0) {
                const std::string mods_s = std::to_string(snap->enabled_mod_count);
                const std::string msg =
                    edg::core::format_i18n_template(txt.empty_no_configs, {{"mods", mods_s}});
                ImGui::TextWrapped("%s", msg.c_str());
            } else {
                const std::string pages_s = std::to_string(snap->total_loaded_pages);
                const std::string msg = edg::core::format_i18n_template(
                    txt.empty_potential_unmet, {{"tag", snap->player_tag}, {"pages", pages_s}});
                ImGui::TextWrapped("%s", msg.c_str());
            }
            if (ImGui::Button(txt.btn_reload_external.c_str())) {
                s.push_intent(UiIntent{UiIntentKind::ReloadConfigs, {}, {}, {}, 0, {}});
            }
        } else {
            const UiPageMeta* cur_page = nullptr;
            if (ImGui::BeginTabBar("##macro_pages_tabs", ImGuiTabBarFlags_AutoSelectNewTabs)) {
                for (const auto& pg : snap->active_pages) {
                    const bool is_sel = (pg.id == snap->selected_page_id);
                    if (ImGui::BeginTabItem((pg.title + "##tab_" + pg.id).c_str())) {
                        cur_page = &pg;
                        if (!is_sel) {
                            s.push_intent(UiIntent{UiIntentKind::SelectPage, pg.id, {}, {}, 0, {}});
                        }
                        ImGui::EndTabItem();
                    }
                }
                ImGui::EndTabBar();
            }
            if (cur_page == nullptr) cur_page = &snap->active_pages.front();

            // Reset per-page sort & checks when switching pages
            if (g_ui.active_page_id != cur_page->id) {
                g_ui.active_page_id = cur_page->id;
                g_ui.sort.column = cur_page->default_sort_col;
                g_ui.sort.descending = cur_page->default_sort_desc;
                g_ui.sort.var_col_index = 0;
                g_ui.filter.selected_area.clear();
                g_ui.filter.selected_trade_goods.clear();
                g_ui.filter.search_text.clear();
                g_ui.filter.quick_filter_on.clear();
                g_ui.checked_provinces.clear();
            }

            // Small utility buttons right-aligned on next line
            if (ImGui::SmallButton(txt.btn_refresh.c_str())) {
                s.push_intent(UiIntent{UiIntentKind::ForceRefresh, {}, {}, {}, 0, {}});
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(txt.btn_reload.c_str())) {
                s.push_intent(UiIntent{UiIntentKind::ReloadConfigs, {}, {}, {}, 0, {}});
            }
            if (!snap->status_banner.empty()) {
                ImGui::SameLine(0.0f, 12.0f);
                ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.35f, 1.0f), "%s", snap->status_banner.c_str());
            }

            const auto& pdata = snap->active_page_data;
            const auto visible_indices = edg_macro::build_filtered_sorted_indices(pdata.rows, g_ui.filter, g_ui.sort);
            std::size_t ready_rows = 0;
            for (std::size_t ri : visible_indices) {
                for (auto st : pdata.rows[ri].action_states) {
                    if (st == edg_macro::ActionAvailability::Ready) {
                        ++ready_rows;
                        break;
                    }
                }
            }

            draw_header_stats(*snap, pdata, visible_indices.size(), ready_rows);
            draw_macro_allocator(*snap, *cur_page, pdata, visible_indices);
            ImGui::Spacing();
            draw_filter_bar(*snap, *cur_page, pdata, visible_indices);
            ImGui::Separator();
            draw_province_table(*snap, *cur_page, pdata, visible_indices);
        }
    }
    ImGui::End();

    if (!open) {
        s.window_open.store(false, std::memory_order_release);
    }
}

}  // namespace edg::macro_actions::detail
