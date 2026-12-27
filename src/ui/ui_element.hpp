// MIT License © 2025 Binary Dice Games
/// @file ui_element.hpp
/// @brief Typed C++ base class for all wish UI elements.
///
/// `ui_element` inherits from `bison::dynamic` so that element-specific logic
/// (render ordering, future helpers) lives as member functions rather than
/// free functions operating on raw `dynamic` objects.
///
/// All wish element instances created by `ui_importer` are `ui_element` objects.
///
/// `ui_element_ptr` inherits from `std::shared_ptr<ui_element>`, giving it all
/// standard shared-pointer operations.  It adds `operator[]` so field access can
/// be written as `ptr["key"_key] = value` instead of `(*ptr)["key"_key] = value`,
/// and an implicit conversion to `bison::dynamic_ptr` so `ui_element_ptr` values
/// can be stored in bison fields without explicit casting.
///
/// ### Typical usage
///
///   auto result = wish::import_json(desc);      // name_map<string, ui_element_ptr>
///   auto& win = result[""];
///   win->refresh_children_order();              // called automatically at import
///   win["title"_key] = "Hello";                // no (*win) needed
///
///   win->for_each_child_ordered([](bison::key_t, wish::ui_element& child) {
///     render(child);
///   });
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::wish {

class ui_element;

/**
 * @brief A two-float pair, shaped like ImGui's `ImVec2` but with no ImGui
 *        dependency, so this header stays usable in builds without
 *        `WISH_ENABLE_IMGUI`. Used for both a size and a position -- the
 *        first component is width/x, the second height/y depending on
 *        context.
 */
struct vec2f {
  float x = 0.0f;
  float y = 0.0f;
};

/**
 * @brief Transient, per-frame layout geometry computed by the ImGui
 *        renderer's measure/arrange pass (`src/imgui/imgui_layout.cpp`).
 *
 * Recomputed every frame -- never serialized, never RMI-visible (unlike the
 * `std::map<key_t,field>` dynamic fields other `ui_element` state lives in),
 * and not preserved across `clone()`: `cloneable_dynamic<Derived>::
 * clone_ptr()` default-constructs a fresh `Derived` and only copies
 * `dynamic`'s own field map into it, so a cloned node always starts with
 * `arranged_frame == -1` (never arranged) until the next measure/arrange
 * pass runs -- exactly the "self-heal" behavior `is_arrange_fresh()` is
 * designed to produce anyway.
 */
struct layout_stash {
  vec2f measured; ///< Node's own natural (intrinsic) size.
  int measured_frame = -1; ///< `ImGui::GetFrameCount()` at the last measure
                            ///< write; -1 means "never measured".
  vec2f last_rendered_size; ///< This node's own real, ImGui-computed item
                             ///< rect size from the last time it was
                             ///< actually rendered (`imgui_renderer::
                             ///< render_node()`'s generic post-dispatch
                             ///< rect capture -- the same one automation/
                             ///< highlight already use). `measure_node()`
                             ///< falls back to this for any class with no
                             ///< registered `measure_fn`, instead of
                             ///< assuming `{0,0}` -- self-correcting within
                             ///< one frame of any real size change, exactly
                             ///< like the pre-refactor `layout_height_cache`,
                             ///< but automatically correct for every widget
                             ///< class, present and future, with no
                             ///< per-class formula to write or keep in sync.
  vec2f arranged_pos; ///< Resolved top-left, relative to the parent's
                       ///< content-region cursor-start origin.
  vec2f arranged_size; ///< Resolved content box size -- the space this node
                        ///< was *given* by its parent (or, for a self-healed
                        ///< root, whatever the ambient avail happened to be),
                        ///< not necessarily how much of it children actually
                        ///< used. See `content_extent` for that.
  vec2f content_extent; ///< For `VerticalLayout`/`HorizontalLayout` only: how
                         ///< much space this node's own children actually
                         ///< consumed after arrangement (<= `arranged_size`
                         ///< on each axis). Equals `arranged_size` whenever a
                         ///< stretch/fill child soaks up the remainder (the
                         ///< common case for a real Layout row/column), but
                         ///< can be much smaller when a node self-heals in a
                         ///< context with no meaningful bound (e.g. inside a
                         ///< Table cell, where the ambient available height
                         ///< is "however much of the table's scroll region is
                         ///< left", not this node's own row) and none of its
                         ///< children stretch to fill it. This -- not
                         ///< `arranged_size` -- is what render_vertical_
                         ///< layout()/render_horizontal_layout() size their
                         ///< own self-managed `BeginChild()` wrap to, so a
                         ///< self-healed row with no stretch child doesn't
                         ///< balloon its own panel out to the whole ambient
                         ///< avail.
  int arranged_frame = -1; ///< `ImGui::GetFrameCount()` at the last arrange
                            ///< write; -1 means "never arranged".
  vec2f clip_size; ///< See `ui_element::clip_size()`.
  vec2f clip_metric; ///< What `clip_size` is valid for.
};

/**
 * @brief Smart pointer for wish UI elements; inherits `std::shared_ptr<ui_element>`.
 *
 * All standard shared-pointer operations (`->`, `*`, `bool`, `get()`,
 * comparisons, `reset()`, `swap()`, …) are inherited.  Two extras are added:
 *   - `operator[]` so field assignments read as `ptr["key"_key] = val`
 *     rather than `(*ptr)["key"_key] = val`.
 *   - Implicit conversion to `bison::dynamic_ptr` for storage in bison fields.
 */
class ui_element_ptr : public std::shared_ptr<ui_element> {
 public:
  using std::shared_ptr<ui_element>::shared_ptr;
  using std::shared_ptr<ui_element>::operator=;

  ui_element_ptr(const std::shared_ptr<ui_element>& that);
  ui_element_ptr(std::shared_ptr<ui_element>&& that);

  /// @brief Construct by upgrading a plain bison::dynamic rvalue into a ui_element.
  ///
  /// Always produces a plain `ui_element`, even for a class registered with a
  /// more-derived factory (e.g. `"TableRow"` -> `ui_table_row`). Prefer
  /// `ui_element_ptr::create()` for runtime-constructed nodes (e.g. table rows
  /// rebuilt from data) so the resulting object matches the C++ type any
  /// render code may `static_cast` it to; this constructor exists for classes
  /// intentionally registered with `dynamic::make_factory<ui_element>()`.
  explicit ui_element_ptr(bison::dynamic&& base);

  /// @brief Instantiate a registered class through its factory (see
  /// `bison::dynamic::create_instance()`), producing the actual registered
  /// C++ type (e.g. `ui_table_row` for `"TableRow"`) rather than a plain
  /// `ui_element`. Use this instead of the `dynamic&&` constructor above for
  /// any class that may have a typed factory -- code that later
  /// `static_cast`s a child to its typed subclass (e.g. `render_table`'s
  /// `static_cast<const ui_table_row&>`) relies on the object actually being
  /// that type, not just carrying the right `CLASS` field value.
  static ui_element_ptr create(bison::key_t ns, bison::key_t klass) {
    return ui_element_ptr{std::static_pointer_cast<ui_element>(
        std::shared_ptr<bison::dynamic>(bison::dynamic::create_instance(ns, klass)))};
  }

  /// @brief Field access: `ptr["key"_key] = value` without needing `(*ptr)`.
  template <typename K>
  decltype(auto) operator[](K key) const {
    return (**this)[key];
  }

  /// @brief Implicit conversion to bison::dynamic_ptr for field assignments
  ///        and bison APIs that store elements by dynamic_ptr.
  operator bison::dynamic_ptr() const; // NOLINT(google-explicit-constructor)
};

/**
 * @brief Typed base class for all wish UI elements.
 *
 * Inherits from `bison::cloneable_dynamic<ui_element>` (rather than
 * `bison::dynamic` directly) so that cloning a tree of `ui_element`s — e.g.
 * `bison::dynamic::clone()`/`clone_ptr()` on a nested `dynamic_ptr` field —
 * reconstructs `ui_element` instances at every level instead of slicing them
 * down to plain `dynamic`, which would break `dynamic_cast<ui_element*>`
 * (used by `for_each_child_ordered`) on the clone. See
 * `bison::cloneable_dynamic` for how the mixin works.
 *
 * Instances are created by `ui_importer` via
 * `bison::dynamic::instantiate<ui_element>(...)`.
 */
class ui_element : public bison::cloneable_dynamic<ui_element> {
 public:
  /**
   * @brief Construct a `ui_element` by moving a plain `dynamic` into it.
   *
   * Used by `dynamic::instantiate<ui_element>()` to upgrade the base object
   * returned by the non-template overload.
   *
   * @param base  `dynamic` object produced by `dynamic::instantiate(ns, klass)`.
   */
  explicit ui_element(bison::dynamic&& base);

  /**
   * @brief Deep-clone this element, then rebuild its (and every descendant's)
   *        render-order cache.
   *
   * `bison::cloneable_dynamic<ui_element>::clone_ptr()` would otherwise be
   * inherited as-is: it copies fields via `clone_into()` -- recursing into
   * "children" and cloning each descendant's most-derived type -- but
   * `resolved_children_order_`/`has_resolved_children_order_` are plain
   * (non-field) members that `clone_into()` never touches, so a freshly
   * cloned node always starts with `has_resolved_children_order_ = false`.
   * `for_each_child_ordered()` then silently falls back to hash-sorted map
   * order on the entire cloned subtree. This matters in practice because
   * `ui_template::do_instantiate()` (`ui_template.cpp`) builds every
   * template-instantiated tree -- e.g. the whole widget-demo UI -- via
   * exactly this clone path. `clone_into()` clones children bottom-up (a
   * child's `clone_ptr()` returns before its parent's `clone_into()` call
   * returns), so calling `refresh_children_order()` here, after
   * `clone_into()`, is enough to fix this node; each descendant fixes
   * itself the same way as its own `clone_ptr()` unwinds.
   */
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_element>(bison::dynamic{})};
    clone_into(*result);
    static_cast<ui_element&>(*result).refresh_children_order();
    return result;
  }

  /**
   * @brief Rebuild the render-order cache from children's `order` fields.
   *
   * Reads each child's `order` field, stable-sorts the children ascending, and
   * writes the result to `__children_order__` on this element.  Called
   * automatically at import time; call again after mutating any child's `order`
   * field at runtime.
   */
  void refresh_children_order();

  /**
   * @brief Iterate children in render order.
   *
   * Uses the cache built by `refresh_children_order` when available; falls back
   * to hash-sorted map order otherwise.  Children that are not `ui_element`
   * instances (e.g. in manually-constructed trees) are silently skipped.
   *
   * A template (rather than a `std::function` parameter) because this is called
   * 1-3x per node per frame during measure/arrange/render: a `std::function`
   * temporary forced a type-erased indirect call (and, for a lambda capturing
   * more than the small-object buffer, a heap allocation) on the hottest path
   * in the renderer. Matches `bison::dynamic::forEach`/`forEachChild`.
   *
   * @param fn  Called as `fn(bison::key_t, ui_element&)` for each child in
   *            render order.
   */
  template <typename F>
  void for_each_child_ordered(F&& fn) const {
    bison::field* children_field = cached_field(children_field_, bison::key_t{"children"});
    if (!children_field || !children_field->is<bison::dynamic_ptr>())
      return;
    const auto& children = children_field->as<bison::dynamic_ptr>();
    if (!children)
      return;

    if (has_resolved_children_order_) {
      // Cache built by refresh_children_order() -- already in render order,
      // already resolved to live ui_element_ptrs. No further field lookups.
      for (auto& [key, elem] : resolved_children_order_) {
        if (elem)
          fn(key, *elem);
      }
      return;
    }

    // Fallback: no cache -- use forEachChild<ui_element> (hash-sorted order).
    children->template forEachChild<ui_element>(std::forward<F>(fn));
  }

  /// @brief True if this node has at least one `ui_element` child. O(1) on the
  ///        common (resolved-order-cache present) path -- avoids a full
  ///        `for_each_child_ordered` walk at the "probe then iterate" call
  ///        sites (`render_selectable()`, `render_node()`'s Selectable check).
  bool has_children() const {
    if (has_resolved_children_order_)
      return !resolved_children_order_.empty();
    bool any = false;
    for_each_child_ordered([&](bison::key_t, ui_element&) { any = true; });
    return any;
  }

  /// @brief Number of `ui_element` children when the resolved-order cache is
  ///        present, else `0`. Intended only as a `vector::reserve` hint in
  ///        the layout arrange functions -- `0` simply means "no hint".
  std::size_t resolved_child_count() const {
    return has_resolved_children_order_ ? resolved_children_order_.size() : 0;
  }

  /// @brief True if a direct child has class `MenuBar` -- cached (lazily
  ///        computed once, invalidated by `refresh_children_order()`), so
  ///        `render_window()`/`render_dockspace_viewport()` don't rescan every
  ///        child every frame just to decide `ImGuiWindowFlags_MenuBar`.
  bool has_menu_bar_child() const {
    if (has_menu_bar_child_ < 0) {
      has_menu_bar_child_ = 0;
      for_each_child_ordered([&](bison::key_t, ui_element& child) {
        if (child.class_key() == bison::key_t{"MenuBar"})
          has_menu_bar_child_ = 1;
      });
    }
    return has_menu_bar_child_ != 0;
  }

  // ── Hot field pointer cache ─────────────────────────────────────────────────
  //
  // Lazily-cached `field*` pointers for hot fields read on (nearly) every
  // node in every measure/arrange/render pass. Caches the *pointer* returned
  // by `findField()`, not the field's value: `bison::dynamic` never erases a
  // named-key field once created (only numeric/array-index entries, via
  // `erase(size_t)`/`clear()`), and `fields_` is a node-based `std::map`, so
  // a named field's address is stable for the object's lifetime. Reading
  // through the cached pointer always observes the current value, so this
  // needs no invalidation logic on write, no matter which of `dynamic`'s
  // several independent write paths touched the field. See `CLAUDE.md`'s
  // "Performance: hot-path bison::dynamic field access" section before
  // adding more of these.
  //
  // `cached_field()`/`cached_field_or()` below factor out the boilerplate
  // shared by every accessor: resolve `findField()` at most once (caching
  // whatever it returns, including null -- a field that doesn't exist yet
  // gets a fresh lookup attempt on each call until it does), then either
  // hand back the raw `field*` (for callers with their own is<T>()/emptiness
  // logic, e.g. `profiler_marker()`) or a `T` with a default substituted for
  // "absent or wrong type" (the common case). These are generic across any
  // field, not just the ones cached here -- reuse them for the next hot
  // field found, rather than hand-rolling the pattern again.

  /// @brief Resolve and cache `findField(key)` in `*cache`, reusing it on
  ///        every later call. `*cache` must be a `mutable field*` member
  ///        dedicated to this one field.
  bison::field* cached_field(bison::field*& cache, bison::key_t key) const {
    if (!cache)
      cache = findField(key);
    return cache;
  }

  /// @brief Like `cached_field()`, but never returns null: a field absent
  ///        from this instance and its prototype chain is created (as an
  ///        empty entry) via `operator[]` and cached. For hot *write* paths
  ///        that stamp a field on (nearly) every node every frame -- e.g.
  ///        `report_self_rect()`'s per-frame window-rect fields. `const`
  ///        (writing through a `mutable field*` cache into the `mutable`
  ///        `fields_` map) so it stays callable through the `const
  ///        ui_element&` every `render_*` function receives.
  bison::field* ensured_field(bison::field*& cache, bison::key_t key) const {
    if (!cache)
      cache = &(const_cast<ui_element&>(*this))[key];
    return cache;
  }

  /// @brief Like `cached_field()`, but returns the field's value as `T`
  ///        (via `field::get_as<T>()`, which cross-type-converts -- e.g. a
  ///        JSON integer literal like `"width": -1` is stored as an
  ///        `int32_t` field, and a `float`-typed accessor must still see
  ///        `-1.0f`, not silently fall back to @p default_value), or
  ///        @p default_value if the field is absent. Matches
  ///        `dynamic::get_as<T>(key, default_value)`'s semantics exactly --
  ///        including throwing for a genuinely incompatible stored type --
  ///        so callers migrating from `get_as()` to a cached accessor see
  ///        no behavior change.
  template <typename T>
  T cached_field_or(bison::field*& cache, bison::key_t key, T default_value) const {
    bison::field* f = cached_field(cache, key);
    return f ? f->get_as<T>() : default_value;
  }

  /// @brief Like `cached_field_or()`, but for a field storing a
  ///        `std::vector<T>` that hot code needs to iterate without
  ///        copying (e.g. plot series data). Returns `nullptr` if the field
  ///        is absent or not exactly a `std::vector<T>` -- unlike
  ///        `cached_field_or()`, there is no cross-type coercion for
  ///        vectors, matching the pre-refactor `vec_field()`/
  ///        `i32_vec_field()` helpers this replaces.
  template <typename T>
  const std::vector<T>* cached_vector_field(bison::field*& cache, bison::key_t key) const {
    bison::field* f = cached_field(cache, key);
    return (f && f->is<std::vector<T>>()) ? &f->as<std::vector<T>>() : nullptr;
  }

  /// @brief Like `cached_field_or<std::string>()`, but returns a `const
  ///        std::string&` bound directly to the stored field value -- no
  ///        copy. Returns a reference to a shared empty string when the
  ///        field is absent or does not currently hold a `std::string`.
  ///
  /// Unlike `cached_field_or()` there is **no** cross-type coercion: only use
  /// this for a field whose stored type is always `std::string`. Intended for
  /// hot accessors (`path`, `tooltip`, `font_path`, a leaf's `text`/`label`,
  /// ...) read once per node per frame and only ever `.c_str()`'d, compared,
  /// or `.empty()`-tested -- the by-value `cached_field_or<std::string>()`
  /// form copied the string on every such call. The returned reference is
  /// valid for the node's lifetime (a named field's address is stable -- see
  /// the `cached_field()` note above; the empty-string fallback is a
  /// function-local `static`).
  const std::string& cached_field_str(bison::field*& cache, bison::key_t key) const {
    static const std::string kEmpty;
    bison::field* f = cached_field(cache, key);
    return (f && f->is<std::string>()) ? f->as<std::string>() : kEmpty;
  }

  /// @brief Cached `as<key_t>(dynamic::CLASS)`. CLASS is set exactly once
  ///        per instance, inside `bison::dynamic::instantiate()`, and never
  ///        reassigned afterward in production code.
  bison::key_t class_key() const { return cached_field_or<bison::key_t>(class_field_, dynamic::CLASS, bison::key_t{}); }

  /// @brief Cached `get_as<bool>("visible"_key, true)`.
  bool visible() const { return cached_field_or<bool>(visible_field_, bison::key_t{"visible"}, true); }

  /// @brief Cached `findField("__path__"_key)`'s string value, or `""` if
  ///        absent -- e.g. a form-generated node with no RMI identity of its
  ///        own (see `stable_id()` in `src/imgui/imgui_ui_renderer.cpp`).
  std::string path() const { return cached_field_or<std::string>(path_field_, bison::key_t{"__path__"}, std::string{}); }

  /// @brief Zero-copy form of `path()` -- see `cached_field_str()`. Read on
  ///        every node every frame by `stable_id()`.
  const std::string& path_ref() const { return cached_field_str(path_field_, bison::key_t{"__path__"}); }

  /// @brief Cached `get_as<key_t>("__wish_id"_key, key_t{})`.
  bison::key_t wish_id() const {
    return cached_field_or<bison::key_t>(wish_id_field_, bison::key_t{"__wish_id"}, bison::key_t{});
  }

  /// @brief Cached `get_as<std::string>("font_path"_key, "")`.
  std::string font_path() const {
    return cached_field_or<std::string>(font_path_field_, bison::key_t{"font_path"}, std::string{});
  }

  /// @brief Zero-copy form of `font_path()` -- see `cached_field_str()`. Read
  ///        on every node every frame by `resolve_element_font()`.
  const std::string& font_path_ref() const { return cached_field_str(font_path_field_, bison::key_t{"font_path"}); }

  /// @brief Cached `get_as<float>("font_size"_key, 0.0f)`.
  float font_size() const { return cached_field_or<float>(font_size_field_, bison::key_t{"font_size"}, 0.0f); }

  /// @brief Cached `get_as<bool>("__wish_highlight__"_key, false)`.
  bool highlight() const {
    return cached_field_or<bool>(highlight_field_, bison::key_t{"__wish_highlight__"}, false);
  }

  /// @brief Cached `get_as<std::string>("tooltip"_key, "")`. When non-empty,
  ///        `imgui_renderer::render_node()` shows it via `ImGui::SetTooltip()`
  ///        whenever this element is hovered. Read once per node per render
  ///        pass, so cached like every other hot field here.
  std::string tooltip() const {
    return cached_field_or<std::string>(tooltip_field_, bison::key_t{"tooltip"}, std::string{});
  }

  /// @brief Zero-copy form of `tooltip()` -- see `cached_field_str()`. Read on
  ///        every node every frame by `handle_tooltip()`.
  const std::string& tooltip_ref() const { return cached_field_str(tooltip_field_, bison::key_t{"tooltip"}); }

  /// @brief Cached, non-empty `"profiler_marker"` string, or `nullptr` if
  ///        the field is absent, not a string, or empty. Returns a raw
  ///        pointer (rather than going through `cached_field_or()`) because
  ///        callers need "absent" and "present but empty" to both mean "no
  ///        marker", matching `BISON_TRACE_SCOPE`'s `const char*` contract.
  const std::string* profiler_marker() const {
    bison::field* f = cached_field(profiler_marker_field_, bison::key_t{"profiler_marker"});
    return (f && f->is<std::string>() && !f->as<std::string>().empty()) ? &f->as<std::string>() : nullptr;
  }

  /// @brief Cached `get_as<float>("width"_key, def)`. Most widgets store
  ///        `width` as `float`; use `width_i()` for widgets (window,
  ///        dockspace) that store it as `int32_t` -- both accessors share
  ///        one cached `field*`, since the cache only pins the field's
  ///        location, not its stored type. `def` lets each call site match
  ///        its previous `get_as()` default.
  float width(float def = 0.0f) const { return cached_field_or<float>(width_field_, bison::key_t{"width"}, def); }

  /// @brief Cached `get_as<int32_t>("width"_key, def)`. See `width()`.
  int32_t width_i(int32_t def = 0) const {
    return cached_field_or<int32_t>(width_field_, bison::key_t{"width"}, def);
  }

  /// @brief Cached `get_as<float>("height"_key, def)`. See `width()` for
  ///        why this shares a cache with `height_i()`.
  float height(float def = 0.0f) const { return cached_field_or<float>(height_field_, bison::key_t{"height"}, def); }

  /// @brief Cached `get_as<int32_t>("height"_key, def)`. See `height()`.
  int32_t height_i(int32_t def = 0) const {
    return cached_field_or<int32_t>(height_field_, bison::key_t{"height"}, def);
  }

  /// @brief Cached `get_as<float>("weight"_key, def)`.
  float weight(float def = 0.0f) const { return cached_field_or<float>(weight_field_, bison::key_t{"weight"}, def); }

  /// @brief Cached `get_as<float>("spacing"_key, def)`.
  float spacing(float def = 0.0f) const {
    return cached_field_or<float>(spacing_field_, bison::key_t{"spacing"}, def);
  }

  /// @brief Cached `get_as<bool>("scroll"_key, def)`. When true on a
  ///        `VerticalLayout` (or a `TabItem`), the layout's children render
  ///        inside their own vertically-scrolling child region sized to the
  ///        available height, instead of overflowing/clipping the enclosing
  ///        window -- see `render_vertical_layout()`/`render_tab_item()`.
  bool scroll(bool def = false) const {
    return cached_field_or<bool>(scroll_field_, bison::key_t{"scroll"}, def);
  }

  /// @brief Cached `get_as<bool>("card"_key, def)`. When true on a
  ///        `VerticalLayout`/`HorizontalLayout`, its children render on a
  ///        rounded, filled, bordered panel inset by `padding` -- read by
  ///        the layout measure/arrange/render passes for every layout node.
  bool card(bool def = false) const {
    return cached_field_or<bool>(card_field_, bison::key_t{"card"}, def);
  }

  /// @brief Padding of a `card` layout (0 when it isn't one).
  float card_padding() const {
    return card() ? std::max(0.0f, get_as<float>(bison::key_t{"padding"}, 12.0f)) : 0.0f;
  }

  // ── Drag & drop ───────────────────────────────────────────────────────────
  //
  // `handle_drag_drop()` (`src/imgui/imgui_renderer.cpp`) is called for every
  // node on every frame, and read `"drag_type"`/`"drag_payload"`/`"drop_type"`
  // off each one -- three `get_as<std::string>()` map lookups per node per
  // frame even though the overwhelming majority of nodes set none of them.
  // Cached like every other hot field.

  /// @brief Cached `get_as<std::string>("drag_type"_key, "")`.
  std::string drag_type() const {
    return cached_field_or<std::string>(drag_type_field_, bison::key_t{"drag_type"}, std::string{});
  }
  /// @brief Cached `get_as<std::string>("drag_payload"_key, "")`.
  std::string drag_payload() const {
    return cached_field_or<std::string>(drag_payload_field_, bison::key_t{"drag_payload"}, std::string{});
  }
  /// @brief Cached `get_as<std::string>("drop_type"_key, "")`.
  std::string drop_type() const {
    return cached_field_or<std::string>(drop_type_field_, bison::key_t{"drop_type"}, std::string{});
  }

  /// @brief Zero-copy forms of the three drag/drop accessors -- see
  ///        `cached_field_str()`. `handle_drag_drop()` reads all three on
  ///        every node every frame just to `.empty()`-test them.
  const std::string& drag_type_ref() const { return cached_field_str(drag_type_field_, bison::key_t{"drag_type"}); }
  const std::string& drag_payload_ref() const {
    return cached_field_str(drag_payload_field_, bison::key_t{"drag_payload"});
  }
  const std::string& drop_type_ref() const { return cached_field_str(drop_type_field_, bison::key_t{"drop_type"}); }

  // ── Self-reported window / group rect ─────────────────────────────────────
  //
  // The four classes that open their own real ImGui window or `BeginChild`
  // (Window, DockSpaceViewport, VerticalLayout, HorizontalLayout) stamp their
  // own screen-space rect here every frame via `report_self_rect()`
  // (`src/imgui/imgui_ui_renderer.cpp`); `imgui_renderer::render_node()` reads
  // it straight back the same frame as the authoritative rect for those
  // classes (a `BeginGroup()/EndGroup()` wrap around their dispatch call
  // cannot see across the `Begin()/End()` / `BeginChild()/EndChild()`
  // boundary). Both the write and the read run per frame on every such
  // container, so both go through cached `field*`s -- four named keys that,
  // once created, are never erased, exactly like every other hot field here.

  /// @brief Stamp this frame's self-reported rect (screen-space top-left
  ///        @p pos and @p size). `const` for the same reason as the layout
  ///        stash setters below.
  void set_self_rect(vec2f pos, vec2f size) const {
    *ensured_field(win_rect_x_field_, bison::key_t{"__wish_win_rect_x__"}) = pos.x;
    *ensured_field(win_rect_y_field_, bison::key_t{"__wish_win_rect_y__"}) = pos.y;
    *ensured_field(win_rect_w_field_, bison::key_t{"__wish_win_rect_w__"}) = size.x;
    *ensured_field(win_rect_h_field_, bison::key_t{"__wish_win_rect_h__"}) = size.y;
  }

  /// @brief Read back the rect stamped by `set_self_rect()`. Returns `false`,
  ///        leaving @p pos / @p size untouched, when any component is absent
  ///        or not a `float` -- the expected path for a VerticalLayout/
  ///        HorizontalLayout with a degenerate (<=0) self size that skipped
  ///        its own `BeginChild()`/`set_self_rect()` this frame.
  bool self_rect(vec2f& pos, vec2f& size) const {
    const bison::field* x = cached_field(win_rect_x_field_, bison::key_t{"__wish_win_rect_x__"});
    const bison::field* y = cached_field(win_rect_y_field_, bison::key_t{"__wish_win_rect_y__"});
    const bison::field* w = cached_field(win_rect_w_field_, bison::key_t{"__wish_win_rect_w__"});
    const bison::field* h = cached_field(win_rect_h_field_, bison::key_t{"__wish_win_rect_h__"});
    if (!x || !x->is<float>() || !y || !y->is<float>() || !w || !w->is<float>() || !h || !h->is<float>())
      return false;
    pos = {x->as<float>(), y->as<float>()};
    size = {w->as<float>(), h->as<float>()};
    return true;
  }

  // ── Layout stash ──────────────────────────────────────────────────────────
  //
  // Native C++ accessors for the transient per-frame geometry described by
  // `layout_stash` above. Every wish widget class's `addClass(...)`
  // registration already passes `dynamic::make_factory<ui_element>(...)` as
  // its factory, so every instantiated widget is already a real
  // `ui_element*` -- this state belongs here, plain and typed, rather than
  // round-tripped through the generic `std::map<key_t,field>` dynamic-field
  // store reserved for genuinely RMI-visible fields. All setters are `const`
  // (writing through the `mutable` `layout_stash_` member below) so they can
  // be called through the same `const ui_element&` every `render_*` function
  // already receives, with no `const_cast` needed.

  /// @brief Node's own natural size, as of the last measure pass.
  vec2f measured_size() const { return layout_stash_.measured; }
  /// @brief Record this frame's measured natural size.
  /// @param size   Node's own natural size.
  /// @param frame  `ImGui::GetFrameCount()` at write time; drives
  ///               `is_measure_fresh()`.
  void set_measured_size(vec2f size, int frame) const {
    layout_stash_.measured = size;
    layout_stash_.measured_frame = frame;
  }

  /// @brief This node's real, ImGui-computed item rect size from the last
  ///        time it was actually rendered. See `layout_stash::
  ///        last_rendered_size`'s doc comment.
  vec2f last_rendered_size() const { return layout_stash_.last_rendered_size; }
  /// @brief Record this node's real rendered size (called generically for
  ///        every node by `imgui_renderer::render_node()`, not per-class).
  void set_last_rendered_size(vec2f size) const { layout_stash_.last_rendered_size = size; }

  /// @brief Resolved top-left from the last arrange pass, relative to the
  ///        parent's content-region cursor-start origin.
  vec2f arranged_pos() const { return layout_stash_.arranged_pos; }
  /// @brief Resolved content box size from the last arrange pass.
  vec2f arranged_size() const { return layout_stash_.arranged_size; }
  /// @brief Record this frame's resolved arrange geometry.
  /// @param pos    Resolved top-left, relative to the parent's
  ///               content-region cursor-start origin.
  /// @param size   Resolved content box size.
  /// @param frame  `ImGui::GetFrameCount()` at write time; drives
  ///               `is_arrange_fresh()`.
  void set_arranged_rect(vec2f pos, vec2f size, int frame) const {
    layout_stash_.arranged_pos = pos;
    layout_stash_.arranged_size = size;
    layout_stash_.arranged_frame = frame;
  }

  /// @brief True once `set_arranged_rect()` has been called at least once
  ///        (any frame, not just this one) -- distinguishes "never arranged"
  ///        from a legitimate `arranged_pos()`/`arranged_size()` of `{0,0}`.
  bool has_arranged() const { return layout_stash_.arranged_frame >= 0; }

  /// @brief How much space this `VerticalLayout`/`HorizontalLayout` node's
  ///        own children actually consumed after arrangement -- see
  ///        `layout_stash::content_extent`'s doc comment for why this can
  ///        differ from `arranged_size()`. Meaningless (default `{0,0}`) for
  ///        any other class.
  vec2f content_extent() const { return layout_stash_.content_extent; }
  /// @brief Record this frame's actual content extent (see `content_extent()`).
  void set_content_extent(vec2f extent) const { layout_stash_.content_extent = extent; }

  /// @brief True when this node's arrange stash was written during
  ///        @p current_frame.
  ///
  /// Lets `ensure_arranged()` (`src/imgui/imgui_layout.cpp`) distinguish "an
  /// ancestor's top-down pass already resolved this node this frame" from a
  /// stale leftover from a frame where an ancestor `Window`/`TreeNode` was
  /// collapsed or not rendered -- a stale rect must never be trusted.
  bool is_arrange_fresh(int current_frame) const { return layout_stash_.arranged_frame == current_frame; }

  /// @brief True when this node's measured-size stash was written during
  ///        @p current_frame.
  ///
  /// Lets `ensure_arranged()` (`src/imgui/imgui_layout.cpp`) skip a
  /// redundant `measure_node()` walk of this subtree when an enclosing
  /// layout's own measure pass already reached it earlier this frame -- only
  /// the `arrange_node()` call still needs to run. See `src/imgui/DESIGN.md`'s "ensure_arranged() -- the
  /// self-heal mechanism" section.
  bool is_measure_fresh(int current_frame) const { return layout_stash_.measured_frame == current_frame; }

  /// @brief Size this table row or WrapLayout tile had when it was last
  ///        drawn, or null when it was not drawn yet or under another
  ///        @p metric (`clip_metric()`, `src/imgui/imgui_clip.hpp`).
  const vec2f* clip_size(vec2f metric) const {
    const bool valid = layout_stash_.clip_size.y > 0.0f && layout_stash_.clip_metric.x == metric.x &&
        layout_stash_.clip_metric.y == metric.y;
    return valid ? &layout_stash_.clip_size : nullptr;
  }
  void set_clip_size(vec2f size, vec2f metric) const {
    layout_stash_.clip_size = size;
    layout_stash_.clip_metric = metric;
  }

 private:
  mutable bison::field* class_field_ = nullptr;
  mutable bison::field* visible_field_ = nullptr;
  mutable bison::field* path_field_ = nullptr;
  mutable bison::field* wish_id_field_ = nullptr;
  mutable bison::field* font_path_field_ = nullptr;
  mutable bison::field* font_size_field_ = nullptr;
  mutable bison::field* highlight_field_ = nullptr;
  mutable bison::field* tooltip_field_ = nullptr;
  mutable bison::field* profiler_marker_field_ = nullptr;
  mutable bison::field* width_field_ = nullptr;
  mutable bison::field* height_field_ = nullptr;
  mutable bison::field* weight_field_ = nullptr;
  mutable bison::field* spacing_field_ = nullptr;
  mutable bison::field* scroll_field_ = nullptr;
  mutable bison::field* card_field_ = nullptr;
  mutable bison::field* drag_type_field_ = nullptr;
  mutable bison::field* drag_payload_field_ = nullptr;
  mutable bison::field* drop_type_field_ = nullptr;
  mutable bison::field* win_rect_x_field_ = nullptr;
  mutable bison::field* win_rect_y_field_ = nullptr;
  mutable bison::field* win_rect_w_field_ = nullptr;
  mutable bison::field* win_rect_h_field_ = nullptr;
  mutable layout_stash layout_stash_;

  // ── for_each_child_ordered() cache ──────────────────────────────────────
  //
  // `children_field_` caches the "children" findField() lookup shared by
  // both `refresh_children_order()` and `for_each_child_ordered()`.
  // `resolved_children_order_` caches the actual (key, ui_element_ptr)
  // pairs in render order, rebuilt by `refresh_children_order()` -- so
  // `for_each_child_ordered()` (called 1-3x per node per frame during
  // measure/arrange/render) iterates it directly with zero further
  // findField() calls, instead of re-resolving every child's field* from
  // "children" via `children->findField(child_key)` on every call. Holds
  // `ui_element_ptr` (not a raw pointer) so each cached child stays alive
  // between refreshes, matching the existing contract that callers re-run
  // `refresh_children_order()` after structurally adding/removing children
  // (see `file_dialog.cpp`, `properties_dialog.cpp`). `__children_order__`
  // is still written to a field for any external/observability consumers,
  // but `for_each_child_ordered()` no longer reads it back.
  mutable bison::field* children_field_ = nullptr;
  mutable std::vector<std::pair<bison::key_t, ui_element_ptr>> resolved_children_order_;
  mutable bool has_resolved_children_order_ = false;

  /// -1 = not yet computed, 0/1 = cached result of `has_menu_bar_child()`.
  /// Reset to -1 by `refresh_children_order()` when the child set changes.
  mutable std::int8_t has_menu_bar_child_ = -1;
};

