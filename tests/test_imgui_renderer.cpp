// MIT License © 2025 Binary Dice Games
#include <gtest/gtest.h>

#include <context/style_service.hpp>
#include <imgui/imgui_dock_layout.hpp>
#include <imgui/imgui_renderer.hpp>
#include <imgui/imgui_ui_renderer.hpp>
#include <server/registry.hpp>
#include <ui/dock_layout_spec.hpp>
#include <ui/ui_elements/window.hpp>
#include <ui/ui_importer.hpp>

#include "src/bison/bison_common.hpp"
#include "src/bison/bison_object.hpp"
#include "src/rmi/shared/ids.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace bdg::bison;
using bdg::wish::imgui_renderer;
using bdg::wish::render_children;
using bdg::wish::context;
using bdg::wish::style_service;
using bdg::wish::ui_element;
using bdg::wish::vec2f;

// ── Test fixture ──────────────────────────────────────────────────────────────

class ImguiRendererTest : public ::testing::Test {
 protected:
  void SetUp() override {
    bdg::wish::register_all();
    ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // Hermetic: never load/save a real imgui.ini. Without this, a stale
    // entry left on disk by an earlier run (window titles here are static
    // test-fixture strings, several sharing stable_id() == "0" since these
    // ad-hoc trees never go through ui_template's __wish_id assignment)
    // could silently override a test's expected fresh-window pos/size,
    // now that render_window uses ImGuiCond_FirstUseEver instead of Once.
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    // Build font atlas in headless mode (no platform backend does this for us).
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    // Place mouse somewhere valid so window hover detection works.
    io.MousePos = ImVec2(10.0f, 10.0f);
    // A fresh id per test: resource_dir is /tmp/wish_<id> and ~context()
    // deletes it, so a fixed id made parallel ctest processes share -- and
    // delete -- one another's sandbox.
    sess_ = std::make_unique<context>(bdg::bison::rmi::shared::generate_id());
    renderer_ = std::make_unique<imgui_renderer>();
  }

  void TearDown() override {
    renderer_.reset();
    sess_.reset();
    ImGui::DestroyContext(ctx_);
    ctx_ = nullptr;
  }

  // Render fn() inside a plain full-screen test window.
  void in_window(const std::function<void()>& fn) {
    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(800, 600), ImGuiCond_Always);
    ImGui::Begin(
        "TestWindow",
        nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoScrollbar);
    fn();
    ImGui::End();
  }

  // Simulate a press-and-release on @p item_id after a NewFrame.
  // Must be called AFTER ImGui::NewFrame() and BEFORE rendering.
  // Sets internal imgui state so ButtonBehavior returns true for that item.
  static void fake_click(ImGuiID item_id) {
    ImGuiContext& g = *GImGui;
    g.ActiveId = item_id;
    g.ActiveIdIsAlive = item_id;
    g.ActiveIdSource = ImGuiInputSource_Mouse;
    // ActiveIdMouseButton must NOT be -1: ButtonBehavior calls ClearActiveID()
    // immediately when it finds -1 (programmatic set) before reaching release logic.
    g.ActiveIdMouseButton = 0; // left button
    g.ActiveIdWindow = ImGui::FindWindowByName("TestWindow");
    g.IO.MouseDown[0] = false;
    g.IO.MouseDownDuration[0] = 0.05f; // was held briefly
    g.IO.MouseReleased[0] = true; // just released
    g.IO.MousePos = ImVec2(10.0f, 10.0f);
  }

  ImGuiContext* ctx_ = nullptr;
  std::unique_ptr<context> sess_;
  std::unique_ptr<imgui_renderer> renderer_;
};

// ── stable_id: deterministic ImGui ID across runs ────────────────────────────

TEST_F(ImguiRendererTest, StableIdSameForSamePathAcrossRebuilds) {
  // Two independently-built trees (as if from two separate process runs)
  // with a child at the same dot-path must agree on stable_id, even though
  // the child's other fields differ.
  auto map1 = bdg::wish::import_json(R"({"type":"Window","title":"W",
      "children":{"body":{"type":"Label","text":"x"}}})");
  auto map2 = bdg::wish::import_json(R"({"type":"Window","title":"W",
      "children":{"body":{"type":"Label","text":"y"}}})");

  EXPECT_EQ(bdg::wish::stable_id(*map1["body"]), bdg::wish::stable_id(*map2["body"]));
}

TEST_F(ImguiRendererTest, StableIdDiffersForDifferentPaths) {
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"W",
      "children":{"a":{"type":"Label","text":"x"},"b":{"type":"Label","text":"y"}}})");

  EXPECT_NE(bdg::wish::stable_id(*map["a"]), bdg::wish::stable_id(*map["b"]));
}

TEST_F(ImguiRendererTest, StableIdFallsBackToWishIdWhenPathEmpty) {
  // The root node's "__path__" is "" (see import_json), which is not a
  // usable stable identity -- stable_id() must fall back to __wish_id,
  // matching pre-existing behavior for nodes without a template-assigned
  // dot-path (e.g. form-internal elements).
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"W"})");
  auto& root = *map[""];
  root["__wish_id"_key] = bdg::bison::key_t{hash_t{42}};

  EXPECT_EQ(bdg::wish::stable_id(root), "42");
}

// ── begin_frame / end_frame ───────────────────────────────────────────────────

TEST_F(ImguiRendererTest, BeginEndFrameDoNotThrow) {
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    renderer_->end_frame();
  });
}

// ── Label: no throw, no event ─────────────────────────────────────────────────

TEST_F(ImguiRendererTest, LabelDoesNotThrowOrEmitEvent) {
  bool event_fired = false;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t, dynamic) { event_fired = true; };

  auto map = bdg::wish::import_json(R"({"type":"Label","text":"hello"})");

  renderer_->begin_frame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  renderer_->end_frame();

  EXPECT_FALSE(event_fired);
}

TEST_F(ImguiRendererTest, LabelWithTextColorDoesNotThrow) {
  auto map = bdg::wish::import_json(R"({"type":"Label","text":"hi","text_color":"#7EC8FFFF"})");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

// text_color_light/text_color_dark let a Label pick its color live from the
// session's active theme (style_service::is_light_theme()), re-read every
// frame -- unlike a fixed text_color baked in once, which goes stale the
// moment the theme changes (see tail::append_row(), the motivating case).
// Verifies the actual rendered glyph color, not just "does not throw": the
// vertices render_label() emits via ImGui::TextUnformatted() are colored
// with whichever ImGuiCol_Text PushStyleColor() was in effect, so the first
// non-transparent vertex added during the render call reveals the color
// that was actually picked.
TEST_F(ImguiRendererTest, LabelWithThemeColorsFollowsIsLightTheme) {
  auto svc = std::make_shared<style_service>(dynamic::instantiate("wish"_key, "__WishStyle"_key));
  sess_->style_service = svc;

  auto map = bdg::wish::import_json(
      R"({"type":"Label","text":"hi","text_color_light":"#FF0000FF","text_color_dark":"#00FF00FF"})");

  auto render_and_capture_color = [&]() -> ImU32 {
    ImU32 found = 0;
    renderer_->begin_frame();
    in_window([&] {
      ImDrawList* draw_list = ImGui::GetWindowDrawList();
      int before = draw_list->VtxBuffer.Size;
      renderer_->render_session(*map[""], *sess_);
      for (int i = before; i < draw_list->VtxBuffer.Size; ++i) {
        if (draw_list->VtxBuffer[i].col != 0) {
          found = draw_list->VtxBuffer[i].col;
          break;
        }
      }
    });
    renderer_->end_frame();
    return found;
  };

  svc->set_preset("light");
  ImU32 light_col = render_and_capture_color();
  EXPECT_EQ(light_col, ImGui::ColorConvertFloat4ToU32(bdg::wish::parse_hex_color("#FF0000FF")));

  svc->set_preset("dark");
  ImU32 dark_col = render_and_capture_color();
  EXPECT_EQ(dark_col, ImGui::ColorConvertFloat4ToU32(bdg::wish::parse_hex_color("#00FF00FF")));
}

// Image.tint_light/tint_dark go through the same get_theme_color() helper
// as Label.text_color_light/text_color_dark (see imgui_ui_renderer.cpp) --
// that shared logic is already verified in detail by
// LabelWithThemeColorsFollowsIsLightTheme above, so this just confirms
// render_image() actually wires the fields through without throwing.
TEST_F(ImguiRendererTest, ImageWithThemeColorsDoesNotThrow) {
  auto svc = std::make_shared<style_service>(dynamic::instantiate("wish"_key, "__WishStyle"_key));
  sess_->style_service = svc;
  svc->set_preset("dark");

  auto map = bdg::wish::import_json(
      R"({"type":"Image","src":"res/icons/file.png","width":16,"height":16,)"
      R"("tint_light":"#FF0000FF","tint_dark":"#00FF00FF"})");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_session(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, LabelWithWrapDoesNotThrow) {
  auto map = bdg::wish::import_json(
      R"({"type":"Label","text":"a fairly long line of text meant to wrap across more than one line","wrap":true})");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, LabelWithWrapInsideNarrowTableColumnDoesNotThrow) {
  // Exercises the "wrap at the current column's boundary, not the window's"
  // path a bare wrap:true test above doesn't reach on its own.
  auto map = bdg::wish::import_json(R"({
    "type": "Table", "id": "##t", "columns": 1,
    "children": {
      "col": { "type": "TableColumn", "label": "Col" },
      "row": { "type": "TableRow", "children": {
        "cell": { "type": "Label", "wrap": true,
                  "text": "a fairly long line of text meant to wrap inside a narrow column" }
      } }
    }
  })");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

// ── Button: emits "clicked" on simulated press+release ───────────────────────

TEST_F(ImguiRendererTest, ButtonEmitsClickedEvent) {
  bdg::bison::key_t last_event{hash_t{0}};
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) { last_event = ev; };

  auto map = bdg::wish::import_json(R"({"type":"Button","label":"OK"})");

  // Frame 1: render to register the window and discover the button's ImGui ID.
  renderer_->begin_frame();
  ImGuiID btn_id{0};
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    btn_id = ImGui::GetItemID();
  });
  renderer_->end_frame();

  // Frame 2: manually set press+release state AFTER NewFrame, then render.
  // This is the standard headless-testing technique for ImGui widgets.
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(btn_id);
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  // Drain pending_events: simulates the server render loop's post-frame dispatch.
  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "clicked"_key);
}

TEST_F(ImguiRendererTest, DisabledButtonDoesNotEmitClicked) {
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"OK","enabled":false})");
  renderer_->begin_frame();
  ImGuiID btn_id{0};
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    btn_id = ImGui::GetItemID();
  });
  renderer_->end_frame();

  ImGui::NewFrame();
  fake_click(btn_id);
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();
  EXPECT_TRUE(sess_->pending_events.empty());
}

TEST_F(ImguiRendererTest, CheckedButtonDrawsInTheActiveColor) {
  auto count_color = [](ImU32 color) {
    int n = 0;
    for (ImGuiWindow* w : GImGui->Windows)
      if (w->Active)
        for (const ImDrawVert& v : w->DrawList->VtxBuffer)
          n += v.col == color ? 1 : 0;
    return n;
  };
  for (bool checked : {false, true}) {
    auto map = bdg::wish::import_json(
        std::string(R"({"type":"Button","label":"Tool","checked":)") + (checked ? "true" : "false") + "}");
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    ImU32 active = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    int n = count_color(active);
    renderer_->end_frame();
    if (checked)
      EXPECT_GT(n, 0) << "a checked button's frame uses ButtonActive";
    else
      EXPECT_EQ(n, 0);
  }
}

TEST_F(ImguiRendererTest, DockSpaceViewportHeaderStripSitsAboveTheDockspace) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  auto node_top = [&](const char* json) {
    auto map = bdg::wish::import_json(json);
    float top = -1.0f;
    for (int frame = 0; frame < 2; ++frame) {
      renderer_->begin_frame();
      renderer_->render_node(*map[""], *sess_);
      ImGuiWindow* host = ImGui::FindWindowByName("hdr_test");
      if (host) {
        ImGuiID id = ImHashStr("hdr_test", 0, host->ID);
        if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(id))
          top = node->Pos.y;
      }
      renderer_->end_frame();
    }
    return top;
  };
  float plain = node_top(R"({"type":"DockSpaceViewport","id":"hdr_test"})");
  float with_header = node_top(R"({"type":"DockSpaceViewport","id":"hdr_test","children":{
      "toolbar":{"type":"HorizontalLayout","children":{"b":{"type":"Button","label":"Tool"}}}}})");
  ASSERT_GE(plain, 0.0f);
  EXPECT_GT(with_header, plain + ImGui::GetFrameHeight() * 0.9f) << "the toolbar takes height above the dock area";
}

// ── Icons on Button / MenuButton / MenuItem ─────────────────────────────────

/// Resolves every texture request to one fake id, so an `icon` field draws
/// without a GPU backend; counts draw commands that reference it.
class icon_texture_renderer : public imgui_renderer {
 public:
  static constexpr ImTextureID kIconTex = ImTextureID{42};

  ImTextureID get_or_load_texture(
      const std::string&,
      const std::filesystem::path&,
      const std::unordered_map<std::string, uint32_t>*) override {
    return kIconTex;
  }

  /// Draw commands using kIconTex in every window drawn this frame.
  static int icon_draw_count() {
    int n = 0;
    for (ImGuiWindow* w : GImGui->Windows)
      if (w->WasActive || w->Active)
        for (const ImDrawCmd& cmd : w->DrawList->CmdBuffer)
          if (cmd.ElemCount > 0 && cmd.TexRef.GetTexID() == kIconTex)
            ++n;
    return n;
  }
};

TEST_F(ImguiRendererTest, ButtonWithIconDrawsIconAndStillEmitsClicked) {
  bdg::bison::key_t last_event{hash_t{0}};
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) { last_event = ev; };
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"Settings","icon":"res/icons/settings.png"})");
  auto plain = bdg::wish::import_json(R"({"type":"Button","label":"Settings"})");
  icon_texture_renderer r;

  r.begin_frame();
  ImGuiID btn_id{0};
  float icon_w = 0.0f, plain_w = 0.0f;
  int icons = 0;
  in_window([&] {
    r.render_node(*plain[""], *sess_);
    plain_w = ImGui::GetItemRectSize().x;
    r.render_node(*map[""], *sess_);
    btn_id = ImGui::GetItemID();
    icon_w = ImGui::GetItemRectSize().x;
    icons = icon_texture_renderer::icon_draw_count();
  });
  r.end_frame();
  EXPECT_EQ(icons, 1);
  // The icon (text height + inner spacing) widens the auto-sized button.
  EXPECT_GT(icon_w, plain_w + ImGui::GetTextLineHeight() * 0.5f);

  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(btn_id);
  in_window([&] { r.render_node(*map[""], *sess_); });
  ImGui::EndFrame();
  for (auto& ev : sess_->pending_events)
    sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();
  EXPECT_EQ(last_event, "clicked"_key);
}

TEST_F(ImguiRendererTest, IconOnlyButtonIsSquare) {
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"","icon":"res/icons/add.png"})");
  icon_texture_renderer r;
  ImVec2 size;
  r.begin_frame();
  in_window([&] {
    r.render_node(*map[""], *sess_);
    size = ImGui::GetItemRectSize();
  });
  r.end_frame();
  EXPECT_FLOAT_EQ(size.x, ImGui::GetFrameHeight());
  EXPECT_FLOAT_EQ(size.y, ImGui::GetFrameHeight());
}

TEST_F(ImguiRendererTest, ButtonWithoutLoadableIconFallsBackToPlainButton) {
  // The default renderer has no texture backend, so no icon is drawn and
  // the button keeps its plain size.
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"OK","icon":"res/icons/check.png"})");
  auto plain = bdg::wish::import_json(R"({"type":"Button","label":"OK"})");
  float w_icon = 0.0f, w_plain = 0.0f;
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    w_icon = ImGui::GetItemRectSize().x;
    renderer_->render_node(*plain[""], *sess_);
    w_plain = ImGui::GetItemRectSize().x;
  });
  renderer_->end_frame();
  EXPECT_FLOAT_EQ(w_icon, w_plain);
}

TEST_F(ImguiRendererTest, MenuButtonAndMenuItemIconsAreDrawnWhenPopupOpens) {
  auto map = bdg::wish::import_json(R"({"type":"MenuButton","label":"","icon":"res/icons/more.png","children":{)"
                                    R"("a":{"type":"MenuItem","label":"Copy","icon":"res/icons/copy.png"},)"
                                    R"("b":{"type":"MenuItem","label":"No icon"}}})");
  icon_texture_renderer r;

  r.begin_frame();
  ImGuiID btn_id{0};
  int closed_icons = 0;
  in_window([&] {
    r.render_node(*map[""], *sess_);
    btn_id = ImGui::GetItemID();
    closed_icons = icon_texture_renderer::icon_draw_count();
  });
  r.end_frame();
  EXPECT_EQ(closed_icons, 1); // the trigger button only

  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(btn_id);
  int open_icons = 0;
  in_window([&] { r.render_node(*map[""], *sess_); });
  open_icons = icon_texture_renderer::icon_draw_count();
  ImGui::EndFrame();
  EXPECT_EQ(open_icons, 2); // trigger button + the one MenuItem with an icon
}

// ── Checkbox: emits "changed" with correct boolean payload ───────────────────

TEST_F(ImguiRendererTest, CheckboxEmitsChangedWithCorrectPayload) {
  bdg::bison::key_t last_event{hash_t{0}};
  bool last_value = false;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic payload) {
    last_event = ev;
    auto* f = payload.findField("value"_key);
    if (f && f->is<bool>())
      last_value = f->as<bool>();
  };

  // Checkbox starts unchecked; fake-click will toggle it to true.
  auto map = bdg::wish::import_json(R"({"type":"Checkbox","label":"Check","value":false})");

  // Frame 1: register the window and get the checkbox's ID.
  renderer_->begin_frame();
  ImGuiID cb_id{0};
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    cb_id = ImGui::GetItemID();
  });
  renderer_->end_frame();

  // Frame 2: simulate press+release on the checkbox.
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(cb_id);
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  // Drain pending_events: simulates the server render loop's post-frame dispatch.
  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "changed"_key);
  EXPECT_TRUE(last_value);
}

// ── TableRow: background_color ───────────────────────────────────────────────

// background_color fills the row; a row without it draws nothing in that
// color.
TEST_F(ImguiRendererTest, TableRowBackgroundColorFillsTheRow) {
  const ImU32 band = IM_COL32(0xFF, 0x00, 0x00, 0x80);
  auto count_band_vertices = [&](const char* row_fields) {
    auto map = bdg::wish::import_json(std::string{R"({"type":"Table","id":"##t","columns":1,"children":{
        "c0":{"type":"TableColumn","label":"A"},
        "r0":{"type":"TableRow",)"} + row_fields + R"("children":{"l":{"type":"Label","text":"Row"}}}}})");
    size_t hits = 0;
    renderer_->begin_frame();
    in_window([&] {
      renderer_->render_node(*map[""], *sess_);
      for (const ImDrawVert& v : ImGui::GetWindowDrawList()->VtxBuffer)
        hits += v.col == band ? 1 : 0;
    });
    renderer_->end_frame();
    return hits;
  };
  EXPECT_GT(count_band_vertices(R"("background_color":"#FF000080",)"), 0u);
  EXPECT_EQ(count_band_vertices(""), 0u);
}

// ── "ellipsis": text cut by its measured width ──────────────────────────────

TEST_F(ImguiRendererTest, EllipsisLabelTakesNoMoreThanItsWidth) {
  auto map = bdg::wish::import_json(
      R"({"type":"Label","text":"a long caption that cannot fit","ellipsis":true,"width":60})");

  renderer_->begin_frame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  renderer_->end_frame();

  EXPECT_FLOAT_EQ(map[""]->last_rendered_size().x, 60.0f);
}

TEST_F(ImguiRendererTest, EllipsisLabelThatFitsKeepsItsTextWidth) {
  auto map = bdg::wish::import_json(R"({"type":"Label","text":"ab","ellipsis":true,"width":200})");

  float text_width = 0.0f;
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    text_width = ImGui::CalcTextSize("ab").x;
  });
  renderer_->end_frame();

  EXPECT_FLOAT_EQ(map[""]->last_rendered_size().x, text_width);
}

TEST_F(ImguiRendererTest, EllipsisSelectableDrawsOnlyWhatFitsItsWidth) {
  const auto glyph_vertices = [&](const std::string& fields) {
    auto map = bdg::wish::import_json(
        R"({"type":"Selectable","label":"a long caption that cannot fit","width":60)" + fields + "}");
    int count = 0;
    renderer_->begin_frame();
    in_window([&] {
      const int before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
      renderer_->render_node(*map[""], *sess_);
      count = ImGui::GetWindowDrawList()->VtxBuffer.Size - before;
    });
    renderer_->end_frame();
    return count;
  };

  const int clipped = glyph_vertices("");
  const int ellipsized = glyph_vertices(R"(,"ellipsis":true)");
  EXPECT_GT(ellipsized, 0);
  EXPECT_LT(ellipsized, clipped);
}

// ── Selectable: plain click, and children-overlay support ───────────────────

TEST_F(ImguiRendererTest, SelectableEmitsChangedWithCorrectPayload) {
  bdg::bison::key_t last_event{hash_t{0}};
  bool last_selected = false;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic payload) {
    last_event = ev;
    auto* f = payload.findField("selected"_key);
    if (f && f->is<bool>())
      last_selected = f->as<bool>();
  };

  auto map = bdg::wish::import_json(R"({"type":"Selectable","label":"Item","selected":false})");

  renderer_->begin_frame();
  ImGuiID sel_id{0};
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    sel_id = ImGui::GetItemID();
  });
  renderer_->end_frame();

  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(sel_id);
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "changed"_key);
  EXPECT_TRUE(last_selected);
}

// A rounded Selectable (a sidebar row: badge Image + Label children laid out
// as a row) inside a VerticalLayout still gets clicked by real mouse input
// -- the row's children must not swallow the click.
TEST_F(ImguiRendererTest, RoundedSelectableRowClicksWithRealMouseInput) {
  bool changed = false;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) {
    changed = changed || ev == "changed"_key;
  };
  auto map = bdg::wish::import_json(R"({"type":"VerticalLayout","spacing":2,"children":{
      "a":{"type":"Selectable","label":"##a","height":32,"rounding":6,"selected":true,"children":{
          "icon":{"type":"Image","src":"res/icons/settings.png","width":24,"height":24,"badge":"#8E8E93"},
          "text":{"type":"Label","text":"General"}}},
      "b":{"type":"Selectable","label":"##b","height":32,"rounding":6,"children":{
          "icon":{"type":"Image","src":"res/icons/palette.png","width":24,"height":24,"badge":"#AF52DE"},
          "text":{"type":"Label","text":"Example"}}}
  }})");
  auto frame = [&] {
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  };
  frame();
  frame();
  // Row "b": below row "a" (32 px + 2 px spacing) inside the window padding.
  const ImVec2 pad = ImGui::GetStyle().WindowPadding;
  ImVec2 center(pad.x + 100.0f, pad.y + 32.0f + 2.0f + 16.0f);
  ImGuiIO& io = ImGui::GetIO();
  io.AddMousePosEvent(center.x, center.y);
  frame();
  io.AddMouseButtonEvent(0, true);
  frame();
  io.AddMouseButtonEvent(0, false);
  frame();
  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();
  EXPECT_TRUE(changed);
  EXPECT_TRUE(map["b"]->get_as<bool>("selected"_key, false));
}

// A Selectable with children renders them as overlay content on top of its
// own hit-test area (pix's thumbnail grid cells: Image + filename Label),
// per render_selectable()'s doc comment in imgui_ui_renderer.cpp. Verifies
// both halves of that support: (1) the reported rect covers the
// Selectable's own declared box, not just the last overlay child's single
// text line -- the imgui_renderer.cpp needs_group_wrap fix this depends on
// -- and (2) a click still fires "changed", proving the overlay children
// don't swallow the hit-test.
TEST_F(ImguiRendererTest, SelectableWithChildrenReportsFullRectAndStillClicks) {
  bdg::bison::key_t last_event{hash_t{0}};
  bool last_selected = false;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic payload) {
    last_event = ev;
    auto* f = payload.findField("selected"_key);
    if (f && f->is<bool>())
      last_selected = f->as<bool>();
  };

  auto map = bdg::wish::import_json(R"({
    "type": "Selectable", "label": "cellsel", "width": 84.0, "height": 108.0,
    "children": {
      "thumb": { "type": "Image", "src": "res/icons/file.png", "width": 84, "height": 84 },
      "caption": { "type": "Label", "text": "a.png" }
    }
  })");

  // A group-wrapped node's post-render ImGui::GetItemID() reports 0 on any
  // frame where nothing was active/deactivated inside the group (see
  // imgui_renderer.cpp's needs_group_wrap doc comment) -- true for this idle
  // first frame, so (unlike the plain-leaf case above) the Selectable's own
  // id can't be read back after render_node() returns. Capture it instead
  // right as its first overlay child (the "thumb" Image) is about to
  // render, mirroring MenuButtonOpensPopupAndRendersChildOnClick's
  // menu_item_capturing_renderer below: render_selectable() draws the
  // Selectable (setting g.LastItemData.ID) and only then dispatches its
  // children, so GetItemID() read right before -- not after -- the first
  // child's own dispatch still reports the Selectable's id, since nothing
  // in between has touched LastItemData.
  class selectable_id_capturing_renderer : public imgui_renderer {
   public:
    ImGuiID selectable_id{0};
    bool captured = false;
    void render_node(const ui_element& node, const context& s) override {
      if (!captured && node.as<bdg::bison::key_t>(dynamic::CLASS) == "Image"_key) {
        selectable_id = ImGui::GetItemID();
        captured = true;
      }
      imgui_renderer::render_node(node, s);
    }
  };
  selectable_id_capturing_renderer r;

  // Frame 1: create the window and capture the Selectable's real id.
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();
  ASSERT_TRUE(r.captured);
  ImGuiID sel_id = r.selectable_id;

  // ~108px tall, not the ~13-19px a single overlay child's own text line
  // would report if the group-wrap fix were missing.
  EXPECT_GT(map[""]->last_rendered_size().y, 90.0f);

  // Frame 2: a plain (non-click) re-render. ImGuiSelectableFlags_AllowOverlap
  // requires an item to already be g.HoveredIdPreviousFrame before it can
  // register as hovered (see ImGui::ItemHoverable()'s "AllowOverlap mode"
  // branch) -- and a window's own hover can't resolve on the very first
  // frame it exists (ImGui determines the hovered window from the *previous*
  // frame's window stack, which is empty for a window that didn't exist
  // yet), so frame 1 above can never leave this Selectable truly hovered.
  // This settle frame is what real usage gets for free from any window
  // that's already been open a frame or two -- without it, frame 3's
  // fake_click() below would set the right ActiveId but ItemHoverable()
  // would still reject the hover, and the click would silently never fire.
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  // Frame 3: simulate press+release on the now-genuinely-hoverable Selectable.
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(sel_id);
  in_window([&] { r.render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "changed"_key);
  EXPECT_TRUE(last_selected);
}

