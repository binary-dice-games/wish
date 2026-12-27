// MIT License © 2026 Binary Dice Games
/// @file imgui_clip.cpp
/// @brief Skipping rows and tiles that are scrolled out of view.
#include "imgui_clip.hpp"

#ifdef WISH_IMGUI_ENABLED

#include <imgui_internal.h>

namespace bdg::wish {

namespace {

/// @brief Whether something in @p window needs items at @p y .. @p y + @p h
///        submitted although they are off-screen.
bool needs_off_screen_items(const ImGuiWindow* window, float y, float h) {
  const ImGuiContext& g = *ImGui::GetCurrentContext();
  // A keyboard/tab navigation request is scored against submitted items.
  if (g.NavMoveScoringItems || g.NavInitRequest)
    return true;
  // The focused item.
  if (g.NavId != 0 && window->NavLastIds[0] == g.NavId) {
    const ImRect focused = ImGui::WindowRectRelToAbs(const_cast<ImGuiWindow*>(window), window->NavRectRel[0]);
    if (y <= focused.Max.y && y + h >= focused.Min.y)
      return true;
  }
  // An active item (a drag source, a text field) is dropped once it is no
  // longer submitted, and so is a popup opened from one of the rows.
  for (const ImGuiWindow* w = g.ActiveIdWindow; w; w = w->ParentWindow) {
    if (w == window)
      return true;
  }
  if (g.OpenPopupStack.Size > g.BeginPopupStack.Size) {
    const ImGuiWindow* popup = g.OpenPopupStack[g.BeginPopupStack.Size].Window;
    return !popup || popup->ParentWindowInBeginStack == window;
  }
  return false;
}

} // namespace

vec2f clip_metric(float width) {
  return {ImGui::GetFrameHeightWithSpacing(), width};
}

bool is_off_screen(float height) {
  const ImGuiWindow* window = ImGui::GetCurrentWindowRead();
  const float y = window->DC.CursorPos.y;
  if (window->SkipItems || (y + height >= window->ClipRect.Min.y && y <= window->ClipRect.Max.y))
    return false;
  return !needs_off_screen_items(window, y, height);
}

void push_skipped_tree_node(ImGuiID id) {
  ImGui::TreePushOverrideID(id);
}

bool begin_popup_by_id(ImGuiID id) {
  return ImGui::BeginPopupEx(
      id, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
}

bool table_rows_can_be_skipped() {
  const ImGuiTable* table = ImGui::GetCurrentTable();
  if (!table->IsLayoutLocked || !table->IsUnfrozenRows)
    return false;
  for (const ImGuiTableColumn& column : table->Columns) {
    if (!column.IsEnabled)
      continue;
    if (column.AutoFitQueue != 0 || column.CannotSkipItemsQueue != 0)
      return false; // sized to its content right now
    if ((column.Flags & ImGuiTableColumnFlags_NoResize) && column.InitStretchWeightOrWidth <= 0.0f &&
        (table->Flags & ImGuiTableFlags_SizingMask_) != ImGuiTableFlags_SizingStretchSame)
      return false; // always sized to its content
  }
  return true;
}

bool is_next_table_row_off_screen(float height) {
  const ImGuiTable* table = ImGui::GetCurrentTable();
  const float y = table->RowPosY2;
  // Not InnerWindow->SkipItems: it is set between a skipped row and the next.
  if (y + height >= table->InnerClipRect.Min.y && y <= table->InnerClipRect.Max.y)
    return false;
  return !needs_off_screen_items(table->InnerWindow, y, height);
}

void skip_table_row(ImGuiTableRowFlags flags, float height) {
  ImGui::TableNextRow(flags, height);
  const ImGuiTable* table = ImGui::GetCurrentTable();
  ImGui::ItemAdd(ImRect(table->WorkRect.Min.x, table->RowPosY1, table->WorkRect.Max.x, table->RowPosY1 + height), 0);
}

float table_row_top() {
  return ImGui::GetCurrentTable()->RowPosY1;
}

} // namespace bdg::wish

#endif // WISH_IMGUI_ENABLED