/**
 * @brief CRTP mixin fixing clone-slicing one level below
 *        `bison::cloneable_dynamic<Derived>`.
 *
 * `bison::cloneable_dynamic<ui_element>::clone_ptr()` (inherited by every
 * `ui_element` subclass) hardcodes `std::make_shared<ui_element>(...)` --
 * correct for plain `ui_element` instances, but it slices any further
 * subclass (e.g. `ui_button`) down to base `ui_element` when cloned, which
 * is exactly what `ui_template.cpp`'s prototype instantiation does on every
 * `"instantiate"_key` call. A subsequent `static_cast<const ui_button&>`
 * on the clone (as every per-class `render_*` function now performs) is
 * then undefined behavior.
 *
 * Deriving a leaf class from `cloneable_ui_element<Leaf, Base>` instead of
 * `Base` directly overrides `clone_ptr()` to reconstruct the correct
 * concrete `Leaf` type, while still cloning through `Base`'s (and
 * `dynamic`'s) field map via `clone_into()`.
 *
 * @tparam Derived  The concrete leaf class being defined.
 * @tparam Base     Immediate base class (defaults to `ui_element`; use
 *                   e.g. `ui_root` or `form` for classes deeper in the
 *                   hierarchy).
 */
template <typename Derived, typename Base = ui_element>
class cloneable_ui_element : public Base {
 public:
  explicit cloneable_ui_element(bison::dynamic&& base) : Base(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<Derived>(bison::dynamic{})};
    this->clone_into(*result);
    // Rebuild the render-order cache on the clone -- see ui_element::
    // clone_ptr()'s doc comment for why this is required after clone_into().
    static_cast<ui_element&>(*result).refresh_children_order();
    return result;
  }
};

