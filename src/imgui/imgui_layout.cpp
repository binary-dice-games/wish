// MIT License © 2025 Binary Dice Games
/// @file imgui_layout.cpp
/// @brief Two-pass measure/arrange layout engine for the ImGui renderer.
///
/// See imgui_layout.hpp and src/imgui/DESIGN.md for the architecture. This
/// file is pure geometry computation -- no `Begin`/`BeginChild`, no widget
/// drawing.
#include "imgui_layout.hpp"

#include "src/rmi/shared/profiling.hpp"

#ifdef WISH_IMGUI_ENABLED

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory_resource>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::wish {

using namespace bdg::bison;

// ── Optional frame-to-frame instability log ──────────────────────────────────
//
// Diagnostic aid only, not part of the normal build's behavior: set
// WISH_LAYOUT_DEBUG_LOG=/path/to/file before launching the app to have
// arrange_node() append one line every time a node's resolved position/size
// changes from what it was the *previous* frame by more than half a pixel --
// i.e. every frame where this node's on-screen box actually moved or
// resized, for a reason other than "it was never arranged before". A node
// whose layout is genuinely stable across frames produces no output at all;
// a node logging every single frame (or oscillating between two values) is
// the direct signature of visible flicker -- this exists specifically to let
// a user reproduce a flicker report once with this env var set and hand back
// the resulting file instead of a hard-to-narrate description.
static std::ofstream* layout_debug_log() {
  static std::ofstream* stream = [] {
    const char* path = std::getenv("WISH_LAYOUT_DEBUG_LOG");
    if (!path || !*path)
      return static_cast<std::ofstream*>(nullptr);
    auto* f = new std::ofstream(path, std::ios::app);
    return f->is_open() ? f : (delete f, static_cast<std::ofstream*>(nullptr));
  }();
  return stream;
}

static std::string debug_node_label(const ui_element& node) {
  std::string path = node.path();
  if (!path.empty())
    return path;
  // No "__path__" (e.g. a form-generated TableRow cell -- see stable_id()'s
  // identical fallback in imgui_ui_renderer.cpp): identify by class hash id
  // instead of leaving the log line unattributed.
  auto cls = node.class_key();
  char buf[32];
  std::snprintf(buf, sizeof(buf), "class#%08x", static_cast<unsigned>(cls.id));
  return buf;
}

// ── Measure dispatch table ───────────────────────────────────────────────────

using measure_fn = natural_size (*)(imgui_renderer&, const ui_element&, const context&);
using measure_fn_map = std::unordered_map<hash_t, measure_fn>;

// Spring has no content at all -- its own size comes 100% from the stretch
// pool division its enclosing Layout gives it, never from anything it would
// render on its own. (This is the one leaf-shaped class that keeps an
// explicit measure_fn: the generic last_rendered_size() fallback below
// would create a feedback loop for Spring specifically, since render_spring()
// always draws Dummy() at exactly its *previous* arranged size -- "what did
// I render last frame" is circular for a widget whose only content is
// whatever this frame's arrange pass decides to give it.)
static natural_size measure_spring(imgui_renderer&, const ui_element&, const context&) {
  return {0.0f, 0.0f};
}

// Shortcut draws nothing at all (render_shortcut()), so it must never take
// layout space -- the generic last_rendered_size() fallback would hand it
// whatever item happened to be drawn just before it.
static natural_size measure_shortcut(imgui_renderer&, const ui_element&, const context&) {
  return {0.0f, 0.0f};
}

// TextEditor shares Spring's exact hazard: render_text_editor()
// (imgui_text_editor_renderer.cpp) turns an unhinted width/height of 0 into
// ImGui's own "-1 = fill remaining space" convention, not a genuine
// content-derived natural size -- there is no "natural" width/height for a
// scrolling code editor the way there is for a Label's text extent. Letting
// it fall through to the generic last_rendered_size() fallback below (as it
// did before this entry existed) creates the identical unbounded feedback
// loop as Spring would: an enclosing HorizontalLayout/VerticalLayout with no
// stretch child reads this node's last real render as its own cross-axis
// content_extent, wraps a BeginChild of exactly that size around it, and
// TextEditor's own "-1 fill" then renders slightly smaller inside that
// child window (BeginChild padding/border overhead) every single frame --
// confirmed live via a "shrinking text editor" bug report. Returning {0,0}
// here means an unhinted TextEditor renders at 0x0 (visibly blank) instead
// of slowly shrinking -- a loud, immediately-diagnosable failure instead of
// a silent one. A TextEditor placed outside any wish Layout (e.g. nano's
// TabItem child) never calls measure_node() at all and is unaffected either
// way. Always give a Layout-nested TextEditor an explicit "width": -1,
// "height": -1 (or a fixed size) rather than leaving it auto/0.
static natural_size measure_text_editor(imgui_renderer&, const ui_element&, const context&) {
  return {0.0f, 0.0f};
}

// Combo's *width* shares Spring/TextEditor's exact hazard: render_combo()
// (imgui_ui_renderer.cpp) only calls SetNextItemWidth() when an explicit
// "width" field is set -- an unhinted Combo renders at ImGui's own default
// item width, which (absent a PushItemWidth()) is "fill to the current
// window's right edge", not a genuine content-derived natural size the way
// a Label/Button's auto width is. Falling through to the generic
// last_rendered_size() fallback below created the identical unbounded
// feedback loop Spring/TextEditor's own comments describe: an enclosing
// HorizontalLayout with no other sized sibling reads this Combo's last real
// render as its own natural content_extent, wraps a BeginChild of exactly
// that (already-once-shrunk) size around the row, and the Combo's "fill to
// edge" default then renders slightly smaller inside that child window
// every single frame -- confirmed live via a real "extension filter combo
// shrinks to nothing" bug report (a lone, unhinted Combo inside its own
// HorizontalLayout row, e.g. file_dialog.cpp's filter_row).
//
// Combo's *height*, unlike its width, is NOT ambient-dependent -- a single-
// line framed widget's height is always exactly ImGui::GetFrameHeight()
// (font size + frame padding), the same stable, content-derived quantity a
// Button's height is. Zeroing it out too (matching Spring/TextEditor's
// return {0,0} verbatim, tried first) under-predicts an auto-height
// enclosing row's real screen space: a sibling row that resolves *its* own
// height from "whatever's left over" (a stretch/fill child, e.g.
// file_dialog.cpp's file_table with "height": -1) then gets handed too
// much of the budget, overflowing the window's real available height and
// pushing/clipping everything after it -- confirmed live as the Open/Cancel
// buttons disappearing below an Open File dialog's now-taller file list
// once the width-only fix landed. Reporting the real frame height keeps
// every sibling row's space budget accurate while still fixing the width
// hazard -- always give a Layout-nested Combo an explicit "width" (or let
// it stay the sole/last child of a row with no self-wrap trigger) if it
// needs a specific one.
static natural_size measure_combo(imgui_renderer&, const ui_element&, const context&) {
  return {0.0f, ImGui::GetFrameHeight()};
}

natural_size measure_node(imgui_renderer& r, const ui_element& node, const context& s);

static const measure_fn_map& measure_dispatch_fns();

// Layout::spacing (src/ui/ui_elements/layout.cpp) defaults to 0.0f, the same
// sentinel this codebase's other Layout hints (width/height) use for "no
// explicit opinion, use the default" -- for spacing specifically, "the
// default" is the active theme's own ImGuiStyle::ItemSpacing, exactly what
// plain sequential ImGui widgets get for free from their normal cursor
// advance. Before the two-pass measure/arrange engine, every
// VerticalLayout/HorizontalLayout child was placed via that same natural
// ImGui flow, so an author who never set "spacing" still saw the theme's
// gap; arrange_vertical_layout()/arrange_horizontal_layout() stamping
// absolute positions via SetCursorPos() lost that for free -- a real,
// user-reported regression (buttons/rows touching with the "wish" theme's
// nonzero ItemSpacing/FramePadding/WindowPadding all set). An explicit
// positive "spacing" field still wins outright (it's the literal pixel gap
// the author asked for, not an addition on top of the theme).
float effective_spacing(const ui_element& node, float axis_item_spacing) {
  float spacing = node.spacing(0.0f);
  return spacing > 0.0f ? spacing : axis_item_spacing;
}

static natural_size measure_vertical_layout(imgui_renderer& r, const ui_element& node, const context& s) {
  float spacing = effective_spacing(node, ImGui::GetStyle().ItemSpacing.y);
  float total_h = 0.0f;
  float max_w = 0.0f;
  int n = 0;
  node.for_each_child_ordered([&](key_t, ui_element& child) {
    bool is_spring = child.class_key() == "Spring"_key;
    natural_size child_sz = measure_node(r, child, s);
    if (!is_spring) {
      float h = child.height(0.0f);
      // A stretch child (h < 0) contributes 0 to the parent's own natural
      // height -- it wants to fill whatever's left over, not define it.
      total_h += h > 0.0f ? h : (h < 0.0f ? 0.0f : child_sz.y);
      max_w = std::max(max_w, child_sz.x);
    }
    ++n;
  });
  if (n > 1)
    total_h += spacing * float(n - 1);
  // A "scroll" VerticalLayout has no intrinsic height -- its children scroll
  // inside whatever box its parent hands it (render_vertical_layout()'s
  // want_scroll branch). Reporting the summed child height would make an
  // auto-height ancestor try to grow to fit content the scroll region is
  // meant to absorb. Report 0 on that axis (same "size me from outside"
  // convention as Spring), still returning the measured max width. Children
  // were already measured above so their own self-heal stashes are fresh.
  const float pad = 2.0f * node.card_padding();
  if (node.scroll(false))
    return {max_w + pad, 0.0f};
  return {max_w + pad, total_h + pad};
}

static natural_size measure_horizontal_layout(imgui_renderer& r, const ui_element& node, const context& s) {
  float spacing = effective_spacing(node, ImGui::GetStyle().ItemSpacing.x);
  float total_w = 0.0f;
  float max_h = 0.0f;
  int n = 0;
  node.for_each_child_ordered([&](key_t, ui_element& child) {
    // A hidden child takes no part in the row (see render_horizontal_layout()).
    if (!child.visible())
      return;
    bool is_spring = child.class_key() == "Spring"_key;
    natural_size child_sz = measure_node(r, child, s);
    if (!is_spring) {
      float w = child.width(0.0f);
      total_w += w > 0.0f ? w : (w < 0.0f ? 0.0f : child_sz.x);
      max_h = std::max(max_h, child_sz.y);
    }
    ++n;
  });
  if (n > 1)
    total_w += spacing * float(n - 1);
  const float pad = 2.0f * node.card_padding();
  return {total_w + pad, max_h + pad};
}

static natural_size measure_splitter(imgui_renderer& r, const ui_element& node0, const context& s) {
  const auto& node = static_cast<const ui_splitter&>(node0);
  auto orientation = node.orientation("vertical");
  bool is_vertical = orientation != "horizontal";
  float thickness = std::max(1.0f, node.thickness(4.0f));
  float total = 0.0f;
  float cross = 0.0f;
  int n = 0;
  node.for_each_child_ordered([&](key_t, ui_element& child) {
    natural_size sz = measure_node(r, child, s);
    float own = is_vertical ? child.width(0.0f) : child.height(0.0f);
    float extent = is_vertical ? sz.x : sz.y;
    total += own > 0.0f ? own : extent;
    cross = std::max(cross, is_vertical ? sz.y : sz.x);
    ++n;
  });
  if (n > 1)
    total += thickness * float(n - 1);
  return is_vertical ? natural_size{total, cross} : natural_size{cross, total};
}

// Table's own natural size (when acting as an auto/unhinted child, e.g. to
// feed a sibling Spring's stretch-pool math) is no longer computed by a
// bespoke row-height formula here -- that formula duplicated ImGui's own
// TableNextRow()/TableEndRow() row-height arithmetic (CellPadding.y et al.)
// in a second, physically separate place, which is exactly the kind of
// drift bug this codebase keeps hitting (it once undercounted every row by
// ~4px because CellPadding was missing). Table instead falls through to
// measure_node()'s generic last_rendered_size() fallback below, same as
// Plot/Button and every other composite/leaf without a registered
// measure_fn: one frame of lag on a genuinely brand-new Table,
// self-correcting immediately after, in exchange for zero duplicated math.
// An explicit positive "outer_width"/"outer_height" is unaffected either
// way -- render_table() passes those straight to ImGui::BeginTable()
// regardless of what measure_node() returns for the auto/fallback case.
//
// A *negative* "outer_width"/"outer_height", though, is the same hazard as
// Spring/TextEditor below on that one axis: it asks ImGui::BeginTable() to
// fill whatever ambient region it renders into (extern/imgui/
// imgui_tables.cpp's BeginTable() doc comment), not a value derived from
// this Table's own content -- there is no genuine natural size to report on
// that axis. Falling through to last_rendered_size() on that axis is
// self-referential exactly like Spring/TextEditor: an ancestor
// VerticalLayout/HorizontalLayout with this Table left at its default
// Layout width/height hint of 0 (auto) sums this Table's last real render
// into its own natural size (measure_vertical_layout()/
// measure_horizontal_layout() above), that sum becomes the BeginChild this
// Table renders inside next frame, and BeginTable()'s own "-1 fill" then
// resolves against a region that already embeds last frame's render --
// confirmed live via mc_sample_ui.json's "left_table"/"right_table", each
// an "outer_height": -1 Table nested in a default (height: 0) VerticalLayout
// column, drifting per frame the exact same way TextEditor did. This is the
// identical hazard already fixed once from the *other* direction in
// render_table() itself (see its "own_width_hint"/"own_height_hint" gate
// and the "sustained +4px-per-frame growth" incident cited there) -- that
// gate only intercepts a Table reading its *own* stale arranged_size() back
// into its *own* render call; it does nothing for an ancestor summing this
// Table's stale last_rendered_size() into *its* natural size instead, which
// is the path mc_sample_ui.json's Tables actually hit. measure_table()
// below closes that second path. The non-filling axis (outer_width/
// outer_height == 0, genuine ImGui auto-size-to-content) is unaffected --
// it keeps using last_rendered_size(), same as the general case above.
// Always give an "outer_width"/"outer_height": -1 Table's *enclosing*
// Layout child a matching negative "width"/"height" hint (mirroring
// TextEditor's fix) so the ancestor treats it as a genuine stretch/fill
// child -- computed live from the stretch pool -- instead of an auto child
// whose size depends on this Table's own last render.
static natural_size measure_table(imgui_renderer&, const ui_element& node0, const context&) {
  const auto& node = static_cast<const ui_table&>(node0);
  natural_size sz = node.last_rendered_size();
  if (node.outer_width(0.0f) < 0.0f)
    sz.x = 0.0f;
  if (node.outer_height(0.0f) < 0.0f)
    sz.y = 0.0f;
  return sz;
}

// Treemap shares Table's hazard on any axis it fills: render_treemap()
// (imgui_treemap_renderer.cpp) turns a width/height <= 0 into "the space
// that is left", which is not a content-derived size, so that axis reports
// 0 here and must be given a negative Layout hint (stretch) by its owner.
static natural_size measure_treemap(imgui_renderer&, const ui_element& node, const context&) {
  natural_size sz = node.last_rendered_size();
  if (node.width(0.0f) <= 0.0f)
    sz.x = 0.0f;
  if (node.height(0.0f) <= 0.0f)
    sz.y = 0.0f;
  return sz;
}
//
// Exactly six entries, in two distinct categories:
// - VerticalLayout/HorizontalLayout/Splitter need their own natural size
//   *before* anything renders because they distribute space to children --
//   ImGui has no "what would this row's content naturally add up to" query,
//   since that's wish's own declarative fixed/stretch/auto model, not
//   something ImGui itself has any concept of.
// - Spring, TextEditor, and Table keep their own entries for a different
//   reason -- not "ImGui knows this and we don't" (Spring has no ImGui
//   content at all to ask about; TextEditor's content is a scrolling buffer
//   with no meaningful "natural" extent; Table's outer_width/outer_height
//   fields can request an ImGui-level fill on either axis independently of
//   its own Layout width/height hint), but circularity: the generic
//   last_rendered_size() fallback below would be self-referential for all
//   three, since their render_*() functions draw at exactly whatever size
//   they were last given on the affected axis -- render_spring() via
//   Dummy() at its previous arranged size (see measure_spring()'s own
//   comment), render_text_editor() via ImGui's own "-1 = fill remaining
//   space" convention for an unhinted width/height (see
//   measure_text_editor()'s own comment), render_table() via that same "-1
//   fill" convention whenever outer_width/outer_height is negative (see
//   measure_table()'s own comment). Any future class whose render function
//   does the same "0/auto -> ImGui ambient fill" translation (rather than
//   computing a genuine content-derived size) needs the identical
//   treatment -- {0,0} on the affected axis, not the fallback.
//
// Every other class -- Label, Image, TreeNode, TabBar, Button,
// ProgressBar, Plot, and anything added in the future -- is intentionally
// absent: measure_node()'s fallback below uses that node's
// own real, last-rendered size instead (ui_element::last_rendered_size(),
// populated generically by imgui_renderer::render_node() after every real
// render, not per-class code) rather than a hand-written formula
// re-deriving what ImGui already computed correctly itself. This used to be
// a narrower list -- Label/Image/TreeNode/TabBar each had their own formula
// -- but every one of those formulas was a second, physically separate
// place that could (and did) drift out of sync with what its render_*()
// counterpart actually drew (see the Table row-height bug this same
// rationale already applies to). The trade-off is one frame of lag on a
// genuinely brand-new node, self-correcting immediately after -- invisible
// in practice for anything that renders every frame, and no longer a
// correctness problem for a node that's destroyed and recreated every frame
// (e.g. file_browser_utils.cpp's per-row icon+label cells) either: since
// render_vertical_layout()/render_horizontal_layout() render an unhinted
// (auto) sibling via ImGui's own natural cursor flow rather than an
// absolute pre-computed position (see imgui_ui_renderer.cpp), a fresh
// icon's real (nonzero) width is what a following label's SameLine()
// actually lands after, regardless of what this pass measured it as -- the
// one-frame-lag-here risk that made Label/Image worth a bespoke formula no
// longer exists once nothing downstream trusts a stale measurement for
// *positioning*. A stale measurement can still misjudge a Spring's
// stretch-pool share or a grandparent's own natural size by one frame in a
// row that also mixes a brand-new node with a stretch/spring sibling --
// exactly the same one-frame-lag tradeoff every other fallback-eligible
// class already accepts.
static const measure_fn_map& measure_dispatch_fns() {
  static const measure_fn_map tbl{
      {"Spring"_key.id, measure_spring},
      {"Shortcut"_key.id, measure_shortcut},
      {"TextEditor"_key.id, measure_text_editor},
      {"Combo"_key.id, measure_combo},
      {"Table"_key.id, measure_table},
      {"Treemap"_key.id, measure_treemap},
      {"VerticalLayout"_key.id, measure_vertical_layout},
      // Renders through render_vertical_layout() (its [Table, Label]
      // children stack vertically), so it must measure and arrange as one
      // too: the last_rendered_size() fallback only captured its last item,
      // about one row tall, so a following sibling drew over its table.
      {"ObjectInspector"_key.id, measure_vertical_layout},
      {"HorizontalLayout"_key.id, measure_horizontal_layout},
      {"Splitter"_key.id, measure_splitter},
  };
  return tbl;
}

natural_size measure_node(imgui_renderer& r, const ui_element& node, const context& s) {
  if (!node.visible()) {
    node.set_measured_size({0.0f, 0.0f}, ImGui::GetFrameCount());
    return {0.0f, 0.0f};
  }

  const auto& tbl = measure_dispatch_fns();
  auto it = tbl.find(node.class_key().id);
  if (it == tbl.end()) {
    // Unregistered class: this node's own real, last-rendered size (see
    // ui_element::last_rendered_size()'s doc comment) -- {0,0} only for a
    // node that has genuinely never been rendered yet, self-correcting the
    // very next frame once it has. Its children are not measured: whether
    // they are shown at all (a closed menu, a collapsed TreeNode, an inactive
    // tab) is only known when it renders, and a nested Layout that does
    // render measures itself in ensure_arranged().
    const natural_size sz = node.last_rendered_size();
    node.set_measured_size(sz, ImGui::GetFrameCount());
    return sz;
  }

  const std::string* profiler_marker = node.profiler_marker();
  BISON_TRACE_SCOPE(profiler_marker ? profiler_marker->c_str() : nullptr);

  ImFont* font = resolve_element_font(r, node, s);
  ImGui::PushFont(font);
  const natural_size sz = it->second(r, node, s);
  ImGui::PopFont();
  node.set_measured_size(sz, ImGui::GetFrameCount());
  return sz;
}

// ── Arrange dispatch table ───────────────────────────────────────────────────

using arrange_fn = void (*)(imgui_renderer&, const ui_element&, ImVec2, ImVec2, const context&);
using arrange_fn_map = std::unordered_map<hash_t, arrange_fn>;

void arrange_node(imgui_renderer& r, const ui_element& node, ImVec2 origin, ImVec2 avail, const context& s);

static const arrange_fn_map& arrange_dispatch_fns();

static void arrange_vertical_layout(imgui_renderer& r, const ui_element& node, ImVec2 origin, ImVec2 avail, const context& s) {
  float spacing = effective_spacing(node, ImGui::GetStyle().ItemSpacing.y);
  // A card's children are arranged inside its padding.
  const float pad = node.card_padding();
  origin = ImVec2(origin.x + pad, origin.y + pad);
  avail = ImVec2(std::max(0.0f, avail.x - 2.0f * pad), std::max(0.0f, avail.y - 2.0f * pad));
  struct child_info {
    ui_element* elem;
    float height;
    bool is_spring;
    float spring_weight;
  };
  // Runs per layout per frame: no heap allocation for the usual child count.
  std::array<std::byte, 1024> buffer;
  std::pmr::monotonic_buffer_resource pool{buffer.data(), buffer.size()};
  std::pmr::vector<child_info> children{&pool};
  children.reserve(node.resolved_child_count());
  float fixed_total = 0.0f;
  float stretch_weight_total = 0.0f;
  int n = 0;
  node.for_each_child_ordered([&](key_t, ui_element& child) {
    bool is_spring = child.class_key() == "Spring"_key;
    if (is_spring) {
      float weight = std::max(0.0f, child.weight(1.0f));
      stretch_weight_total += weight;
      children.push_back({&child, 0.0f, true, weight});
      ++n;
      return;
    }
    float h = child.height(0.0f);
    children.push_back({&child, h, false, 0.0f});
    if (h > 0.0f)
      fixed_total += h;
    else if (h < 0.0f)
      stretch_weight_total += -h;
    else
      fixed_total += child.measured_size().y;
    ++n;
  });
  float spacing_total = n > 1 ? spacing * float(n - 1) : 0.0f;
  float stretch_pool = std::max(0.0f, avail.y - fixed_total - spacing_total);

  // A "scroll" layout whose rows overflow its height gets a vertical
  // scrollbar inside render_vertical_layout()'s scroll child, which eats
  // ScrollbarSize off the content width. Rows arranged at the full avail.x
  // would then extend under the scrollbar and be clipped on the right.
  float row_avail_w = avail.x;
  if (node.scroll(false) && fixed_total + spacing_total > avail.y)
    row_avail_w = std::max(0.0f, avail.x - ImGui::GetStyle().ScrollbarSize);

  float y = origin.y;
  bool first = true;
  for (auto& c : children) {
    if (!first)
      y += spacing;
    first = false;

    float row_h;
    if (c.is_spring)
      row_h = stretch_weight_total > 0.0f ? stretch_pool * (c.spring_weight / stretch_weight_total) : 0.0f;
    else if (c.height > 0.0f)
      row_h = c.height;
    else if (c.height < 0.0f)
      row_h = stretch_weight_total > 0.0f ? stretch_pool * (-c.height / stretch_weight_total) : 0.0f;
    else
      row_h = c.elem->measured_size().y;

    // Cross-axis (width): a Spring has no content, so it must never be
    // what drives the row's own size -- 0, not the full row width, same
    // as render_vertical_layout()'s pre-refactor spring stamping.
    float row_w = c.is_spring ? 0.0f : row_avail_w;
    arrange_node(r, *c.elem, ImVec2(origin.x, y), ImVec2(row_w, row_h), s);
    y += row_h;
  }

  // See layout_stash::content_extent's doc comment: this equals avail.y
  // whenever a stretch/fill child (or a plain sum that happens to reach
  // avail.y) soaks up the remainder, but can be much smaller when none of
  // the children stretch and avail.y itself came from an unbounded ambient
  // context (e.g. self-healing inside a Table cell).
  node.set_content_extent({avail.x + 2.0f * pad, y - origin.y + 2.0f * pad});
}

static void arrange_horizontal_layout(imgui_renderer& r, const ui_element& node, ImVec2 origin, ImVec2 avail, const context& s) {
  float spacing = effective_spacing(node, ImGui::GetStyle().ItemSpacing.x);
  // A card's children are arranged inside its padding.
  const float pad = node.card_padding();
  origin = ImVec2(origin.x + pad, origin.y + pad);
  avail = ImVec2(std::max(0.0f, avail.x - 2.0f * pad), std::max(0.0f, avail.y - 2.0f * pad));
  struct child_info {
    ui_element* elem;
    float width;
    bool is_spring;
    float spring_weight;
  };
  // Runs per layout per frame: no heap allocation for the usual child count.
  std::array<std::byte, 1024> buffer;
  std::pmr::monotonic_buffer_resource pool{buffer.data(), buffer.size()};
  std::pmr::vector<child_info> children{&pool};
  children.reserve(node.resolved_child_count());
  float fixed_total = 0.0f;
  float stretch_weight_total = 0.0f;
  int n = 0;
  node.for_each_child_ordered([&](key_t, ui_element& child) {
    if (!child.visible())
      return; // takes no part in the row (see render_horizontal_layout())
    bool is_spring = child.class_key() == "Spring"_key;
    if (is_spring) {
      float weight = std::max(0.0f, child.weight(1.0f));
      stretch_weight_total += weight;
      children.push_back({&child, 0.0f, true, weight});
      ++n;
      return;
    }
    float w = child.width(0.0f);
    children.push_back({&child, w, false, 0.0f});
    if (w > 0.0f)
      fixed_total += w;
    else if (w < 0.0f)
      stretch_weight_total += -w;
    else
      fixed_total += child.measured_size().x;
    ++n;
  });
  float spacing_total = n > 1 ? spacing * float(n - 1) : 0.0f;
  float stretch_pool = std::max(0.0f, avail.x - fixed_total - spacing_total);

  float x = origin.x;
  float max_col_h = 0.0f;
  bool first = true;
  for (auto& c : children) {
    if (!first)
      x += spacing;
    first = false;

    float col_w;
    if (c.is_spring)
      col_w = stretch_weight_total > 0.0f ? stretch_pool * (c.spring_weight / stretch_weight_total) : 0.0f;
    else if (c.width > 0.0f)
      col_w = c.width;
    else if (c.width < 0.0f)
      col_w = stretch_weight_total > 0.0f ? stretch_pool * (-c.width / stretch_weight_total) : 0.0f;
    else
      col_w = c.elem->measured_size().x;

    // Cross-axis (height): a Spring contributes 0, same reasoning as
    // arrange_vertical_layout()'s width special-case above. A real column
    // honors its own "height" field (0 = auto, >0 fixed, <0 = fill the row).
    float col_h;
    if (c.is_spring) {
      col_h = 0.0f;
    } else {
      float h_hint = c.elem->height(0.0f);
      col_h = h_hint > 0.0f ? h_hint : (h_hint < 0.0f ? avail.y : c.elem->measured_size().y);
    }

    arrange_node(r, *c.elem, ImVec2(x, origin.y), ImVec2(col_w, col_h), s);
    x += col_w;
    max_col_h = std::max(max_col_h, col_h);
  }

  // See layout_stash::content_extent's doc comment (and
  // arrange_vertical_layout()'s identical fixup above): the cross-axis
  // (height) extent is the tallest column actually assigned, not avail.y --
  // a column only reaches avail.y when its own height hint says to (fixed
  // >= avail.y, or an explicit fill), never merely because avail.y was
  // large. The main-axis (width) extent is the actual x the cursor reached,
  // not avail.x, for the identical reason.
  node.set_content_extent({x - origin.x + 2.0f * pad, max_col_h + 2.0f * pad});
}

static void arrange_splitter(imgui_renderer& r, const ui_element& node0, ImVec2 origin, ImVec2 avail, const context& s) {
  const auto& node = static_cast<const ui_splitter&>(node0);
  auto orientation = node.orientation("vertical");
  bool is_vertical = orientation != "horizontal";
  float thickness = std::max(1.0f, node.thickness(4.0f));

  std::vector<ui_element*> panes;
  panes.reserve(node.resolved_child_count());
  node.for_each_child_ordered([&](key_t, ui_element& child) { panes.push_back(&child); });
  if (panes.empty())
    return;

  float main_avail = is_vertical ? avail.x : avail.y;
  float usable = std::max(0.0f, main_avail - thickness * float(panes.size() > 1 ? panes.size() - 1 : 0));
  float used = 0.0f;
  for (size_t i = 0; i + 1 < panes.size(); ++i)
    used += std::max(0.0f, is_vertical ? panes[i]->width(0.0f) : panes[i]->height(0.0f));
  float last_size = std::max(0.0f, usable - used);

  float pos = is_vertical ? origin.x : origin.y;
  int frame = ImGui::GetFrameCount();
  for (size_t i = 0; i < panes.size(); ++i) {
    bool is_last = (i + 1 == panes.size());
    float sz =
        is_last ? last_size : std::max(0.0f, is_vertical ? panes[i]->width(0.0f) : panes[i]->height(0.0f));
    ImVec2 pane_origin = is_vertical ? ImVec2(pos, origin.y) : ImVec2(origin.x, pos);
    ImVec2 pane_avail = is_vertical ? ImVec2(sz, avail.y) : ImVec2(avail.x, sz);
    // Route through the generic arrange_node() (not a direct
    // set_arranged_rect() stamp) so a pane that is itself a
    // VerticalLayout/HorizontalLayout/Table/Splitter gets its own
    // arrange_fn invoked too, cascading pane_avail down into *its*
    // children and setting its own content_extent -- exactly like
    // arrange_vertical_layout()/arrange_horizontal_layout() already do for
    // every child of theirs, hinted or not. Skipping this (as an earlier
    // version of this function did, stamping the pane directly) leaves a
    // Layout/Table pane's content_extent() at its stale/default value,
    // since nothing else ever calls its arrange_fn -- render_vertical_layout()
    // then sees a false has_self_size, skips its own BeginChild wrap, and
    // every further-nested descendant free-falls into ensure_arranged()'s
    // ambient-GetContentRegionAvail() self-heal instead of the size this
    // Splitter actually allocated it, drifting further off with each
    // nesting level (observed: a pane's own Table ending up taller than
    // the pane itself, and a deeper pane's last child rendering below the
    // window entirely). A plain leaf pane (Label, TreeNode, ...) is
    // unaffected either way, since arrange_node() no-ops for any class
    // without a registered arrange_fn.
    arrange_node(r, *panes[i], pane_origin, pane_avail, s);
    pos += sz + thickness;
  }
}

// Table's own box is already stamped generically by arrange_node() before
// this dispatches -- TableRow/TableColumn children are never wish
// width/height-hint-driven (TableColumn uses "init_width", TableRow uses
// none), so there is nothing further to distribute here. Registered
// explicitly (rather than omitted) so a reader sees this is a deliberate
// no-op, not a missing case -- render_table() still calls ensure_arranged()
// to get Table's own resolved box before BeginTable().
static void arrange_table(imgui_renderer&, const ui_element&, ImVec2, ImVec2, const context&) {}

static const arrange_fn_map& arrange_dispatch_fns() {
  static const arrange_fn_map tbl{
      {"VerticalLayout"_key.id, arrange_vertical_layout},
      {"ObjectInspector"_key.id, arrange_vertical_layout},
      {"HorizontalLayout"_key.id, arrange_horizontal_layout},
      {"Splitter"_key.id, arrange_splitter},
      {"Table"_key.id, arrange_table},
  };
  return tbl;
}

void arrange_node(imgui_renderer& r, const ui_element& node, ImVec2 origin, ImVec2 avail, const context& s) {
  if (std::ofstream* log = layout_debug_log()) {
    // Compare against last frame's stash *before* overwriting it. Skip a
    // node's first-ever arrange (has_arranged() false): everything would log
    // once on its very first appearance otherwise, drowning out the signal
    // this exists to surface -- a node whose box keeps changing on frames
    // *after* it already had a real one.
    vec2f prev_pos = node.arranged_pos();
    vec2f prev_size = node.arranged_size();
    constexpr float kEpsilon = 0.5f;
    bool moved = std::abs(prev_pos.x - origin.x) > kEpsilon || std::abs(prev_pos.y - origin.y) > kEpsilon;
    bool resized = std::abs(prev_size.x - avail.x) > kEpsilon || std::abs(prev_size.y - avail.y) > kEpsilon;
    if (node.has_arranged() && (moved || resized)) {
      *log << "[frame " << ImGui::GetFrameCount() << "] " << debug_node_label(node) << " arrange changed:"
           << " pos (" << prev_pos.x << "," << prev_pos.y << ") -> (" << origin.x << "," << origin.y << ")"
           << " size (" << prev_size.x << "," << prev_size.y << ") -> (" << avail.x << "," << avail.y << ")"
           << "\n";
      log->flush();
    }
  }

  node.set_arranged_rect({origin.x, origin.y}, {avail.x, avail.y}, ImGui::GetFrameCount());
  auto cls = node.class_key();
  const auto& tbl = arrange_dispatch_fns();
  auto it = tbl.find(cls.id);
  if (it != tbl.end())
    it->second(r, node, origin, avail, s);
}

bool ensure_arranged(imgui_renderer& r, const ui_element& node, const context& s) {
  int frame = ImGui::GetFrameCount();
  if (node.is_arrange_fresh(frame))
    return true;
  // An enclosing layout's measure pass may already have reached this node
  // this frame (e.g. a layout inside a Splitter pane) -- then only
  // arrange_node() still needs to run.
  if (!node.is_measure_fresh(frame))
    measure_node(r, node, s);
  arrange_node(r, node, ImGui::GetCursorPos(), ImGui::GetContentRegionAvail(), s);
  return false;
}

} // namespace bdg::wish

#endif // WISH_IMGUI_ENABLED