// ── InputText: multiline renders via InputTextMultiline without throwing ────

TEST_F(ImguiRendererTest, InputTextMultilineDoesNotThrow) {
  auto map = bdg::wish::import_json(
      R"({"type":"InputText","value":"line one\nline two","multiline":true,"height":60})");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

// ── ColorEdit: renders and emits "changed" with the edited components ───────

TEST_F(ImguiRendererTest, ColorEditFourComponentsDoesNotThrow) {
  auto map = bdg::wish::import_json(R"({"type":"ColorEdit","value":[1.0,0.0,0.0,1.0]})");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, ColorEditThreeComponentsUsesColorEdit3WithoutThrow) {
  auto map = bdg::wish::import_json(R"({"type":"ColorEdit","value":[0.2,0.4,0.6]})");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

// ── Table: a mixed fixed-width/stretch column layout (object_inspector's own
//    shape -- see object_inspector.cpp's set_target()) must not hit ImGui's
//    TableSetupColumnApply() assertion, which fires whenever a column
//    supplies a non-zero init_width but the table has no explicit sizing
//    policy flag. This is a real crash this repo shipped once (an
//    object_inspector-built Table's "Field" column had init_width set with
//    neither ImGuiTableColumnFlags_WidthFixed on the column nor
//    ImGuiTableFlags_SizingFixedFit on the table) -- IM_ASSERT aborts the
//    process rather than throwing, so EXPECT_NO_THROW alone would not have
//    caught it, but a crash here still fails the test binary under ctest.

TEST_F(ImguiRendererTest, TableWithFixedAndStretchColumnsDoesNotAssert) {
  auto map = bdg::wish::import_json(R"({
    "type": "Table", "columns": 2, "headers": false,
    "flags": "SizingFixedFit|RowBg",
    "children": {
      "col_field": {"type": "TableColumn", "label": "Field", "flags": "WidthFixed", "init_width": 140.0},
      "col_value": {"type": "TableColumn", "label": "Value", "flags": "WidthStretch"}
    }
  })");

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

// ── MenuButton: opens a popup on click, exposing its children ───────────────

// Captures the MenuItem's ImGui item id from inside render_menu_button()'s
// still-open popup scope. EndPopup() (an End() call) restores
// g.LastItemData to whatever it was before BeginPopup() was entered, so
// ImGui::GetItemID() read *after* render_node() returns reports the
// trigger Button's id again, not the MenuItem's -- the same End()
// last-item-restore behavior documented on
// WindowRestoresFloatingSizeAfterUndock above, just hitting GetItemID()
// instead of GetID().
class menu_item_capturing_renderer : public imgui_renderer {
 public:
  ImGuiID menu_item_id{0};

  void render_node(const ui_element& node, const context& s) override {
    imgui_renderer::render_node(node, s);
    if (node.as<bdg::bison::key_t>(dynamic::CLASS) == "MenuItem"_key)
      menu_item_id = ImGui::GetItemID();
  }
};

TEST_F(ImguiRendererTest, MenuButtonOpensPopupAndRendersChildOnClick) {
  auto map = bdg::wish::import_json(
      R"({"type":"MenuButton","label":"Create","children":{"item":{"type":"MenuItem","label":"Object"}}})");
  // Root has no "__path__"/"__wish_id" in this ad-hoc tree (see
  // StableIdFallsBackToWishIdWhenPathEmpty above and stable_id()'s own doc
  // comment for its final fallback tier), so stable_id() falls back to this
  // node's own address -- computed via the real helper rather than
  // hardcoded so this doesn't silently drift from stable_id()'s own logic.
  std::string root_id = bdg::wish::stable_id(*map[""]);
  std::string popup_id = "Create###" + root_id;

  menu_item_capturing_renderer r;

  // Frame 1: popup starts closed -- only the trigger Button renders.
  //
  // Checking IsPopupOpen() here is fiddlier than a plain widget check for
  // two reasons:
  //  - render_node() (imgui_renderer.cpp) wraps every node's dispatch in
  //    ImGui::PushID(stable_id(node)), so render_menu_button() computed
  //    the popup's id one ID-stack level deeper than "TestWindow" alone --
  //    replicate that same PushID here so IsPopupOpen() hashes the exact
  //    id OpenPopup() used.
  //  - ImGui::IsPopupOpen(name) also requires an active window scope on
  //    top of that (it calls ImGuiWindow::GetID() on the current window,
  //    same caveat documented on
  //    ModalWindowStaysOpenAcrossFramesWithoutReopening above), so it's
  //    checked from inside in_window() rather than after end_frame().
  r.begin_frame();
  ImGuiID btn_id{0};
  bool popup_open_before_click = true;
  in_window([&] {
    r.render_node(*map[""], *sess_);
    btn_id = ImGui::GetItemID();
    ImGui::PushID(root_id.c_str());
    popup_open_before_click = ImGui::IsPopupOpen(popup_id.c_str());
    ImGui::PopID();
  });
  r.end_frame();
  EXPECT_FALSE(popup_open_before_click);

  // Frame 2: simulate press+release on the trigger button -- opens the
  // popup and renders its MenuItem child in this same frame (standard
  // ImGui OpenPopup()-then-BeginPopup() idiom needs no extra frame delay).
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(btn_id);
  bool popup_open_after_click = false;
  in_window([&] {
    r.render_node(*map[""], *sess_);
    ImGui::PushID(root_id.c_str());
    popup_open_after_click = ImGui::IsPopupOpen(popup_id.c_str());
    ImGui::PopID();
  });
  ImGui::EndFrame();

  EXPECT_TRUE(popup_open_after_click);
  // menu_item_capturing_renderer captured the MenuItem's id from inside
  // the still-open popup scope, before EndPopup() could reset it.
  EXPECT_NE(r.menu_item_id, btn_id);
  EXPECT_NE(r.menu_item_id, ImGuiID{0});
}

// Regression test: opening a MenuButton's popup enqueues no wish event (only
// a later "clicked" MenuItem selection does), so nothing forced the render
// loop's post-dispatch settle frames (server::render_loop()'s "events not
// empty" check) -- the newly opened popup's content could sit invisible
// until an unrelated input event (e.g. a mouse move) drove the next render.
// render_menu_button() must force those settle frames itself on the frame
// the popup opens.
TEST_F(ImguiRendererTest, MenuButtonOpeningPopupMarksSessionDirty) {
  auto map = bdg::wish::import_json(
      R"({"type":"MenuButton","label":"Create","children":{"item":{"type":"MenuItem","label":"Object"}}})");

  ImGuiID btn_id{0};
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    btn_id = ImGui::GetItemID();
  });
  renderer_->end_frame();

  sess_->dirty.store(0, std::memory_order_release);
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(btn_id);
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  EXPECT_GT(sess_->dirty.load(std::memory_order_acquire), 0);
}

// ── Combo ─────────────────────────────────────────────────────────────────────

// Regression test for the same class of bug: opening a Combo's dropdown
// (clicking its header) enqueues no wish event either -- only an actual
// selection change does -- so it needs the identical explicit dirty-store
// fix as MenuButton above.
TEST_F(ImguiRendererTest, ComboOpeningDropdownMarksSessionDirty) {
  auto map = bdg::wish::import_json(R"({"type":"Combo","label":"Pick","items":"A\nB\nC","value":0})");

  // Frame 1: dropdown starts closed -- only the header renders. Compute the
  // popup's id the same way BeginCombo() does internally (ImHashStr("##Combo
  // Popup", 0, header_id)) so frame 2 can confirm it actually opened.
  ImGuiID header_id{0};
  ImGuiID popup_id{0};
  bool popup_open_before_click = true;
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    header_id = ImGui::GetItemID();
    popup_id = ImHashStr("##ComboPopup", 0, header_id);
    popup_open_before_click = ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None);
  });
  renderer_->end_frame();
  ASSERT_FALSE(popup_open_before_click);

  // Frame 2: simulate press+release on the header -- opens the dropdown in
  // this same frame (standard ImGui OpenPopup()-then-Begin idiom), same as
  // MenuButtonOpensPopupAndRendersChildOnClick above.
  sess_->dirty.store(0, std::memory_order_release);
  bool popup_open_after_click = false;
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_click(header_id);
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    popup_open_after_click = ImGui::IsPopupOpen(popup_id, ImGuiPopupFlags_None);
  });
  ImGui::EndFrame();

  ASSERT_TRUE(popup_open_after_click);
  // The click only opened the dropdown -- selection (value) did not change --
  // yet the render loop must still be told to schedule follow-up frames.
  EXPECT_EQ(map[""]->get_as<int32_t>("value"_key, -1), 0);
  EXPECT_GT(sess_->dirty.load(std::memory_order_acquire), 0);
}

// ── ContextMenu: right-click popup ───────────────────────────────────────────

// Simulate a right mouse button release at screen position `pos`. Must be
// called after NewFrame() and before the target item renders this same
// frame: unlike fake_click()'s ActiveId-based press+release simulation
// (needed for ButtonBehavior widgets), ImGui::BeginPopupContextItem() relies
// on IsItemHovered(), which is computed immediately from io.MousePos the
// moment the item is added -- there is no ActiveId shortcut for it.
static void fake_right_click_at(ImVec2 pos) {
  ImGuiIO& io = ImGui::GetIO();
  io.MousePos = pos;
  io.MouseDown[1] = false;
  io.MouseReleased[1] = true;
}

// Captures the rect of "the last item drawn" right before a ContextMenu
// node's own dispatch -- i.e. its preceding sibling (or, inside a TableRow,
// the row's own Selectable) -- the exact item render_context_menu's
// BeginPopupContextItem() call attaches to. Reading GetItemRectMin/Max()
// before forwarding to the base class is what makes this the *preceding*
// item's rect rather than the ContextMenu's own (it draws nothing).
class preceding_item_rect_capturing_renderer : public imgui_renderer {
 public:
  ImVec2 rect_min{}, rect_max{};
  bool captured{false};

  void render_node(const ui_element& node, const context& s) override {
    if (!captured && node.as<bdg::bison::key_t>(dynamic::CLASS) == "ContextMenu"_key) {
      rect_min = ImGui::GetItemRectMin();
      rect_max = ImGui::GetItemRectMax();
      captured = true;
    }
    imgui_renderer::render_node(node, s);
  }
};

TEST_F(ImguiRendererTest, ContextMenuOpensOnRightClickOfPrecedingSibling) {
  auto map = bdg::wish::import_json(R"({
    "type": "VerticalLayout",
    "children": {
      "btn": { "type": "Button", "label": "Target" },
      "ctx": { "type": "ContextMenu", "children": {
        "item": { "type": "MenuItem", "label": "Delete" }
      }}
    }
  })");

  // Frame 1: capture the Button's rect (the ContextMenu's preceding
  // sibling); the popup starts closed.
  preceding_item_rect_capturing_renderer rect_r;
  rect_r.begin_frame();
  in_window([&] { rect_r.render_node(*map[""], *sess_); });
  rect_r.end_frame();
  ASSERT_TRUE(rect_r.captured);
  ImVec2 center{(rect_r.rect_min.x + rect_r.rect_max.x) * 0.5f, (rect_r.rect_min.y + rect_r.rect_max.y) * 0.5f};

  // Frame 2: right-click the Button's center -- opens the ContextMenu and
  // renders its MenuItem child in this same frame.
  menu_item_capturing_renderer item_r;
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_right_click_at(center);
  in_window([&] { item_r.render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  EXPECT_NE(item_r.menu_item_id, ImGuiID{0});
}

// ── Table row ContextMenu: right-click anywhere on the row ──────────────────

// Captures the ImGui column index a Label cell renders into -- used to
// confirm a ContextMenu child (regardless of its position among a
// TableRow's children) never consumes a column slot.
class column_index_capturing_renderer : public imgui_renderer {
 public:
  std::vector<int32_t> label_columns;

  void render_node(const ui_element& node, const context& s) override {
    if (node.as<bdg::bison::key_t>(dynamic::CLASS) == "Label"_key)
      label_columns.push_back(ImGui::TableGetColumnIndex());
    imgui_renderer::render_node(node, s);
  }
};

TEST_F(ImguiRendererTest, TableRowContextMenuChildExcludedFromColumnCount) {
  // ContextMenu is listed *first*, ahead of both real cells -- if it were
  // ever treated as a column, "c0"/"c1" would land in columns 1/2 instead
  // of 0/1 (or overflow into a wrapped second row).
  auto map = bdg::wish::import_json(R"({
    "type": "Table", "id": "t_ctx2", "columns": 2, "flags": 0, "headers": false,
    "children": {
      "ca": { "type": "TableColumn", "label": "Name" },
      "cb": { "type": "TableColumn", "label": "Value" },
      "r0": { "type": "TableRow", "children": {
        "ctx": { "type": "ContextMenu", "children": {
          "item": { "type": "MenuItem", "label": "Kill" }
        }},
        "c0": { "type": "Label", "text": "proc" },
        "c1": { "type": "Label", "text": "42" }
      }}
    }
  })");

  column_index_capturing_renderer r;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();

  ASSERT_EQ(r.label_columns.size(), 2u);
  EXPECT_EQ(r.label_columns[0], 0);
  EXPECT_EQ(r.label_columns[1], 1);
}

TEST_F(ImguiRendererTest, TableRowContextMenuOpensOnRightClickAnywhereOnRow) {
  auto map = bdg::wish::import_json(R"({
    "type": "Table", "id": "t_ctx3", "columns": 2, "flags": 0, "headers": false,
    "children": {
      "ca": { "type": "TableColumn", "label": "Name" },
      "cb": { "type": "TableColumn", "label": "Value" },
      "r0": { "type": "TableRow", "children": {
        "c0": { "type": "Label", "text": "proc" },
        "c1": { "type": "Label", "text": "42" },
        "ctx": { "type": "ContextMenu", "children": {
          "item": { "type": "MenuItem", "label": "Kill" }
        }}
      }}
    }
  })");

  // Frame 1: capture the row's own Selectable rect (the item immediately
  // preceding the row's ContextMenu child, per render_table()'s call order).
  preceding_item_rect_capturing_renderer rect_r;
  rect_r.begin_frame();
  in_window([&] { rect_r.render_node(*map[""], *sess_); });
  rect_r.end_frame();
  ASSERT_TRUE(rect_r.captured);
  ImVec2 center{(rect_r.rect_min.x + rect_r.rect_max.x) * 0.5f, (rect_r.rect_min.y + rect_r.rect_max.y) * 0.5f};

  // Frame 2: right-click the row's midpoint -- opens the popup and renders
  // its MenuItem child in this same frame, same as the standalone case.
  menu_item_capturing_renderer item_r;
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  fake_right_click_at(center);
  in_window([&] { item_r.render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  EXPECT_NE(item_r.menu_item_id, ImGuiID{0});
}

// ── Table: Shift+drag range-select extension ─────────────────────────────────

// Captures each TableRow's own Selectable rect via the same "preceding
// item" trick as preceding_item_rect_capturing_renderer above, keyed by the
// row's single Label cell text (TableRow itself is handled entirely inside
// render_table() and never dispatched through render_node(), so there's no
// direct hook on the row -- only on a cell within it).
class row_rect_capturing_renderer : public imgui_renderer {
 public:
  std::unordered_map<std::string, std::pair<ImVec2, ImVec2>> rects;

  void render_node(const ui_element& node, const context& s) override {
    if (node.as<bdg::bison::key_t>(dynamic::CLASS) == "Label"_key) {
      auto text = node.get_as<std::string>("text"_key, "");
      if (!text.empty() && !rects.count(text))
        rects[text] = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
    }
    imgui_renderer::render_node(node, s);
  }
};

class TableDragSelectTest : public ImguiRendererTest {
 protected:
  bdg::wish::ui_tree map_;
  std::unordered_map<std::string, std::pair<ImVec2, ImVec2>> row_rects_;
  std::vector<bdg::bison::dynamic> captured_row_selected_;

  void SetUp() override {
    ImguiRendererTest::SetUp();
    map_ = bdg::wish::import_json(R"({
      "type": "Table", "id": "t_drag", "columns": 1, "flags": 0, "headers": false,
      "children": {
        "ca": { "type": "TableColumn", "label": "Name" },
        "r0": { "type": "TableRow", "children": { "c0": { "type": "Label", "text": "row0" } } },
        "r1": { "type": "TableRow", "children": { "c0": { "type": "Label", "text": "row1" } } },
        "r2": { "type": "TableRow", "children": { "c0": { "type": "Label", "text": "row2" } } }
      }
    })");
    (*map_[""])["__wish_id"_key] = bdg::bison::key_t{hash_t{7}};

    row_rect_capturing_renderer rect_r;
    rect_r.begin_frame();
    in_window([&] { rect_r.render_node(*map_[""], *sess_); });
    rect_r.end_frame();
    row_rects_ = rect_r.rects;

    sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, bdg::bison::dynamic payload) {
      if (ev == "row_selected"_key)
        captured_row_selected_.push_back(std::move(payload));
    };
  }

  ImVec2 row_center(const std::string& row) const {
    auto& [mn, mx] = row_rects_.at(row);
    return ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
  }

  // Renders one more frame with the given held-mouse-drag state, then
  // drains any events the frame enqueued into captured_row_selected_.
  void drag_frame(const std::string& hovered_row, bool shift, bool mouse_down) {
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::GetIO().KeyShift = shift;
    ImGui::GetIO().MouseDown[0] = mouse_down;
    ImGui::GetIO().MousePos = row_center(hovered_row);
    in_window([&] { renderer_->render_node(*map_[""], *sess_); });
    ImGui::EndFrame();
    for (auto& ev : sess_->pending_events)
      if (sess_->emit_event)
        sess_->emit_event(ev.id, ev.event_name, ev.payload);
    sess_->pending_events.clear();
  }
};

TEST_F(TableDragSelectTest, ShiftDragExtendsSelectionToEachNewlyHoveredRow) {
  ASSERT_EQ(row_rects_.size(), 3u);

  drag_frame("row0", /*shift=*/true, /*mouse_down=*/true);
  ASSERT_EQ(captured_row_selected_.size(), 1u);
  EXPECT_EQ(captured_row_selected_[0].as<int32_t>("index"_key), 0);
  EXPECT_TRUE(captured_row_selected_[0].as<bool>("shift"_key));
  EXPECT_FALSE(captured_row_selected_[0].as<bool>("ctrl"_key));
  captured_row_selected_.clear();

  // The drag sweeps straight to row2 without pausing on row1 in between --
  // still extends correctly to whatever row is hovered this frame.
  drag_frame("row2", /*shift=*/true, /*mouse_down=*/true);
  ASSERT_EQ(captured_row_selected_.size(), 1u);
  EXPECT_EQ(captured_row_selected_[0].as<int32_t>("index"_key), 2);
}

TEST_F(TableDragSelectTest, ShiftDragHoveringTheSameRowAgainDoesNotReemit) {
  drag_frame("row1", /*shift=*/true, /*mouse_down=*/true);
  ASSERT_EQ(captured_row_selected_.size(), 1u);
  captured_row_selected_.clear();

  drag_frame("row1", /*shift=*/true, /*mouse_down=*/true);
  EXPECT_TRUE(captured_row_selected_.empty())
      << "hovering the same row again during the same drag must not re-emit";
}

TEST_F(TableDragSelectTest, ReleasingAndStartingANewShiftDragEmitsAgainForTheSameRow) {
  drag_frame("row1", /*shift=*/true, /*mouse_down=*/true);
  ASSERT_EQ(captured_row_selected_.size(), 1u);
  captured_row_selected_.clear();

  drag_frame("row1", /*shift=*/false, /*mouse_down=*/false); // released
  captured_row_selected_.clear();

  drag_frame("row1", /*shift=*/true, /*mouse_down=*/true); // fresh drag, same row
  EXPECT_EQ(captured_row_selected_.size(), 1u)
      << "the per-table dedupe cache must reset once the mouse button is released";
}

TEST_F(TableDragSelectTest, PlainClickDragWithoutShiftDoesNotExtendSelection) {
  // No Shift held: a plain click-drag across rows must stay free for a
  // row's own drag-and-drop (drag_type/drop_type), not trigger range-select.
  drag_frame("row0", /*shift=*/false, /*mouse_down=*/true);
  drag_frame("row2", /*shift=*/false, /*mouse_down=*/true);
  EXPECT_TRUE(captured_row_selected_.empty());
}

// ── Unknown class: no throw ───────────────────────────────────────────────────

TEST_F(ImguiRendererTest, UnknownClassDoesNotThrow) {
  // Rendering any fully-valid tree exercises the dispatch table, including
  // the else (unknown-class) branch when a class key is not in the table.
  // We verify no exception escapes render_node.
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"T","children":{"s":{"type":"Separator"}}})");
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  });
}

// ── Window with two Label children ───────────────────────────────────────────

// Counting subclass: wraps the real imgui_renderer and counts per-type calls.
class counting_imgui_renderer : public imgui_renderer {
 public:
  int label_count = 0;

  void render_node(const ui_element& node, const context& s) override {
    if (node.as<bdg::bison::key_t>(dynamic::CLASS) == "Label"_key)
      ++label_count;
    imgui_renderer::render_node(node, s);
  }
};

TEST_F(ImguiRendererTest, WindowWithTwoLabelsCallsRenderNodeTwiceForLabels) {
  constexpr auto desc = R"({
    "type": "Window",
    "title": "W",
    "children": {
      "a": { "type": "Label", "text": "first"  },
      "b": { "type": "Label", "text": "second" }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  counting_imgui_renderer r;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  EXPECT_EQ(r.label_count, 2);
}

// ── Step 10: layout support ───────────────────────────────────────────────────

TEST_F(ImguiRendererTest, VerticalLayoutWithThreeLabelsDoesNotThrow) {
  constexpr auto desc = R"({
    "type": "Window",
    "title": "VL",
    "children": {
      "vl": {
        "type": "VerticalLayout",
        "spacing": 4.0,
        "children": {
          "a": { "type": "Label", "text": "one"   },
          "b": { "type": "Label", "text": "two"   },
          "c": { "type": "Label", "text": "three" }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, HorizontalLayoutWithThreeButtonsDoesNotThrow) {
  constexpr auto desc = R"({
    "type": "Window",
    "title": "HL",
    "children": {
      "hl": {
        "type": "HorizontalLayout",
        "spacing": 4.0,
        "children": {
          "a": { "type": "Button", "label": "A" },
          "b": { "type": "Button", "label": "B" },
          "c": { "type": "Button", "label": "C" }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  });
}

// A hidden first child of a HorizontalLayout must not take the row with
// it: invisible children are skipped entirely (no empty group, no SameLine),
// so the visible ones lay out as if it weren't there.
TEST_F(ImguiRendererTest, HorizontalLayoutSkipsHiddenChildren) {
  constexpr auto desc = R"({
    "type": "VerticalLayout",
    "children": {
      "row": {
        "type": "HorizontalLayout",
        "spacing": 6.0,
        "children": {
          "hidden": { "type": "Button", "label": "Hidden", "visible": false },
          "shown":  { "type": "Button", "label": "Shown" },
          "next":   { "type": "Button", "label": "Next" }
        }
      },
      "below": { "type": "Button", "label": "Below" }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  for (int frame = 0; frame < 3; ++frame) {
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  }
  auto size_of = [&](const char* path) { return map[path]->last_rendered_size(); };
  EXPECT_GT(size_of("row.shown").x, 0.0f) << "the visible button rendered";
  EXPECT_GT(size_of("row.next").x, 0.0f);
  EXPECT_GT(size_of("below").x, 0.0f);
  const auto row = size_of("row");
  const auto shown = size_of("row.shown");
  const auto next = size_of("row.next");
  EXPECT_NEAR(row.x, shown.x + 6.0f + next.x, 1.0f) << "no gap or width left by the hidden child";
  EXPECT_NEAR(row.y, shown.y, 1.0f);
}

TEST_F(ImguiRendererTest, NestedLayoutTreeRendersWithoutError) {
  constexpr auto desc = R"({
    "type": "Window",
    "title": "Nested",
    "children": {
      "vl": {
        "type": "VerticalLayout",
        "children": {
          "row0": {
            "type": "HorizontalLayout",
            "children": {
              "lbl": { "type": "Label",  "text": "Name" },
              "btn": { "type": "Button", "label": "OK"  }
            }
          },
          "row1": {
            "type": "HorizontalLayout",
            "children": {
              "lbl": { "type": "Label",  "text": "Value" },
              "btn": { "type": "Button", "label": "Cancel" }
            }
          }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, VerticalLayoutSpacingZeroAndNonzeroDoNotThrow) {
  constexpr auto desc_zero = R"({
    "type": "Window", "title": "V0",
    "children": {
      "vl": {
        "type": "VerticalLayout", "spacing": 0.0,
        "children": {
          "a": { "type": "Label", "text": "A" },
          "b": { "type": "Label", "text": "B" }
        }
      }
    }
  })";
  constexpr auto desc_eight = R"({
    "type": "Window", "title": "V8",
    "children": {
      "vl": {
        "type": "VerticalLayout", "spacing": 8.0,
        "children": {
          "a": { "type": "Label", "text": "A" },
          "b": { "type": "Label", "text": "B" }
        }
      }
    }
  })";
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    auto m0 = bdg::wish::import_json(desc_zero);
    renderer_->render_node(*m0[""], *sess_);
    renderer_->end_frame();
  });
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    auto m8 = bdg::wish::import_json(desc_eight);
    renderer_->render_node(*m8[""], *sess_);
    renderer_->end_frame();
  });
}

// ── Splitter ──────────────────────────────────────────────────────────────────

TEST_F(ImguiRendererTest, SplitterWithTwoPanesDoesNotThrow) {
  constexpr auto desc = R"({
    "type": "Splitter",
    "children": {
      "a": { "type": "Label", "text": "Left"  },
      "b": { "type": "Label", "text": "Right" }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, SplitterSinglePaneRendersChildDirectly) {
  auto map = bdg::wish::import_json(R"({"type":"Splitter","children":{"a":{"type":"Label","text":"Only"}}})");
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, SplitterEvenSplitsUnsetPanesOnFirstRender) {
  auto map = bdg::wish::import_json(
      R"({"type":"Splitter","children":{"a":{"type":"Label","text":"A"},"b":{"type":"Label","text":"B"}}})");

  renderer_->begin_frame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  renderer_->end_frame();

  float wa = map["a"]->get_as<float>("width"_key, -1.0f);
  float wb = map["b"]->get_as<float>("width"_key, -1.0f);
  ASSERT_GT(wa, 0.0f);
  ASSERT_GT(wb, 0.0f);
  EXPECT_NEAR(wa, wb, 0.5f);
}

TEST_F(ImguiRendererTest, SplitterHorizontalOrientationUsesHeightField) {
  auto map = bdg::wish::import_json(R"({
    "type": "Splitter", "orientation": "horizontal",
    "children": {
      "a": { "type": "Label", "text": "Top"    },
      "b": { "type": "Label", "text": "Bottom" }
    }
  })");

  renderer_->begin_frame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  renderer_->end_frame();

  // Sizing goes into "height" for a horizontal splitter -- "width" is untouched.
  EXPECT_GT(map["a"]->get_as<float>("height"_key, -1.0f), 0.0f);
  EXPECT_FLOAT_EQ(map["a"]->get_as<float>("width"_key, 0.0f), 0.0f);
}

// Drags the bar between two panes and checks both the live field mutation
// and the "resized" event fired on release. Uses the same headless
// press/hold/release technique as ButtonEmitsClickedEvent (forced ActiveId,
// not a natural hover-click sequence) -- fine here since, unlike drag-drop
// (see DragDropTest's own doc comment), nothing in render_splitter consults
// ImGui's natural click-threshold bookkeeping; it only reads IsItemActive()
// and GetIO().MouseDelta.
TEST_F(ImguiRendererTest, SplitterDragResizesPanesAndEmitsResizedEvent) {
  bdg::bison::key_t last_event{hash_t{0}};
  float last_size1 = -1.0f, last_size2 = -1.0f;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic payload) {
    last_event = ev;
    const auto* s1 = payload.findField("size1"_key);
    const auto* s2 = payload.findField("size2"_key);
    last_size1 = (s1 && s1->is<float>()) ? s1->as<float>() : -1.0f;
    last_size2 = (s2 && s2->is<float>()) ? s2->as<float>() : -1.0f;
  };

  // "a" gets an explicit starting width; "b" is the last pane and always
  // fills the remainder, so it is deliberately left unset.
  constexpr auto desc = R"({
    "type": "Splitter", "thickness": 4.0, "min_pane_size": 20.0,
    "children": {
      "a": { "type": "Label", "text": "Left",  "width": 200.0 },
      "b": { "type": "Label", "text": "Right" }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  auto splitter_sid = bdg::wish::stable_id(*map[""]);
  auto pane_a_sid = bdg::wish::stable_id(*map["a"]);

  // Frame 1: render once (first-render init is a no-op here since "a" is
  // already explicit) and compute the drag bar's deterministic ImGui ID
  // from the same stable-id-based scheme render_splitter uses internally.
  ImGuiID bar_id{0};
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    ImGui::PushID(splitter_sid.c_str());
    bar_id = ImGui::GetID(("##sp_bar_" + pane_a_sid).c_str());
    ImGui::PopID();
  });
  renderer_->end_frame();

  ASSERT_FLOAT_EQ(map["a"]->get_as<float>("width"_key, 0.0f), 200.0f);
  float b_before = map["b"]->get_as<float>("width"_key, -1.0f);
  ASSERT_GT(b_before, 0.0f);

  // Frame 2: press-and-hold the bar, dragging 50px along the primary axis.
  ImGui::GetIO().MousePos.x += 50.0f;
  ImGui::NewFrame();
  {
    ImGuiContext& g = *GImGui;
    g.ActiveId = bar_id;
    g.ActiveIdIsAlive = bar_id;
    g.ActiveIdSource = ImGuiInputSource_Mouse;
    g.ActiveIdMouseButton = 0;
    g.ActiveIdWindow = ImGui::FindWindowByName("TestWindow");
    ImGui::GetIO().MouseDown[0] = true;
  }
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  EXPECT_FLOAT_EQ(map["a"]->get_as<float>("width"_key, 0.0f), 250.0f);
  EXPECT_FLOAT_EQ(map["b"]->get_as<float>("width"_key, 0.0f), b_before - 50.0f);

  // Frame 3: release.
  ImGui::NewFrame();
  ImGui::GetIO().MouseDown[0] = false;
  ImGui::GetIO().MouseReleased[0] = true;
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "resized"_key);
  EXPECT_FLOAT_EQ(last_size1, 250.0f);
  EXPECT_FLOAT_EQ(last_size2, b_before - 50.0f);
}