// ── Buttons, labels, static text ────────────────────────────────────────────

class ui_button : public cloneable_ui_element<ui_button> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }

  /// @brief Zero-copy form of `label()` (empty-string fallback) -- see
  ///        `cached_field_str()`. `render_button()` reads this every frame.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  /// @brief Zero-copy `icon` (empty fallback) -- see `cached_field_str()`.
  const std::string& icon_ref() const {
    return cached_field_str(icon_field_, bison::key_t{"icon"});
  }
  /// @brief Zero-copy `icon_color` (empty fallback) -- see `cached_field_str()`.
  const std::string& icon_color_ref() const {
    return cached_field_str(icon_color_field_, bison::key_t{"icon_color"});
  }
  /// @brief Zero-copy `shortcut` (empty fallback) -- see `cached_field_str()`.
  const std::string& shortcut_ref() const {
    return cached_field_str(shortcut_field_, bison::key_t{"shortcut"});
  }
  /// @brief Zero-copy `shortcut_scope` ("window"/"app"; empty fallback).
  const std::string& shortcut_scope_ref() const {
    return cached_field_str(shortcut_scope_field_, bison::key_t{"shortcut_scope"});
  }
  /// @brief `checked` (toggle-button pressed look).
  bool checked(bool def = false) const {
    return cached_field_or<bool>(checked_field_, bison::key_t{"checked"}, def);
  }
  /// @brief `enabled` (false grays the button out).
  bool enabled(bool def = true) const {
    return cached_field_or<bool>(enabled_field_, bison::key_t{"enabled"}, def);
  }

 private:
  mutable bison::field* checked_field_ = nullptr;
  mutable bison::field* enabled_field_ = nullptr;
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* icon_field_ = nullptr;
  mutable bison::field* icon_color_field_ = nullptr;
  mutable bison::field* shortcut_field_ = nullptr;
  mutable bison::field* shortcut_scope_field_ = nullptr;
};

