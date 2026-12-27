// MIT License © 2025 Binary Dice Games
/// @file window.hpp
/// @brief Concrete ui_root for the "Window" bison class.
#pragma once

#include <ui/ui_root.hpp>

#include <optional>
#include <utility>

namespace bdg::wish {

/// @brief Typed C++ class for wish Window elements.
///
/// Sits at the end of the primary inheritance chain:
///   `bison::dynamic ← ui_element ← ui_root ← window`
///
/// Because `window` inherits `ui_root`, only Window elements (not generic
/// ui_elements) are registered in `context::top_level_handlers` and receive
/// `on_event` callbacks from the render loop.
class window : public cloneable_ui_element<window, ui_root> {
 public:
  explicit window(bison::dynamic&& base);

  /// @brief Cached `get_as<bool>("closable"_key, def)`.
  bool closable(bool def = false) const {
    return cached_field_or<bool>(closable_field_, bison::key_t{"closable"}, def);
  }

  /// @brief Cached `get_as<int32_t>("flags"_key, def)`.
  int32_t flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def);
  }

  /// @brief Cached `get_as<std::string>("title"_key, def)`.
  std::string title(std::string def = {}) const {
    return cached_field_or<std::string>(title_field_, bison::key_t{"title"}, std::move(def));
  }
  /// @brief Zero-copy form of `title()` (empty fallback) -- see
  ///        `ui_element::cached_field_str()`. `render_window()` reads this
  ///        every frame.
  const std::string& title_ref() const { return cached_field_str(title_field_, bison::key_t{"title"}); }

  /// @brief Cached `get_as<bool>("modal"_key, def)`.
  bool modal(bool def = false) const {
    return cached_field_or<bool>(modal_field_, bison::key_t{"modal"}, def);
  }

  /// @brief Cached `get_as<int32_t>("pos_x"_key, def)`.
  int32_t pos_x(int32_t def = -1) const {
    return cached_field_or<int32_t>(pos_x_field_, bison::key_t{"pos_x"}, def);
  }

  /// @brief Cached `get_as<int32_t>("pos_y"_key, def)`.
  int32_t pos_y(int32_t def = -1) const {
    return cached_field_or<int32_t>(pos_y_field_, bison::key_t{"pos_y"}, def);
  }

  /// @brief Zero-copy `dock_target` (empty fallback): the id of a named
  /// dockspace (a `DockSpaceViewport`'s `id`) this window docks into the
  /// central node of on first use, instead of the ambient dockspace.
  const std::string& dock_target_ref() const {
    return cached_field_str(dock_target_field_, bison::key_t{"dock_target"});
  }

  /// @brief Cached `get_as<int32_t>("focus_request"_key, def)`.
  int32_t focus_request(int32_t def = 0) const {
    return cached_field_or<int32_t>(focus_request_field_, bison::key_t{"focus_request"}, def);
  }

  /// @brief True when @p request differs from the value seen on the
  /// previous call -- the frame render_window() should bring the window to
  /// the front. Before the first call that value is 0: a window that was
  /// hidden until now, and is shown with a request, must come to the front
  /// of the tabs it is docked with.
  bool take_focus_request(int32_t request) const {
    bool changed = seen_focus_request_ != request;
    seen_focus_request_ = request;
    return changed;
  }

  /// @brief True when the requested size (@p w, @p h) differs from the one
  /// seen on the previous call -- the frame render_window() should force the
  /// window to it. The first call only records the size, which is applied
  /// as the initial (ImGuiCond_FirstUseEver) size instead, so a size the
  /// user picked and imgui.ini remembered is kept until the app changes it.
  bool take_size_change(int32_t w, int32_t h) const {
    bool changed = seen_size_.has_value() && *seen_size_ != std::pair{w, h};
    seen_size_ = std::pair{w, h};
    return changed;
  }

  /// @brief True exactly on the frame @p is_focused transitions from false
  /// to true -- the frame render_window() emits `"focused"`. Always updates
  /// the recorded focus state to @p is_focused.
  bool just_focused(bool is_focused) const {
    bool was = was_focused_;
    was_focused_ = is_focused;
    return !was && is_focused;
  }

  /// @brief One-shot modal-open latch: true once `ImGui::OpenPopup()` has
  /// already been called for this popup, false once it has fully closed.
  /// Replaces the old `"__modal_opened__"` hidden field -- this state is
  /// pure per-frame render bookkeeping never read outside render_window(),
  /// so it doesn't need to be a bison::dynamic field (and, unlike that
  /// field, is correctly *not* copied by clone()).
  bool modal_opened() const { return modal_opened_; }
  void set_modal_opened(bool v) const { modal_opened_ = v; }

  /// @brief True if @p is_collapsed differs from the collapse state
  /// recorded on the previous call (or this is the first call); always
  /// updates the recorded state to @p is_collapsed. Replaces
  /// `"__was_collapsed__"`.
  bool collapse_transitioned(bool is_collapsed) const {
    bool was = was_collapsed_.value_or(is_collapsed);
    was_collapsed_ = is_collapsed;
    return was != is_collapsed;
  }

  /// @brief True exactly on the frame @p is_docked transitions from true to
  /// false -- the frame render_window() should restore the last-known
  /// floating size via float_width()/float_height(). Always updates the
  /// recorded docked state to @p is_docked. Replaces `"__was_docked__"`.
  bool just_undocked(bool is_docked) const {
    bool was = was_docked_.value_or(is_docked);
    was_docked_ = is_docked;
    return was && !is_docked;
  }

  /// @brief Last floating (undocked) window size recorded by
  /// set_float_size(), or 0 if the window has never been floating.
  /// Replaces `"__float_width__"`/`"__float_height__"`.
  int32_t float_width() const { return float_width_; }
  int32_t float_height() const { return float_height_; }
  void set_float_size(int32_t w, int32_t h) const {
    float_width_ = w;
    float_height_ = h;
  }

  /// @brief Whether the window is or was focused as of its last render
  /// (itself or one of its child windows) -- the state `just_focused()`
  /// tracks. Read by the desktop shell's taskbar to highlight the active
  /// window.
  bool is_focused() const {
    return was_focused_;
  }

  /// @brief Desktop-shell minimize state: a minimized window is skipped by
  /// render_window() (not submitted to ImGui at all), so it vanishes from
  /// the screen while ImGui keeps its position, size and dock state for
  /// when it is restored. Server-side render bookkeeping only -- not a
  /// bison field, never sent to the client.
  bool minimized() const {
    return minimized_;
  }
  void set_minimized(bool v) const {
    minimized_ = v;
  }

  /// @brief Asks render_window() to bring the window to the front on its
  /// next render (selecting its tab when docked) -- the server-side
  /// equivalent of bumping the client's `focus_request` field, used by the
  /// desktop shell's taskbar and window switcher.
  void request_raise() const {
    raise_requested_ = true;
  }

  /// @brief True once after request_raise(); clears the request.
  bool take_raise_request() const {
    return std::exchange(raise_requested_, false);
  }

  /// @brief Maximize state driven by the desktop caption buttons.
  desktop_maximize_state& maximize_state() const {
    return maximize_;
  }

 private:
  mutable desktop_maximize_state maximize_;
  mutable bison::field* closable_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* title_field_ = nullptr;
  mutable bison::field* modal_field_ = nullptr;
  mutable bison::field* pos_x_field_ = nullptr;
  mutable bison::field* pos_y_field_ = nullptr;
  mutable bison::field* dock_target_field_ = nullptr;
  mutable bison::field* focus_request_field_ = nullptr;

  mutable bool modal_opened_ = false;
  mutable std::optional<bool> was_collapsed_;
  mutable std::optional<bool> was_docked_;
  mutable int32_t float_width_ = 0;
  mutable int32_t float_height_ = 0;
  mutable int32_t seen_focus_request_ = 0;
  mutable std::optional<std::pair<int32_t, int32_t>> seen_size_;
  mutable bool was_focused_ = false;
  mutable bool minimized_ = false;
  mutable bool raise_requested_ = false;
};

} // namespace bdg::wish