// ── Table, TableColumn, TableRow ──────────────────────────────────────────────

TEST_F(ImguiRendererTest, TableWithHeadersAndRowsDoesNotThrow) {
  constexpr auto desc = R"({
    "type": "Window", "title": "tbl",
    "children": {
      "t": { "type": "Table", "id": "t_basic", "columns": 3,
             "flags": "Resizable|RowBg|Borders", "headers": true,
        "children": {
          "ca": { "type": "TableColumn", "label": "Name"     },
          "cb": { "type": "TableColumn", "label": "Price"    },
          "cc": { "type": "TableColumn", "label": "Category" },
          "r0": { "type": "TableRow", "children": {
            "c0": { "type": "Label", "text": "Widget" },
            "c1": { "type": "Label", "text": "$9.99"  },
            "c2": { "type": "Label", "text": "HW"     }
          }},
          "r1": { "type": "TableRow", "children": {
            "c0": { "type": "Label", "text": "Gizmo" },
            "c1": { "type": "Label", "text": "$4.50" },
            "c2": { "type": "Label", "text": "SW"    }
          }}
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

// Records where each cell of a row starts, so a test can read the column
// positions a Table actually laid out (see ExtraRenderFns* below for the
// extra_render_fns mechanism).
namespace {
std::vector<float> g_cell_probe_x;

void render_cell_probe(bdg::wish::imgui_renderer&, const ui_element&, const context&) {
  g_cell_probe_x.push_back(ImGui::GetCursorScreenPos().x);
  ImGui::Dummy(ImVec2(10.0f, 10.0f));
}
} // namespace

TEST_F(ImguiRendererTest, ResizePushesTableFillsItsWidthWithTheStretchColumn) {
  // "resize_pushes" declares every column fixed to ImGui (so a border drag
  // pushes the following columns) but still gives the WidthStretch column
  // the spare width while the user has not resized anything.
  constexpr auto desc = R"({
    "type": "Table", "id": "t_push", "columns": 3, "outer_width": 600, "outer_height": 200,
    "flags": "Resizable|Borders|ScrollX|ScrollY", "headers": true, "resize_pushes": true,
    "children": {
      "ca": { "type": "TableColumn", "label": "A", "flags": "WidthFixed", "init_width": 100, "column_id": 0 },
      "cb": { "type": "TableColumn", "label": "B", "flags": "WidthStretch", "column_id": 1 },
      "cc": { "type": "TableColumn", "label": "C", "flags": "WidthFixed", "init_width": 80, "column_id": 2 },
      "r0": { "type": "TableRow", "children": {
        "c0": { "type": "Label", "text": "" },
        "c1": { "type": "Label", "text": "" },
        "c2": { "type": "Label", "text": "" }
      }}
    }
  })";
  auto map = bdg::wish::import_json(desc);
  for (const char* cell : {"r0.c0", "r0.c1", "r0.c2"})
    (*map[cell])[dynamic::CLASS] = "CellProbe"_key;

  imgui_renderer r({{"CellProbe"_key.id, render_cell_probe}});
  auto columns = [&] {
    for (int i = 0; i < 4; ++i) { // a few frames for the widths to settle
      g_cell_probe_x.clear();
      r.begin_frame();
      in_window([&] { r.render_node(*map[""], *sess_); });
      r.end_frame();
    }
    return g_cell_probe_x;
  };

  auto x = columns();
  ASSERT_EQ(x.size(), 3u);
  const float table_left = x[0];
  EXPECT_NEAR(x[1] - x[0], 100.0f, 20.0f) << "A keeps its fixed width";
  EXPECT_GT(x[2] - x[1], 300.0f) << "B takes the spare width";
  EXPECT_LE(x[2] + 80.0f, table_left + 600.0f) << "C still fits: no horizontal overflow";
  EXPECT_GT(x[2] + 80.0f, table_left + 560.0f) << "...and the columns reach the table's right edge";

  // Until the user resizes a column, the fill column follows the table's width.
  const float c_before = x[2];
  (*map[""])["outer_width"_key] = 500.0f;
  x = columns();
  ASSERT_EQ(x.size(), 3u);
  EXPECT_NEAR(c_before - x[2], 100.0f, 2.0f);
}

TEST_F(ImguiRendererTest, TableCellsRenderWithoutThrowIncludingButton) {
  // Verify that a Table containing TableColumn, TableRow, and a Button in a
  // cell renders across multiple frames without crashing.  Button click events
  // are covered by ButtonEmitsClickedEvent; here we focus on table plumbing.
  constexpr auto desc = R"({
    "type": "Table", "id": "t_btn", "columns": 2,
    "flags": "Borders", "headers": true,
    "children": {
      "ca": { "type": "TableColumn", "label": "Name"   },
      "cb": { "type": "TableColumn", "label": "Action" },
      "r0": { "type": "TableRow", "children": {
        "c0": { "type": "Label",  "text": "Item A"  },
        "c1": { "type": "Button", "label": "Select" }
      }}
    }
  })";
  auto map = bdg::wish::import_json(desc);

  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
}

TEST_F(ImguiRendererTest, AutoHeightTableInsideVerticalLayoutDoesNotGrowFrameToFrame) {
  // Regression test: a Table with no explicit "outer_height" that is an
  // *auto* (height:0, the default -- not set at all here) child of a
  // VerticalLayout must render at a stable, row-count-driven size forever,
  // never compounding. Table has no measure_fn of its own (see
  // imgui_layout.cpp's measure_dispatch_fns() comment) -- its natural size
  // comes from ui_element::last_rendered_size(), this node's own previous
  // frame's *real* rendered size. If render_table() fed that back in as
  // this frame's outer_height whenever an ancestor's arrange pass merely
  // touched this node (rather than only when a real hint-driven box was
  // given), any ImGui-side overhead added on top of a requested
  // outer_height compounds without bound across frames -- confirmed via
  // WISH_LAYOUT_DEBUG_LOG against top's real auto-height
  // "proc_table" as a sustained growth, never settling, several frames
  // after this exact scenario was introduced by deleting measure_table()'s
  // row-height formula in favor of the generic fallback.
  constexpr auto desc = R"({
    "type": "Window", "title": "T2", "width": 300, "height": 400,
    "pos_x": 0, "pos_y": 0,
    "children": { "vl": { "type": "VerticalLayout", "children": {
      "tbl": { "type": "Table", "id": "t_auto", "columns": 1, "children": {
        "c": { "type": "TableColumn", "label": "Col" },
        "r0": { "type": "TableRow" }
      }}
    }}}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& tbl = *map["vl.tbl"];

  std::vector<vec2f> sizes;
  for (int i = 0; i < 10; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
    sizes.push_back(tbl.last_rendered_size());
  }

  // Settles after the first frame (a real row-count-driven height) and
  // never changes again -- not merely "close", but bit-for-bit stable,
  // since even a slow monotonic drift (the actual bug) would eventually
  // show up as a real visual/functional regression.
  for (size_t i = 2; i < sizes.size(); ++i) {
    EXPECT_FLOAT_EQ(sizes[i].x, sizes[1].x) << "frame " << i;
    EXPECT_FLOAT_EQ(sizes[i].y, sizes[1].y) << "frame " << i;
  }
}

TEST_F(ImguiRendererTest, ScrollYTableSticksToTrueBottomAfterABatchOfNewRowsInOneFrame) {
  // Regression test for a real user-reported bug (modules/bdg/desktop/tail
  // running "tail -f": several lines appended to the watched file between
  // two polls arrive as one push_lines() batch, all landing in a single
  // render frame). The sticky-bottom auto-scroll (render_table()'s "Stick
  // to the bottom..." block) used to target SetScrollY(GetScrollMaxY()).
  // GetScrollMaxY() reflects the content height ImGui finished computing
  // at the *previous* frame's End()/EndChild(), not whatever was just
  // rendered this frame -- invisible for rows trickling in one per frame
  // (each frame's stale target still moves closer, settling within a
  // frame or two) but visibly wrong for a whole batch landing in one
  // frame: the view lands exactly where the bottom was *before* that
  // batch, one batch short of the real bottom, and never catches up
  // (row_idx == last_count on every later frame, so the "just grew"
  // branch never fires again). Fixed by SetScrollHereY(1.0f), which
  // targets the cursor position actually reached this frame, reflecting
  // the whole batch immediately.
  constexpr auto desc = R"({
    "type": "Window", "title": "T3b", "width": 300, "height": 220,
    "pos_x": 0, "pos_y": 0,
    "children": { "tbl": {
      "type": "Table", "id": "t_scroll", "columns": 1, "outer_height": 60,
      "flags": "ScrollY",
      "children": { "c": { "type": "TableColumn", "label": "Col" } }
    }}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& tbl = *map["tbl"];
  // A unique string key (not a small int like the id{7}/{42}/{99} used by
  // other tests in this file) so this test's entry in render_table()'s
  // process-lifetime table_row_count_cache() can never collide with one
  // left behind by another test.
  tbl["__wish_id"_key] = "__ScrollYTableSticksToTrueBottomAfterABatchOfNewRowsInOneFrame__"_key;

  size_t next_row_key = 0;
  auto add_rows = [&](int count) {
    auto* children_p = tbl.findField<dynamic_ptr>("children"_key);
    ASSERT_NE(children_p, nullptr);
    ASSERT_TRUE(static_cast<bool>(*children_p));
    auto& children = *children_p;
    for (int i = 0; i < count; ++i) {
      bdg::wish::ui_element_ptr cell{std::static_pointer_cast<bdg::wish::ui_element>(
          std::shared_ptr<dynamic>(dynamic::create_instance("wish"_key, "Label"_key)))};
      (*cell)["text"_key] = "row " + std::to_string(next_row_key);
      auto row_children = dynamic_ptr{bdg::bison::key_t{0U}, {}};
      (*row_children)[size_t{0}] = dynamic_ptr{cell};

      bdg::wish::ui_element_ptr row{std::static_pointer_cast<bdg::wish::ui_element>(
          std::shared_ptr<dynamic>(dynamic::create_instance("wish"_key, "TableRow"_key)))};
      (*row)["children"_key] = row_children;
      (*row)["order"_key] = static_cast<int32_t>(next_row_key);

      (*children)[next_row_key] = dynamic_ptr{row};
      ++next_row_key;
    }
    tbl.refresh_children_order();
  };

  auto render_frame = [&] {
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  };

  // Frame 1: a handful of rows. First-ever render for this table id also
  // counts as "growth" (last_count starts at 0), so this already scrolls
  // toward the bottom for these rows.
  add_rows(3);
  render_frame();

  // Frame 2: no new rows -- lets the scroll target frame 1 set actually
  // apply (ImGui applies a pending scroll target at the *next* frame's
  // window Begin()).
  render_frame();

  // Frame 3: a whole batch lands in one call, exactly like several new
  // lines arriving between two polls of a followed file.
  add_rows(20);
  render_frame();

  // Frame 4: no new rows -- lets frame 3's scroll target apply, and lets
  // ScrollMax catch up to frame 3's real (23-row) content height.
  render_frame();

  ImGuiContext& g = *ImGui::GetCurrentContext();
  ImGuiWindow* inner = nullptr;
  for (ImGuiWindow* w : g.Windows) {
    if ((w->Flags & ImGuiWindowFlags_ChildWindow) && w->ScrollMax.y > 0.0f) {
      inner = w;
      break;
    }
  }
  ASSERT_NE(inner, nullptr) << "no scrollable child window found -- table never needed to scroll";
  EXPECT_NEAR(inner->Scroll.y, inner->ScrollMax.y, 1.0f)
      << "scroll.y=" << inner->Scroll.y << " scroll_max.y=" << inner->ScrollMax.y
      << " -- view is stuck short of the true bottom after the batch";
}

TEST_F(ImguiRendererTest, StretchTabBarWrappingFillHeightTableDoesNotGrowFrameToFrame) {
  // Regression test for a real user-reported bug (modules/bdg/desktop/tail,
  // git, nano): a "outer_height": -1 Table nested inside a TabItem/TabBar
  // that is itself an *auto* (height:0, the default) child of a
  // VerticalLayout grows without bound over successive frames, visible as a
  // table/window that "keeps getting taller" the longer the app renders.
  //
  // TabBar has no measure_fn of its own (see imgui_layout.cpp's
  // measure_dispatch_fns() comment), so its natural size for the *next*
  // frame's arrange pass comes from ui_element::last_rendered_size() --
  // this node's own previous frame's real rendered rect, captured via a
  // BeginGroup()/EndGroup() wrap (imgui_renderer.cpp's needs_group_wrap)
  // that spans everything drawn inside the tab strip AND the active tab's
  // content. Since that content includes a Table asking to fill whatever
  // ambient region it's given ("outer_height": -1), TabBar's own
  // last_rendered_size() already embeds however much room the Table filled
  // -- feeding that back as an *auto* child's own natural height hands the
  // Table even more room next frame, compounding without bound (confirmed
  // via WISH_LAYOUT_DEBUG_LOG against a live tail session: +250px per
  // rendered frame, no ceiling). Marking the TabBar itself as a stretch
  // (height:-1) child breaks the cycle: its size becomes a deterministic
  // share of the VerticalLayout's own real avail instead of a function of
  // what it rendered last time -- see render_vertical_layout() for how a
  // nonzero height hint gets a real bounding BeginChild() wrap.
  constexpr auto desc = R"({
    "type": "Window", "title": "T3", "width": 300, "height": 400,
    "pos_x": 0, "pos_y": 0,
    "children": { "vl": { "type": "VerticalLayout", "children": {
      "hdr": { "type": "Label", "text": "Header" },
      "tabs": { "type": "TabBar", "id": "tb", "height": -1, "children": {
        "t0": { "type": "TabItem", "label": "All", "children": {
          "tbl": { "type": "Table", "id": "t_fill", "columns": 1, "outer_height": -1, "children": {
            "c": { "type": "TableColumn", "label": "Col" },
            "r0": { "type": "TableRow" }
          }}
        }}
      }}
    }}}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& tab_bar = *map["vl.tabs"];

  std::vector<vec2f> sizes;
  for (int i = 0; i < 10; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
    sizes.push_back(tab_bar.last_rendered_size());
  }

  // Settles after the first frame and never changes again -- not merely
  // "close", but bit-for-bit stable, since even a slow monotonic drift (the
  // actual bug) would eventually show up as a real visual regression.
  for (size_t i = 2; i < sizes.size(); ++i) {
    EXPECT_FLOAT_EQ(sizes[i].x, sizes[1].x) << "frame " << i;
    EXPECT_FLOAT_EQ(sizes[i].y, sizes[1].y) << "frame " << i;
  }
}

TEST_F(ImguiRendererTest, RelabelingSelectedTabItemKeepsItSelected) {
  // Regression test for a real user-reported bug (modules/bdg/desktop/nano):
  // a tab's whole "label" string used to be passed straight to
  // ImGui::BeginTabItem() as its ID. nano's unsaved-changes indicator
  // toggles a tab's label between e.g. "test.txt" and "test.txt *" as the
  // user edits/saves -- since that changed the ACTIVE tab's ImGui ID too,
  // ImGui saw the previously-selected tab vanish and a brand-new tab appear
  // in its place, and its own tab-bar fallback silently handed "selected"
  // to a sibling tab instead (observed live: saving the active middle tab
  // moved selection to a neighboring tab, with no click involved at all).
  // render_tab_item() now suffixes the label with "###<stable_id>" (see
  // with_id() in imgui_ui_renderer.cpp, the same convention already used
  // for Window titles -- see WindowRestoresFloatingSizeAfterUndock above)
  // so a tab's ID depends only on its node identity, never its display text.
  constexpr auto desc = R"({
    "type": "Window", "title": "T4", "width": 300, "height": 400,
    "pos_x": 0, "pos_y": 0,
    "children": { "tabs": { "type": "TabBar", "id": "tb", "children": {
      "tab_b": { "type": "TabItem", "label": "b *", "order": 0,
                 "children": { "marker": { "type": "Label", "text": "b-content" } } },
      "tab_a": { "type": "TabItem", "label": "a", "order": 1,
                 "children": { "marker": { "type": "Label", "text": "a-content" } } }
    }}}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& tab_b = static_cast<bdg::wish::ui_tab_item&>(*map["tabs.tab_b"]);
  auto& tab_a = static_cast<bdg::wish::ui_tab_item&>(*map["tabs.tab_a"]);

  // Frame 1: tab_b is the first TabItem in a fresh TabBar, so it's
  // auto-selected -- confirm via its own is_selected() bookkeeping
  // (set by render_tab_item()'s edge-triggered "selected" event logic).
  renderer_->begin_frame();
  renderer_->render_node(*map[""], *sess_);
  renderer_->end_frame();
  ASSERT_TRUE(tab_b.is_selected());
  ASSERT_FALSE(tab_a.is_selected());

  // Frame 2: simulate the "*" suffix clearing (Ctrl+S, or nano's "Save"
  // button, on the active tab) -- nothing else about the tab changes, and
  // nothing is clicked.
  tab_b["label"_key] = std::string{"b"};
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  renderer_->render_node(*map[""], *sess_);
  ImGui::EndFrame();

  EXPECT_TRUE(tab_b.is_selected()) << "relabeling the active tab must not hand selection to a sibling";
  EXPECT_FALSE(tab_a.is_selected());
}

TEST_F(ImguiRendererTest, TabItemScrollGivesContentItsOwnScrollRegion) {
  // Regression test for a real user-reported bug (examples/demo): scrolling
  // down inside a tab used to scroll the whole enclosing Window, carrying the
  // TabBar's tab-selection row out of view. "scroll": true on a TabItem now
  // wraps its content in a BeginChild() that fills the region below the tab
  // row, so overflow scrolls inside the tab and the row stays pinned.
  auto build = [](bool scroll) {
    std::string rows;
    for (int i = 0; i < 60; ++i)
      rows += "\"l" + std::to_string(i) + "\": { \"type\": \"Label\", \"text\": \"row " + std::to_string(i) + "\" },";
    rows.pop_back();
    // A header label + separator above the TabBar, mirroring examples/demo's
    // status bar -- this is what makes GetContentRegionAvail() at the tab
    // content point differ from the whole-window height.
    return std::string(R"({
      "type": "Window", "title": "TS", "width": 300, "height": 200, "pos_x": 0, "pos_y": 0,
      "children": {
        "hdr": { "type": "Label", "text": "header" },
        "sep": { "type": "Separator" },
        "tabs": { "type": "TabBar", "id": "tb", "children": {
          "t0": { "type": "TabItem", "label": "One", "scroll": )") +
           (scroll ? "true" : "false") + R"(, "children": { )" + rows + R"( } }
        }}
      }
    })";
  };

  auto render = [&](const std::string& desc) {
    auto map = bdg::wish::import_json(desc);
    // A few frames to let ImGui settle any first-frame scrollbar reservation.
    for (int i = 0; i < 4; ++i) {
      renderer_->begin_frame();
      renderer_->render_node(*map[""], *sess_);
      renderer_->end_frame();
    }
  };

  auto find_window = [](auto pred) -> ImGuiWindow* {
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
      if (w->WasActive && pred(w))
        return w;
    return nullptr;
  };
  auto is_tab_scroll_child = [](ImGuiWindow* w) {
    return (w->Flags & ImGuiWindowFlags_ChildWindow) && std::string(w->Name).find("tabscroll_") != std::string::npos;
  };
  auto is_outer = [](ImGuiWindow* w) {
    return !(w->Flags & ImGuiWindowFlags_ChildWindow) && std::string(w->Name).rfind("TS", 0) == 0;
  };

  // scroll:true -- an inner "##tabscroll_" child owns the overflow; the
  // top-level Window itself does not need to scroll, so the tab row stays put.
  render(build(true));
  ImGuiWindow* inner = find_window(is_tab_scroll_child);
  ASSERT_NE(inner, nullptr) << "scroll:true did not create a tab content child window";
  EXPECT_GT(inner->ScrollMax.y, 0.0f) << "tab content child should overflow and scroll internally";
  ImGuiWindow* outer = find_window(is_outer);
  ASSERT_NE(outer, nullptr);
  EXPECT_LE(outer->ScrollMax.y, 2.0f)
      << "outer window must not scroll when the tab owns its scroll region -- ScrollMax.y=" << outer->ScrollMax.y;

  // The fill child fills the enclosing window's visible height (bar a small
  // bottom margin) -- it is never starved to a sliver, and never overruns
  // past the window edge (which would clip its own lower rows).
  float outer_visible_bottom = outer->InnerClipRect.Max.y;
  float child_bottom = inner->Pos.y + inner->Size.y;
  EXPECT_GT(child_bottom, outer_visible_bottom - 24.0f)
      << "tab content child stops well short of the window bottom: child_bottom=" << child_bottom
      << " window_visible_bottom=" << outer_visible_bottom;
  EXPECT_LT(child_bottom, outer_visible_bottom + 2.0f)
      << "tab content child overruns the window bottom: child_bottom=" << child_bottom
      << " window_visible_bottom=" << outer_visible_bottom;

  // scroll:false baseline -- no such child; the overflow lands on the Window.
  render(build(false));
  EXPECT_EQ(find_window(is_tab_scroll_child), nullptr);
  ImGuiWindow* outer2 = find_window(is_outer);
  ASSERT_NE(outer2, nullptr);
  EXPECT_GT(outer2->ScrollMax.y, 100.0f) << "baseline: the whole window scrolls, carrying the tab row out of view";
}