/// @brief Invisible keyboard binding (`Shortcut` class): emits `pressed`
///        when its `keys` chord is pressed.
class ui_shortcut : public cloneable_ui_element<ui_shortcut> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  /// @brief Zero-copy `keys` (empty fallback) -- see `cached_field_str()`.
  const std::string& keys_ref() const {
    return cached_field_str(keys_field_, bison::key_t{"keys"});
  }
  bool enabled(bool def = true) const {
    return cached_field_or<bool>(enabled_field_, bison::key_t{"enabled"}, def);
  }
  /// @brief Zero-copy `scope` ("window"/"app"; empty fallback).
  const std::string& scope_ref() const {
    return cached_field_str(scope_field_, bison::key_t{"scope"});
  }

 private:
  mutable bison::field* keys_field_ = nullptr;
  mutable bison::field* enabled_field_ = nullptr;
  mutable bison::field* scope_field_ = nullptr;
};

class ui_label : public cloneable_ui_element<ui_label> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string text(std::string def = {}) const {
    return cached_field_or<std::string>(text_field_, bison::key_t{"text"}, std::move(def));
  }

  /// @brief Zero-copy form of `text()` (empty-string fallback) -- see
  ///        `cached_field_str()`. Labels are the highest-volume node type
  ///        (table cells, `tail` log lines); `render_label()` reads this
  ///        every frame.
  const std::string& text_ref() const { return cached_field_str(text_field_, bison::key_t{"text"}); }

  bool wrap(bool def = false) const { return cached_field_or<bool>(wrap_field_, bison::key_t{"wrap"}, def); }

  /// @brief Resolved text color hex string for the active theme: the
  ///        `text_color_light`/`text_color_dark` variant matching @p is_light
  ///        when set, else the plain `text_color`, else `""`. Zero-copy and
  ///        field-pointer-cached (three `mutable field*`) -- `render_label()`
  ///        calls this every Label every frame; the previous free-function
  ///        `get_theme_color()` did two uncached `findField` + `std::string`
  ///        copies per call.
  const std::string& text_color_ref(bool is_light) const {
    const std::string& variant = is_light
        ? cached_field_str(text_color_light_field_, bison::key_t{"text_color_light"})
        : cached_field_str(text_color_dark_field_, bison::key_t{"text_color_dark"});
    if (!variant.empty())
      return variant;
    return cached_field_str(text_color_field_, bison::key_t{"text_color"});
  }

 private:
  mutable bison::field* text_field_ = nullptr;
  mutable bison::field* wrap_field_ = nullptr;
  mutable bison::field* text_color_field_ = nullptr;
  mutable bison::field* text_color_light_field_ = nullptr;
  mutable bison::field* text_color_dark_field_ = nullptr;
};

class ui_separator_text : public cloneable_ui_element<ui_separator_text> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }

 private:
  mutable bison::field* label_field_ = nullptr;
};

// ── Images, layout ───────────────────────────────────────────────────────────

class ui_image : public cloneable_ui_element<ui_image> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string src(std::string def = {}) const {
    return cached_field_or<std::string>(src_field_, bison::key_t{"src"}, std::move(def));
  }
  /// @brief Zero-copy form of `src()` (empty fallback) -- see `cached_field_str()`.
  const std::string& src_ref() const { return cached_field_str(src_field_, bison::key_t{"src"}); }
  bool auto_size_to_font(bool def = false) const {
    return cached_field_or<bool>(auto_size_to_font_field_, bison::key_t{"__auto_size_to_font__"}, def);
  }
  bool tint_to_text_color(bool def = false) const {
    return cached_field_or<bool>(tint_to_text_color_field_, bison::key_t{"__tint_to_text_color__"}, def);
  }

 private:
  mutable bison::field* src_field_ = nullptr;
  mutable bison::field* auto_size_to_font_field_ = nullptr;
  mutable bison::field* tint_to_text_color_field_ = nullptr;
};

class ui_horizontal_layout : public cloneable_ui_element<ui_horizontal_layout> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string align(std::string def = {}) const {
    return cached_field_or<std::string>(align_field_, bison::key_t{"align"}, std::move(def));
  }

 private:
  mutable bison::field* align_field_ = nullptr;
};

// ── Checkboxes, radio buttons, selectables ──────────────────────────────────

