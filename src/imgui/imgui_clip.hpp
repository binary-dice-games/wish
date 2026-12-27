// MIT License © 2026 Binary Dice Games
/// @file imgui_clip.hpp
/// @brief Skipping rows and tiles that are scrolled out of view.
///
/// A skipped item only reserves the size it had when it was last drawn, so
/// the scroll range and every other item stay where they are. The rules
/// follow `ImGuiListClipper`: items stay submitted while keyboard navigation
/// scores them, while they hold the focus, and while one of them is active
/// (being dragged or edited) or has its context menu open.
///
/// Also begin_popup_by_id(), for a menu opened later than the click.
///
/// Lives in its own translation unit because it reads imgui_internal.h,
/// which imgui_ui_renderer.cpp does not include (see imgui_table_fit.hpp).
#pragma once

#include <ui/ui_element.hpp>

#include <imgui.h>

namespace bdg::wish {

/// @brief What a drawn size depends on besides the item's own content: the
///        font and frame padding, and @p width for content that wraps. A size
///        remembered under another value is not reused.
vec2f clip_metric(float width = 0.0f);

/// @brief Whether an item of @p height at the current cursor would be fully
///        above or below the visible part of the current window, and nothing
///        in that window needs its off-screen items submitted.
bool is_off_screen(float height);

/// @brief `ImGui::TreePush()` for a node whose row was skipped: @p id is the
///        ImGui id the row had when it was drawn, so its children keep theirs.
void push_skipped_tree_node(ImGuiID id);

/// @brief `ImGui::BeginPopup()` for a popup opened by id, styled like
///        `ImGui::BeginPopupContextItem()`'s.
bool begin_popup_by_id(ImGuiID id);

/// @brief Whether rows of the current table may be skipped this frame: false
///        while a column's width is being computed from the rows' content.
///        Call after the table's first row has been started.
bool table_rows_can_be_skipped();

/// @brief is_off_screen() for the current table's next row.
bool is_next_table_row_off_screen(float height);

/// @brief Starts a table row of @p height without cells, and makes its
///        rectangle ImGui's last item (for automation hit tests).
void skip_table_row(ImGuiTableRowFlags flags, float height);

/// @brief Top of the current table's current row, in screen coordinates.
float table_row_top();

} // namespace bdg::wish