TEST_F(ImguiRendererTest, ManyTabTabBarDoesNotInflateEnclosingWindowContentSize) {
  // Regression test for a real user-reported bug (examples/demo, docked): a
  // TabBar with many tabs gave its enclosing Window a spurious scrollbar even
  // when the content clearly fit. render_node() used to wrap every TabItem in
  // BeginGroup()/EndGroup(); EndGroup()'s trailing Dummy()+ItemSize() advances
  // the enclosing window's DC.CursorMaxPos by one ItemSpacing.y for *every
  // non-selected tab* -- height the window never actually drew (a non-selected
  // tab renders only its button, in the strip). N tabs => (N-1)*ItemSpacing.y
  // of phantom content. TabItem is no longer group-wrapped.
  auto content_size_with = [&](int n_tabs) {
    std::string tabs;
    for (int i = 0; i < n_tabs; ++i) {
      if (i) tabs += ",";
      tabs += "\"t" + std::to_string(i) + "\": { \"type\": \"TabItem\", \"label\": \"Tab " + std::to_string(i) +
              "\", \"children\": { \"x" + std::to_string(i) + "\": { \"type\": \"Label\", \"text\": \"hi\" } } }";
    }
    auto map = bdg::wish::import_json(
        std::string(R"({ "type": "Window", "title": "MT", "width": 400, "height": 500, "pos_x": 0, "pos_y": 0,
          "children": { "tabs": { "type": "TabBar", "id": "tb", "children": { )") +
        tabs + R"( }}}})");
    for (int i = 0; i < 4; ++i) {
      renderer_->begin_frame();
      renderer_->render_node(*map[""], *sess_);
      renderer_->end_frame();
    }
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
      if (w->WasActive && std::string(w->Name).rfind("MT", 0) == 0 && !(w->Flags & ImGuiWindowFlags_ChildWindow))
        return w->ContentSize.y;
    return -1.0f;
  };

  float c2 = content_size_with(2);
  float c20 = content_size_with(20);
  ASSERT_GT(c2, 0.0f);
  ASSERT_GT(c20, 0.0f);
  // The visible content (one tab's single Label) is identical regardless of
  // tab count -- so is the window's content height, bar sub-pixel rounding.
  EXPECT_NEAR(c20, c2, 2.0f) << "content height grew with tab count: 2 tabs=" << c2 << " 20 tabs=" << c20;
}

// ── Docking: undock restores pre-dock floating size ──────────────────────────

TEST_F(ImguiRendererTest, WindowRestoresFloatingSizeAfterUndock) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto map = bdg::wish::import_json(R"({"type":"Window","title":"Dockable","width":400,"height":300})");
  auto& win = static_cast<bdg::wish::window&>(*map[""]);
  // "###" (not "##") matches with_id()'s convention in imgui_ui_renderer.cpp:
  // the ID must depend only on stable_id(), not the visible "Dockable"
  // prefix, so editing a window's title doesn't reset ImGui's per-window
  // state (position/size/dock/focus) -- see with_id()'s doc comment. Calls
  // the real stable_id() helper (rather than reimplementing its "__wish_id"
  // formula here) so this doesn't silently drift from stable_id()'s own
  // fallback logic -- this ad-hoc `import_json()` tree has no real
  // "__wish_id" of its own (never registered with a session's object
  // system), so stable_id() falls back to this node's own address, not a
  // hardcoded "0" -- see stable_id()'s own doc comment.
  std::string label = "Dockable###" + bdg::wish::stable_id(win);

  // Render one floating frame: establishes the ImGuiCond_Once 400x300 size
  // and populates the hidden __float_width__/__float_height__ fields.
  renderer_->begin_frame();
  renderer_->render_node(win, *sess_);
  renderer_->end_frame();
  EXPECT_EQ(win.float_width(), 400);
  EXPECT_EQ(win.float_height(), 300);

  // Programmatically dock the window via DockBuilder (no simulated drag
  // needed -- imgui_internal.h is already included above).
  //
  // ImGui::GetID() hashes against GImGui->CurrentWindow, so it can only be
  // called inside a Begin()/End() scope; here we're between frames (right
  // after end_frame()), so CurrentWindow is null and GetID() would
  // dereference it unconditionally (no assert in release builds -- this
  // segfaulted before this fix, see git history for the investigation).
  // ImHashStr() computes the same kind of stable id without touching
  // CurrentWindow, which is all a docking id needs to be.
  ImGuiID dock_id = ImHashStr("TestDockSpace");
  ImGui::DockBuilderRemoveNode(dock_id);
  ImGui::DockBuilderAddNode(dock_id, ImGuiDockNodeFlags_None);
  ImGui::DockBuilderSetNodeSize(dock_id, ImVec2(800, 600));
  ImGui::DockBuilderDockWindow(label.c_str(), dock_id);
  ImGui::DockBuilderFinish(dock_id);

  // A live DockSpace() host is required for ImGui to merge the pending dock
  // request into a real dock node. Drive a bounded number of frames until
  // the window reports as docked.
  bool docked = false;
  for (int i = 0; i < 5 && !docked; ++i) {
    renderer_->begin_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(800, 600));
    ImGui::Begin(
        "Host",
        nullptr,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove);
    ImGui::DockSpace(dock_id, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    renderer_->render_node(win, *sess_);
    renderer_->end_frame();
    auto* w = ImGui::FindWindowByName(label.c_str());
    docked = w && w->DockIsActive;
  }
  ASSERT_TRUE(docked);
  ImVec2 docked_size = ImGui::FindWindowByName(label.c_str())->Size;
  EXPECT_NE(docked_size.x, 400.0f); // sanity: docking actually changed the size

  // Force undock via DockBuilder's documented idiom (dock to node 0).
  ImGui::DockBuilderDockWindow(label.c_str(), 0);

  bool restored = false;
  for (int i = 0; i < 3 && !restored; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(win, *sess_);
    renderer_->end_frame();
    auto* w = ImGui::FindWindowByName(label.c_str());
    restored = w && !w->DockIsActive && w->Size.x == 400.0f && w->Size.y == 300.0f;
  }
  EXPECT_TRUE(restored);
}

// ── Modal: true input-blocking popup ─────────────────────────────────────────

TEST_F(ImguiRendererTest, ModalWindowSetsModalAndNoDockingFlags) {
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"MB","modal":true})");
  auto& win = *map[""];
  std::string label = "MB###" + bdg::wish::stable_id(win);

  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win, *sess_);
  renderer_->end_frame();

  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  EXPECT_TRUE(w->Flags & ImGuiWindowFlags_Modal);
  EXPECT_TRUE(w->Flags & ImGuiWindowFlags_NoDocking);
}

TEST_F(ImguiRendererTest, ModalWindowStaysOpenAcrossFramesWithoutReopening) {
  // OpenPopup() must be called exactly once (on activation), not every
  // frame -- render several frames and confirm the popup stays open and the
  // one-shot latch (__modal_opened__) stays true, with no crash from a
  // mismatched Begin/End or popup-stack assertion.
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"MB","modal":true})");
  auto& win = static_cast<bdg::wish::window&>(*map[""]);
  std::string label = "MB###" + bdg::wish::stable_id(win);

  // ImGui::IsPopupOpen(name) requires an active window scope (it calls
  // ImGuiWindow::GetID() on the current window), so it can only be checked
  // from inside a Begin/End pair -- same caveat documented above for
  // ImGui::GetID() between frames. Check it via render_window's own return
  // path instead: FindWindowByName() (used elsewhere in this file between
  // frames) plus the __modal_opened__ latch are sufficient to confirm the
  // popup opened once and stayed open, without crashing.
  (void)label;
  for (int i = 0; i < 3; ++i) {
    EXPECT_NO_THROW({
      renderer_->begin_frame();
      bdg::wish::render_window(*renderer_, win, *sess_);
      renderer_->end_frame();
    });
    EXPECT_TRUE(win.modal_opened());
  }
  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  EXPECT_TRUE(w->WasActive);
}

TEST_F(ImguiRendererTest, NonClosableModalEmitsClosedWhenPopupClosedProgrammatically) {
  // No closable field, so the only way this modal closes is via
  // ImGui::CloseCurrentPopup() (e.g. an in-content OK/Cancel handler).
  // ClosePopupToLevel(0, true) is the same internal call CloseCurrentPopup()
  // makes; it's already used in this file (via imgui_internal.h) for
  // DockBuilder above.
  bdg::bison::key_t last_event{hash_t{0}};
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) { last_event = ev; };

  auto map = bdg::wish::import_json(R"({"type":"Window","title":"MB","modal":true})");
  auto& win = static_cast<bdg::wish::window&>(*map[""]);
  win["__wish_id"_key] = bdg::bison::key_t{hash_t{99}};

  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win, *sess_);
  renderer_->end_frame();
  EXPECT_TRUE(win.modal_opened());

  ImGui::ClosePopupToLevel(0, true);

  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win, *sess_);
  renderer_->end_frame();

  EXPECT_FALSE(win.modal_opened());
  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();
  EXPECT_EQ(last_event, "closed"_key);
}

TEST_F(ImguiRendererTest, ClosableModalDoesNotDoubleFireOnNormalFrame) {
  // Sanity check: a closable modal that nobody has closed must not emit
  // "closed" just from being rendered normally across frames.
  bool event_fired = false;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t, dynamic) { event_fired = true; };

  auto map = bdg::wish::import_json(R"({"type":"Window","title":"MB","modal":true,"closable":true})");
  auto& win = *map[""];

  for (int i = 0; i < 2; ++i) {
    renderer_->begin_frame();
    bdg::wish::render_window(*renderer_, win, *sess_);
    renderer_->end_frame();
  }
  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_FALSE(event_fired);
}

// ── Modal: app-requested close (message_box::request_close()'s mechanism) ────

TEST_F(ImguiRendererTest, RequestCloseFieldClosesPopupAndFiresClosedEvent) {
  // Mirrors what message_box::request_close() does: app code (running
  // outside any ImGui frame) can't call ImGui::CloseCurrentPopup() itself,
  // so it sets this hidden field instead and waits for render_window() to
  // act on it and confirm the close via a "closed" event.
  bdg::bison::key_t last_event{hash_t{0}};
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) { last_event = ev; };

  auto map = bdg::wish::import_json(R"({"type":"Window","title":"MB","modal":true})");
  auto& win = static_cast<bdg::wish::window&>(*map[""]);

  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win, *sess_);
  renderer_->end_frame();
  ASSERT_TRUE(win.modal_opened());

  // Simulate an app handler's request_close(): set the field directly,
  // exactly as message_box::request_close() does via a session lock, with
  // no accompanying real ImGui call (that's render_window()'s job).
  win["__request_close__"_key] = true;

  // Frame where render_window() notices the request and calls
  // CloseCurrentPopup() -- must also mark the session dirty on its own
  // (nothing else does), or a caller relying on the dirty flag to decide
  // whether to render again would stall here forever.
  sess_->dirty.store(false, std::memory_order_release);
  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win, *sess_);
  renderer_->end_frame();
  EXPECT_TRUE(sess_->dirty.load(std::memory_order_acquire));
  EXPECT_FALSE(win.get_as<bool>("__request_close__"_key, true));

  // Next frame: BeginPopupModal now reports closed; "closed" fires and the
  // one-shot latch resets, ready for this exact ID to be reopened cleanly.
  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win, *sess_);
  renderer_->end_frame();
  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "closed"_key);
  EXPECT_FALSE(win.modal_opened());
}

TEST_F(ImguiRendererTest, SecondModalReusingSameStableIdOpensCleanlyAfterProperClose) {
  // Regression test for the actual reported bug: a *second* modal instance
  // that reuses the first one's stable id (e.g. because
  // form::next_available_key() recycled the freed key -- see
  // message_box::rebuild()) must open normally on its very first render,
  // not require an unrelated input event before ImGui's popup stack
  // reconciles. This only holds if the first instance was closed the
  // proper way (ImGui::CloseCurrentPopup(), not just abandoned).
  auto map1 = bdg::wish::import_json(R"({"type":"Window","title":"First","modal":true})");
  auto& win1 = static_cast<bdg::wish::window&>(*map1[""]);
  win1["__path__"_key] = std::string{"__test_modal_reuse__"};

  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win1, *sess_);
  renderer_->end_frame();
  ASSERT_TRUE(win1.modal_opened());

  // Properly close it -- the fixed request_close()/"__request_close__" path.
  win1["__request_close__"_key] = true;
  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win1, *sess_);
  renderer_->end_frame();
  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win1, *sess_);
  renderer_->end_frame();
  ASSERT_FALSE(win1.modal_opened());
  // win1 is now abandoned (as remove_internal_objects() would do) -- never
  // rendered again, same as a real form after its "closed" event fires.

  auto map2 = bdg::wish::import_json(R"({"type":"Window","title":"Second","modal":true})");
  auto& win2 = static_cast<bdg::wish::window&>(*map2[""]);
  win2["__path__"_key] = std::string{"__test_modal_reuse__"}; // same stable id as win1

  renderer_->begin_frame();
  bdg::wish::render_window(*renderer_, win2, *sess_);
  renderer_->end_frame();

  // Must open on this very first render -- no extra frame/input needed.
  EXPECT_TRUE(win2.modal_opened());
  std::string label = "Second###" + bdg::wish::stable_id(win2);
  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  EXPECT_TRUE(w->Flags & ImGuiWindowFlags_Modal);
}

// ── Construction-time extra_render_fns dispatch ──────────────────────────────
//
// imgui_renderer's dispatch table is seeded with wish's built-ins at
// construction and merged with whatever the caller passes as
// extra_render_fns -- see imgui_renderer::imgui_renderer(). These functions
// must be plain function pointers (render_fn's signature), so state is
// tracked via file-scope statics rather than captures.

namespace {
bool g_dummy_render_called = false;

void render_dummy_test_element(bdg::wish::imgui_renderer&, const ui_element&, const context&) {
  g_dummy_render_called = true;
}
} // namespace

TEST_F(ImguiRendererTest, ExtraRenderFnsDispatchesToProjectSpecificClass) {
  g_dummy_render_called = false;
  auto map = bdg::wish::import_json(R"({"type":"Label","text":"x"})");
  auto& node = *map[""];
  node[dynamic::CLASS] = "DummyTestElement"_key;

  imgui_renderer r({{"DummyTestElement"_key.id, render_dummy_test_element}});
  r.begin_frame();
  in_window([&] { r.render_node(node, *sess_); });
  r.end_frame();

  EXPECT_TRUE(g_dummy_render_called);
}

TEST_F(ImguiRendererTest, ExtraRenderFnsDoNotClobberUnrelatedBuiltIns) {
  g_dummy_render_called = false;
  auto map = bdg::wish::import_json(R"({"type":"Label","text":"built-in"})");

  // Constructed with an extra entry for an unrelated class id -- the "Label"
  // built-in must still dispatch to wish's own render_label, not the dummy.
  imgui_renderer r({{"DummyTestElement"_key.id, render_dummy_test_element}});
  EXPECT_NO_THROW({
    r.begin_frame();
    in_window([&] { r.render_node(*map[""], *sess_); });
    r.end_frame();
  });

  EXPECT_FALSE(g_dummy_render_called);
}

TEST_F(ImguiRendererTest, ExtraRenderFnsOverrideIsPerInstanceNotGlobal) {
  g_dummy_render_called = false;
  auto map = bdg::wish::import_json(R"({"type":"Label","text":"overridden"})");

  // One instance overrides "Label"'s built-in dispatch entry...
  imgui_renderer overriding_r({{"Label"_key.id, render_dummy_test_element}});
  overriding_r.begin_frame();
  in_window([&] { overriding_r.render_node(*map[""], *sess_); });
  overriding_r.end_frame();
  EXPECT_TRUE(g_dummy_render_called);

  // ...but a separately-constructed instance with no override still uses
  // wish's built-in render_label, proving the mapping is per-instance.
  g_dummy_render_called = false;
  EXPECT_NO_THROW({
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  });
  EXPECT_FALSE(g_dummy_render_called);
}

// ── Container rect capture ────────────────────────────────────────────────────
//
// Verifies the fix for the documented "container rect capture" limitation:
// GetItemRectMin/Max() right after a container's dispatch call used to
// reflect whatever its last-rendered descendant drew, not the container's
// own bounds. imgui_renderer::render_node() now resolves each node's own
// rect into last_resolved_rect_min_/max_ -- the bounding box of everything
// the container drew (via a BeginGroup()/EndGroup() wrap) for most classes,
// or the window's own GetWindowPos()/GetWindowSize() (via the
// "__wish_win_rect_*__" hidden fields) for Window/DockSpaceViewport, which
// open a new top-level window a group can't see into.

class rect_capturing_renderer : public imgui_renderer {
 public:
  bdg::bison::key_t target_class;
  ImVec2 captured_min{-1.0f, -1.0f};
  ImVec2 captured_max{-1.0f, -1.0f};

  void render_node(const ui_element& node, const context& s) override {
    imgui_renderer::render_node(node, s);
    if (node.as<bdg::bison::key_t>(dynamic::CLASS) == target_class) {
      captured_min = last_resolved_rect_min_;
      captured_max = last_resolved_rect_max_;
    }
  }
};

// Captures every rendered node's rect keyed by its own class, in one render
// pass -- for a test that needs two different classes' rects at once (e.g.
// an Image icon and a Label filename) where re-using rect_capturing_renderer
// twice would mean two separate begin_frame()/render_node()/end_frame()
// passes on the same (stable, ID-persisting) window, which can shift the
// measured content region (e.g. ImGui reactively reserving a scrollbar one
// frame late) and produce bogus deltas -- see labeled_rect_capturing_
// renderer below for the identical reasoning.
class by_class_rect_capturing_renderer : public imgui_renderer {
 public:
  std::unordered_map<uint32_t, std::pair<ImVec2, ImVec2>> by_class;

  void render_node(const ui_element& node, const context& s) override {
    imgui_renderer::render_node(node, s);
    auto cls = node.as<bdg::bison::key_t>(dynamic::CLASS);
    by_class[cls.id] = {last_resolved_rect_min_, last_resolved_rect_max_};
  }
};

TEST_F(ImguiRendererTest, WindowRectMatchesWindowSizeNotLastChild) {
  // A small trailing child ("small") would be the last thing GetItemRect*()
  // saw pre-fix -- its own rect is nowhere near 400x300.
  auto map = bdg::wish::import_json(
      R"({"type":"Window","title":"W","width":400,"height":300,"children":{
            "big":{"type":"Button","label":"Big","width":350,"height":40},
            "small":{"type":"Button","label":"X","width":10,"height":10}
          }})");

  rect_capturing_renderer r;
  r.target_class = "Window"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  float width = r.captured_max.x - r.captured_min.x;
  float height = r.captured_max.y - r.captured_min.y;
  EXPECT_NEAR(width, 400.0f, 1.0f);
  EXPECT_NEAR(height, 300.0f, 1.0f);
}

TEST_F(ImguiRendererTest, VerticalLayoutRectSpansAllChildrenNotLastOnly) {
  auto map = bdg::wish::import_json(
      R"({"type":"VerticalLayout","children":{
            "a":{"type":"Button","label":"A","width":300,"height":60},
            "b":{"type":"Button","label":"B","width":10,"height":10}
          }})");

  rect_capturing_renderer r;
  r.target_class = "VerticalLayout"_key;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();

  float width = r.captured_max.x - r.captured_min.x;
  float height = r.captured_max.y - r.captured_min.y;
  // The last child ("b") alone is only 10x10 -- a bounding box spanning both
  // children must be at least as wide/tall as the bigger first child.
  EXPECT_GE(width, 300.0f);
  EXPECT_GE(height, 60.0f);
}

TEST_F(ImguiRendererTest, StretchHeightTableInsideVerticalLayoutFillsTheRow) {
  // The File Explorer bug this behavior originally fixed (src/imgui/PLAN.md
  // step 6): a Table with no explicit "outer_height" that is a *stretch*
  // (height:-1) child of a VerticalLayout must fill the row it was given,
  // not collapse to ImGui's own row-count auto-fit size.
  constexpr auto desc = R"({
    "type": "Window", "title": "T", "width": 300, "height": 400,
    "pos_x": 0, "pos_y": 0,
    "children": { "vl": { "type": "VerticalLayout", "children": {
      "hdr": { "type": "Label", "text": "Header", "height": 20 },
      "tbl": { "type": "Table", "id": "t_stretch", "columns": 1, "height": -1, "children": {
        "c": { "type": "TableColumn", "label": "Col" },
        "r0": { "type": "TableRow" }
      }}
    }}}
  })";
  auto map = bdg::wish::import_json(desc);

  rect_capturing_renderer r;
  r.target_class = "Table"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  float height = r.captured_max.y - r.captured_min.y;
  // A single-row auto-fit table would be well under 100px; filling the
  // stretch row of a 400px window (minus the 20px header and window chrome)
  // is far taller than that.
  EXPECT_GT(height, 200.0f);
}

TEST_F(ImguiRendererTest, FreshIconThenLabelRowDoesNotOverlapOnFirstRealRender) {
  // Regression test for the historical mc bug: a brand-new
  // HorizontalLayout of an auto-size-to-font Image (icon) followed by a
  // Label (filename), rendered for the very first time -- matching
  // file_browser_utils.cpp's make_name_cell(), a fresh instance built on
  // every navigate/sort/select. Neither Image nor Label has a measure_fn of
  // its own (see imgui_layout.cpp's measure_dispatch_fns() comment), so
  // this row's *arrange*-level natural sizes are {0,0} on this first frame
  // (see test_imgui_layout.cpp's IconThenLabelRowArrangePosCanUnderMeasure
  // BeforeAnyRealRender) -- but that no longer matters for where things
  // actually draw: render_horizontal_layout() places an unhinted sibling
  // via ImGui's own real SameLine() cursor advance, not a pre-computed
  // arranged position, so the label lands after the icon's actual (real,
  // nonzero) drawn width regardless of what this frame's measure pass
  // guessed.
  auto map = bdg::wish::import_json(R"({"type":"HorizontalLayout","spacing":6,"children":{
      "icon":{"type":"Image","src":"res/icons/file.png"},
      "name":{"type":"Label","text":"clang-format"}
  }})");
  (*map["icon"])["__auto_size_to_font__"_key] = true;

  by_class_rect_capturing_renderer r;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();

  ASSERT_TRUE(r.by_class.count("Image"_key.id));
  ASSERT_TRUE(r.by_class.count("Label"_key.id));
  auto [icon_min, icon_max] = r.by_class["Image"_key.id];
  auto [name_min, name_max] = r.by_class["Label"_key.id];

  EXPECT_GT(icon_max.x - icon_min.x, 0.0f);
  EXPECT_GE(name_min.x, icon_max.x);
}

TEST_F(ImguiRendererTest, TableRowCellUsesGroupWrapInsteadOfChildWindow) {
  // Regression test for the layout-refactor bug where a Table row with an
  // icon+label HorizontalLayout cell (file_browser_utils.cpp's
  // make_name_cell()) stopped responding to clicks landing on the cell's own
  // content, while clicking empty row space still worked. Root cause:
  // render_horizontal_layout()'s wrap_self opened a real ImGui::BeginChild()
  // -- a distinct window that always wins hover/click priority over
  // whatever's behind it in the parent window, regardless of
  // ImGuiSelectableFlags_AllowOverlap -- over the row's own spanning
  // Selectable. There is no BeginChild()/window flag that opts a window out
  // of that priority without also disabling input for its own descendants
  // (ImGuiWindowFlags_NoMouseInputs would equally block a real interactive
  // widget placed in a cell, e.g. a Button) -- so a real window cannot be
  // used here at all. context::suppress_layout_wrap_self (set by
  // render_table() around each cell's dispatch) makes
  // render_vertical_layout()/render_horizontal_layout() wrap in a plain
  // ImGui::BeginGroup() instead of BeginChild() for that one dispatch --
  // matching the per-child BeginGroup() wrap already used a few lines below
  // in render_horizontal_layout() (see its own "Each child gets its own
  // group" comment) -- since a Group is not a window at all, there is
  // nothing for it to ever intercept hover from. report_self_rect_from()
  // stamps the identical "__wish_win_rect_*__" fields from the group's own
  // GetItemRectMin/Max() bounding box, so this switch costs nothing in
  // self-rect accuracy for automation/hit-testing: the field is still
  // present, and still describes the real combined icon+label extent, not
  // just the pre-fix band-aid of silently losing that geometry by skipping
  // the wrap outright.
  constexpr auto cell_json = R"({ "type": "HorizontalLayout", "spacing": 6, "children": {
    "icon": { "type": "Image", "src": "res/icons/file.png" },
    "name": { "type": "Label", "text": "clang-format" }
  }})";

  // Control: the identical HorizontalLayout rendered standalone (not as a
  // Table cell) opens a real BeginChild(), proving this content is exactly
  // the kind that normally gets wrapped -- so the table case below matching
  // its rect isn't just "this content never wraps anyway". Two frames: per
  // FreshIconThenLabelRowDoesNotOverlapOnFirstRealRender's own comment, an
  // Image/Label's *measured* size underestimates (often {0,0}) on the very
  // first frame, which would make wrap_self's content_extent() look
  // degenerate too -- the second frame reflects the first's real rendered
  // size instead.
  auto standalone = bdg::wish::import_json(cell_json);
  (*standalone["icon"])["__auto_size_to_font__"_key] = true;
  for (int i = 0; i < 2; ++i) {
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*standalone[""], *sess_); });
    renderer_->end_frame();
  }
  const auto* standalone_w = standalone[""]->findField("__wish_win_rect_w__"_key);
  const auto* standalone_h = standalone[""]->findField("__wish_win_rect_h__"_key);
  ASSERT_NE(standalone_w, nullptr);
  ASSERT_NE(standalone_h, nullptr);

  // The same layout, as a Table row's cell: render_table() sets
  // suppress_layout_wrap_self for the duration of this dispatch.
  auto map = bdg::wish::import_json(R"({
    "type": "Table", "id": "t_sel", "columns": 1,
    "children": {
      "ca": { "type": "TableColumn", "label": "Name" },
      "r0": { "type": "TableRow", "children": { "cell": )" + std::string(cell_json) + R"( }}
    }
  })");
  (*map["r0.cell.icon"])["__auto_size_to_font__"_key] = true;

  for (int i = 0; i < 2; ++i) {
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  }

  // Not opened as a real window: EndGroup() based, so IsWindowHovered()/
  // hit-testing on an overlapping sibling window is never at stake here.
  // Still self-reports a rect -- and one that matches the standalone
  // BeginChild() case's geometry (within a few px of ImGui's own default
  // Table CellPadding, which the standalone case never pays), not a
  // degenerate/absent one.
  const auto* cell_w = map["r0.cell"]->findField("__wish_win_rect_w__"_key);
  const auto* cell_h = map["r0.cell"]->findField("__wish_win_rect_h__"_key);
  ASSERT_NE(cell_w, nullptr);
  ASSERT_NE(cell_h, nullptr);
  EXPECT_NEAR(cell_w->as<float>(), standalone_w->as<float>(), 2.0f);
  EXPECT_NEAR(cell_h->as<float>(), standalone_h->as<float>(), 6.0f);
}