class ui_checkbox : public cloneable_ui_element<ui_checkbox> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  bool value_bool(bool def = false) const { return cached_field_or<bool>(value_field_, bison::key_t{"value"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
};

class ui_radio_button : public cloneable_ui_element<ui_radio_button> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  bool active(bool def = false) const { return cached_field_or<bool>(active_field_, bison::key_t{"active"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* active_field_ = nullptr;
};

class ui_selectable : public cloneable_ui_element<ui_selectable> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  bool selected(bool def = false) const {
    return cached_field_or<bool>(selected_field_, bison::key_t{"selected"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* selected_field_ = nullptr;
};

// ── Sliders, drags ──────────────────────────────────────────────────────────

class ui_slider_float : public cloneable_ui_element<ui_slider_float> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  float value_float(float def = 0.0f) const {
    return cached_field_or<float>(value_field_, bison::key_t{"value"}, def);
  }
  float min_float(float def = 0.0f) const { return cached_field_or<float>(min_field_, bison::key_t{"min"}, def); }
  float max_float(float def = 0.0f) const { return cached_field_or<float>(max_field_, bison::key_t{"max"}, def); }
  std::string format(std::string def = {}) const {
    return cached_field_or<std::string>(format_field_, bison::key_t{"format"}, std::move(def));
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* min_field_ = nullptr;
  mutable bison::field* max_field_ = nullptr;
  mutable bison::field* format_field_ = nullptr;
};

class ui_slider_int : public cloneable_ui_element<ui_slider_int> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  int32_t value_int(int32_t def = 0) const { return cached_field_or<int32_t>(value_field_, bison::key_t{"value"}, def); }
  int32_t min_int(int32_t def = 0) const { return cached_field_or<int32_t>(min_field_, bison::key_t{"min"}, def); }
  int32_t max_int(int32_t def = 0) const { return cached_field_or<int32_t>(max_field_, bison::key_t{"max"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* min_field_ = nullptr;
  mutable bison::field* max_field_ = nullptr;
};

class ui_drag_float : public cloneable_ui_element<ui_drag_float> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  float value_float(float def = 0.0f) const {
    return cached_field_or<float>(value_field_, bison::key_t{"value"}, def);
  }
  float speed(float def = 0.0f) const { return cached_field_or<float>(speed_field_, bison::key_t{"speed"}, def); }
  float min_float(float def = 0.0f) const { return cached_field_or<float>(min_field_, bison::key_t{"min"}, def); }
  float max_float(float def = 0.0f) const { return cached_field_or<float>(max_field_, bison::key_t{"max"}, def); }
  std::string format(std::string def = {}) const {
    return cached_field_or<std::string>(format_field_, bison::key_t{"format"}, std::move(def));
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* speed_field_ = nullptr;
  mutable bison::field* min_field_ = nullptr;
  mutable bison::field* max_field_ = nullptr;
  mutable bison::field* format_field_ = nullptr;
};

class ui_drag_int : public cloneable_ui_element<ui_drag_int> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  int32_t value_int(int32_t def = 0) const { return cached_field_or<int32_t>(value_field_, bison::key_t{"value"}, def); }
  float speed(float def = 0.0f) const { return cached_field_or<float>(speed_field_, bison::key_t{"speed"}, def); }
  int32_t min_int(int32_t def = 0) const { return cached_field_or<int32_t>(min_field_, bison::key_t{"min"}, def); }
  int32_t max_int(int32_t def = 0) const { return cached_field_or<int32_t>(max_field_, bison::key_t{"max"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* speed_field_ = nullptr;
  mutable bison::field* min_field_ = nullptr;
  mutable bison::field* max_field_ = nullptr;
};

// ── Numeric / text inputs ────────────────────────────────────────────────────

class ui_input_int : public cloneable_ui_element<ui_input_int> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  int32_t value_int(int32_t def = 0) const { return cached_field_or<int32_t>(value_field_, bison::key_t{"value"}, def); }
  int32_t step_int(int32_t def = 0) const { return cached_field_or<int32_t>(step_field_, bison::key_t{"step"}, def); }
  int32_t step_fast_int(int32_t def = 0) const {
    return cached_field_or<int32_t>(step_fast_field_, bison::key_t{"step_fast"}, def);
  }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* step_field_ = nullptr;
  mutable bison::field* step_fast_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
};

class ui_input_float : public cloneable_ui_element<ui_input_float> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  float value_float(float def = 0.0f) const {
    return cached_field_or<float>(value_field_, bison::key_t{"value"}, def);
  }
  float step_float(float def = 0.0f) const { return cached_field_or<float>(step_field_, bison::key_t{"step"}, def); }
  float step_fast_float(float def = 0.0f) const {
    return cached_field_or<float>(step_fast_field_, bison::key_t{"step_fast"}, def);
  }
  std::string format(std::string def = {}) const {
    return cached_field_or<std::string>(format_field_, bison::key_t{"format"}, std::move(def));
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* step_field_ = nullptr;
  mutable bison::field* step_fast_field_ = nullptr;
  mutable bison::field* format_field_ = nullptr;
};

class ui_input_text : public cloneable_ui_element<ui_input_text> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  std::string hint(std::string def = {}) const {
    return cached_field_or<std::string>(hint_field_, bison::key_t{"hint"}, std::move(def));
  }
  std::string value_string(std::string def = {}) const {
    return cached_field_or<std::string>(value_field_, bison::key_t{"value"}, std::move(def));
  }
  /// @brief Zero-copy forms of `label()`/`hint()`/`value_string()` (empty
  ///        fallback) -- see `cached_field_str()`. `render_input_text()` reads
  ///        all three every frame.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::string& hint_ref() const { return cached_field_str(hint_field_, bison::key_t{"hint"}); }
  const std::string& value_string_ref() const { return cached_field_str(value_field_, bison::key_t{"value"}); }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  bool multiline(bool def = false) const {
    return cached_field_or<bool>(multiline_field_, bison::key_t{"multiline"}, def);
  }
  int32_t max_length(int32_t def = 256) const {
    return cached_field_or<int32_t>(max_length_field_, bison::key_t{"max_length"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* hint_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* multiline_field_ = nullptr;
  mutable bison::field* max_length_field_ = nullptr;
};

class ui_color_edit : public cloneable_ui_element<ui_color_edit> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  std::vector<float> value_floats() const {
    return cached_field_or<std::vector<float>>(value_field_, bison::key_t{"value"}, std::vector<float>{});
  }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
};

class ui_combo : public cloneable_ui_element<ui_combo> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  int32_t value_int(int32_t def = 0) const { return cached_field_or<int32_t>(value_field_, bison::key_t{"value"}, def); }
  std::string items(std::string def = {}) const {
    return cached_field_or<std::string>(items_field_, bison::key_t{"items"}, std::move(def));
  }
  /// @brief Zero-copy forms of `label()`/`items()` (empty fallback) -- see
  ///        `cached_field_str()`. `render_combo()` reads both every frame.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::string& items_ref() const { return cached_field_str(items_field_, bison::key_t{"items"}); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
  mutable bison::field* items_field_ = nullptr;
};

class ui_progress_bar : public cloneable_ui_element<ui_progress_bar> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  float value_float(float def = 0.0f) const {
    return cached_field_or<float>(value_field_, bison::key_t{"value"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* value_field_ = nullptr;
};

// ── Menus ────────────────────────────────────────────────────────────────────

class ui_menu : public cloneable_ui_element<ui_menu> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  bool enabled(bool def = true) const { return cached_field_or<bool>(enabled_field_, bison::key_t{"enabled"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* enabled_field_ = nullptr;
};

class ui_menu_item : public cloneable_ui_element<ui_menu_item> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  bool enabled(bool def = true) const { return cached_field_or<bool>(enabled_field_, bison::key_t{"enabled"}, def); }
  std::string shortcut(std::string def = {}) const {
    return cached_field_or<std::string>(shortcut_field_, bison::key_t{"shortcut"}, std::move(def));
  }
  bool checked(bool def = false) const { return cached_field_or<bool>(checked_field_, bison::key_t{"checked"}, def); }
  std::string copy_text(std::string def = {}) const {
    return cached_field_or<std::string>(copy_text_field_, bison::key_t{"copy_text"}, std::move(def));
  }
  /// @brief Zero-copy forms of `label()`/`shortcut()`/`copy_text()` (empty
  ///        fallback) -- see `cached_field_str()`. `render_menu_item()` reads
  ///        all three every frame.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::string& shortcut_ref() const { return cached_field_str(shortcut_field_, bison::key_t{"shortcut"}); }
  /// @brief Zero-copy `shortcut_scope` ("window"/"app"; empty fallback).
  const std::string& shortcut_scope_ref() const {
    return cached_field_str(shortcut_scope_field_, bison::key_t{"shortcut_scope"});
  }
  const std::string& copy_text_ref() const { return cached_field_str(copy_text_field_, bison::key_t{"copy_text"}); }
  /// @brief Zero-copy `icon` (empty fallback) -- see `cached_field_str()`.
  const std::string& icon_ref() const {
    return cached_field_str(icon_field_, bison::key_t{"icon"});
  }

 private:
  mutable bison::field* shortcut_scope_field_ = nullptr;
  mutable bison::field* icon_field_ = nullptr;
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* enabled_field_ = nullptr;
  mutable bison::field* shortcut_field_ = nullptr;
  mutable bison::field* checked_field_ = nullptr;
  mutable bison::field* copy_text_field_ = nullptr;
};

class ui_context_menu : public cloneable_ui_element<ui_context_menu> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  /// @brief Whether the menu asks for its items ("opening" event) when it is
  /// about to open, instead of having them all along.
  bool lazy(bool def = false) const { return cached_field_or<bool>(lazy_field_, bison::key_t{"lazy"}, def); }

  /// @brief Records that the user asked for a lazy menu, which opens once it
  /// has children; the request lapses at time @p until (`ImGui::GetTime()`).
  void request_open(double until) const { open_until_ = until; }
  void clear_open_request() const { open_until_.reset(); }
  bool open_requested() const { return open_until_.has_value(); }
  /// @brief Whether a request exists that has not lapsed at time @p now.
  bool open_requested_at(double now) const { return open_until_ && now <= *open_until_; }

 private:
  mutable bison::field* lazy_field_ = nullptr;
  mutable std::optional<double> open_until_;
};

class ui_menu_button : public cloneable_ui_element<ui_menu_button> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  /// @brief Zero-copy `icon` (empty fallback) -- see `cached_field_str()`.
  const std::string& icon_ref() const {
    return cached_field_str(icon_field_, bison::key_t{"icon"});
  }
  /// @brief Zero-copy `shortcut` (empty fallback) -- see `cached_field_str()`.
  const std::string& shortcut_ref() const {
    return cached_field_str(shortcut_field_, bison::key_t{"shortcut"});
  }
  /// @brief Zero-copy `shortcut_scope` ("window"/"app"; empty fallback).
  const std::string& shortcut_scope_ref() const {
    return cached_field_str(shortcut_scope_field_, bison::key_t{"shortcut_scope"});
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* icon_field_ = nullptr;
  mutable bison::field* shortcut_field_ = nullptr;
  mutable bison::field* shortcut_scope_field_ = nullptr;
};

// ── Tabs ─────────────────────────────────────────────────────────────────────

class ui_tab_item : public cloneable_ui_element<ui_tab_item> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  bool closable(bool def = false) const {
    return cached_field_or<bool>(closable_field_, bison::key_t{"closable"}, def);
  }
  // `scroll()` is inherited from `ui_element` (same "children render inside a
  // vertically-scrolling child region" contract for TabItem and VerticalLayout).

  /// @brief True iff @p is_selected differs from the selected state
  /// recorded on the previous call (or this is the first call); always
  /// updates the recorded state. Replaces `"__selected__"`.
  bool toggled_since_last_frame(bool is_selected) const {
    bool was = was_selected_.value_or(is_selected);
    was_selected_ = is_selected;
    return was != is_selected;
  }

  /// @brief Last selected state recorded by toggled_since_last_frame(),
  /// without mutating it. false before the first render.
  bool is_selected() const { return was_selected_.value_or(false); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* closable_field_ = nullptr;
  mutable std::optional<bool> was_selected_;
};

class ui_tab_bar : public cloneable_ui_element<ui_tab_bar> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string id(std::string def = {}) const {
    return cached_field_or<std::string>(id_field_, bison::key_t{"id"}, std::move(def));
  }
  /// @brief Zero-copy form of `id()` (empty fallback -- caller substitutes its
  ///        own default) -- see `cached_field_str()`.
  const std::string& id_ref() const { return cached_field_str(id_field_, bison::key_t{"id"}); }

 private:
  mutable bison::field* id_field_ = nullptr;
};

// ── Splitter ─────────────────────────────────────────────────────────────────

class ui_splitter : public cloneable_ui_element<ui_splitter> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string orientation(std::string def = {}) const {
    return cached_field_or<std::string>(orientation_field_, bison::key_t{"orientation"}, std::move(def));
  }
  float thickness(float def = 0.0f) const {
    return cached_field_or<float>(thickness_field_, bison::key_t{"thickness"}, def);
  }
  float min_pane_size(float def = 20.0f) const {
    return cached_field_or<float>(min_pane_size_field_, bison::key_t{"min_pane_size"}, def);
  }

  /// @brief True the first time this is called, false on every later call.
  /// Replaces `"__splitter_inited__"` -- pure per-frame render bookkeeping
  /// never read outside render_splitter(), so it doesn't need to be a
  /// bison::dynamic field.
  bool consume_init_guard() const {
    if (inited_)
      return false;
    inited_ = true;
    return true;
  }

 private:
  mutable bison::field* orientation_field_ = nullptr;
  mutable bison::field* thickness_field_ = nullptr;
  mutable bison::field* min_pane_size_field_ = nullptr;
  mutable bool inited_ = false;
};

// ── Tree ─────────────────────────────────────────────────────────────────────

class ui_tree_node : public cloneable_ui_element<ui_tree_node> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  bool open(bool def = false) const { return cached_field_or<bool>(open_field_, bison::key_t{"open"}, def); }
  bool leaf(bool def = false) const { return cached_field_or<bool>(leaf_field_, bison::key_t{"leaf"}, def); }
  bool selected(bool def = false) const {
    return cached_field_or<bool>(selected_field_, bison::key_t{"selected"}, def);
  }
  bool open_on_arrow(bool def = false) const {
    return cached_field_or<bool>(open_on_arrow_field_, bison::key_t{"open_on_arrow"}, def);
  }
  bool double_click_toggles(bool def = true) const {
    return cached_field_or<bool>(double_click_toggles_field_, bison::key_t{"double_click_toggles"}, def);
  }
  /// @brief Zero-copy `text_color` (empty: the theme's text color).
  const std::string& text_color_ref() const { return cached_field_str(text_color_field_, bison::key_t{"text_color"}); }
  /// @brief Zero-copy `icon` (empty fallback) -- see `cached_field_str()`.
  const std::string& icon_ref() const { return cached_field_str(icon_field_, bison::key_t{"icon"}); }
  /// @brief `row_buttons`: Button children sit at the right end of the row.
  bool row_buttons(bool def = false) const {
    return cached_field_or<bool>(row_buttons_field_, bison::key_t{"row_buttons"}, def);
  }

  /// @brief True iff @p is_open differs from the open state recorded on the
  /// previous call (or this is the first call); always updates the
  /// recorded state. Replaces `"__open__"`.
  bool toggled_since_last_frame(bool is_open) const {
    bool was = was_open_.value_or(is_open);
    was_open_ = is_open;
    return was != is_open;
  }

  /// @brief True iff the `open` field's value @p want_open differs from the
  /// one seen on the previous call, i.e. the application changed it and the
  /// renderer must force it into ImGui. False on the first call (the initial
  /// value is applied once, ImGui owns the state afterwards). A forced
  /// change is also recorded as the last rendered state, so it does not
  /// read back as a user toggle.
  bool consume_open_change(bool want_open) const {
    bool changed = seen_open_.has_value() && *seen_open_ != want_open;
    seen_open_ = want_open;
    if (changed)
      was_open_ = want_open;
    return changed;
  }
  /// @brief Records that the renderer itself wrote @p is_open back into the
  /// `open` field (a user toggle), so consume_open_change() does not take it
  /// for an application change.
  void note_open_written(bool is_open) const { seen_open_ = is_open; }

  /// @brief True on the first call after `selected` went from false to true
  /// (including a node first rendered while selected).
  bool became_selected(bool is_selected) const {
    bool was = was_selected_;
    was_selected_ = is_selected;
    return is_selected && !was;
  }

  /// @brief Asks for the node to be scrolled into view over the next
  /// @p frames rendered frames (see consume_scroll_frame()).
  void request_scroll_into_view(int frames) const { scroll_frames_ = frames; }
  /// @brief True while a scroll-into-view request has frames left; uses one.
  bool consume_scroll_frame() const {
    if (scroll_frames_ <= 0)
      return false;
    --scroll_frames_;
    return true;
  }

  // ── Skipping a row that is scrolled out of view ───────────────────────────

  /// @brief Records the row as it was drawn: its ImGui id and its size
  /// without the sub-tree, valid for @p metric (see `clip_metric()`).
  void remember_row(uint32_t id, bool leaf, vec2f size, vec2f metric) const {
    row_id_ = id;
    row_leaf_ = leaf;
    row_size_ = size;
    row_metric_ = metric;
  }
  uint32_t row_id() const { return row_id_; }
  vec2f row_size() const { return row_size_; }
  /// @brief Open state of the node when it was last drawn.
  bool was_open() const { return was_open_.value_or(false); }
  /// @brief Whether the row, if out of view, can be left out: its size is
  /// known for @p metric, and neither a new `open`, `leaf` or `selected` value nor a
  /// scroll-into-view request waits to be handled.
  bool can_skip_row(bool want_open, bool leaf, bool is_selected, vec2f metric) const {
    return row_size_.y > 0.0f && row_metric_.x == metric.x && row_metric_.y == metric.y && seen_open_ == want_open &&
        row_leaf_ == leaf && was_selected_ == is_selected && scroll_frames_ <= 0;
  }

 private:
  mutable uint32_t row_id_ = 0;
  mutable bool row_leaf_ = false;
  mutable vec2f row_size_;
  mutable vec2f row_metric_;
  mutable bison::field* double_click_toggles_field_ = nullptr;
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* open_field_ = nullptr;
  mutable bison::field* leaf_field_ = nullptr;
  mutable bison::field* selected_field_ = nullptr;
  mutable bison::field* open_on_arrow_field_ = nullptr;
  mutable bison::field* icon_field_ = nullptr;
  mutable bison::field* text_color_field_ = nullptr;
  mutable bison::field* row_buttons_field_ = nullptr;
  mutable std::optional<bool> was_open_;
  mutable std::optional<bool> seen_open_;
  mutable bool was_selected_ = false;
  mutable int scroll_frames_ = 0;
};

class ui_collapsing_header : public cloneable_ui_element<ui_collapsing_header> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }

  /// @brief Server-authoritative open state (default true). Forced into ImGui
  /// every frame via `ImGuiCond_Always` -- see `render_collapsing_header()`.
  bool open(bool def = true) const {
    return cached_field_or<bool>(open_field_, bison::key_t{"open"}, def);
  }

  /// @brief True iff @p is_open differs from the open state recorded on the
  /// previous call (or this is the first call); always updates the
  /// recorded state. Replaces `"__open__"`.
  bool toggled_since_last_frame(bool is_open) const {
    bool was = was_open_.value_or(is_open);
    was_open_ = is_open;
    return was != is_open;
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* open_field_ = nullptr;
  mutable std::optional<bool> was_open_;
};

// ── Docking, table ───────────────────────────────────────────────────────────

/// @brief Desktop-shell maximize state of an app's top-level window (a
///        `Window` or a `DockSpaceViewport`), set by its title-bar caption
///        buttons. Server-side render bookkeeping only, never a bison field.
struct desktop_maximize_state {
  /// Filling the desktop work area (cannot be moved or resized).
  bool maximized = false;
  /// Set when un-maximized: the next render moves the window back to
  /// `restore_pos`/`restore_size`, then clears it.
  bool restore_pending = false;
  float restore_pos[2] = {0.0f, 0.0f};
  float restore_size[2] = {0.0f, 0.0f};
};

class ui_dockspace_viewport : public cloneable_ui_element<ui_dockspace_viewport> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string id(std::string def = {}) const {
    return cached_field_or<std::string>(id_field_, bison::key_t{"id"}, std::move(def));
  }
  /// @brief Zero-copy form of `id()` (empty fallback) -- see `cached_field_str()`.
  const std::string& id_ref() const { return cached_field_str(id_field_, bison::key_t{"id"}); }
  /// @brief User-facing name shown on the tab/title bar when `embedded` is
  ///        true (falls back to `id()` when empty). Never affects the
  ///        DockSpace/DockBuilder identity, which is always derived from
  ///        `id()` alone -- a nested `DockLayout.target` still names `id()`,
  ///        never this.
  std::string title(std::string def = {}) const {
    return cached_field_or<std::string>(title_field_, bison::key_t{"title"}, std::move(def));
  }
  /// @brief Zero-copy form of `title()` (empty fallback) -- see `cached_field_str()`.
  const std::string& title_ref() const { return cached_field_str(title_field_, bison::key_t{"title"}); }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  bool passthru(bool def = false) const {
    return cached_field_or<bool>(passthru_field_, bison::key_t{"passthru"}, def);
  }
  /// @brief When true, renders as an ordinary dockable window (title bar,
  ///        resizable/movable, auto-docks into whatever dockspace is
  ///        already ambient via `ImGuiCond_FirstUseEver`) instead of a
  ///        fullscreen, `NoDocking` host -- so this element becomes one
  ///        dockable tile among siblings, with its own nested dockspace for
  ///        its children. Lets one app isolate its own dock tree from a
  ///        sibling app sharing the same outer/host dockspace. Default
  ///        false preserves the original fullscreen-host behavior.
  bool embedded(bool def = false) const {
    return cached_field_or<bool>(embedded_field_, bison::key_t{"embedded"}, def);
  }
  /// @brief Show a close button on the frame's title bar; clicking it
  ///        emits `closed`. Desktop mode also offers it from the taskbar.
  bool closable(bool def = false) const {
    return cached_field_or<bool>(closable_field_, bison::key_t{"closable"}, def);
  }

  // ── Desktop shell bookkeeping (server-side only; see window.hpp's
  //    identical accessors). In a desktop, a DockSpaceViewport is an app's
  //    main frame: it floats, and the taskbar minimizes/raises it. ──

  bool minimized() const {
    return minimized_;
  }
  void set_minimized(bool v) const {
    minimized_ = v;
  }
  void request_raise() const {
    raise_requested_ = true;
  }
  bool take_raise_request() const {
    return std::exchange(raise_requested_, false);
  }
  /// @brief Whether its host window (or a window docked in it) had focus
  ///        at its last render.
  bool is_focused() const {
    return focused_;
  }
  void set_focused(bool v) const {
    focused_ = v;
  }
  /// @brief The ImGui dockspace id of its last render (0 before the first),
  ///        kept alive while minimized so docked windows stay docked.
  unsigned int last_dockspace_id() const {
    return last_dockspace_id_;
  }
  void set_last_dockspace_id(unsigned int id) const {
    last_dockspace_id_ = id;
  }
  /// @brief Maximize state driven by the desktop caption buttons.
  desktop_maximize_state& maximize_state() const {
    return maximize_;
  }

  /// @brief Cached `get_as<int32_t>("layout_reset_request"_key, def)`.
  int32_t layout_reset_request(int32_t def = 0) const {
    return cached_field_or<int32_t>(layout_reset_field_, bison::key_t{"layout_reset_request"}, def);
  }
  /// @brief Asks the next render to put the frame's panels back in its
  ///        default `DockLayout` (the caption menu's / taskbar's "Reset
  ///        layout"). Server-side; clients bump `layout_reset_request`.
  void request_layout_reset() const {
    layout_reset_requested_ = true;
  }
  /// @brief True once after request_layout_reset() or after
  ///        `layout_reset_request` changed since the previous call (the
  ///        first call only records the field); clears the request.
  bool take_layout_reset_request() const {
    const int32_t request = layout_reset_request(0);
    const bool changed = seen_layout_reset_.has_value() && *seen_layout_reset_ != request;
    seen_layout_reset_ = request;
    return std::exchange(layout_reset_requested_, false) || changed;
  }

 private:
  mutable desktop_maximize_state maximize_;
  mutable bool layout_reset_requested_ = false;
  mutable std::optional<int32_t> seen_layout_reset_;
  mutable bison::field* layout_reset_field_ = nullptr;
  mutable bool minimized_ = false;
  mutable bool raise_requested_ = false;
  mutable bool focused_ = false;
  mutable unsigned int last_dockspace_id_ = 0;
  mutable bison::field* id_field_ = nullptr;
  mutable bison::field* title_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* passthru_field_ = nullptr;
  mutable bison::field* embedded_field_ = nullptr;
  mutable bison::field* closable_field_ = nullptr;
};

class ui_dockspace : public cloneable_ui_element<ui_dockspace> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string id(std::string def = {}) const {
    return cached_field_or<std::string>(id_field_, bison::key_t{"id"}, std::move(def));
  }
  /// @brief Zero-copy form of `id()` (empty fallback) -- see `cached_field_str()`.
  const std::string& id_ref() const { return cached_field_str(id_field_, bison::key_t{"id"}); }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }

 private:
  mutable bison::field* id_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
};

/// @brief Typed C++ class for the `DockLayout` element -- a declarative
///        default docking arrangement realized once via ImGui's DockBuilder
///        (see `render_dock_layout()` in imgui_ui_renderer.cpp). Its single
///        child is a `DockSplit` or `DockArea` tree.
class ui_dock_layout : public cloneable_ui_element<ui_dock_layout> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  /// @brief Zero-copy form of the `"target"` field: the dockspace id to
  ///        seed. Empty (default) means the ambient host/viewport dockspace.
  const std::string& target_ref() const { return cached_field_str(target_field_, bison::key_t{"target"}); }
  /// @brief Layout revision. Bumping it forces the arrangement to re-apply
  ///        once even over a user's own rearrangement; see
  ///        `render_dock_layout()` / docs/dock-layout.md for the full
  ///        apply/leave-alone rules.
  int32_t version(int32_t def = 1) const {
    return cached_field_or<int32_t>(version_field_, bison::key_t{"version"}, def);
  }

 private:
  mutable bison::field* target_field_ = nullptr;
  mutable bison::field* version_field_ = nullptr;
};

/// @brief Typed C++ class for the `DockSplit` element -- one binary split in
///        a `DockLayout` tree. Has exactly two ordered children (each a
///        `DockSplit` or `DockArea`): the first goes in `dir`, the second
///        opposite.
class ui_dock_split : public cloneable_ui_element<ui_dock_split> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  /// @brief Zero-copy form of the `"dir"` field: `"left"`, `"right"`,
  ///        `"up"`, or `"down"`.
  const std::string& dir_ref() const { return cached_field_str(dir_field_, bison::key_t{"dir"}); }
  /// @brief Fraction (0..1) of the parent node handed to the first child
  ///        (the one placed in `dir`).
  float ratio(float def = 0.5f) const {
    return cached_field_or<float>(ratio_field_, bison::key_t{"ratio"}, def);
  }
  /// @brief Pixels handed to the first child along the split axis; 0 means
  ///        "use `ratio()`".
  float size(float def = 0.0f) const { return cached_field_or<float>(size_field_, bison::key_t{"size"}, def); }

 private:
  mutable bison::field* dir_field_ = nullptr;
  mutable bison::field* ratio_field_ = nullptr;
  mutable bison::field* size_field_ = nullptr;
};

/// @brief Typed C++ class for the `DockArea` element -- a leaf of a
///        `DockLayout` tree: one dock node holding one or more tabbed
///        `Window`s, named by their `__path__`.
class ui_dock_area : public cloneable_ui_element<ui_dock_area> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  /// @brief Zero-copy form of the `"windows"` field: a newline-separated
  ///        list of `Window` paths to dock into this node.
  const std::string& windows_ref() const { return cached_field_str(windows_field_, bison::key_t{"windows"}); }
  /// @brief Zero-copy form of the `"focused"` field: which of `windows` is
  ///        the initially-selected tab. Empty means the first.
  const std::string& focused_ref() const { return cached_field_str(focused_field_, bison::key_t{"focused"}); }

 private:
  mutable bison::field* windows_field_ = nullptr;
  mutable bison::field* focused_field_ = nullptr;
};

class ui_table : public cloneable_ui_element<ui_table> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string id(std::string def = {}) const {
    return cached_field_or<std::string>(id_field_, bison::key_t{"id"}, std::move(def));
  }
  /// @brief Zero-copy form of `id()` (empty fallback) -- see `cached_field_str()`.
  const std::string& id_ref() const { return cached_field_str(id_field_, bison::key_t{"id"}); }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  int32_t columns(int32_t def = 1) const { return cached_field_or<int32_t>(columns_field_, bison::key_t{"columns"}, def); }
  float outer_width(float def = 0.0f) const {
    return cached_field_or<float>(outer_width_field_, bison::key_t{"outer_width"}, def);
  }
  float outer_height(float def = 0.0f) const {
    return cached_field_or<float>(outer_height_field_, bison::key_t{"outer_height"}, def);
  }
  float inner_width(float def = 0.0f) const {
    return cached_field_or<float>(inner_width_field_, bison::key_t{"inner_width"}, def);
  }
  bool headers(bool def = false) const { return cached_field_or<bool>(headers_field_, bison::key_t{"headers"}, def); }
  bool auto_scroll(bool def = true) const {
    return cached_field_or<bool>(auto_scroll_field_, bison::key_t{"auto_scroll"}, def);
  }
  bool resize_pushes(bool def = false) const {
    return cached_field_or<bool>(resize_pushes_field_, bison::key_t{"resize_pushes"}, def);
  }
  bool cell_tooltips(bool def = false) const {
    return cached_field_or<bool>(cell_tooltips_field_, bison::key_t{"cell_tooltips"}, def);
  }