TEST_F(ImguiRendererTest, TreeNodeCollapsedStillReportsOwnRectWithoutThrow) {
  // A collapsed TreeNode's dispatch draws only its own header row (no
  // children) -- exercises the trailing Dummy()'s "container drew something,
  // but very little" path without a genuinely empty group.
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open":false,"children":{
            "child":{"type":"Label","text":"hidden"}
          }})");

  rect_capturing_renderer r;
  r.target_class = "TreeNode"_key;
  EXPECT_NO_THROW({
    r.begin_frame();
    in_window([&] { r.render_node(*map[""], *sess_); });
    r.end_frame();
  });

  EXPECT_GT(r.captured_max.x, r.captured_min.x);
}

TEST_F(ImguiRendererTest, ButtonRectStillPrecise) {
  // Leaf widgets must remain unaffected by the group-wrap.
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"OK","width":80,"height":30})");

  rect_capturing_renderer r;
  r.target_class = "Button"_key;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();

  float width = r.captured_max.x - r.captured_min.x;
  float height = r.captured_max.y - r.captured_min.y;
  EXPECT_NEAR(width, 80.0f, 1.0f);
  EXPECT_NEAR(height, 30.0f, 1.0f);
}

// ── Spring ────────────────────────────────────────────────────────────────────

// Captures a target class's rect (like rect_capturing_renderer) AND the rect
// of every rendered node that has a non-empty "label" field, keyed by that
// label, all within a single render pass. A Spring test needs both a
// layout's own rect and one or two labeled widgets' rects at once, and a
// second, separate begin_frame()/render_node()/end_frame() pass on the same
// (stable, ID-persisting) window reuses window state left over from the
// first pass -- e.g. ImGui reactively reserving a scrollbar one frame late
// -- which shifts the measured content region and produces bogus deltas.
// One renderer, one pass, avoids that entirely.
class labeled_rect_capturing_renderer : public imgui_renderer {
 public:
  bdg::bison::key_t target_class{};
  ImVec2 captured_min{-1.0f, -1.0f};
  ImVec2 captured_max{-1.0f, -1.0f};
  std::unordered_map<std::string, std::pair<ImVec2, ImVec2>> by_label;

  void render_node(const ui_element& node, const context& s) override {
    imgui_renderer::render_node(node, s);
    if (target_class.id != 0 && node.as<bdg::bison::key_t>(dynamic::CLASS) == target_class) {
      captured_min = last_resolved_rect_min_;
      captured_max = last_resolved_rect_max_;
    }
    auto label = node.get_as<std::string>("label"_key, "");
    if (!label.empty())
      by_label[label] = {last_resolved_rect_min_, last_resolved_rect_max_};
  }
};

// ── TreeNode: "open" field changes, selection ────────────────────────────────

TEST_F(ImguiRendererTest, TreeNodeOpenFieldChangeExpandsNodeWithoutToggledEvent) {
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open":false,"selected":true,"open_on_arrow":true,"children":{
            "c":{"type":"Button","label":"Inside"}
          }})");

  labeled_rect_capturing_renderer r1;
  r1.begin_frame();
  in_window([&] { r1.render_node(*map[""], *sess_); });
  r1.end_frame();
  EXPECT_EQ(r1.by_label.count("Inside"), 0u);

  // The application expands the node after it was first rendered.
  (*map[""])["open"_key] = true;
  labeled_rect_capturing_renderer r2;
  r2.begin_frame();
  in_window([&] { r2.render_node(*map[""], *sess_); });
  r2.end_frame();
  EXPECT_EQ(r2.by_label.count("Inside"), 1u);

  for (auto& ev : sess_->pending_events)
    EXPECT_NE(ev.event_name, "toggled"_key);
}

TEST_F(ImguiRendererTest, TreeNodeTextColorTintsTheLabel) {
  auto map = bdg::wish::import_json(R"({"type":"TreeNode","label":"Node","text_color":"#12AB34FF"})");
  const ImU32 color = IM_COL32(0x12, 0xAB, 0x34, 0xFF);
  auto colored_vertices = [&] {
    int count = 0;
    renderer_->begin_frame();
    in_window([&] {
      renderer_->render_node(*map[""], *sess_);
      for (const ImDrawVert& v : ImGui::GetWindowDrawList()->VtxBuffer)
        count += v.col == color ? 1 : 0;
    });
    renderer_->end_frame();
    return count;
  };

  EXPECT_GT(colored_vertices(), 0);
  (*map[""])["text_color"_key] = std::string{};
  EXPECT_EQ(colored_vertices(), 0);
}

TEST_F(ImguiRendererTest, TreeNodeWithUnusableIconFallsBackToPlainLabel) {
  // An icon escaping the sandbox, or one that does not exist, draws no icon;
  // the node still renders, children included.
  for (const char* icon : {"../../etc/passwd.png", "res/icons/no_such_icon.png"}) {
    auto map = bdg::wish::import_json(
        R"({"type":"TreeNode","label":"Node","open":true,"children":{
              "c":{"type":"Button","label":"Inside"}
            }})");
    (*map[""])["icon"_key] = std::string{icon};

    labeled_rect_capturing_renderer r;
    EXPECT_NO_THROW({
      r.begin_frame();
      in_window([&] { r.render_node(*map[""], *sess_); });
      r.end_frame();
    }) << icon;
    EXPECT_EQ(r.by_label.count("Inside"), 1u) << icon;
  }
}

TEST_F(ImguiRendererTest, TreeNodeUserToggleIsWrittenBackToOpenField) {
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open":true,"children":{
            "c":{"type":"Button","label":"Inside"}
          }})");

  // Same nav-driven toggle as the CollapsingHeader test below.
  ImGuiID node_id{0};
  renderer_->begin_frame();
  in_window([&] {
    ImGui::PushID(bdg::wish::stable_id(*map[""]).c_str());
    node_id = ImGui::GetID("Node");
    ImGui::PopID();
    renderer_->render_node(*map[""], *sess_);
  });
  renderer_->end_frame();
  ASSERT_NE(node_id, 0u);

  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  {
    ImGuiContext& g = *GImGui;
    g.NavId = node_id;
    g.NavMoveDir = ImGuiDir_Left;
  }
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  bool toggled = false;
  for (auto& ev : sess_->pending_events)
    toggled = toggled || ev.event_name == "toggled"_key;
  EXPECT_TRUE(toggled);
  EXPECT_FALSE(map[""]->get_as<bool>("open"_key, true));
}

// ── TreeNode: modifiers, activation, row-level hooks ─────────────────────────

namespace {

/// Renders @p root in the test window once per call, feeding real mouse
/// input through ImGuiIO's event queue (no fake ActiveId state).
struct tree_mouse_driver {
  labeled_rect_capturing_renderer& r;
  const ui_element& root;
  context& s;
  std::function<void(const std::function<void()>&)> in_window;

  void frame() {
    r.begin_frame();
    in_window([&] { r.render_node(root, s); });
    r.end_frame();
  }
  void click(ImVec2 at, ImGuiMouseButton button = ImGuiMouseButton_Left) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(at.x, at.y);
    frame();
    io.AddMouseButtonEvent(button, true);
    frame();
    io.AddMouseButtonEvent(button, false);
    frame();
  }
};

std::vector<dynamic> tree_events(context& s, bdg::bison::key_t name) {
  std::vector<dynamic> out;
  for (auto& ev : s.pending_events)
    if (ev.event_name == name)
      out.push_back(ev.payload);
  return out;
}

} // namespace

TEST_F(ImguiRendererTest, TreeNodeClickCarriesModifiersAndDoubleClickActivates) {
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open_on_arrow":true,"double_click_toggles":false,"children":{
            "c":{"type":"Button","label":"Inside"}}})");
  (*map[""])["__wish_id"_key] = bdg::bison::key_t{77u};
  labeled_rect_capturing_renderer r;
  tree_mouse_driver d{r, *map[""], *sess_, [&](const std::function<void()>& fn) { in_window(fn); }};
  d.frame();
  const ImVec2 label{80.0f, 14.0f}; // on the row, right of the arrow

  ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
  d.click(label);
  ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
  d.frame();
  auto clicked = tree_events(*sess_, "clicked"_key);
  ASSERT_EQ(clicked.size(), 1u);
  EXPECT_TRUE(clicked[0].get_as<bool>("ctrl"_key, false));
  EXPECT_FALSE(clicked[0].get_as<bool>("shift"_key, true));

  // A second click right away is a double click: 'activated', and with
  // double_click_toggles off the node stays closed.
  sess_->pending_events.clear();
  d.click(label);
  EXPECT_EQ(tree_events(*sess_, "activated"_key).size(), 1u);
  EXPECT_TRUE(tree_events(*sess_, "toggled"_key).empty());
  EXPECT_FALSE(map[""]->get_as<bool>("open"_key, true));
}

TEST_F(ImguiRendererTest, TreeNodeContextMenuChildOpensOnRowRightClickAndIsNotContent) {
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open":true,"open_on_arrow":true,"children":{
            "c":{"type":"Button","label":"Inside"},
            "menu":{"type":"ContextMenu","children":{"rename":{"type":"MenuItem","label":"Rename"}}}}})");
  labeled_rect_capturing_renderer r;
  tree_mouse_driver d{r, *map[""], *sess_, [&](const std::function<void()>& fn) { in_window(fn); }};
  d.frame();
  EXPECT_EQ(r.by_label.count("Inside"), 1u);
  EXPECT_EQ(r.by_label.count("Rename"), 0u) << "a ContextMenu is not drawn as a child row";

  d.click(ImVec2{80.0f, 14.0f}, ImGuiMouseButton_Right);
  r.by_label.clear();
  d.frame();
  EXPECT_EQ(r.by_label.count("Rename"), 1u) << "right-clicking the row opens the menu";
}

// row_buttons: Button children sit at the right end of the node's own row,
// in child order, stay there while collapsed, and are never sub-tree content.
TEST_F(ImguiRendererTest, TreeNodeRowButtonsSitAtTheRowEndAndAreNotContent) {
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open":true,"open_on_arrow":true,"row_buttons":true,"children":{
            "eye":{"type":"Button","label":"Eye","order":1},
            "lock":{"type":"Button","label":"Lock","order":2},
            "child":{"type":"TreeNode","label":"Child","leaf":true,"order":3}}})");
  labeled_rect_capturing_renderer r;
  tree_mouse_driver d{r, *map[""], *sess_, [&](const std::function<void()>& fn) { in_window(fn); }};
  d.frame();
  ASSERT_EQ(r.by_label.count("Node"), 1u);
  ASSERT_EQ(r.by_label.count("Eye"), 1u);
  ASSERT_EQ(r.by_label.count("Lock"), 1u);
  ASSERT_EQ(r.by_label.count("Child"), 1u);
  const auto node = r.by_label["Node"];
  const auto eye = r.by_label["Eye"];
  const auto lock = r.by_label["Lock"];
  EXPECT_FLOAT_EQ(eye.first.y, node.first.y) << "on the node's own row";
  EXPECT_FLOAT_EQ(lock.first.y, node.first.y);
  EXPECT_LE(eye.second.x, lock.first.x) << "in child order, left to right";
  EXPECT_NEAR(lock.second.x, node.second.x, 1.0f) << "right-aligned to the row's end";
  EXPECT_LE(eye.second.y - eye.first.y, node.second.y - node.first.y + 0.5f) << "no taller than the row";
  // (An open node's rect spans its children, so compare with the button row.)
  EXPECT_GT(r.by_label["Child"].first.y, eye.second.y - 0.5f) << "the child row stays below";

  // Clicking a row button clicks the button, not the node.
  sess_->pending_events.clear();
  (*map["lock"])["__wish_id"_key] = bdg::bison::key_t{91u};
  (*map[""])["__wish_id"_key] = bdg::bison::key_t{92u};
  d.click(ImVec2{(lock.first.x + lock.second.x) * 0.5f, (lock.first.y + lock.second.y) * 0.5f});
  d.frame();
  size_t button_clicks = 0;
  size_t node_clicks = 0;
  for (auto& ev : sess_->pending_events) {
    if (ev.event_name == "clicked"_key && ev.id.id == 91u)
      ++button_clicks;
    if (ev.event_name == "clicked"_key && ev.id.id == 92u)
      ++node_clicks;
  }
  EXPECT_EQ(button_clicks, 1u);
  EXPECT_EQ(node_clicks, 0u);

  // Collapsed: the row buttons are still drawn, the child is not.
  (*map[""])["open"_key] = false;
  r.by_label.clear();
  d.frame();
  d.frame();
  EXPECT_EQ(r.by_label.count("Lock"), 1u);
  EXPECT_EQ(r.by_label.count("Child"), 0u);
}

TEST_F(ImguiRendererTest, TreeNodeWithoutRowButtonsDrawsButtonChildrenAsContent) {
  auto map = bdg::wish::import_json(
      R"({"type":"TreeNode","label":"Node","open":true,"children":{"b":{"type":"Button","label":"Inside"}}})");
  labeled_rect_capturing_renderer r;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();
  ASSERT_EQ(r.by_label.count("Inside"), 1u);
  EXPECT_GT(r.by_label["Inside"].first.y, r.by_label["Node"].first.y) << "below the row, as content";
}

TEST_F(ImguiRendererTest, CollapsingHeaderContextMenuIsNotContentAndOpensOnRightClick) {
  auto map = bdg::wish::import_json(
      R"({"type":"CollapsingHeader","label":"Section","open":true,"menu_button":true,"children":{
            "c":{"type":"Button","label":"Inside"},
            "menu":{"type":"ContextMenu","children":{"remove":{"type":"MenuItem","label":"Remove"}}}}})");
  labeled_rect_capturing_renderer r;
  tree_mouse_driver d{r, *map[""], *sess_, [&](const std::function<void()>& fn) { in_window(fn); }};
  d.frame();
  EXPECT_EQ(r.by_label.count("Inside"), 1u);
  EXPECT_EQ(r.by_label.count("Remove"), 0u);
  d.click(ImVec2{60.0f, 14.0f}, ImGuiMouseButton_Right);
  r.by_label.clear();
  d.frame();
  EXPECT_EQ(r.by_label.count("Remove"), 1u);
}

TEST_F(ImguiRendererTest, InputTextFocusRequestFocusesTheField) {
  auto map = bdg::wish::import_json(R"({"type":"InputText","label":"##name","value":"abc"})");
  auto frame = [&] {
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
  };
  frame();
  EXPECT_EQ(GImGui->ActiveId, 0u);
  (*map[""])["focus_request"_key] = int32_t{1};
  frame();
  frame();
  EXPECT_NE(GImGui->ActiveId, 0u) << "the text field is being edited";
}

TEST_F(ImguiRendererTest, WrapLayoutWrapsChildrenToTheAvailableWidth) {
  std::string json = R"({"type":"WrapLayout","spacing":8,"children":{)";
  for (int i = 0; i < 10; ++i)
    json += std::string(i ? "," : "") + "\"b" + std::to_string(i) + "\":{\"type\":\"Button\",\"label\":\"b" +
        std::to_string(i) + "\",\"width\":100,\"order\":" + std::to_string(i) + "}";
  json += "}}";
  auto map = bdg::wish::import_json(json);
  labeled_rect_capturing_renderer r;
  float avail = 0.0f;
  for (int frame = 0; frame < 2; ++frame) {
    r.begin_frame();
    in_window([&] {
      avail = ImGui::GetContentRegionAvail().x;
      r.render_node(*map[""], *sess_);
    });
    r.end_frame();
  }
  const int per_line = static_cast<int>((avail + 8.0f) / 108.0f);
  ASSERT_GT(per_line, 1);
  ASSERT_LT(per_line, 10);
  auto y = [&](int i) { return r.by_label["b" + std::to_string(i)].first.y; };
  for (int i = 1; i < per_line; ++i)
    EXPECT_FLOAT_EQ(y(i), y(0)) << i;
  EXPECT_GT(y(per_line), y(0)) << "wrapped onto a second line";
  EXPECT_FLOAT_EQ(r.by_label["b" + std::to_string(per_line)].first.x, r.by_label["b0"].first.x);
}

TEST_F(ImguiRendererTest, WrapLayoutPlacesLayoutTilesSideBySide) {
  auto map = bdg::wish::import_json(R"({"type":"WrapLayout","spacing":8,"children":{
      "t0":{"type":"VerticalLayout","width":76,"order":0,"children":{
        "b":{"type":"Button","label":"a0","width":64,"height":64,"order":0},
        "c":{"type":"Button","label":"cap0","order":1}}},
      "t1":{"type":"VerticalLayout","width":76,"order":1,"children":{
        "b":{"type":"Button","label":"a1","width":64,"height":64,"order":0},
        "c":{"type":"Button","label":"cap1","order":1}}}}})");
  labeled_rect_capturing_renderer r;
  for (int frame = 0; frame < 3; ++frame) {
    r.by_label.clear();
    r.begin_frame();
    in_window([&] { r.render_node(*map[""], *sess_); });
    r.end_frame();
  }
  ASSERT_EQ(r.by_label.count("a1"), 1u);
  EXPECT_FLOAT_EQ(r.by_label["a1"].first.y, r.by_label["a0"].first.y) << "same line";
  EXPECT_GE(r.by_label["a1"].first.x, r.by_label["a0"].first.x + 76.0f) << "after the first tile";
  EXPECT_GT(r.by_label["cap0"].first.y, r.by_label["a0"].first.y) << "caption below its thumbnail";
}

// ── ObjectInspector layout ───────────────────────────────────────────────────

// An ObjectInspector renders as a vertical layout of [Table, Label]; it must
// also measure as one, or a following sibling draws over its table's rows
// (the measure used to fall back to its last item: about one row tall).
TEST_F(ImguiRendererTest, ObjectInspectorTakesItsFullHeightInAVerticalLayout) {
  auto map = bdg::wish::import_json(R"({"type":"VerticalLayout","children":{
      "oi":{"type":"ObjectInspector","order":0,"children":{
        "t":{"type":"Table","columns":2,"order":0,"children":{
          "r0":{"type":"TableRow","order":0,"children":{"a":{"type":"Button","label":"r0"}}},
          "r1":{"type":"TableRow","order":1,"children":{"a":{"type":"Button","label":"r1"}}},
          "r2":{"type":"TableRow","order":2,"children":{"a":{"type":"Button","label":"r2"}}},
          "r3":{"type":"TableRow","order":3,"children":{"a":{"type":"Button","label":"r3"}}}}},
        "d":{"type":"Label","text":"description","order":1}}},
      "after":{"type":"Button","label":"after","order":1}}})");
  labeled_rect_capturing_renderer r;
  for (int frame = 0; frame < 4; ++frame) {
    r.by_label.clear();
    r.begin_frame();
    in_window([&] { r.render_node(*map[""], *sess_); });
    r.end_frame();
  }
  ASSERT_EQ(r.by_label.count("r0"), 1u);
  ASSERT_EQ(r.by_label.count("r3"), 1u);
  ASSERT_EQ(r.by_label.count("after"), 1u);
  EXPECT_GE(r.by_label["after"].first.y, r.by_label["r3"].second.y) << "the next sibling starts below the last row";
  // What the enclosing layout budgets for it (its measured size) spans the
  // whole table, not just its last item.
  const float rows_span = r.by_label["r3"].second.y - r.by_label["r0"].first.y;
  EXPECT_GE(map["oi"]->measured_size().y, rows_span);
}

// ── CollapsingHeader: server-authoritative "open" state ──────────────────────

TEST_F(ImguiRendererTest, CollapsingHeaderHidesChildrenWhenServerOpenIsFalse) {
  // by_label keys on the "label" field, so use a Button child (Labels carry
  // "text", not "label").
  auto closed = bdg::wish::import_json(
      R"({"type":"CollapsingHeader","label":"Sec","open":false,"children":{
            "c":{"type":"Button","label":"Inside"}
          }})");
  labeled_rect_capturing_renderer r;
  r.begin_frame();
  in_window([&] { r.render_node(*closed[""], *sess_); });
  r.end_frame();
  EXPECT_EQ(r.by_label.count("Inside"), 0u);

  auto open = bdg::wish::import_json(
      R"({"type":"CollapsingHeader","label":"Sec","open":true,"children":{
            "c":{"type":"Button","label":"Inside"}
          }})");
  labeled_rect_capturing_renderer r2;
  r2.begin_frame();
  in_window([&] { r2.render_node(*open[""], *sess_); });
  r2.end_frame();
  EXPECT_EQ(r2.by_label.count("Inside"), 1u);
}

TEST_F(ImguiRendererTest, CollapsingHeaderRebuiltEveryFrameWithStableOpenEmitsNoToggled) {
  // Regression guard for the infinite-refresh loop genie's Inspector hit:
  // rebuilding the header subtree from scratch every frame (fresh nodes, so
  // fresh was_open_) must not spuriously fire "toggled" as long as the
  // server-owned "open" field is stable. Before SetNextItemOpen(Always),
  // ImGui's own (ID-collision-prone) open state disagreed with the wish node
  // and this oscillated.
  int toggled_count = 0;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) {
    if (ev == "toggled"_key)
      ++toggled_count;
  };

  for (int frame = 0; frame < 6; ++frame) {
    auto map = bdg::wish::import_json(
        R"({"type":"CollapsingHeader","label":"Sec","open":true,"children":{
              "c":{"type":"Label","text":"Inside"}
            }})");
    renderer_->begin_frame();
    in_window([&] { renderer_->render_node(*map[""], *sess_); });
    renderer_->end_frame();
    for (auto& ev : sess_->pending_events)
      if (sess_->emit_event)
        sess_->emit_event(ev.id, ev.event_name, ev.payload);
    sess_->pending_events.clear();
  }

  EXPECT_EQ(toggled_count, 0);
}

TEST_F(ImguiRendererTest, CollapsingHeaderToggleWritesOpenBackAndEmitsToggled) {
  // Because "open" is forced into ImGui every frame (ImGuiCond_Always), a
  // click only sticks if the renderer writes the new state back onto the
  // node itself -- otherwise next frame re-forces the old value and the
  // header can never be collapsed. Guards that write-back (same contract as
  // render_checkbox()/render_slider_*).
  // by_label keys on "label", so use a Button child (Labels carry "text").
  auto map = bdg::wish::import_json(
      R"({"type":"CollapsingHeader","label":"Sec","open":true,"children":{
            "c":{"type":"Button","label":"Inside"}
          }})");

  bdg::bison::key_t last_event{hash_t{0}};
  bool last_open = true;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic p) {
    last_event = ev;
    const auto* f = p.findField("open"_key);
    if (f && f->is<bool>())
      last_open = f->as<bool>();
  };

  // Frame 1: header renders open. Compute its ImGui id the same way
  // render_node()->render_collapsing_header() does (PushID(stable_id(node))
  // then the window hashes the label) -- GetItemID() after render_node()
  // returns 0 for a group-wrapped recursing node (see the EndGroup() note in
  // imgui_renderer.cpp).
  ImGuiID header_id{0};
  renderer_->begin_frame();
  in_window([&] {
    ImGui::PushID(bdg::wish::stable_id(*map[""]).c_str());
    header_id = ImGui::GetID("Sec");
    ImGui::PopID();
    renderer_->render_node(*map[""], *sess_);
  });
  renderer_->end_frame();
  ASSERT_NE(header_id, 0u);
  ASSERT_TRUE(map[""]->get_as<bool>("open"_key, false));

  // Frame 2: drive a nav "collapse" (Left on an open header) -- reaches
  // TreeNodeBehavior's toggle path without needing a hoverable mouse press
  // (group-wrapped widgets like a recursing CollapsingHeader don't resolve
  // hover cleanly under fake_click; see the EndGroup() note in
  // imgui_renderer.cpp). The renderer's response to the toggle is identical.
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  {
    ImGuiContext& g = *GImGui;
    g.NavId = header_id;
    g.NavMoveDir = ImGuiDir_Left;
  }
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "toggled"_key);
  EXPECT_FALSE(last_open);
  // The server-authoritative field now reflects the click.
  EXPECT_FALSE(map[""]->get_as<bool>("open"_key, true));

  // Frame 3: no interaction -- the header stays collapsed (children not drawn)
  // because the written-back field feeds SetNextItemOpen(false).
  labeled_rect_capturing_renderer r3;
  r3.begin_frame();
  in_window([&] { r3.render_node(*map[""], *sess_); });
  r3.end_frame();
  EXPECT_EQ(r3.by_label.count("Inside"), 0u);
}