 private:
  mutable bison::field* id_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* columns_field_ = nullptr;
  mutable bison::field* outer_width_field_ = nullptr;
  mutable bison::field* outer_height_field_ = nullptr;
  mutable bison::field* inner_width_field_ = nullptr;
  mutable bison::field* headers_field_ = nullptr;
  mutable bison::field* auto_scroll_field_ = nullptr;
  mutable bison::field* resize_pushes_field_ = nullptr;
  mutable bison::field* cell_tooltips_field_ = nullptr;
};

class ui_table_row : public cloneable_ui_element<ui_table_row> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  float min_height(float def = 0.0f) const {
    return cached_field_or<float>(min_height_field_, bison::key_t{"min_height"}, def);
  }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  bool selected(bool def = false) const {
    return cached_field_or<bool>(selected_field_, bison::key_t{"selected"}, def);
  }

 private:
  mutable bison::field* min_height_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* selected_field_ = nullptr;
};

/// @brief TableColumn: read generically from render_table's column-setup
/// loop only after it has already narrowed to class_key() ==
/// "TableColumn"_key, so it casts rather than keeping these on base.
class ui_table_column : public cloneable_ui_element<ui_table_column> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  float init_width(float def = 0.0f) const {
    return cached_field_or<float>(init_width_field_, bison::key_t{"init_width"}, def);
  }
  int32_t column_id(int32_t def = 0) const {
    return cached_field_or<int32_t>(column_id_field_, bison::key_t{"column_id"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* init_width_field_ = nullptr;
  mutable bison::field* column_id_field_ = nullptr;
};

// ── Graph node ───────────────────────────────────────────────────────────────

class ui_graph_node : public cloneable_ui_element<ui_graph_node> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  int32_t lane(int32_t def = 0) const { return cached_field_or<int32_t>(lane_field_, bison::key_t{"lane"}, def); }
  int32_t color(int32_t def = 0) const { return cached_field_or<int32_t>(color_field_, bison::key_t{"color"}, def); }
  bool is_head(bool def = false) const { return cached_field_or<bool>(is_head_field_, bison::key_t{"is_head"}, def); }
  bool is_working(bool def = false) const {
    return cached_field_or<bool>(is_working_field_, bison::key_t{"is_working"}, def);
  }
  float lane_width(float def = 16.0f) const {
    return cached_field_or<float>(lane_width_field_, bison::key_t{"lane_width"}, def);
  }
  float dot_radius(float def = 4.5f) const {
    return cached_field_or<float>(dot_radius_field_, bison::key_t{"dot_radius"}, def);
  }
  float row_height(float def = 0.0f) const {
    return cached_field_or<float>(row_height_field_, bison::key_t{"row_height"}, def);
  }
  const std::vector<int32_t>* top_from() const {
    return cached_vector_field<int32_t>(top_from_field_, bison::key_t{"top_from"});
  }
  const std::vector<int32_t>* top_to() const {
    return cached_vector_field<int32_t>(top_to_field_, bison::key_t{"top_to"});
  }
  const std::vector<int32_t>* top_color() const {
    return cached_vector_field<int32_t>(top_color_field_, bison::key_t{"top_color"});
  }
  const std::vector<int32_t>* bottom_from() const {
    return cached_vector_field<int32_t>(bottom_from_field_, bison::key_t{"bottom_from"});
  }
  const std::vector<int32_t>* bottom_to() const {
    return cached_vector_field<int32_t>(bottom_to_field_, bison::key_t{"bottom_to"});
  }
  const std::vector<int32_t>* bottom_color() const {
    return cached_vector_field<int32_t>(bottom_color_field_, bison::key_t{"bottom_color"});
  }

 private:
  mutable bison::field* lane_field_ = nullptr;
  mutable bison::field* color_field_ = nullptr;
  mutable bison::field* is_head_field_ = nullptr;
  mutable bison::field* is_working_field_ = nullptr;
  mutable bison::field* lane_width_field_ = nullptr;
  mutable bison::field* dot_radius_field_ = nullptr;
  mutable bison::field* row_height_field_ = nullptr;
  mutable bison::field* top_from_field_ = nullptr;
  mutable bison::field* top_to_field_ = nullptr;
  mutable bison::field* top_color_field_ = nullptr;
  mutable bison::field* bottom_from_field_ = nullptr;
  mutable bison::field* bottom_to_field_ = nullptr;
  mutable bison::field* bottom_color_field_ = nullptr;
};

// ── Treemap ──────────────────────────────────────────────────────────────────

class ui_treemap : public cloneable_ui_element<ui_treemap> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  const std::vector<int32_t>* parents() const {
    return cached_vector_field<int32_t>(parents_field_, bison::key_t{"parents"});
  }
  const std::vector<float>* sizes() const { return cached_vector_field<float>(sizes_field_, bison::key_t{"sizes"}); }
  const std::vector<int32_t>* colors() const {
    return cached_vector_field<int32_t>(colors_field_, bison::key_t{"colors"});
  }
  const std::string& labels_ref() const { return cached_field_str(labels_field_, bison::key_t{"labels"}); }
  const std::string& details_ref() const { return cached_field_str(details_field_, bison::key_t{"details"}); }
  int32_t selected(int32_t def = -1) const {
    return cached_field_or<int32_t>(selected_field_, bison::key_t{"selected"}, def);
  }
  float padding(float def = 2.0f) const {
    return cached_field_or<float>(padding_field_, bison::key_t{"padding"}, def);
  }
  bool headers(bool def = true) const { return cached_field_or<bool>(headers_field_, bison::key_t{"headers"}, def); }

 private:
  mutable bison::field* parents_field_ = nullptr;
  mutable bison::field* sizes_field_ = nullptr;
  mutable bison::field* colors_field_ = nullptr;
  mutable bison::field* labels_field_ = nullptr;
  mutable bison::field* details_field_ = nullptr;
  mutable bison::field* selected_field_ = nullptr;
  mutable bison::field* padding_field_ = nullptr;
  mutable bison::field* headers_field_ = nullptr;
};

// ── Plot (ImPlot) ────────────────────────────────────────────────────────────
//
// PlotItem, the hidden schema base class every concrete series class
// inherits from at the `bison::dynamic` class-registration level, is never
// itself instantiated/rendered, so it keeps the plain `ui_element` factory
// registered for it and has no dedicated C++ type here.
//
// Several sibling series classes (PlotLine/PlotScatter/PlotStairs/
// PlotDigital; PlotBars/PlotBarsH; Plot3DLine/Plot3DScatter/Plot3DTriangle/
// Plot3DQuad below) share an identical field shape and accessor set, so one
// C++ type is registered as the factory for each of those sibling classes
// rather than duplicating an otherwise-identical class body per class key --
// `class_key()` (already cached on the base) is what a render function uses
// to tell them apart, not the C++ type.

class ui_plot : public cloneable_ui_element<ui_plot> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string title(std::string def = {}) const {
    return cached_field_or<std::string>(title_field_, bison::key_t{"title"}, std::move(def));
  }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  std::string x_label(std::string def = {}) const {
    return cached_field_or<std::string>(x_label_field_, bison::key_t{"x_label"}, std::move(def));
  }
  std::string y_label(std::string def = {}) const {
    return cached_field_or<std::string>(y_label_field_, bison::key_t{"y_label"}, std::move(def));
  }
  /// @brief Zero-copy forms of `title()`/`x_label()`/`y_label()` (empty
  ///        fallback) -- see `cached_field_str()`. `render_plot()` reads all
  ///        three every frame.
  const std::string& title_ref() const { return cached_field_str(title_field_, bison::key_t{"title"}); }
  const std::string& x_label_ref() const { return cached_field_str(x_label_field_, bison::key_t{"x_label"}); }
  const std::string& y_label_ref() const { return cached_field_str(y_label_field_, bison::key_t{"y_label"}); }
  int32_t x_flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(x_flags_field_, bison::key_t{"x_flags"}, def);
  }
  int32_t y_flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(y_flags_field_, bison::key_t{"y_flags"}, def);
  }
  float x_min(float def = 0.0f) const { return cached_field_or<float>(x_min_field_, bison::key_t{"x_min"}, def); }
  float x_max(float def = 0.0f) const { return cached_field_or<float>(x_max_field_, bison::key_t{"x_max"}, def); }
  float y_min(float def = 0.0f) const { return cached_field_or<float>(y_min_field_, bison::key_t{"y_min"}, def); }
  float y_max(float def = 0.0f) const { return cached_field_or<float>(y_max_field_, bison::key_t{"y_max"}, def); }
  /// @brief ImPlotLocation for the legend; `-1` (the default) leaves ImPlot's
  ///        own default (top-left, inside). `render_plot()` only calls
  ///        `ImPlot::SetupLegend()` when this is `>= 0` or `legend_flags != 0`.
  int32_t legend_location(int32_t def = -1) const {
    return cached_field_or<int32_t>(legend_location_field_, bison::key_t{"legend_location"}, def);
  }
  /// @brief ImPlotLegendFlags bitmask (e.g. `Outside`, `Horizontal`).
  int32_t legend_flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(legend_flags_field_, bison::key_t{"legend_flags"}, def);
  }

 private:
  mutable bison::field* title_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* x_label_field_ = nullptr;
  mutable bison::field* y_label_field_ = nullptr;
  mutable bison::field* x_flags_field_ = nullptr;
  mutable bison::field* y_flags_field_ = nullptr;
  mutable bison::field* x_min_field_ = nullptr;
  mutable bison::field* x_max_field_ = nullptr;
  mutable bison::field* y_min_field_ = nullptr;
  mutable bison::field* y_max_field_ = nullptr;
  mutable bison::field* legend_location_field_ = nullptr;
  mutable bison::field* legend_flags_field_ = nullptr;
};

/// @brief Shared C++ type for PlotLine, PlotScatter, PlotStairs, and
/// PlotDigital -- all four are `label` + `xs` + `ys`, differing only in
/// which ImPlot::PlotXxx() call the renderer dispatches to by `class_key()`.
class ui_plot_xy_series : public cloneable_ui_element<ui_plot_xy_series> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
};