TEST_F(ImguiRendererTest, SpringCentersSingleChildInHorizontalLayout) {
  constexpr auto desc = R"({
    "type": "Window", "title": "SpringCenter", "width": 400, "height": 100,
    "pos_x": 0, "pos_y": 0,
    "children": {
      "hl": {
        "type": "HorizontalLayout",
        "children": {
          "s1": { "type": "Spring" },
          "btn": { "type": "Button", "label": "Mid", "width": 100, "height": 30 },
          "s2": { "type": "Spring" }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.target_class = "HorizontalLayout"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  auto [bmin, bmax] = r.by_label.at("Mid");
  float layout_center = (r.captured_min.x + r.captured_max.x) / 2.0f;
  float button_center = (bmin.x + bmax.x) / 2.0f;
  EXPECT_NEAR(button_center, layout_center, 2.0f);
  EXPECT_NEAR(bmax.x - bmin.x, 100.0f, 2.0f);
}

TEST_F(ImguiRendererTest, SpringSpaceBetweenTwoChildrenInHorizontalLayout) {
  constexpr auto desc = R"({
    "type": "Window", "title": "SpringBetween", "width": 400, "height": 100,
    "pos_x": 0, "pos_y": 0,
    "children": {
      "hl": {
        "type": "HorizontalLayout",
        "children": {
          "a": { "type": "Button", "label": "A", "width": 60, "height": 24 },
          "s": { "type": "Spring" },
          "b": { "type": "Button", "label": "B", "width": 50, "height": 24 }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.target_class = "HorizontalLayout"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  auto [amin, amax] = r.by_label.at("A");
  auto [bmin, bmax] = r.by_label.at("B");
  EXPECT_NEAR(amin.x, r.captured_min.x, 2.0f);
  EXPECT_NEAR(bmax.x, r.captured_max.x, 2.0f);
  EXPECT_NEAR(amax.x - amin.x, 60.0f, 2.0f);
  EXPECT_NEAR(bmax.x - bmin.x, 50.0f, 2.0f);
}

TEST_F(ImguiRendererTest, SpringWeightBiasesSplitInHorizontalLayout) {
  constexpr auto desc = R"({
    "type": "Window", "title": "SpringWeighted", "width": 400, "height": 100,
    "pos_x": 0, "pos_y": 0,
    "children": {
      "hl": {
        "type": "HorizontalLayout",
        "children": {
          "s1": { "type": "Spring", "weight": 1.0 },
          "btn": { "type": "Button", "label": "Mid", "width": 90, "height": 30 },
          "s2": { "type": "Spring", "weight": 2.0 }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.target_class = "HorizontalLayout"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  auto [bmin, bmax] = r.by_label.at("Mid");
  float left_gap = bmin.x - r.captured_min.x;
  float right_gap = r.captured_max.x - bmax.x;
  ASSERT_GT(right_gap, 1.0f);
  // s1:s2 weights are 1:2, so the leftover space should split ~1:2 too.
  EXPECT_NEAR(left_gap / right_gap, 0.5f, 0.05f);
}

TEST_F(ImguiRendererTest, SpringNegativeWeightClampsToZero) {
  constexpr auto desc = R"({
    "type": "Window", "title": "SpringClamp", "width": 400, "height": 100,
    "pos_x": 0, "pos_y": 0,
    "children": {
      "hl": {
        "type": "HorizontalLayout",
        "children": {
          "s1": { "type": "Spring", "weight": -5.0 },
          "btn": { "type": "Button", "label": "Mid", "width": 100, "height": 30 },
          "s2": { "type": "Spring", "weight": 1.0 }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.target_class = "HorizontalLayout"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  // A negative weight clamps to 0 (can't claim negative space), so s1
  // contributes nothing to the pool and s2 claims all of it -- the button
  // sits right after the collapsed s1, not centered. Tolerance is wide
  // enough to absorb one inter-child gap (arrange_horizontal_layout() still
  // inserts the active style's ItemSpacing.x next to a collapsed Spring,
  // same as any other pair of children -- see effective_spacing()) while
  // still failing if the button were actually centered instead.
  auto [bmin, bmax] = r.by_label.at("Mid");
  EXPECT_NEAR(bmin.x, r.captured_min.x, ImGui::GetStyle().ItemSpacing.x + 2.0f);
}

TEST_F(ImguiRendererTest, SpringZeroWeightCollapsesFlushToThatSide) {
  constexpr auto desc = R"({
    "type": "Window", "title": "SpringZero", "width": 400, "height": 100,
    "pos_x": 0, "pos_y": 0,
    "children": {
      "hl": {
        "type": "HorizontalLayout",
        "children": {
          "s1": { "type": "Spring", "weight": 0.0 },
          "btn": { "type": "Button", "label": "Mid", "width": 100, "height": 30 },
          "s2": { "type": "Spring", "weight": 1.0 }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.target_class = "HorizontalLayout"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  // A weight of exactly 0 is a legitimate "claim no share" value (CSS
  // flex-grow's convention), not clamped to a default -- s1 collapses and
  // the button sits right after it, matching the negative-weight case
  // above, not centered. See that test's identical tolerance comment.
  auto [bmin, bmax] = r.by_label.at("Mid");
  EXPECT_NEAR(bmin.x, r.captured_min.x, ImGui::GetStyle().ItemSpacing.x + 2.0f);
}

TEST_F(ImguiRendererTest, SpringMirrorsVerticalLayout) {
  constexpr auto desc = R"({
    "type": "Window", "title": "SpringVertical", "width": 200, "height": 300,
    "pos_x": 0, "pos_y": 0,
    "children": {
      "vl": {
        "type": "VerticalLayout",
        "children": {
          "s1": { "type": "Spring" },
          "btn": { "type": "Button", "label": "Mid", "width": 80, "height": 30 },
          "s2": { "type": "Spring" }
        }
      }
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.target_class = "VerticalLayout"_key;
  r.begin_frame();
  r.render_node(*map[""], *sess_);
  r.end_frame();

  auto [bmin, bmax] = r.by_label.at("Mid");
  float layout_center = (r.captured_min.y + r.captured_max.y) / 2.0f;
  float button_center = (bmin.y + bmax.y) / 2.0f;
  // Tight tolerance: render_vertical_layout()'s pin_cursor_to_arranged_bottom()
  // (imgui_ui_renderer.cpp) neutralizes the one style.ItemSpacing.y hop
  // imgui_renderer::render_node()'s generic BeginGroup()/EndGroup()
  // rect-capture wrap would otherwise fold into this node's reported
  // height, so the captured group bounds now match the arranged box
  // exactly rather than overshooting by one spacing unit.
  EXPECT_NEAR(button_center, layout_center, 0.5f);
  EXPECT_NEAR(bmax.y - bmin.y, 30.0f, 2.0f);
}

TEST_F(ImguiRendererTest, DeeplyNestedStretchLayoutsStayWithinWindowBounds) {
  // Regression test: arrange_node()'s cascade computes every descendant's
  // position in one shared coordinate frame rooted at the outermost
  // ensure_arranged() call, but rendering re-enters a *fresh* local
  // coordinate frame at every nested BeginChild() render_vertical_layout/
  // render_horizontal_layout open for a nonzero width/height hint. Using
  // each child's raw, globally-cascaded arranged_pos() directly as a
  // SetCursorPos() argument (instead of anchoring it to the *current*
  // rendering frame) made position offsets compound once per nesting
  // level -- three levels deep, as in mc's real
  // main -> panels -> right -> right_header tree, this pushed a widget's
  // on-screen rect far outside the window entirely (observed: an x
  // coordinate over 1000 inside a 920px-wide window). "left_filler"/
  // "inner_filler" below exist purely to give each nesting level a large,
  // nonzero offset -- without them the compounding error is too small to
  // reliably escape the test window's bounds.
  constexpr auto desc = R"({
    "type": "VerticalLayout",
    "children": {
      "row": { "type": "HorizontalLayout", "height": -1, "children": {
        "left_filler": { "type": "Button", "label": "L", "width": 400, "height": 20 },
        "col": { "type": "VerticalLayout", "width": 300, "height": -1, "children": {
          "inner_filler": { "type": "Button", "label": "IF", "height": 200 },
          "inner": { "type": "HorizontalLayout", "height": -1, "children": {
            "left_filler2": { "type": "Button", "label": "LF2", "width": 150, "height": 20 },
            "btn": { "type": "Button", "label": "X", "width": 50, "height": 20 }
          }}
        }}
      }}
    }
  })";
  auto map = bdg::wish::import_json(desc);

  labeled_rect_capturing_renderer r;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();

  ASSERT_TRUE(r.by_label.count("X"));
  auto [bmin, bmax] = r.by_label.at("X");
  EXPECT_GE(bmin.x, 0.0f);
  EXPECT_LE(bmax.x, 800.0f);
  EXPECT_GE(bmin.y, 0.0f);
  EXPECT_LE(bmax.y, 600.0f);
  EXPECT_NEAR(bmax.x - bmin.x, 50.0f, 2.0f);
  EXPECT_NEAR(bmax.y - bmin.y, 20.0f, 2.0f);
}

// Regression: arrange_splitter() (imgui_layout.cpp) used to stamp each
// pane's box directly (set_arranged_rect()) instead of routing through the
// generic arrange_node(), so a pane that is itself a VerticalLayout never
// got its own arrange_fn invoked this frame -- its content_extent() stayed
// at its stale/default value, render_vertical_layout() then saw a false
// has_self_size and skipped its own BeginChild wrap, and each of its
// children rendered via plain sequential ImGui flow, free-falling into its
// own ensure_arranged() ambient GetContentRegionAvail() self-heal instead
// of a coordinated stretch-pool distribution. That self-heal is invisible
// with a single child (nothing else competes for the same ambient space,
// so it happens to land on the right number anyway) -- it only shows up
// with an auto-height sibling *after* the stretch child: the stretch
// child's self-heal greedily claims all remaining ambient space with no
// coordination reserving room for what comes after it, pushing that
// trailing sibling below the window entirely. This exact shape (auto
// header, stretch middle, auto footer) is pix's real right_panel
// (zoom_bar / preview_table / info_panel) -- info_panel required
// scrolling to reach before this fix.
TEST_F(ImguiRendererTest, SplitterPaneThatIsLayoutPropagatesArrangeToDescendants) {
  // Buttons (not Labels): labeled_rect_capturing_renderer keys by_label off
  // the generic "label" field (Button/Selectable/...), which Label doesn't
  // have -- it uses "text" instead -- so a Label here would never appear
  // in by_label regardless of this test's outcome.
  auto map = bdg::wish::import_json(R"({
    "type": "Splitter",
    "children": {
      "left": { "type": "VerticalLayout", "width": 200, "children": {
        "header": { "type": "Button", "label": "Header" },
        "middle": { "type": "VerticalLayout", "height": -1, "children": {
          "leaf": { "type": "Button", "label": "X" }
        }},
        "footer": { "type": "Button", "label": "Footer" }
      }},
      "right": { "type": "Button", "label": "R" }
    }
  })");

  labeled_rect_capturing_renderer r;
  // Two frames: "header"/"footer" are plain Buttons with no registered
  // measure_fn, so their auto-height contribution to "left"'s stretch-pool
  // math comes from measure_node()'s last_rendered_size() fallback -- {0,0}
  // until they've actually rendered once (see imgui_layout.cpp's
  // measure_dispatch_fns() doc comment on this general, accepted one-frame
  // self-heal lag). Asserting after frame 1 would conflate that ordinary,
  // already-documented lag with the bug this test targets.
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  r.begin_frame();
  in_window([&] { r.render_node(*map[""], *sess_); });
  r.end_frame();

  // "footer" must actually render within the 800x600 test window -- not
  // pushed off past the window's bottom edge by "middle"'s self-heal
  // having greedily claimed space that should have been reserved for it.
  ASSERT_TRUE(r.by_label.count("Footer"));
  auto [fmin, fmax] = r.by_label.at("Footer");
  EXPECT_LE(fmax.y, 600.0f);
}

TEST_F(ImguiRendererTest, SpringOutsideLayoutRendersZeroSizeWithoutThrow) {
  auto map = bdg::wish::import_json(R"({"type":"Spring"})");

  rect_capturing_renderer r;
  r.target_class = "Spring"_key;
  EXPECT_NO_THROW({
    r.begin_frame();
    in_window([&] { r.render_node(*map[""], *sess_); });
    r.end_frame();
  });

  EXPECT_NEAR(r.captured_max.x - r.captured_min.x, 0.0f, 0.5f);
  EXPECT_NEAR(r.captured_max.y - r.captured_min.y, 0.0f, 0.5f);
}

TEST_F(ImguiRendererTest, ScrolledOffscreenHorizontalLayoutChildDoesNotFlicker) {
  // Regression test for a real user-reported bug: scroll a demo tab so a
  // HorizontalLayout row sitting next to a Spring is pushed out of the
  // window's visible region, then keep rendering (any mouse move forces a
  // new frame) -- an adjacent auto-height sibling (here, a SliderFloat with
  // an explicit "width" but no "height") visibly flickered every single
  // frame. Root cause, traced via WISH_LAYOUT_DEBUG_LOG against the real
  // repro: once scrolled out of view, ImGui's own ItemAdd() clip test
  // reports the sibling's real item as invisible and leaves it a
  // degenerate rect; that got fed straight into
  // ui_element::last_rendered_size() every frame regardless, corrupting
  // the *next* frame's measure/arrange for the very same node -- a
  // sustained 2-frame oscillation between the real size and the degenerate
  // one. Fixed at two points: imgui_renderer.cpp's render_node() now only
  // updates last_rendered_size() when ImGui::IsItemVisible() is true OR
  // there is no prior confirmed-good value to protect yet (see that call
  // site's own doc comment -- the second half of that condition exists for
  // a different bug, MessageBoxOpensAtCorrectSizeWithoutCorruptingText
  // below, and must not regress *this* test); and
  // render_horizontal_layout()/render_vertical_layout() no longer hand a
  // literal 0 to ImGui::BeginChild() (that means "fill remaining space" to
  // ImGui, not "auto-size to content" -- see those call sites' own doc
  // comments).
  //
  // Reproduced deterministically here (no real scrolling needed) with a
  // huge fixed-height sibling ahead of the row, pushing its cursor position
  // in a small window far past the window's own visible bottom edge --
  // exactly like a real scroll, but reproducible without input events.
  constexpr auto desc = R"({
    "type": "Window", "title": "P", "width": 400, "height": 200,
    "pos_x": 0, "pos_y": 0,
    "children": { "vb": { "type": "VerticalLayout", "children": {
      "filler": { "type": "Image", "width": 10, "height": 1000 },
      "hl": { "type": "HorizontalLayout", "children": {
        "sld": { "type": "SliderFloat", "label": "S", "width": 220.0, "value": 0.5 },
        "s": { "type": "Spring" }
      }}
    }}}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& sld = *map["vb.hl.sld"];

  std::vector<vec2f> sizes;
  for (int i = 0; i < 6; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
    sizes.push_back(sld.last_rendered_size());
  }

  // Every frame after the node is first (never-visible) rendered must
  // report the *same* size -- no oscillation between a real and a
  // degenerate value.
  for (size_t i = 1; i < sizes.size(); ++i) {
    EXPECT_FLOAT_EQ(sizes[i].x, sizes[0].x) << "frame " << i;
    EXPECT_FLOAT_EQ(sizes[i].y, sizes[0].y) << "frame " << i;
  }
}

TEST_F(ImguiRendererTest, AutoResizeWindowGrowsToFitFreshWideLabelInsteadOfDeadlocking) {
  // Regression test for a real user-reported bug (message_box.cpp's
  // "Confirm"/etc. dialogs opening far too small with the message text
  // missing entirely): an "AlwaysAutoResize" Window's own size starts
  // small on the very first frame a brand-new window id appears (ImGui has
  // no prior content-size data for it yet), same as message_box.cpp's
  // icon+message HorizontalLayout -- built fresh every time the dialog
  // opens, from a fresh Image/Label pair with no measure_fn of their own
  // (see imgui_layout.cpp's measure_dispatch_fns() comment), so their real
  // size isn't known until they've rendered once for real. That first real
  // render lands partially outside the window's still-small clip rect
  // (ImGui::IsItemVisible() false for the Label). Before this fix,
  // imgui_renderer.cpp's render_node() unconditionally refused to update
  // ui_element::last_rendered_size() while invisible, which permanently
  // blocked the Label's real size from ever being picked up on ANY later
  // frame either (visible depends on window size, window size depends on
  // last_rendered_size, last_rendered_size update depends on visible -- a
  // true deadlock, not a one-frame startup glitch): the window stayed
  // stuck too small forever, no matter how many more frames rendered.
  constexpr auto desc = R"({
    "type": "Window", "title": "MB", "flags": "AlwaysAutoResize",
    "children": { "body": { "type": "HorizontalLayout", "spacing": 12, "children": {
      "icon": { "type": "Image", "src": "res/icons/msgbox_question.png", "width": 32, "height": 32 },
      "message": { "type": "Label", "text": "This is a fairly long message that must not be clipped." }
    }}}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& message = *map["body.message"];
  auto& body = *map["body"];

  // Render several frames with no other input -- nothing else nudges this
  // along; if it's still going to deadlock, it deadlocks here.
  for (int i = 0; i < 6; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  }

  // The message must have picked up its real (wide) size, not be stuck at
  // the {0,0} bootstrap default forever.
  EXPECT_GT(message.last_rendered_size().x, 100.0f);
  // "body" (the HorizontalLayout) must have grown to actually contain it,
  // not stayed pinned to a tiny first-frame guess.
  EXPECT_GT(body.arranged_size().x, 100.0f);
}

TEST_F(ImguiRendererTest, HorizontalLayoutGrowsWhenEmptyLabelGetsText) {
  // Regression test for a real bug (top module's "N of M processes" filter
  // count): a Label that starts with empty text still renders a real
  // {0, line height} size, which counts as a confirmed last_rendered_size.
  // Its HorizontalLayout row then sizes its child window without it. Once
  // text arrives, the label draws past that child window's right edge
  // (IsItemVisible() false), and the old "only update while visible" rule
  // refused to pick up the new width -- so the row never grew and the
  // label stayed clipped forever. The label's rect is real geometry
  // (its window is not SkipItems), so it must be trusted.
  constexpr auto desc = R"({
    "type": "Window", "title": "F", "width": 600, "height": 200,
    "pos_x": 0, "pos_y": 0,
    "children": { "vb": { "type": "VerticalLayout", "children": {
      "row": { "type": "HorizontalLayout", "spacing": 8, "children": {
        "filter": { "type": "InputText", "hint": "Filter", "width": 240 },
        "count": { "type": "Label", "text": "" }
      }}
    }}}
  })";
  auto map = bdg::wish::import_json(desc);
  auto& count = *map["vb.row.count"];
  auto& row = *map["vb.row"];

  auto render_frames = [&](int n) {
    for (int i = 0; i < n; ++i) {
      renderer_->begin_frame();
      renderer_->render_node(*map[""], *sess_);
      renderer_->end_frame();
    }
  };

  render_frames(4);
  ASSERT_LT(count.last_rendered_size().x, 1.0f);
  const float empty_row_width = row.content_extent().x;

  count["text"_key] = std::string{"2 of 91 processes"};
  render_frames(4);

  EXPECT_GT(count.last_rendered_size().x, 50.0f);
  EXPECT_GT(row.content_extent().x, empty_row_width + 50.0f);
}

// ── Offscreen render target (base class) ─────────────────────────────────────

// The base imgui_renderer has no GPU backend attached, so begin_render_target()
// must report "unsupported" via a null handle rather than throwing or
// fabricating a texture.
TEST_F(ImguiRendererTest, BaseBeginRenderTargetReturnsNullAndDoesNotThrow) {
  ImTextureID tex{};
  EXPECT_NO_THROW(tex = renderer_->begin_render_target(64, 64));
  EXPECT_EQ(tex, ImTextureID{});
}

// Calling end_render_target() without a preceding begin_render_target() call
// is documented as a safe no-op -- the base implementation has no state to
// restore.
TEST_F(ImguiRendererTest, BaseEndRenderTargetWithoutBeginIsSafeNoOp) {
  EXPECT_NO_THROW(renderer_->end_render_target());
}

// The base imgui_renderer has no backend to submit to, so flush_draw_list()
// must be a safe no-op rather than throwing or dereferencing a null backend.
TEST_F(ImguiRendererTest, BaseFlushDrawListIsSafeNoOp) {
  ImDrawList draw_list(ImGui::GetDrawListSharedData());
  draw_list._ResetForNewFrame();
  draw_list.AddRectFilled(ImVec2(0, 0), ImVec2(4, 4), IM_COL32(255, 0, 0, 255));
  EXPECT_NO_THROW(renderer_->flush_draw_list(draw_list, 4, 4));
}

// TextEditor's syntax palette (light vs dark) is chosen inside
// render_text_editor() from style_service::is_light_theme() -- see that
// class's doc comment (context/style_service.hpp) for the underlying
// registered-per-theme design and test_style_service.cpp's
// "RenderSessionSetsIsLightThemeFor{Light,Wish,Dark}Preset" tests, which
// cover the flag itself (including the regression this once was: "wish" is
// light-based even though its preset name doesn't say "light").

// ── TextEditor: breakpoint_lines / current_line / line_context_menu ─────────
//
// Helper: write @p contents to a file inside the session sandbox and return
// a TextEditor node map pointing at it (relative file_path, as file_service
// requires).
static std::unordered_map<std::string, bdg::wish::ui_element_ptr> make_text_editor_map(
    const std::filesystem::path& resource_dir, const std::string& name, const std::string& contents,
    const std::string& extra_fields) {
  std::filesystem::create_directories(resource_dir);
  std::ofstream(resource_dir / name, std::ios::binary) << contents;
  return bdg::wish::import_json(
      R"({"type":"TextEditor","file_path":")" + name + R"(","width":400,"height":300)" + extra_fields + "}");
}

TEST_F(ImguiRendererTest, BreakpointAndCurrentLineFieldsDriveLineDecorator) {
  auto map = make_text_editor_map(
      sess_->resource_dir, "bp.txt", "line1\nline2\nline3\n",
      R"(,"breakpoint_lines":[1,3],"current_line":2)");

  renderer_->begin_frame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  renderer_->end_frame();

  // render_text_editor() registers SetLineDecorator(1, ...) the first time
  // it sees a TextEditor node -- confirms the new fields' presence actually
  // drives the vendored library's decorator state (not just parsed and
  // ignored).
  auto& node = static_cast<bdg::wish::ui_text_editor&>(*map[""]);
  ASSERT_NE(node.breakpoint_lines(), nullptr);
  EXPECT_EQ(*node.breakpoint_lines(), (std::vector<int32_t>{1, 3}));
  EXPECT_EQ(node.current_line(), 2);
}

// ── TextEditor: auto_scroll ──────────────────────────────────────────────────
//
// Renders a 200-line file in a 300px editor for a few frames and returns the
// editor child window's {ScrollY, ScrollMaxY}. ScrollToLine() is a request
// Render() applies, so allow it a frame or two to settle.
static std::pair<float, float> text_editor_scroll_after_load(
    bdg::wish::imgui_renderer& renderer,
    bdg::wish::context& sess,
    const std::function<void(const std::function<void()>&)>& in_window,
    const std::string& file_name,
    bool auto_scroll) {
  std::string contents;
  for (int i = 0; i < 200; ++i)
    contents += "line " + std::to_string(i) + "\n";
  auto map = make_text_editor_map(
      sess.resource_dir,
      file_name,
      contents,
      std::string{R"(,"read_only":true,"auto_scroll":)"} + (auto_scroll ? "true" : "false"));
  // A distinct __wish_id: render_text_editor()'s TextEditor cache is keyed
  // by it and outlives the test, so a shared id would inherit another
  // test's editor (and scroll position).
  (*map[""])["__wish_id"_key] = bdg::bison::key_t{file_name};
  std::pair<float, float> scroll{-1.0f, -1.0f};
  for (int frame = 0; frame < 3; ++frame) {
    renderer.begin_frame();
    in_window([&] {
      renderer.render_node(*map[""], sess);
      auto& children = ImGui::GetCurrentWindow()->DC.ChildWindows;
      if (!children.empty())
        scroll = {children.back()->Scroll.y, children.back()->ScrollMax.y};
    });
    renderer.end_frame();
  }
  return scroll;
}

TEST_F(ImguiRendererTest, TextEditorAutoScrollScrollsToLastLineOnLoad) {
  auto in_win = [this](const std::function<void()>& fn) { in_window(fn); };
  auto [y, max_y] = text_editor_scroll_after_load(*renderer_, *sess_, in_win, "as_on.txt", true);
  ASSERT_GT(max_y, 0.0f);
  EXPECT_FLOAT_EQ(y, max_y);
}

TEST_F(ImguiRendererTest, TextEditorWithoutAutoScrollStaysAtTop) {
  auto in_win = [this](const std::function<void()>& fn) { in_window(fn); };
  auto [y, max_y] = text_editor_scroll_after_load(*renderer_, *sess_, in_win, "as_off.txt", false);
  ASSERT_GT(max_y, 0.0f);
  EXPECT_EQ(y, 0.0f);
}

TEST_F(ImguiRendererTest, LineNumberRightClickEmitsLineContextMenuWithHasBreakpoint) {
  bdg::bison::key_t last_event{hash_t{0}};
  int32_t last_line = -1;
  bool last_has_breakpoint = true;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic payload) {
    last_event = ev;
    if (auto* f = payload.findField("line"_key); f && f->is<int32_t>())
      last_line = f->as<int32_t>();
    if (auto* f = payload.findField("has_breakpoint"_key); f && f->is<bool>())
      last_has_breakpoint = f->as<bool>();
  };

  // Many lines so the line-number gutter is wide enough (2-digit line
  // numbers) that a small, font-metric-independent offset from the gutter's
  // left edge reliably lands inside it.
  std::string contents;
  for (int i = 0; i < 20; ++i)
    contents += "line\n";
  auto map = make_text_editor_map(sess_->resource_dir, "rc.txt", contents, "");

  // Frame 1: render once to register the context-menu callback and obtain
  // the TextEditor child region's screen rect.
  renderer_->begin_frame();
  ImVec2 rect_min;
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    rect_min = ImGui::GetItemRectMin();
  });
  renderer_->end_frame();

  // Frame 2: place the mouse just inside the gutter's top-left (line 0,
  // within TextEditor's default 1-glyph left margin..2-digit-wide gutter)
  // and fake a right-button click -- handleMouseInteractions() reads raw
  // IsMouseClicked(Right)/IsWindowHovered(), not a widget ID, so (unlike
  // fake_click()) setting io.MouseDown transitions across NewFrame is
  // enough; no ActiveId manipulation needed.
  float glyph_x = ImGui::CalcTextSize("0").x;
  float glyph_y = ImGui::GetTextLineHeight();
  ImVec2 right_click_pos(rect_min.x + glyph_x * 1.5f, rect_min.y + glyph_y * 0.5f);
  ImGui::GetIO().MousePos = right_click_pos;
  ImGui::GetIO().MouseDown[1] = true;
  ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();
  ImGui::GetIO().MouseDown[1] = false;

  // Frame 3: a freshly-opened popup is marked Hidden/!WasActive for its
  // first frame (ImGui's auto-resize "sizing" pass, used to measure content
  // before ever showing it) -- FindHoveredWindowEx() (called from the next
  // frame's NewFrame(), using state as of the END of the previous frame)
  // skips any window with `Hidden` set, so the popup cannot be the hovered
  // window until one full frame after it first appeared. Render one settle
  // frame with the mouse left at the right-click position and no button
  // transition so the popup's Hidden/WasActive bookkeeping catches up
  // before we try to hover/click its "Add Breakpoint" item.
  ImGui::NewFrame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  // Frame 4: the popup opened by frame 2's right click is now hoverable.
  // ImGui opens a plain BeginPopup() at the mouse position it was opened at,
  // offset by the popup window's own padding -- move the mouse onto the
  // first menu item ("Add Breakpoint") before clicking it, the same way a
  // real user's cursor lands on the item directly under a context-menu
  // click. Raw ImGui::MenuItem() reads mouse press+release, no fake_click()
  // needed.
  ImVec2 menu_item_pos(
      right_click_pos.x + ImGui::GetStyle().WindowPadding.x + 4.0f,
      right_click_pos.y + ImGui::GetStyle().WindowPadding.y + glyph_y * 0.5f);
  ImGui::GetIO().MousePos = menu_item_pos;
  ImGui::GetIO().MouseDown[0] = true;
  ImGui::NewFrame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();
  ImGui::GetIO().MouseDown[0] = false;
  ImGui::GetIO().MouseReleased[0] = true;
  ImGui::NewFrame();
  in_window([&] { renderer_->render_node(*map[""], *sess_); });
  ImGui::EndFrame();

  for (auto& ev : sess_->pending_events)
    if (sess_->emit_event)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
  sess_->pending_events.clear();

  EXPECT_EQ(last_event, "line_context_menu"_key);
  EXPECT_EQ(last_line, 1); // 1-based first line
  EXPECT_FALSE(last_has_breakpoint); // "rc.txt" has no breakpoint_lines
}

// ── Window auto-placement: unpositioned modal / dock-by-default ──────────────

TEST_F(ImguiRendererTest, UnpositionedModalCentersOnViewport) {
  // No pos_x/pos_y (both default to -1): render_window centers the modal on
  // the main viewport instead of leaving it at ImGui's top-left default.
  auto map = bdg::wish::import_json(
      R"({"type":"Window","title":"MB","modal":true,"width":200,"height":120})");
  auto& win = *map[""];
  std::string label = "MB###" + bdg::wish::stable_id(win);

  for (int i = 0; i < 4; ++i) {
    renderer_->begin_frame();
    bdg::wish::render_window(*renderer_, win, *sess_);
    renderer_->end_frame();
  }

  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  const ImVec2 vp_center = ImGui::GetMainViewport()->GetCenter(); // (400, 300)
  EXPECT_NEAR(w->Pos.x + w->Size.x * 0.5f, vp_center.x, 1.0f);
  EXPECT_NEAR(w->Pos.y + w->Size.y * 0.5f, vp_center.y, 1.0f);
}

TEST_F(ImguiRendererTest, ExplicitlyPositionedModalIsNotRecentered) {
  auto map = bdg::wish::import_json(
      R"({"type":"Window","title":"MB2","modal":true,"width":200,"height":120,
          "pos_x":40,"pos_y":50})");
  auto& win = *map[""];
  std::string label = "MB2###" + bdg::wish::stable_id(win);

  for (int i = 0; i < 4; ++i) {
    renderer_->begin_frame();
    bdg::wish::render_window(*renderer_, win, *sess_);
    renderer_->end_frame();
  }

  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  EXPECT_NEAR(w->Pos.x, 40.0f, 1.0f);
  EXPECT_NEAR(w->Pos.y, 50.0f, 1.0f);
}

TEST_F(ImguiRendererTest, UnpositionedWindowDocksIntoAmbientDockspace) {
  // A dockable Window with no explicit position picks up the frame's ambient
  // dockspace (normally set by the host chrome / a DockSpaceViewport) as its
  // default dock target, so a tool opens docked rather than floating.
  auto map = bdg::wish::import_json(
      R"({"type":"Window","title":"Tool","width":400,"height":300})");
  auto& win = *map[""];
  std::string label = "Tool###" + bdg::wish::stable_id(win);

  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID dock_id = ImHashStr("AmbientTestDock");

  bool docked = false;
  for (int i = 0; i < 12 && !docked; ++i) {
    renderer_->begin_frame();
    // Stand in for host_renderer::render_server_frame(): a live DockSpace()
    // host plus the ambient-id hint render_window() reads.
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(800, 600));
    ImGui::Begin("Host", nullptr,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove);
    ImGui::DockSpace(dock_id, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    renderer_->set_ambient_dockspace_id(dock_id);
    renderer_->render_node(win, *sess_);
    renderer_->end_frame();
    auto* w = ImGui::FindWindowByName(label.c_str());
    docked = w && w->DockIsActive;
  }
  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  // render_window() issued the default dock request into the ambient id...
  EXPECT_EQ(w->DockId, dock_id);
  // ...and ImGui merged it into a live dock node.
  EXPECT_TRUE(docked);
}

TEST_F(ImguiRendererTest, ExplicitlyPositionedWindowDoesNotAutoDock) {
  auto map = bdg::wish::import_json(
      R"({"type":"Window","title":"Floaty","width":400,"height":300,"pos_x":10,"pos_y":20})");
  auto& win = *map[""];
  std::string label = "Floaty###" + bdg::wish::stable_id(win);

  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID dock_id = ImHashStr("AmbientTestDock2");

  for (int i = 0; i < 6; ++i) {
    renderer_->begin_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(800, 600));
    ImGui::Begin("Host2", nullptr,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove);
    ImGui::DockSpace(dock_id, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    renderer_->set_ambient_dockspace_id(dock_id);
    renderer_->render_node(win, *sess_);
    renderer_->end_frame();
  }

  auto* w = ImGui::FindWindowByName(label.c_str());
  ASSERT_NE(w, nullptr);
  EXPECT_FALSE(w->DockIsActive);
  EXPECT_NEAR(w->Pos.x, 10.0f, 1.0f);
  EXPECT_NEAR(w->Pos.y, 20.0f, 1.0f);
}

TEST_F(ImguiRendererTest, BareImguiRendererDrawsNoServerChrome) {
  // The bare imgui backend (sdl3_renderer / web_renderer used directly, e.g.
  // by an example app that roots its UI in its own DockSpaceViewport) must
  // draw nothing at the server level and leave the ambient dockspace id
  // unset -- otherwise a second fullscreen dockspace stacks behind the app's
  // own and swallows its windows (examples/demo showed an empty window).
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  for (int i = 0; i < 3; ++i) {
    renderer_->begin_frame();
    renderer_->render_server_frame({});
    renderer_->end_frame();
    EXPECT_EQ(renderer_->ambient_dockspace_id(), 0u);
  }
  auto* chrome = ImGui::FindWindowByName("##wish_host_chrome");
  EXPECT_TRUE(chrome == nullptr || !chrome->WasActive);
}

// The opt-in server host wrapper that draws the fullscreen dockspace (which a
// session's un-positioned Windows then dock into) lives in src/wish_server_c.cpp
// (dockspace_renderer) and app/wish_cli/host_renderer.cpp, exercised via those
// paths. UnpositionedWindowDocksIntoAmbientDockspace above covers the
// render_window side of that contract with a stand-in DockSpace host.

// ── Docking: default layout (DockLayout element) ────────────────────────────

namespace {

// Build a Window element with a fixed __path__ so its ImGui id is a stable
// hash of that path (see stable_id()/with_id()), matching what
// DockBuilderDockWindow(path) targets.
bdg::wish::ui_element_ptr make_docked_window(const char* title, const char* path) {
  auto map = bdg::wish::import_json(std::string(R"({"type":"Window","title":")") + title +
                                    R"(","width":300,"height":200})");
  auto win = map[""];
  (*win)["__path__"_key] = std::string{path};
  return win;
}

// Drive `frames` frames: a stand-in host DockSpace + ambient id, then the
// DockLayout, then every window.
void drive_dock_frames(bdg::wish::imgui_renderer& r, bdg::wish::context& s, ImGuiID dock_id,
                       const bdg::wish::ui_element& layout,
                       const std::vector<bdg::wish::ui_element_ptr>& windows, int frames) {
  for (int i = 0; i < frames; ++i) {
    r.begin_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(800, 600));
    ImGui::Begin("Host", nullptr,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove);
    ImGui::DockSpace(dock_id, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    r.set_ambient_dockspace_id(dock_id);
    r.render_node(layout, s);
    for (const auto& w : windows)
      r.render_node(*w, s);
    r.end_frame();
  }
}

} // namespace

TEST_F(ImguiRendererTest, DockLayoutBuildsSplitTreeIntoAmbientDockspace) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wA");
  auto wb = make_docked_window("B", "wB");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "wA" },
      { "type": "DockArea", "windows": "wB" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_SplitTest");
  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa, wb}, 12);

  ImGuiDockNode* root = ImGui::DockBuilderGetNode(dock_id);
  ASSERT_NE(root, nullptr);
  EXPECT_TRUE(root->IsSplitNode());

  auto* a = ImGui::FindWindowByName("A###wA");
  auto* b = ImGui::FindWindowByName("B###wB");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_NE(a->DockId, 0u);
  EXPECT_NE(b->DockId, 0u);
  EXPECT_NE(a->DockId, b->DockId);          // landed in different nodes
  EXPECT_NE(a->DockId, dock_id);            // ...both below the root split
  EXPECT_TRUE(a->DockIsActive && b->DockIsActive);

  // `dir: "left"` puts the FIRST child (wA) in the left node.
  ImGuiDockNode* na = ImGui::DockBuilderGetNode(a->DockId);
  ImGuiDockNode* nb = ImGui::DockBuilderGetNode(b->DockId);
  ASSERT_NE(na, nullptr);
  ASSERT_NE(nb, nullptr);
  EXPECT_LT(na->Pos.x, nb->Pos.x);
}

// "size" gives the first pane a width in pixels; the second takes the rest.
TEST_F(ImguiRendererTest, DockSplitSizeGivesFirstPaneAPixelWidth) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wAsz");
  auto wb = make_docked_window("B", "wBsz");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "left", "size": 200, "children": [
      { "type": "DockArea", "windows": "wAsz" },
      { "type": "DockArea", "windows": "wBsz" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_SplitSizeTest");
  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa, wb}, 12);

  auto* a = ImGui::FindWindowByName("A###wAsz");
  auto* b = ImGui::FindWindowByName("B###wBsz");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  ImGuiDockNode* root = ImGui::DockBuilderGetNode(dock_id);
  ImGuiDockNode* na = ImGui::DockBuilderGetNode(a->DockId);
  ImGuiDockNode* nb = ImGui::DockBuilderGetNode(b->DockId);
  ASSERT_NE(root, nullptr);
  ASSERT_NE(na, nullptr);
  ASSERT_NE(nb, nullptr);
  ASSERT_GT(root->Size.x, 500.0f) << "fixture dockspace too narrow for this test";
  EXPECT_LT(na->Pos.x, nb->Pos.x);
  EXPECT_NEAR(na->Size.x, 200.0f, 6.0f); // the splitter takes a few pixels
  EXPECT_GT(nb->Size.x, na->Size.x);
}

TEST_F(ImguiRendererTest, DockLayoutDoesNotReapplyOnceNodeExists) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wA2");
  auto wb = make_docked_window("B", "wB2");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "wA2" },
      { "type": "DockArea", "windows": "wB2" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_NoReapply");
  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa, wb}, 12);

  // User moves B into A's node.
  ImGuiID a_dock = ImGui::FindWindowByName("A###wA2")->DockId;
  ImGui::DockBuilderDockWindow("B###wB2", a_dock);
  ImGui::DockBuilderFinish(ImGui::DockBuilderGetNode(a_dock)->ID);

  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa, wb}, 6);

  // The manual move survived -- the layout was not re-applied.
  EXPECT_EQ(ImGui::FindWindowByName("B###wB2")->DockId, a_dock);
}

TEST_F(ImguiRendererTest, DockLayoutDoesNotReapplyWhenOneWindowIsFloatedOut) {
  // Regression test: dragging one of a layout's windows out to float it
  // standalone (a normal rearrangement, same category as moving it to a
  // different split) makes THAT window's DockId 0. should_apply_dock_layout()
  // never reapplies a layout once it has been applied at its current
  // version -- full stop -- so this can never trigger a rebuild no matter
  // what state the window's DockId is in.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wA5");
  auto wb = make_docked_window("B", "wB5");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "wA5" },
      { "type": "DockArea", "windows": "wB5" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_FloatOut");
  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa, wb}, 12);

  ImGuiID b_dock_before = ImGui::FindWindowByName("B###wB5")->DockId;
  ASSERT_NE(b_dock_before, 0u);

  // User drags A out of the dockspace entirely, floating it standalone.
  ImGui::DockBuilderDockWindow("A###wA5", 0);
  ASSERT_EQ(ImGui::FindWindowByName("A###wA5")->DockId, 0u);

  // A's float must stick, and B's arrangement must not be disturbed either
  // -- checked repeatedly to confirm this isn't a one-frame accident.
  for (int i = 0; i < 5; ++i)
    EXPECT_FALSE(bdg::wish::should_apply_dock_layout(*lay, dock_id, /*version=*/1));
  EXPECT_EQ(ImGui::FindWindowByName("A###wA5")->DockId, 0u);

  // B may legitimately get a new DockId here -- undocking A can merge/
  // reassign IDs for the sibling node, an ImGui-internal bookkeeping detail
  // unrelated to should_apply_dock_layout() -- so don't assert the raw
  // integer is unchanged. What must hold is that B is still *live*: docked
  // in a node whose root is still target_id, i.e. it was never torn down
  // and rebuilt from the hard-coded default.
  ImGuiWindow* b = ImGui::FindWindowByName("B###wB5");
  ASSERT_NE(b, nullptr);
  ASSERT_NE(b->DockId, 0u);
  ImGuiDockNode* b_node = ImGui::DockBuilderGetNode(b->DockId);
  ASSERT_NE(b_node, nullptr);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(b_node)->ID, dock_id);
}

TEST_F(ImguiRendererTest, DockLayoutDoesNotReapplyWhileWindowIsBeingDragged) {
  // Regression test: a real interactive drag (title bar or tab) transiently
  // detaches the dragged window from its dock node -- ImGui models this via
  // GImGui->MovingWindow -- and that must not trigger a reapply, which
  // would cancel the gesture mid-drag by rebuilding the hard-coded default
  // tree underneath it. should_apply_dock_layout() never reapplies a layout
  // once it has been applied at its current version, so a drag -- in
  // progress or just-dropped -- can never trigger one; no special-casing of
  // MovingWindow or DockId is needed.
  //
  // should_apply_dock_layout() is exercised directly (rather than driving a
  // full extra frame) so the test can simulate "window A is momentarily
  // undocked" the same minimal way a real drag leaves it -- via
  // window->DockId -- without also having to replicate the rest of ImGui's
  // internal per-frame docking bookkeeping (DockNode <-> Windows[] linkage)
  // that a real drag keeps consistent but a field-level hack would not.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wA4");
  auto wb = make_docked_window("B", "wB4");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "wA4" },
      { "type": "DockArea", "windows": "wB4" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_DragInProgress");
  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa, wb}, 12);

  ImGuiWindow* a = ImGui::FindWindowByName("A###wA4");
  ASSERT_NE(a, nullptr);

  // A momentarily undocked (DockId cleared), same as what a real drag does
  // to the window ImGui is currently moving. Note: this also removes A from
  // its (now-empty) leaf node, which ImGui may delete outright -- fine here,
  // since should_apply_dock_layout() no longer reads window->DockId at all,
  // and this dock_id is not reused by any later test.
  ImGui::DockBuilderDockWindow("A###wA4", 0);
  ASSERT_EQ(a->DockId, 0u);
  EXPECT_FALSE(bdg::wish::should_apply_dock_layout(*lay, dock_id, /*version=*/1));

  // Same, but with A actually marked as the window ImGui is currently
  // moving: must NOT call for a reapply either, and must hold steady across
  // many frames of the drag being in progress.
  GImGui->MovingWindow = a;
  for (int i = 0; i < 20; ++i)
    EXPECT_FALSE(bdg::wish::should_apply_dock_layout(*lay, dock_id, /*version=*/1));
  GImGui->MovingWindow = nullptr; // don't leak into later tests

  // A sibling app rebuilding target_id out from under this layout is
  // covered by DockLayoutIsNeverForciblyReappliedAfterSiblingRebuild below
  // -- and, per should_apply_dock_layout()'s doc comment, is deliberately
  // NOT reconciled: once applied, a layout is left alone either way.
}

TEST_F(ImguiRendererTest, DockLayoutReappliesOnVersionBump) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wA3");
  auto wb = make_docked_window("B", "wB3");
  auto v1 = bdg::wish::import_json(R"({
    "type": "DockLayout", "version": 1,
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "wA3" },
      { "type": "DockArea", "windows": "wB3" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_VersionBump");
  drive_dock_frames(*renderer_, *sess_, dock_id, *v1, {wa, wb}, 12);

  ImGuiID a_dock = ImGui::FindWindowByName("A###wA3")->DockId;
  ImGui::DockBuilderDockWindow("B###wB3", a_dock);
  ImGui::DockBuilderFinish(ImGui::DockBuilderGetNode(a_dock)->ID);
  drive_dock_frames(*renderer_, *sess_, dock_id, *v1, {wa, wb}, 4);
  ASSERT_EQ(ImGui::FindWindowByName("B###wB3")->DockId, a_dock); // move stuck

  // Same tree, bumped version -> re-applied once, B back in its own node.
  (*v1)["version"_key] = int32_t{2};
  drive_dock_frames(*renderer_, *sess_, dock_id, *v1, {wa, wb}, 12);
  EXPECT_NE(ImGui::FindWindowByName("B###wB3")->DockId, a_dock);
}

TEST_F(ImguiRendererTest, DockLayoutIsNeverForciblyReappliedAfterSiblingRebuild) {
  // Regression test for the exact real-world sequence reported against the
  // old design: `./wish-standalone --run=docker`, then separately
  // `./wish-standalone --run=git`, then `./wish-standalone --run=docker`
  // again -- three separate processes sharing one on-disk imgui.ini and the
  // same ambient dockspace id (docker / kubectl / git all dock into the
  // host chrome's one HostDockSpace). The old design tried to reconcile
  // this by detecting the displacement and silently rebuilding docker's
  // hard-coded default over it -- which also meant it rebuilt over any
  // *manual* rearranging the user had done, discarding it. There is no
  // process boundary left to simulate any more (should_apply_dock_layout()
  // keeps no in-memory-only state -- applied_versions() is exactly what
  // persists to imgui.ini), so this test drives all three "runs" in one
  // process and still exercises the real bug.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID dock_id = ImHashStr("DL_Shared");

  auto d1 = make_docked_window("D1", "cd1");
  auto d2 = make_docked_window("D2", "cd2");
  auto docker_layout = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "cd1" }, { "type": "DockArea", "windows": "cd2" } ] } ]
  })")[""];

  auto g1 = make_docked_window("G1", "cg1");
  auto g2 = make_docked_window("G2", "cg2");
  auto git_layout = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "down", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "cg1" }, { "type": "DockArea", "windows": "cg2" } ] } ]
  })")[""];

  // docker runs -> applies its layout, its two windows land in distinct
  // sibling nodes.
  drive_dock_frames(*renderer_, *sess_, dock_id, *docker_layout, {d1, d2}, 12);
  ASSERT_TRUE(ImGui::FindWindowByName("D1###cd1")->DockIsActive);
  EXPECT_NE(ImGui::FindWindowByName("D1###cd1")->DockId, ImGui::FindWindowByName("D2###cd2")->DockId);

  // git runs into the SAME dockspace -> it is applying for the first time
  // too, so it rebuilds target_id wholesale with its own windows. This
  // really does wipe docker's split tree -- unavoidable when two apps
  // share one physical dockspace id and neither has run before.
  drive_dock_frames(*renderer_, *sess_, dock_id, *git_layout, {g1, g2}, 12);
  ASSERT_TRUE(ImGui::FindWindowByName("G1###cg1")->DockIsActive);
  ImGuiWindow* pd1 = ImGui::FindWindowByName("D1###cd1");
  ASSERT_NE(pd1, nullptr);
  if (ImGuiDockNode* n = pd1->DockId ? ImGui::DockBuilderGetNode(pd1->DockId) : nullptr)
    ASSERT_NE(ImGui::DockNodeGetRootNode(n)->ID, dock_id); // docker's windows really got displaced

  // docker runs again -> already applied once at this version, so it must
  // be left alone: its windows come back wherever ImGui puts them
  // (floating, since the nodes they used to live in are gone), NOT rebuilt
  // back to docker's hard-coded default over whatever happened in between.
  ASSERT_FALSE(bdg::wish::should_apply_dock_layout(*docker_layout, dock_id, /*version=*/1));
  drive_dock_frames(*renderer_, *sess_, dock_id, *docker_layout, {d1, d2}, 4);
  ImGuiWindow* pd1_again = ImGui::FindWindowByName("D1###cd1");
  ASSERT_NE(pd1_again, nullptr);
  if (ImGuiDockNode* n = pd1_again->DockId ? ImGui::DockBuilderGetNode(pd1_again->DockId) : nullptr)
    EXPECT_NE(ImGui::DockNodeGetRootNode(n)->ID, dock_id); // still not rebuilt into dock_id
}

TEST_F(ImguiRendererTest, DockLayoutReappliesWhenTargetChangesEvenAtSameVersion) {
  // Regression test for a real-world "layout completely broken, no window
  // attached to the docking space" report: an app switches its
  // `set_default_dock_layout()` from targeting the ambient dockspace to a
  // named, nested one (e.g. opting into `dock::viewport(...)` -- see
  // PLAN.md's "Isolating an app's dockspace from siblings") while keeping
  // the exact same window-path list and the same `version`. Without
  // target_id folded into the persisted identity, imgui.ini's "already
  // applied" record from the OLD target made should_apply_dock_layout()
  // think this exact layout had already run -- and its only escape hatch
  // ("target node doesn't exist") never fired either, because
  // `ImGui::DockSpace(new_target, ...)` (what render_dockspace_viewport()
  // calls right before a nested DockLayout renders) auto-creates an empty
  // node at new_target as a side effect, so DockBuilderGetNode(new_target)
  // was already non-null the moment the check ran. Net effect: the layout
  // was silently never applied to the new node, so every window it names
  // was left wherever ImGui's stale per-window ini state (or nothing) put
  // it -- exactly "no window attached to the docking space".
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto wa = make_docked_window("A", "wA_retgt");
  auto wb = make_docked_window("B", "wB_retgt");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout", "version": 1,
    "children": [ { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "wA_retgt" },
      { "type": "DockArea", "windows": "wB_retgt" } ] } ]
  })")[""];

  ImGuiID old_target = ImHashStr("DL_Retarget_Old");
  drive_dock_frames(*renderer_, *sess_, old_target, *lay, {wa, wb}, 12);
  ASSERT_FALSE(bdg::wish::should_apply_dock_layout(*lay, old_target, /*version=*/1));

  // Same layout object (same window-path list, same version) now targets a
  // brand-new, never-before-seen id -- as happens when an app wraps its
  // existing layout() call in dock::viewport(...) without bumping version.
  ImGuiID new_target = ImHashStr("DL_Retarget_New");
  // drive_dock_frames() reproduces the exact trap on its very first frame:
  // it calls ImGui::DockSpace(new_target, ...) -- auto-creating an empty
  // node there as a side effect -- BEFORE rendering the DockLayout, exactly
  // the order render_dockspace_viewport() uses for a nested DockSpaceViewport.
  drive_dock_frames(*renderer_, *sess_, new_target, *lay, {wa, wb}, 12);
  ImGuiWindow* pa = ImGui::FindWindowByName("A###wA_retgt");
  ImGuiWindow* pb = ImGui::FindWindowByName("B###wB_retgt");
  ASSERT_NE(pa, nullptr);
  ASSERT_NE(pb, nullptr);
  ASSERT_NE(pa->DockId, 0u);
  ASSERT_NE(pb->DockId, 0u);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(ImGui::DockBuilderGetNode(pa->DockId))->ID, new_target);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(ImGui::DockBuilderGetNode(pb->DockId))->ID, new_target);
}

TEST_F(ImguiRendererTest, DockLayoutFocusedWindowBecomesSelectedTab) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto w1 = make_docked_window("One", "t1");
  auto w2 = make_docked_window("Two", "t2");
  auto w3 = make_docked_window("Three", "t3");
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockArea", "windows": "t1\nt2\nt3", "focused": "t3" } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_Focus");
  drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {w1, w2, w3}, 12);

  auto* w = ImGui::FindWindowByName("Three###t3");
  ASSERT_NE(w, nullptr);
  ASSERT_NE(w->DockNode, nullptr);
  ASSERT_NE(w->DockNode->TabBar, nullptr);
  EXPECT_EQ(w->DockNode->TabBar->SelectedTabId, w->TabId);
}

TEST_F(ImguiRendererTest, DockLayoutNoOpWithoutAmbientDockspace) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockArea", "windows": "nope" } ]
  })")[""];

  ImGuiID absent = ImHashStr("DL_NoAmbient");
  for (int i = 0; i < 3; ++i) {
    renderer_->begin_frame();
    // No set_ambient_dockspace_id(), empty target -> render_dock_layout returns.
    EXPECT_NO_THROW(renderer_->render_node(*lay, *sess_));
    renderer_->end_frame();
  }
  EXPECT_EQ(ImGui::DockBuilderGetNode(absent), nullptr);
}

TEST_F(ImguiRendererTest, DockLayoutMalformedTreeDoesNotThrow) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  auto wa = make_docked_window("A", "mA");
  // DockSplit with only one child + a bogus direction elsewhere.
  auto lay = bdg::wish::import_json(R"({
    "type": "DockLayout",
    "children": [ { "type": "DockSplit", "dir": "sideways", "ratio": 0.5, "children": [
      { "type": "DockArea", "windows": "mA" } ] } ]
  })")[""];

  ImGuiID dock_id = ImHashStr("DL_Malformed");
  EXPECT_NO_THROW(drive_dock_frames(*renderer_, *sess_, dock_id, *lay, {wa}, 6));
}

TEST_F(ImguiRendererTest, DockLayoutAsDockSpaceViewportChildApplies) {
  // The client-template shape: a DockSpaceViewport root with Window children
  // and a DockLayout sibling, all rendered as one tree (no RMI layer).
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  auto tree = bdg::wish::import_json(R"({
    "type": "DockSpaceViewport", "id": "tpl_dock",
    "children": {
      "win_a": { "type": "Window", "title": "Alpha" },
      "win_b": { "type": "Window", "title": "Beta" },
      "layout": { "type": "DockLayout", "children": [
        { "type": "DockSplit", "dir": "left", "ratio": 0.5, "children": [
          { "type": "DockArea", "windows": "win_a" },
          { "type": "DockArea", "windows": "win_b" } ] } ] }
    }
  })");
  auto& root = *tree[""];

  bool both_docked = false;
  for (int i = 0; i < 14 && !both_docked; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(root, *sess_);
    renderer_->end_frame();
    auto* a = ImGui::FindWindowByName("Alpha###win_a");
    auto* b = ImGui::FindWindowByName("Beta###win_b");
    both_docked = a && b && a->DockIsActive && b->DockIsActive;
  }
  auto* a = ImGui::FindWindowByName("Alpha###win_a");
  auto* b = ImGui::FindWindowByName("Beta###win_b");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_TRUE(a->DockIsActive && b->DockIsActive);
  // Different leaf nodes under a shared root => the split was realized (a
  // no-op DockLayout would leave both in one tab node).
  ASSERT_NE(a->DockNode, nullptr);
  ASSERT_NE(b->DockNode, nullptr);
  EXPECT_NE(a->DockNode, b->DockNode);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(a->DockNode), ImGui::DockNodeGetRootNode(b->DockNode));
  EXPECT_TRUE(ImGui::DockNodeGetRootNode(a->DockNode)->IsSplitNode());
}