class ui_plot_stems : public cloneable_ui_element<ui_plot_stems> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  float ref(float def = 0.0f) const { return cached_field_or<float>(ref_field_, bison::key_t{"ref"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* ref_field_ = nullptr;
};

class ui_plot_shaded : public cloneable_ui_element<ui_plot_shaded> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  const std::vector<float>* ys2() const { return cached_vector_field<float>(ys2_field_, bison::key_t{"ys2"}); }
  float ref(float def = 0.0f) const { return cached_field_or<float>(ref_field_, bison::key_t{"ref"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* ys2_field_ = nullptr;
  mutable bison::field* ref_field_ = nullptr;
};

/// @brief Shared C++ type for PlotBars and PlotBarsH -- identical fields;
/// only the ImPlotBarsFlags_Horizontal dispatch differs by `class_key()`.
class ui_plot_bars : public cloneable_ui_element<ui_plot_bars> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  float bar_size(float def = 0.67f) const {
    return cached_field_or<float>(bar_size_field_, bison::key_t{"bar_size"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* bar_size_field_ = nullptr;
};

class ui_plot_histogram : public cloneable_ui_element<ui_plot_histogram> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* values() const {
    return cached_vector_field<float>(values_field_, bison::key_t{"values"});
  }
  int32_t bins(int32_t def = -1) const { return cached_field_or<int32_t>(bins_field_, bison::key_t{"bins"}, def); }
  bool cumulative(bool def = false) const {
    return cached_field_or<bool>(cumulative_field_, bison::key_t{"cumulative"}, def);
  }
  bool density(bool def = false) const {
    return cached_field_or<bool>(density_field_, bison::key_t{"density"}, def);
  }
  float range_min(float def = 0.0f) const {
    return cached_field_or<float>(range_min_field_, bison::key_t{"range_min"}, def);
  }
  float range_max(float def = 0.0f) const {
    return cached_field_or<float>(range_max_field_, bison::key_t{"range_max"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* values_field_ = nullptr;
  mutable bison::field* bins_field_ = nullptr;
  mutable bison::field* cumulative_field_ = nullptr;
  mutable bison::field* density_field_ = nullptr;
  mutable bison::field* range_min_field_ = nullptr;
  mutable bison::field* range_max_field_ = nullptr;
};

class ui_plot_histogram2d : public cloneable_ui_element<ui_plot_histogram2d> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  int32_t x_bins(int32_t def = -1) const {
    return cached_field_or<int32_t>(x_bins_field_, bison::key_t{"x_bins"}, def);
  }
  int32_t y_bins(int32_t def = -1) const {
    return cached_field_or<int32_t>(y_bins_field_, bison::key_t{"y_bins"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* x_bins_field_ = nullptr;
  mutable bison::field* y_bins_field_ = nullptr;
};

class ui_plot_heatmap : public cloneable_ui_element<ui_plot_heatmap> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* values() const {
    return cached_vector_field<float>(values_field_, bison::key_t{"values"});
  }
  int32_t rows(int32_t def = 1) const { return cached_field_or<int32_t>(rows_field_, bison::key_t{"rows"}, def); }
  int32_t cols(int32_t def = 1) const { return cached_field_or<int32_t>(cols_field_, bison::key_t{"cols"}, def); }
  float scale_min(float def = 0.0f) const {
    return cached_field_or<float>(scale_min_field_, bison::key_t{"scale_min"}, def);
  }
  float scale_max(float def = 1.0f) const {
    return cached_field_or<float>(scale_max_field_, bison::key_t{"scale_max"}, def);
  }
  std::string format(std::string def = {}) const {
    return cached_field_or<std::string>(format_field_, bison::key_t{"format"}, std::move(def));
  }
  /// @brief Zero-copy form of `format()` (empty fallback) -- see `cached_field_str()`.
  const std::string& format_ref() const { return cached_field_str(format_field_, bison::key_t{"format"}); }
  float x_min(float def = 0.0f) const { return cached_field_or<float>(x_min_field_, bison::key_t{"x_min"}, def); }
  float x_max(float def = 1.0f) const { return cached_field_or<float>(x_max_field_, bison::key_t{"x_max"}, def); }
  float y_min(float def = 0.0f) const { return cached_field_or<float>(y_min_field_, bison::key_t{"y_min"}, def); }
  float y_max(float def = 1.0f) const { return cached_field_or<float>(y_max_field_, bison::key_t{"y_max"}, def); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* values_field_ = nullptr;
  mutable bison::field* rows_field_ = nullptr;
  mutable bison::field* cols_field_ = nullptr;
  mutable bison::field* scale_min_field_ = nullptr;
  mutable bison::field* scale_max_field_ = nullptr;
  mutable bison::field* format_field_ = nullptr;
  mutable bison::field* x_min_field_ = nullptr;
  mutable bison::field* x_max_field_ = nullptr;
  mutable bison::field* y_min_field_ = nullptr;
  mutable bison::field* y_max_field_ = nullptr;
};

class ui_plot_pie_chart : public cloneable_ui_element<ui_plot_pie_chart> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string labels(std::string def = {}) const {
    return cached_field_or<std::string>(labels_field_, bison::key_t{"labels"}, std::move(def));
  }
  /// @brief Zero-copy form of `labels()` (empty fallback) -- see `cached_field_str()`.
  const std::string& labels_ref() const { return cached_field_str(labels_field_, bison::key_t{"labels"}); }
  const std::vector<float>* values() const {
    return cached_vector_field<float>(values_field_, bison::key_t{"values"});
  }
  float x(float def = 0.5f) const { return cached_field_or<float>(x_field_, bison::key_t{"x"}, def); }
  float y(float def = 0.5f) const { return cached_field_or<float>(y_field_, bison::key_t{"y"}, def); }
  float radius(float def = 0.4f) const {
    return cached_field_or<float>(radius_field_, bison::key_t{"radius"}, def);
  }
  bool normalize(bool def = false) const {
    return cached_field_or<bool>(normalize_field_, bison::key_t{"normalize"}, def);
  }
  std::string label_fmt(std::string def = {}) const {
    return cached_field_or<std::string>(label_fmt_field_, bison::key_t{"label_fmt"}, std::move(def));
  }
  /// @brief Zero-copy form of `label_fmt()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_fmt_ref() const { return cached_field_str(label_fmt_field_, bison::key_t{"label_fmt"}); }
  float angle0(float def = 90.0f) const {
    return cached_field_or<float>(angle0_field_, bison::key_t{"angle0"}, def);
  }

 private:
  mutable bison::field* labels_field_ = nullptr;
  mutable bison::field* values_field_ = nullptr;
  mutable bison::field* x_field_ = nullptr;
  mutable bison::field* y_field_ = nullptr;
  mutable bison::field* radius_field_ = nullptr;
  mutable bison::field* normalize_field_ = nullptr;
  mutable bison::field* label_fmt_field_ = nullptr;
  mutable bison::field* angle0_field_ = nullptr;
};

class ui_plot_text : public cloneable_ui_element<ui_plot_text> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string text(std::string def = {}) const {
    return cached_field_or<std::string>(text_field_, bison::key_t{"text"}, std::move(def));
  }
  /// @brief Zero-copy form of `text()` (empty fallback) -- see `cached_field_str()`.
  const std::string& text_ref() const { return cached_field_str(text_field_, bison::key_t{"text"}); }
  float x(float def = 0.0f) const { return cached_field_or<float>(x_field_, bison::key_t{"x"}, def); }
  float y(float def = 0.0f) const { return cached_field_or<float>(y_field_, bison::key_t{"y"}, def); }
  float offset_x(float def = 0.0f) const {
    return cached_field_or<float>(offset_x_field_, bison::key_t{"offset_x"}, def);
  }
  float offset_y(float def = 0.0f) const {
    return cached_field_or<float>(offset_y_field_, bison::key_t{"offset_y"}, def);
  }

 private:
  mutable bison::field* text_field_ = nullptr;
  mutable bison::field* x_field_ = nullptr;
  mutable bison::field* y_field_ = nullptr;
  mutable bison::field* offset_x_field_ = nullptr;
  mutable bison::field* offset_y_field_ = nullptr;
};

class ui_plot_inf_lines : public cloneable_ui_element<ui_plot_inf_lines> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* values() const {
    return cached_vector_field<float>(values_field_, bison::key_t{"values"});
  }
  bool horizontal(bool def = false) const {
    return cached_field_or<bool>(horizontal_field_, bison::key_t{"horizontal"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* values_field_ = nullptr;
  mutable bison::field* horizontal_field_ = nullptr;
};

// ── Plot3D (ImPlot3D) ────────────────────────────────────────────────────────
//
// Plot3DItem, like PlotItem above, is a hidden schema base never itself
// instantiated, so it keeps the plain `ui_element` factory.

class ui_plot3d : public cloneable_ui_element<ui_plot3d> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string title(std::string def = {}) const {
    return cached_field_or<std::string>(title_field_, bison::key_t{"title"}, std::move(def));
  }
  std::string x_label(std::string def = {}) const {
    return cached_field_or<std::string>(x_label_field_, bison::key_t{"x_label"}, std::move(def));
  }
  std::string y_label(std::string def = {}) const {
    return cached_field_or<std::string>(y_label_field_, bison::key_t{"y_label"}, std::move(def));
  }
  std::string z_label(std::string def = {}) const {
    return cached_field_or<std::string>(z_label_field_, bison::key_t{"z_label"}, std::move(def));
  }
  /// @brief Zero-copy forms of the axis-label accessors (empty fallback) --
  ///        see `cached_field_str()`. `render_plot3d()` reads all four every frame.
  const std::string& title_ref() const { return cached_field_str(title_field_, bison::key_t{"title"}); }
  const std::string& x_label_ref() const { return cached_field_str(x_label_field_, bison::key_t{"x_label"}); }
  const std::string& y_label_ref() const { return cached_field_str(y_label_field_, bison::key_t{"y_label"}); }
  const std::string& z_label_ref() const { return cached_field_str(z_label_field_, bison::key_t{"z_label"}); }
  int32_t flags(int32_t def = 0) const { return cached_field_or<int32_t>(flags_field_, bison::key_t{"flags"}, def); }
  int32_t x_flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(x_flags_field_, bison::key_t{"x_flags"}, def);
  }
  int32_t y_flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(y_flags_field_, bison::key_t{"y_flags"}, def);
  }
  int32_t z_flags(int32_t def = 0) const {
    return cached_field_or<int32_t>(z_flags_field_, bison::key_t{"z_flags"}, def);
  }

 private:
  mutable bison::field* title_field_ = nullptr;
  mutable bison::field* x_label_field_ = nullptr;
  mutable bison::field* y_label_field_ = nullptr;
  mutable bison::field* z_label_field_ = nullptr;
  mutable bison::field* flags_field_ = nullptr;
  mutable bison::field* x_flags_field_ = nullptr;
  mutable bison::field* y_flags_field_ = nullptr;
  mutable bison::field* z_flags_field_ = nullptr;
};

/// @brief Shared C++ type for Plot3DLine, Plot3DScatter, Plot3DTriangle, and
/// Plot3DQuad -- all four are `label` + `xs` + `ys` + `zs`, differing only
/// in which ImPlot3D::PlotXxx() call the renderer dispatches to.
class ui_plot3d_xyz_series : public cloneable_ui_element<ui_plot3d_xyz_series> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  const std::vector<float>* zs() const { return cached_vector_field<float>(zs_field_, bison::key_t{"zs"}); }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* zs_field_ = nullptr;
};

class ui_plot3d_surface : public cloneable_ui_element<ui_plot3d_surface> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  const std::vector<float>* zs() const { return cached_vector_field<float>(zs_field_, bison::key_t{"zs"}); }
  int32_t x_count(int32_t def = 2) const {
    return cached_field_or<int32_t>(x_count_field_, bison::key_t{"x_count"}, def);
  }
  int32_t y_count(int32_t def = 2) const {
    return cached_field_or<int32_t>(y_count_field_, bison::key_t{"y_count"}, def);
  }
  float scale_min(float def = 0.0f) const {
    return cached_field_or<float>(scale_min_field_, bison::key_t{"scale_min"}, def);
  }
  float scale_max(float def = 0.0f) const {
    return cached_field_or<float>(scale_max_field_, bison::key_t{"scale_max"}, def);
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* zs_field_ = nullptr;
  mutable bison::field* x_count_field_ = nullptr;
  mutable bison::field* y_count_field_ = nullptr;
  mutable bison::field* scale_min_field_ = nullptr;
  mutable bison::field* scale_max_field_ = nullptr;
};

class ui_plot3d_mesh : public cloneable_ui_element<ui_plot3d_mesh> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string label(std::string def = {}) const {
    return cached_field_or<std::string>(label_field_, bison::key_t{"label"}, std::move(def));
  }
  /// @brief Zero-copy form of `label()` (empty fallback) -- see `cached_field_str()`.
  const std::string& label_ref() const { return cached_field_str(label_field_, bison::key_t{"label"}); }
  const std::vector<float>* xs() const { return cached_vector_field<float>(xs_field_, bison::key_t{"xs"}); }
  const std::vector<float>* ys() const { return cached_vector_field<float>(ys_field_, bison::key_t{"ys"}); }
  const std::vector<float>* zs() const { return cached_vector_field<float>(zs_field_, bison::key_t{"zs"}); }
  const std::vector<int32_t>* indices() const {
    return cached_vector_field<int32_t>(indices_field_, bison::key_t{"indices"});
  }

 private:
  mutable bison::field* label_field_ = nullptr;
  mutable bison::field* xs_field_ = nullptr;
  mutable bison::field* ys_field_ = nullptr;
  mutable bison::field* zs_field_ = nullptr;
  mutable bison::field* indices_field_ = nullptr;
};

class ui_plot3d_text : public cloneable_ui_element<ui_plot3d_text> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string text(std::string def = {}) const {
    return cached_field_or<std::string>(text_field_, bison::key_t{"text"}, std::move(def));
  }
  /// @brief Zero-copy form of `text()` (empty fallback) -- see `cached_field_str()`.
  const std::string& text_ref() const { return cached_field_str(text_field_, bison::key_t{"text"}); }
  float x(float def = 0.0f) const { return cached_field_or<float>(x_field_, bison::key_t{"x"}, def); }
  float y(float def = 0.0f) const { return cached_field_or<float>(y_field_, bison::key_t{"y"}, def); }
  float z(float def = 0.0f) const { return cached_field_or<float>(z_field_, bison::key_t{"z"}, def); }
  float angle(float def = 0.0f) const {
    return cached_field_or<float>(angle_field_, bison::key_t{"angle"}, def);
  }
  float offset_x(float def = 0.0f) const {
    return cached_field_or<float>(offset_x_field_, bison::key_t{"offset_x"}, def);
  }
  float offset_y(float def = 0.0f) const {
    return cached_field_or<float>(offset_y_field_, bison::key_t{"offset_y"}, def);
  }

 private:
  mutable bison::field* text_field_ = nullptr;
  mutable bison::field* x_field_ = nullptr;
  mutable bison::field* y_field_ = nullptr;
  mutable bison::field* z_field_ = nullptr;
  mutable bison::field* angle_field_ = nullptr;
  mutable bison::field* offset_x_field_ = nullptr;
  mutable bison::field* offset_y_field_ = nullptr;
};

// ── Text editor ──────────────────────────────────────────────────────────────

class ui_text_editor : public cloneable_ui_element<ui_text_editor> {
 public:
  using cloneable_ui_element::cloneable_ui_element;

  std::string file_path(std::string def = {}) const {
    return cached_field_or<std::string>(file_path_field_, bison::key_t{"file_path"}, std::move(def));
  }
  /// @brief Zero-copy form of `file_path()` (empty fallback) -- see `cached_field_str()`.
  const std::string& file_path_ref() const { return cached_field_str(file_path_field_, bison::key_t{"file_path"}); }
  std::string language(std::string def = {}) const {
    return cached_field_or<std::string>(language_field_, bison::key_t{"language"}, std::move(def));
  }
  bool read_only(bool def = false) const {
    return cached_field_or<bool>(read_only_field_, bison::key_t{"read_only"}, def);
  }
  bool wish_ui_schema(bool def = false) const {
    return cached_field_or<bool>(wish_ui_schema_field_, bison::key_t{"wish_ui_schema"}, def);
  }
  bool auto_scroll(bool def = false) const {
    return cached_field_or<bool>(auto_scroll_field_, bison::key_t{"auto_scroll"}, def);
  }
  const std::vector<int32_t>* breakpoint_lines() const {
    return cached_vector_field<int32_t>(breakpoint_lines_field_, bison::key_t{"breakpoint_lines"});
  }
  int32_t current_line(int32_t def = 0) const {
    return cached_field_or<int32_t>(current_line_field_, bison::key_t{"current_line"}, def);
  }
  /// @brief Go-to request: a change of `goto_request` selects
  /// `goto_length` characters at 1-based `goto_line`, 0-based character
  /// `goto_column`, and scrolls it into view (see TextEditor's field docs).
  /// Read only when the request changes, so not pointer-cached.
  int32_t goto_request(int32_t def = 0) const { return get_as<int32_t>(bison::key_t{"goto_request"}, def); }
  int32_t goto_line(int32_t def = 0) const { return get_as<int32_t>(bison::key_t{"goto_line"}, def); }
  int32_t goto_column(int32_t def = 0) const { return get_as<int32_t>(bison::key_t{"goto_column"}, def); }
  int32_t goto_length(int32_t def = 0) const { return get_as<int32_t>(bison::key_t{"goto_length"}, def); }

 private:
  mutable bison::field* file_path_field_ = nullptr;
  mutable bison::field* language_field_ = nullptr;
  mutable bison::field* read_only_field_ = nullptr;
  mutable bison::field* wish_ui_schema_field_ = nullptr;
  mutable bison::field* auto_scroll_field_ = nullptr;
  mutable bison::field* breakpoint_lines_field_ = nullptr;
  mutable bison::field* current_line_field_ = nullptr;
};

} // namespace bdg::wish