// ── Docking: embedded DockSpaceViewport (one app = one tile, own dockspace) ─

namespace {

// Drive `frames` frames of an outer host DockSpace (the shared, ambient
// chrome) plus whatever top-level elements are passed -- mirrors how
// host_renderer/dockspace_renderer set the ambient id once per frame and
// every session's top-level objects (an embedded DockSpaceViewport among
// them) render against it.
// `focus_window`, when given, is re-selected as the active tab every frame
// (ImGui::SetWindowFocus) -- needed once more than one embedded viewport
// shares the outer ambient node: only the *visible* tab's Begin() actually
// runs its content (ImGui sets SkipItems on background tabs), so a
// backgrounded viewport's nested DockSpace() never gets to host its own
// windows until it is the selected tab at least once.
void drive_embedded_frames(bdg::wish::imgui_renderer& r, bdg::wish::context& s, ImGuiID outer_dock_id,
                           const std::vector<bdg::wish::ui_element_ptr>& roots, int frames,
                           const char* focus_window = nullptr) {
  for (int i = 0; i < frames; ++i) {
    r.begin_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(800, 600));
    ImGui::Begin("Host", nullptr,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove);
    ImGui::DockSpace(outer_dock_id, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    if (focus_window)
      ImGui::SetWindowFocus(focus_window);
    r.set_ambient_dockspace_id(outer_dock_id);
    for (const auto& root : roots)
      r.render_node(*root, s);
    r.end_frame();
  }
}

// A `viewport(id, layout(...))` tree, built directly as JSON: an embedded
// DockSpaceViewport whose only child is a DockLayout targeting its own id.
bdg::wish::ui_element_ptr make_app_shell(const std::string& id, const char* dock_area_windows) {
  auto tree = bdg::wish::import_json(std::string(R"({
    "type": "DockSpaceViewport", "id": ")") + id +
      R"(", "embedded": true,
    "children": [ { "type": "DockLayout", "target": ")" + id + R"(", "children": [
      { "type": "DockArea", "windows": ")" + dock_area_windows + R"(" } ] } ]
  })");
  return tree[""];
}

} // namespace

TEST_F(ImguiRendererTest, EmbeddedDockSpaceViewportDocksIntoOuterAmbient) {
  // An embedded DockSpaceViewport is never explicitly positioned, so -- just
  // like an ordinary un-positioned Window -- it must dock into whatever
  // dockspace is already ambient when it first renders.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Embedded_Outer1");

  auto shell = make_app_shell("shell1", "shell1_win");
  drive_embedded_frames(*renderer_, *sess_, outer, {shell}, 8);

  auto* w = ImGui::FindWindowByName("shell1");
  ASSERT_NE(w, nullptr);
  ASSERT_NE(w->DockNode, nullptr);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(w->DockNode)->ID, outer);
}

TEST_F(ImguiRendererTest, EmbeddedDockSpaceViewportNestedLayoutTargetsOwnNode) {
  // The DockLayout child targets the viewport's own id, which resolves
  // against the viewport's own window's id (not the current ID stack, which
  // by the time a nested child renders has other elements' PushID scopes on
  // top of it) -- so its DockArea windows land in a node distinct from,
  // though descended from, the outer ambient node.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Embedded_Outer2");

  auto shell = make_app_shell("shell2", "shell2_win");
  auto win = make_docked_window("Alpha", "shell2_win");
  drive_embedded_frames(*renderer_, *sess_, outer, {shell, win}, 20);

  auto* shell_w = ImGui::FindWindowByName("shell2");
  auto* alpha = ImGui::FindWindowByName("Alpha###shell2_win");
  ASSERT_NE(shell_w, nullptr);
  ASSERT_NE(alpha, nullptr);
  ASSERT_TRUE(alpha->DockIsActive);

  // Same hash render_dock_layout() computed at apply time: ImHashStr(id, 0,
  // window->ID) -- the id ImGui::GetID(id) produces right after Begin(),
  // before any child's PushID.
  ImGuiID expected_nested = ImHashStr("shell2", 0, shell_w->ID);
  EXPECT_NE(expected_nested, outer);
  ASSERT_NE(alpha->DockNode, nullptr);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(alpha->DockNode)->ID, expected_nested);
}

TEST_F(ImguiRendererTest, EmbeddedDockSpaceViewportRestoresOuterAmbientAfterward) {
  // Once the embedded viewport finishes rendering, ambient_dockspace_id()
  // must be back to the outer id -- otherwise a sibling top-level object
  // (or the next session sharing this same process-wide slot) would
  // wrongly auto-dock into the app's private nested dockspace instead of
  // the shared host one.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Embedded_Outer3");

  auto shell = make_app_shell("shell3", "shell3_win");
  auto shell_win = make_docked_window("Alpha", "shell3_win");
  // Unrelated sibling, not listed in shell3's DockArea -- must fall back to
  // whatever is ambient *after* the shell renders, i.e. the outer id.
  auto sibling = bdg::wish::import_json(R"({"type":"Window","title":"Sibling"})")[""];

  drive_embedded_frames(*renderer_, *sess_, outer, {shell, shell_win, sibling}, 10);

  auto* sib = ImGui::FindWindowByName(("Sibling###" + bdg::wish::stable_id(*sibling)).c_str());
  ASSERT_NE(sib, nullptr);
  ASSERT_NE(sib->DockNode, nullptr);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(sib->DockNode)->ID, outer);
}

TEST_F(ImguiRendererTest, DockerAndGitInSeparateShellsDoNotDisturbEachOther) {
  // The concrete regression for the reported bug: two apps, each wrapped in
  // its own viewport(...), share the same outer host dockspace but no
  // longer the same physical dock node -- so settling one's layout can
  // never rearrange or evict the other's.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Embedded_Outer4");

  using namespace bdg::wish::dock;
  // A real split (not make_app_shell's single flat DockArea) so d1/d2 land
  // in two distinct dock nodes -- proving docker's internal arrangement,
  // not just its outer tile, survives git running alongside it.
  auto docker_shell = viewport("docker_dock", "Docker",
      layout(split(dir::left, 0.5f, area({"d1"}), area({"d2"})), 1, "docker_dock"));
  auto d1 = make_docked_window("D1", "d1");
  auto d2 = make_docked_window("D2", "d2");

  auto git_shell = viewport("git_dock", "Git",
      layout(split(dir::left, 0.5f, area({"g1"}), area({"g2"})), 1, "git_dock"));
  auto g1 = make_docked_window("G1", "g1");
  auto g2 = make_docked_window("G2", "g2");

  // "docker runs" first and settles.
  drive_embedded_frames(*renderer_, *sess_, outer, {docker_shell, d1, d2}, 20);
  auto* pd1 = ImGui::FindWindowByName("D1###d1");
  ASSERT_NE(pd1, nullptr);
  ASSERT_TRUE(pd1->DockIsActive);
  ImGuiID docker_root_before = ImGui::DockNodeGetRootNode(pd1->DockNode)->ID;

  // "git runs" alongside it, into the same outer chrome. Both shells are
  // un-positioned, so they land as tabs of the same outer node; only the
  // selected tab's Begin() actually executes its content (ImGui hides
  // background tabs), so git needs to be the focused tab at least once for
  // its own nested dockspace to ever host g1/g2 -- focus it explicitly
  // rather than relying on "last rendered" tab-selection order.
  drive_embedded_frames(*renderer_, *sess_, outer, {docker_shell, d1, d2, git_shell, g1, g2}, 20, "git_dock");

  auto* pg1 = ImGui::FindWindowByName("G1###g1");
  auto* pg2 = ImGui::FindWindowByName("G2###g2");
  ASSERT_NE(pg1, nullptr);
  ASSERT_NE(pg2, nullptr);
  ASSERT_TRUE(pg1->DockIsActive);
  ASSERT_TRUE(pg2->DockIsActive);

  // Bring docker back to the front and confirm its own split is untouched
  // by git having run in between.
  drive_embedded_frames(*renderer_, *sess_, outer, {docker_shell, d1, d2, git_shell, g1, g2}, 5, "docker_dock");

  pd1 = ImGui::FindWindowByName("D1###d1");
  auto* pd2 = ImGui::FindWindowByName("D2###d2");
  ASSERT_NE(pd1, nullptr);
  ASSERT_NE(pd2, nullptr);
  ASSERT_TRUE(pd1->DockIsActive);
  ASSERT_TRUE(pd2->DockIsActive);
  // Docker's own split survived untouched.
  EXPECT_EQ(ImGui::DockNodeGetRootNode(pd1->DockNode)->ID, docker_root_before);
  EXPECT_NE(pd1->DockNode, pd2->DockNode);
  // Docker's and git's nested trees are physically distinct nodes.
  EXPECT_NE(ImGui::DockNodeGetRootNode(pd1->DockNode)->ID, ImGui::DockNodeGetRootNode(pg1->DockNode)->ID);
}

// ── Docking scope: panels dock only into their own parent docker ────────────

TEST_F(ImguiRendererTest, EmbeddedAppPanelsAreScopedToTheirOwnDockspace) {
  // curl's panels must only dock into curl's own nested dockspace, never
  // kubectl's, and the app windows themselves only into the outer host
  // dockspace. ImGui enforces it through window classes: a classed
  // dockspace refuses windows of any other class (and unclassed ones).
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Scope_Outer1");

  using namespace bdg::wish::dock;
  auto curl_shell = viewport("curl_dock", "Curl", layout(area({"c1"}), 1, "curl_dock"));
  auto c1 = make_docked_window("C1", "c1");
  auto kube_shell = viewport("kube_dock", "Kubectl", layout(area({"k1"}), 1, "kube_dock"));
  auto k1 = make_docked_window("K1", "k1");
  drive_embedded_frames(*renderer_, *sess_, outer, {curl_shell, c1, kube_shell, k1}, 10, "curl_dock");
  drive_embedded_frames(*renderer_, *sess_, outer, {curl_shell, c1, kube_shell, k1}, 10, "kube_dock");

  auto* curl_w = ImGui::FindWindowByName("Curl###curl_dock");
  auto* kube_w = ImGui::FindWindowByName("Kubectl###kube_dock");
  auto* pc1 = ImGui::FindWindowByName("C1###c1");
  auto* pk1 = ImGui::FindWindowByName("K1###k1");
  ASSERT_NE(curl_w, nullptr);
  ASSERT_NE(kube_w, nullptr);
  ASSERT_NE(pc1, nullptr);
  ASSERT_NE(pk1, nullptr);

  ImGuiDockNode* curl_node = ImGui::DockBuilderGetNode(ImHashStr("curl_dock", 0, curl_w->ID));
  ImGuiDockNode* kube_node = ImGui::DockBuilderGetNode(ImHashStr("kube_dock", 0, kube_w->ID));
  ASSERT_NE(curl_node, nullptr);
  ASSERT_NE(kube_node, nullptr);

  // Each nested dockspace has its own class and refuses unclassed windows.
  EXPECT_NE(curl_node->WindowClass.ClassId, 0u);
  EXPECT_NE(kube_node->WindowClass.ClassId, 0u);
  EXPECT_NE(curl_node->WindowClass.ClassId, kube_node->WindowClass.ClassId);
  EXPECT_FALSE(curl_node->WindowClass.DockingAllowUnclassed);
  EXPECT_FALSE(kube_node->WindowClass.DockingAllowUnclassed);

  // Each panel carries its own app's class only, and refuses unclassed
  // hosts -- including the outer host dockspace.
  EXPECT_EQ(pc1->WindowClass.ClassId, curl_node->WindowClass.ClassId);
  EXPECT_EQ(pk1->WindowClass.ClassId, kube_node->WindowClass.ClassId);
  EXPECT_FALSE(pc1->WindowClass.DockingAllowUnclassed);
  EXPECT_FALSE(pk1->WindowClass.DockingAllowUnclassed);

  // The app windows are unclassed: they dock into the outer (unclassed)
  // host dockspace, and are refused by every nested app dockspace.
  EXPECT_EQ(curl_w->WindowClass.ClassId, 0u);
  EXPECT_EQ(kube_w->WindowClass.ClassId, 0u);
  ImGuiDockNode* outer_node = ImGui::DockBuilderGetNode(outer);
  ASSERT_NE(outer_node, nullptr);
  EXPECT_EQ(outer_node->WindowClass.ClassId, 0u);
}

TEST_F(ImguiRendererTest, DockTargetWindowIsScopedToTargetDockspace) {
  // A window an app creates at runtime (nano's documents) belongs to the
  // dockspace its dock_target names, even as a separate top-level object.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Scope_Outer2");

  auto shell = make_app_shell("nano_scope", "nano_toolbar");
  auto doc = make_docked_window("Doc", "nano_doc");
  (*doc)["dock_target"_key] = std::string{"nano_scope"};
  auto loose = make_docked_window("Loose", "loose_win");
  drive_embedded_frames(*renderer_, *sess_, outer, {shell, doc, loose}, 10);

  auto* shell_w = ImGui::FindWindowByName("nano_scope");
  auto* pdoc = ImGui::FindWindowByName("Doc###nano_doc");
  auto* ploose = ImGui::FindWindowByName("Loose###loose_win");
  ASSERT_NE(shell_w, nullptr);
  ASSERT_NE(pdoc, nullptr);
  ASSERT_NE(ploose, nullptr);
  ImGuiDockNode* nested = ImGui::DockBuilderGetNode(ImHashStr("nano_scope", 0, shell_w->ID));
  ASSERT_NE(nested, nullptr);
  EXPECT_NE(pdoc->WindowClass.ClassId, 0u);
  EXPECT_EQ(pdoc->WindowClass.ClassId, nested->WindowClass.ClassId);
  // A window with no tie to the app stays unclassed (host dockspace only).
  EXPECT_EQ(ploose->WindowClass.ClassId, 0u);
}

TEST_F(ImguiRendererTest, WindowChildOfEmbeddedViewportIsScopedToIt) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("Scope_Outer3");

  auto shell = bdg::wish::import_json(R"({
    "type": "DockSpaceViewport", "id": "child_scope", "embedded": true,
    "children": { "panel": { "type": "Window", "title": "Panel" } }
  })")[""];
  drive_embedded_frames(*renderer_, *sess_, outer, {shell}, 6);

  auto* shell_w = ImGui::FindWindowByName("child_scope");
  ASSERT_NE(shell_w, nullptr);
  ImGuiDockNode* nested = ImGui::DockBuilderGetNode(ImHashStr("child_scope", 0, shell_w->ID));
  ASSERT_NE(nested, nullptr);
  ImGuiWindow* panel = nullptr;
  for (ImGuiWindow* w : GImGui->Windows)
    if (std::string(w->Name).rfind("Panel###", 0) == 0)
      panel = w;
  ASSERT_NE(panel, nullptr);
  EXPECT_NE(panel->WindowClass.ClassId, 0u);
  EXPECT_EQ(panel->WindowClass.ClassId, nested->WindowClass.ClassId);
}

TEST_F(ImguiRendererTest, FullscreenDockSpaceViewportStaysUnclassed) {
  // A fullscreen (non-embedded) viewport is a root docker like the host
  // chrome: any unclassed window may still dock into it.
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  auto root = bdg::wish::import_json(R"({
    "type": "DockSpaceViewport", "id": "root_scope",
    "children": { "panel": { "type": "Window", "title": "RootPanel" } }
  })")[""];
  for (int i = 0; i < 4; ++i) {
    renderer_->begin_frame();
    renderer_->render_node(*root, *sess_);
    renderer_->end_frame();
  }
  auto* host = ImGui::FindWindowByName("root_scope");
  ASSERT_NE(host, nullptr);
  ImGuiDockNode* node = ImGui::DockBuilderGetNode(ImHashStr("root_scope", 0, host->ID));
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->WindowClass.ClassId, 0u);
  EXPECT_EQ(renderer_->ambient_dock_class_id(), 0u);
}

// ── Per-element tooltip ("tooltip" field -> ImGui::SetTooltip) ──────────────

namespace {

// Renders `root` for two frames with the mouse parked at `mouse_pos`, then
// returns the "##Tooltip_00" window if it is currently active this frame.
// Two frames: ImGui's hover bookkeeping (g.HoveredIdPreviousFrame) needs one
// settled frame before IsItemHovered() reports true.
ImGuiWindow* render_and_get_tooltip_window(
    imgui_renderer& r, ui_element& root, context& s, ImVec2 mouse_pos,
    const std::function<void(const std::function<void()>&)>& in_window) {
  for (int i = 0; i < 2; ++i) {
    ImGui::GetIO().MousePos = mouse_pos;
    r.begin_frame();
    in_window([&] { r.render_node(root, s); });
    r.end_frame();
  }
  ImGuiWindow* tw = ImGui::FindWindowByName("##Tooltip_00");
  return (tw && tw->Active) ? tw : nullptr;
}

} // namespace

TEST_F(ImguiRendererTest, HoveringElementWithTooltipFieldShowsTooltip) {
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"Hi","tooltip":"Helpful text"})");

  // Locate the button's rect first (mouse away from it).
  ImVec2 center{0, 0};
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    center = ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
  });
  renderer_->end_frame();

  ImGuiWindow* tw =
      render_and_get_tooltip_window(*renderer_, *map[""], *sess_, center, [&](const std::function<void()>& f) {
        in_window(f);
      });
  ASSERT_NE(tw, nullptr) << "hovering a Button with a \"tooltip\" field must open a tooltip window";
}

TEST_F(ImguiRendererTest, ElementWithNoTooltipFieldShowsNoTooltip) {
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"Hi"})");

  ImVec2 center{0, 0};
  renderer_->begin_frame();
  in_window([&] {
    renderer_->render_node(*map[""], *sess_);
    ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    center = ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f);
  });
  renderer_->end_frame();

  ImGuiWindow* tw =
      render_and_get_tooltip_window(*renderer_, *map[""], *sess_, center, [&](const std::function<void()>& f) {
        in_window(f);
      });
  EXPECT_EQ(tw, nullptr);
}

TEST_F(ImguiRendererTest, TooltipNotShownWhenElementNotHovered) {
  auto map = bdg::wish::import_json(R"({"type":"Button","label":"Hi","tooltip":"Helpful text"})");

  // Mouse parked far from the button (still inside the host window).
  ImGuiWindow* tw =
      render_and_get_tooltip_window(*renderer_, *map[""], *sess_, ImVec2(700, 550), [&](const std::function<void()>& f) {
        in_window(f);
      });
  EXPECT_EQ(tw, nullptr);
}

// ── Window.dock_target / focus_request / "focused", TextEditor go-to ─────────

namespace {

// An embedded "nested" viewport like dock::viewport(): a Toolbar strip along
// the top and, below it, an *empty* DockArea -- the dockspace's central
// node, which a Window with "dock_target" docks into on first use.
bdg::wish::ui_element_ptr make_shell_with_empty_central(const std::string& id, const std::string& toolbar_path) {
  using namespace bdg::wish::dock;
  return viewport(id, "Shell",
      layout(split(dir::up, 0.2f, area({toolbar_path}), area({})), /*version=*/1, /*target=*/id));
}

bdg::wish::ui_element_ptr make_target_window(const char* title, const char* path, const std::string& target) {
  auto win = make_docked_window(title, path);
  (*win)["dock_target"_key] = target;
  return win;
}

} // namespace

TEST_F(ImguiRendererTest, DockTargetWindowDocksIntoEmptyCentralNodeOfNamedViewport) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("DockTarget_Outer1");

  auto shell = make_shell_with_empty_central("dt1_dock", "dt1_toolbar");
  auto toolbar = make_docked_window("Toolbar", "dt1_toolbar");
  auto doc = make_target_window("Doc", "dt1_doc", "dt1_dock");
  drive_embedded_frames(*renderer_, *sess_, outer, {shell, toolbar, doc}, 20);

  auto* shell_w = ImGui::FindWindowByName("Shell###dt1_dock");
  auto* tb = ImGui::FindWindowByName("Toolbar###dt1_toolbar");
  auto* d = ImGui::FindWindowByName("Doc###dt1_doc");
  ASSERT_NE(shell_w, nullptr);
  ASSERT_NE(tb, nullptr);
  ASSERT_NE(d, nullptr);
  ASSERT_TRUE(d->DockIsActive);

  ImGuiID nested = ImHashStr("dt1_dock", 0, shell_w->ID);
  ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(nested);
  ASSERT_NE(central, nullptr);
  EXPECT_EQ(d->DockId, central->ID);   // the empty DockArea's node...
  EXPECT_NE(d->DockId, tb->DockId);    // ...not the toolbar's
}

TEST_F(ImguiRendererTest, DockTargetWithoutThatViewportFallsBackToAmbient) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("DockTarget_Outer2");

  auto doc = make_target_window("Doc", "dt2_doc", "no_such_dock");
  drive_embedded_frames(*renderer_, *sess_, outer, {doc}, 8);

  auto* d = ImGui::FindWindowByName("Doc###dt2_doc");
  ASSERT_NE(d, nullptr);
  ASSERT_NE(d->DockNode, nullptr);
  EXPECT_EQ(ImGui::DockNodeGetRootNode(d->DockNode)->ID, outer);
}

TEST_F(ImguiRendererTest, FocusRequestSelectsThatDockedTab) {
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGuiID outer = ImHashStr("DockTarget_Outer3");

  auto shell = make_shell_with_empty_central("dt3_dock", "dt3_toolbar");
  auto toolbar = make_docked_window("Toolbar", "dt3_toolbar");
  auto a = make_target_window("A", "dt3_a", "dt3_dock");
  auto b = make_target_window("B", "dt3_b", "dt3_dock");
  drive_embedded_frames(*renderer_, *sess_, outer, {shell, toolbar, a, b}, 20);

  auto* wa = ImGui::FindWindowByName("A###dt3_a");
  auto* wb = ImGui::FindWindowByName("B###dt3_b");
  ASSERT_NE(wa, nullptr);
  ASSERT_NE(wb, nullptr);
  ASSERT_EQ(wa->DockNode, wb->DockNode); // tabbed together in the central node
  ImGuiDockNode* node = wa->DockNode;

  // Whichever tab is showing, request the other one.
  bool a_visible = node->VisibleWindow == wa;
  auto& hidden = a_visible ? b : a;
  ImGuiWindow* hidden_w = a_visible ? wb : wa;
  (*hidden)["focus_request"_key] = int32_t{1};
  drive_embedded_frames(*renderer_, *sess_, outer, {shell, toolbar, a, b}, 4);
  EXPECT_EQ(node->VisibleWindow, hidden_w);
}

TEST_F(ImguiRendererTest, FocusRequestOfAWindowNeverDrawnIsNotLost) {
  auto plain = make_docked_window("Plain", "fr_plain");
  auto requested = make_docked_window("Requested", "fr_requested");
  const auto& w0 = static_cast<const bdg::wish::window&>(*plain);
  const auto& w1 = static_cast<const bdg::wish::window&>(*requested);
  EXPECT_FALSE(w0.take_focus_request(0));
  EXPECT_TRUE(w1.take_focus_request(1)); // asked for while it was hidden
  EXPECT_FALSE(w1.take_focus_request(1));
  EXPECT_TRUE(w1.take_focus_request(2));
}

TEST_F(ImguiRendererTest, WindowEmitsFocusedWhenItGainsFocus) {
  std::vector<bdg::bison::key_t> events;
  sess_->emit_event = [&](bdg::bison::key_t, bdg::bison::key_t ev, dynamic) { events.push_back(ev); };
  auto win = make_docked_window("Focus", "fw_win");
  auto other = make_docked_window("Other", "fw_other");

  auto frame = [&](const char* focus) {
    renderer_->begin_frame();
    if (focus)
      ImGui::SetWindowFocus(focus);
    renderer_->render_node(*win, *sess_);
    renderer_->render_node(*other, *sess_);
    renderer_->end_frame();
    for (auto& ev : sess_->pending_events)
      sess_->emit_event(ev.id, ev.event_name, ev.payload);
    sess_->pending_events.clear();
  };
  frame(nullptr);
  frame("Other###fw_other");
  events.clear();
  frame("Focus###fw_win");
  frame(nullptr); // staying focused does not fire again
  EXPECT_EQ(std::count(events.begin(), events.end(), "focused"_key), 1);
}

TEST_F(ImguiRendererTest, TextEditorGotoRequestScrollsToTheRequestedLine) {
  std::string contents;
  for (int i = 0; i < 200; ++i)
    contents += "line " + std::to_string(i) + "\n";
  auto map = make_text_editor_map(sess_->resource_dir, "goto.txt", contents, "");
  (*map[""])["__wish_id"_key] = bdg::bison::key_t{"goto.txt"};

  auto scroll_after = [&](int frames) {
    float y = -1.0f;
    for (int frame = 0; frame < frames; ++frame) {
      renderer_->begin_frame();
      in_window([&] {
        renderer_->render_node(*map[""], *sess_);
        auto& children = ImGui::GetCurrentWindow()->DC.ChildWindows;
        if (!children.empty())
          y = children.back()->Scroll.y;
      });
      renderer_->end_frame();
    }
    return y;
  };

  EXPECT_EQ(scroll_after(3), 0.0f); // no request yet: stays at the top

  (*map[""])["goto_line"_key] = int32_t{150};
  (*map[""])["goto_column"_key] = int32_t{0};
  (*map[""])["goto_length"_key] = int32_t{4};
  (*map[""])["goto_request"_key] = int32_t{1};
  EXPECT_GT(scroll_after(3), 0.0f);
}

// ── Window: runtime size changes ─────────────────────────────────────────────

TEST_F(ImguiRendererTest, WindowTakeSizeChangeReportsOnlyLaterChanges) {
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"resize","width":200,"height":100})");
  const auto& win = static_cast<const bdg::wish::window&>(*map[""]);
  EXPECT_FALSE(win.take_size_change(200, 100));  // first sight: initial size only
  EXPECT_FALSE(win.take_size_change(200, 100));
  EXPECT_TRUE(win.take_size_change(300, 100));
  EXPECT_FALSE(win.take_size_change(300, 100));
  EXPECT_TRUE(win.take_size_change(300, 150));
}

TEST_F(ImguiRendererTest, WindowFollowsAWidthChangeMadeAfterCreation) {
  auto map = bdg::wish::import_json(R"({"type":"Window","title":"resize_test","width":200,"height":120})");
  auto frame = [&] {
    renderer_->begin_frame();
    renderer_->render_node(*map[""], *sess_);
    renderer_->end_frame();
  };
  frame();
  frame();
  EXPECT_FLOAT_EQ(map[""]->last_rendered_size().x, 200.0f);

  (*map[""])["width"_key] = int32_t{320};
  frame();
  frame();
  EXPECT_FLOAT_EQ(map[""]->last_rendered_size().x, 320.0f);
}
