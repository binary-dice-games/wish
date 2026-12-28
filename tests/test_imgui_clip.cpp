// MIT License © 2026 Binary Dice Games
// What a frame does not pay for: rows and tiles scrolled out of view, closed
// sub-trees in the measure pass, menus nobody opened.
#include <gtest/gtest.h>

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <imgui/imgui_ui_renderer.hpp>
#include <server/registry.hpp>
#include <ui/ui_importer.hpp>

#include "src/bison/bison_common.hpp"
#include "src/bison/bison_object.hpp"
#include "src/rmi/shared/ids.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;
using bdg::wish::context;
using bdg::wish::imgui_renderer;
using bdg::wish::ui_element;

namespace {

// Records what a frame draws: how many nodes, the labels and their positions,
// and the images asked for.
class recording_renderer : public imgui_renderer {
 public:
  std::map<std::string, ImVec2> label_pos; // Label text -> screen position
  int labels = 0;
  int nodes = 0;
  std::vector<std::string> images;

  void render_node(const ui_element& node, const context& s) override {
    ++nodes;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    imgui_renderer::render_node(node, s);
    if (node.class_key() == "Label"_key) {
      ++labels;
      label_pos[node.get_as<std::string>("text"_key, "")] = at;
    }
  }

  ImTextureID get_or_load_texture(
      const std::string& src, const std::filesystem::path&, const std::unordered_map<std::string, uint32_t>*) override {
    images.push_back(src);
    return ImTextureID{42};
  }

  void reset() {
    label_pos.clear();
    labels = 0;
    nodes = 0;
    images.clear();
  }
};

class ImguiClipTest : public ::testing::Test {
 protected:
  void SetUp() override {
    bdg::wish::register_all();
    ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
    io.MousePos = ImVec2(790.0f, 590.0f);
    sess_ = std::make_unique<context>(rmi::shared::generate_id());
    renderer_ = std::make_unique<recording_renderer>();
  }

  void TearDown() override {
    renderer_.reset();
    sess_.reset();
    ImGui::DestroyContext(ctx_);
  }

  // Draws `root` until its widgets know their sizes and the window its content.
  void settle(const ui_element& root) {
    for (int i = 0; i < 4; ++i)
      frame(root, 0.0f);
  }

  // Draws one frame of `root` in a 400x200 window scrolled to `scroll_y`
  // (kept when negative). The renderer's records are of this frame only.
  void frame(const ui_element& root, float scroll_y = -1.0f) {
    renderer_->reset();
    renderer_->begin_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(400, 200));
    if (scroll_y >= 0.0f)
      ImGui::SetNextWindowScroll(ImVec2(-1.0f, scroll_y));
    ImGui::Begin("clip", nullptr, ImGuiWindowFlags_NoTitleBar);
    renderer_->render_node(root, *sess_);
    window_ = ImGui::GetCurrentWindow();
    ImGui::End();
    renderer_->end_frame();
  }

  // The scrolling child window (of a table or a `scroll` layout).
  ImGuiWindow* scroll_window() const {
    for (ImGuiWindow* w : ctx_->Windows)
      if ((w->Flags & ImGuiWindowFlags_ChildWindow) && w->Active && w->ScrollMax.y > 0.0f)
        return w;
    return nullptr;
  }

  int events(bdg::bison::key_t name) const {
    int n = 0;
    for (const auto& e : sess_->pending_events)
      n += e.event_name == name;
    return n;
  }

  ImGuiContext* ctx_ = nullptr;
  ImGuiWindow* window_ = nullptr;
  std::unique_ptr<context> sess_;
  std::unique_ptr<recording_renderer> renderer_;
};

// Rows "n0".."n<count-1>", every tenth one open with a leaf child.
std::string tree_json(int count, const std::string& layout = {}) {
  std::string children;
  for (int i = 0; i < count; ++i) {
    const std::string n = std::to_string(i);
    children += (i ? "," : "") + ("\"n" + n) + R"(":{"type":"TreeNode","label":"node )" + n +
        R"(","icon":"i.png","order":)" + n;
    if (i % 10 == 0)
      children += R"(,"open":true,"children":{"c":{"type":"TreeNode","leaf":true,"icon":"i.png","label":"child"}})";
    children += "}";
  }
  return R"({"type":"VerticalLayout",)" + layout + R"("children":{)" + children + "}}";
}

std::string table_json(int count, const std::string& column) {
  std::string rows;
  for (int i = 0; i < count; ++i) {
    const std::string n = std::to_string(i);
    // Every seventh row is taller.
    rows += ",\"r" + n + R"(":{"type":"TableRow","order":)" + std::to_string(i + 1) +
        (i % 7 == 0 ? R"(,"min_height":40)" : "") + R"(,"children":{"l":{"type":"Label","text":"row )" + n + "\"}}}";
  }
  return R"({"type":"Table","id":"t","columns":1,"outer_height":150,"auto_scroll":false,)" + column + rows + "}}";
}

const char* const kFixedColumn =
    R"("flags":"Resizable|ScrollY","children":{"c":{"type":"TableColumn","label":"C","flags":"WidthFixed","init_width":90})";

} // namespace

// ── Measure pass ─────────────────────────────────────────────────────────────

TEST_F(ImguiClipTest, ClosedMenuItemsAreNotMeasured) {
  auto map = bdg::wish::import_json(R"({"type":"VerticalLayout","children":{
      "b":{"type":"Button","label":"B"},
      "m":{"type":"ContextMenu","children":{"item":{"type":"MenuItem","label":"Delete"}}}}})");
  frame(*map[""]);
  EXPECT_TRUE(map["m"]->is_measure_fresh(ImGui::GetFrameCount()));
  EXPECT_FALSE(map["m.item"]->is_measure_fresh(ImGui::GetFrameCount()));
}

TEST_F(ImguiClipTest, LayoutInsideAnOpenedHeaderHasItsSizeOnTheFirstFrame) {
  auto map = bdg::wish::import_json(R"({"type":"VerticalLayout","children":{
      "h":{"type":"CollapsingHeader","label":"H","open":false,"children":{
        "col":{"type":"VerticalLayout","children":{
          "a":{"type":"Button","label":"A","height":30},"b":{"type":"Button","label":"B","height":50}}}}}}})");
  frame(*map[""]);
  frame(*map[""]);
  EXPECT_FALSE(map["h.col"]->is_measure_fresh(ImGui::GetFrameCount()));
  (*map["h"])["open"_key] = true;
  frame(*map[""]);
  EXPECT_FLOAT_EQ(map["h.col"]->measured_size().y, 80.0f + ImGui::GetStyle().ItemSpacing.y);
}

// ── Image paths ──────────────────────────────────────────────────────────────

TEST_F(ImguiClipTest, ImagePathsStaySandboxedWhenRemembered) {
  for (int i = 0; i < 2; ++i) { // the second round is answered from memory
    EXPECT_EQ(renderer_->resolve_image_path(*sess_, "res/a.png"), (sess_->resource_dir / "res/a.png").string());
    EXPECT_EQ(renderer_->resolve_image_path(*sess_, "../a.png"), "");
    sess_->allow_absolute_paths = false;
    EXPECT_EQ(renderer_->resolve_image_path(*sess_, "file:///tmp/a.png"), "");
    sess_->allow_absolute_paths = true;
    EXPECT_NE(renderer_->resolve_image_path(*sess_, "file:///tmp/a.png"), "");
  }
  // Another session's sandbox has its own answer.
  context other{rmi::shared::generate_id()};
  EXPECT_EQ(renderer_->resolve_image_path(other, "res/a.png"), (other.resource_dir / "res/a.png").string());
}

// ── Tree rows ────────────────────────────────────────────────────────────────

TEST_F(ImguiClipTest, TreeDrawsOnlyRowsInViewWhateverItsLength) {
  size_t drawn[2];
  int i = 0;
  for (int count : {100, 1000}) {
    auto map = bdg::wish::import_json(tree_json(count));
    frame(*map[""], 0.0f);
    EXPECT_EQ(renderer_->images.size(), size_t(count + count / 10)); // every row once, to learn its size
    frame(*map[""], 0.0f);
    drawn[i++] = renderer_->images.size();
  }
  EXPECT_GT(drawn[0], 5u);
  EXPECT_LT(drawn[0], 25u);
  EXPECT_EQ(drawn[0], drawn[1]);
}

TEST_F(ImguiClipTest, SkippedTreeRowsKeepTheScrollRangeAndPositions) {
  auto map = bdg::wish::import_json(tree_json(100));
  settle(*map[""]);
  const float range = window_->ContentSize.y;
  EXPECT_GT(range, 1000.0f);
  for (float y : {300.0f, 750.0f, 0.0f}) {
    frame(*map[""], y);
    frame(*map[""], y);
    EXPECT_FLOAT_EQ(window_->Scroll.y, y);
    EXPECT_FLOAT_EQ(window_->ContentSize.y, range);
  }
}

TEST_F(ImguiClipTest, ClosedTreeRowsOutOfViewCostNoRenderCall) {
  auto map = bdg::wish::import_json(tree_json(1000));
  settle(*map[""]);
  EXPECT_LT(renderer_->nodes, 200); // the 100 open rows, and those in view
}

TEST_F(ImguiClipTest, SelectingAnOffScreenTreeRowScrollsToIt) {
  auto map = bdg::wish::import_json(tree_json(100, R"("scroll":true,"height":150,)"));
  settle(*map[""]);
  ASSERT_NE(scroll_window(), nullptr);
  EXPECT_LT(renderer_->images.size(), 25u);
  (*map["n80"])["selected"_key] = true;
  for (int i = 0; i < 4; ++i)
    frame(*map[""]);
  EXPECT_GT(scroll_window()->Scroll.y, 1000.0f);
}

TEST_F(ImguiClipTest, OpeningAnOffScreenTreeRowShowsItsChildren) {
  auto map = bdg::wish::import_json(tree_json(100));
  settle(*map[""]);
  const float range = window_->ContentSize.y;
  (*map["n90"])["open"_key] = false;
  for (int i = 0; i < 3; ++i)
    frame(*map[""]);
  EXPECT_LT(window_->ContentSize.y, range);
  EXPECT_EQ(events("toggled"_key), 0);
  (*map["n90"])["open"_key] = true;
  for (int i = 0; i < 3; ++i)
    frame(*map[""]);
  EXPECT_FLOAT_EQ(window_->ContentSize.y, range);
}

TEST_F(ImguiClipTest, KeyboardNavigationSeesOffScreenTreeRows) {
  auto map = bdg::wish::import_json(tree_json(100));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  settle(*map[""]);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, true);
  frame(*map[""]);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, false);
  frame(*map[""]);
  ImGui::GetIO().AddKeyEvent(ImGuiKey_End, true);
  for (int i = 0; i < 4; ++i)
    frame(*map[""]);
  EXPECT_NEAR(window_->Scroll.y, window_->ScrollMax.y, ImGui::GetStyle().WindowPadding.y + 1.0f);
}

// ── Table rows ───────────────────────────────────────────────────────────────

TEST_F(ImguiClipTest, ScrollingTableDrawsOnlyRowsInViewWhateverItsLength) {
  int drawn[2];
  int i = 0;
  for (int count : {100, 1000}) {
    auto map = bdg::wish::import_json(table_json(count, kFixedColumn));
    for (int f = 0; f < 3; ++f)
      frame(*map[""]);
    drawn[i++] = renderer_->labels;
  }
  EXPECT_GT(drawn[0], 3);
  EXPECT_LT(drawn[0], 15);
  EXPECT_EQ(drawn[0], drawn[1]);
}

TEST_F(ImguiClipTest, SkippedTableRowsKeepTheirHeights) {
  auto map = bdg::wish::import_json(table_json(100, kFixedColumn));
  frame(*map[""]); // draws every row
  const auto all = renderer_->label_pos;
  settle(*map[""]);
  ASSERT_NE(scroll_window(), nullptr);
  const float range = scroll_window()->ScrollMax.y;
  for (float y : {500.0f, 1200.0f, 0.0f}) {
    ImGui::SetScrollY(scroll_window(), y);
    frame(*map[""]);
    frame(*map[""]);
    EXPECT_FLOAT_EQ(scroll_window()->Scroll.y, y);
    EXPECT_FLOAT_EQ(scroll_window()->ScrollMax.y, range);
    EXPECT_LT(renderer_->labels, 15);
    for (const auto& [text, pos] : renderer_->label_pos)
      EXPECT_FLOAT_EQ(pos.y, all.at(text).y - y) << text;
  }
}

TEST_F(ImguiClipTest, ContentSizedColumnKeepsEveryRow) {
  auto map = bdg::wish::import_json(table_json(
      60, R"("flags":"ScrollY|SizingFixedFit","children":{"c":{"type":"TableColumn","label":"C","flags":"WidthFixed"})"));
  for (int f = 0; f < 5; ++f)
    frame(*map[""]);
  EXPECT_EQ(renderer_->labels, 60);
}

TEST_F(ImguiClipTest, LastTableRowIsAlwaysDrawnAndHiddenRowsAreNot) {
  auto map = bdg::wish::import_json(table_json(100, kFixedColumn));
  (*map["r99"])["visible"_key] = false;
  for (int f = 0; f < 3; ++f)
    frame(*map[""]);
  EXPECT_TRUE(renderer_->label_pos.count("row 98"));
  EXPECT_FALSE(renderer_->label_pos.count("row 99"));
  EXPECT_FALSE(renderer_->label_pos.count("row 97"));
}

TEST_F(ImguiClipTest, TableInAScrolledWindowDrawsOnlyRowsInView) {
  // The table has no scroll region of its own: the window scrolls.
  std::string json = table_json(100, R"("flags":"Borders","children":{"c":{"type":"TableColumn","label":"C"})");
  json.replace(json.find(R"("outer_height":150,)"), 19, "");
  auto map = bdg::wish::import_json(json);
  frame(*map[""], 0.0f); // draws every row
  EXPECT_EQ(renderer_->labels, 100);
  const auto all = renderer_->label_pos;
  settle(*map[""]);
  const float range = window_->ScrollMax.y;
  EXPECT_GT(range, 1500.0f);
  for (float y : {0.0f, 700.0f}) {
    frame(*map[""], y);
    frame(*map[""], y);
    EXPECT_FLOAT_EQ(window_->ScrollMax.y, range);
    EXPECT_LT(renderer_->labels, 18);
    for (const auto& [text, pos] : renderer_->label_pos)
      EXPECT_FLOAT_EQ(pos.y, all.at(text).y - y) << text;
  }
}

// ── Tiles ────────────────────────────────────────────────────────────────────

TEST_F(ImguiClipTest, WrapLayoutDrawsOnlyTilesInView) {
  std::string tiles;
  for (int i = 0; i < 200; ++i)
    tiles += (i ? ",\"t" : "\"t") + std::to_string(i) + R"(":{"type":"VerticalLayout","width":80,"order":)" +
        std::to_string(i) + R"(,"children":{"l":{"type":"Label","text":"tile )" + std::to_string(i) + "\"}}}";
  auto map = bdg::wish::import_json(R"({"type":"WrapLayout","children":{)" + tiles + "}}");
  frame(*map[""], 0.0f);
  EXPECT_EQ(renderer_->labels, 200);
  const auto all = renderer_->label_pos;
  frame(*map[""], 0.0f);
  const float range = window_->ContentSize.y;
  frame(*map[""], 400.0f);
  frame(*map[""], 400.0f);
  EXPECT_FLOAT_EQ(window_->ContentSize.y, range);
  EXPECT_GT(renderer_->labels, 8);
  EXPECT_LT(renderer_->labels, 80);
  for (const auto& [text, pos] : renderer_->label_pos) {
    EXPECT_FLOAT_EQ(pos.y, all.at(text).y - 400.0f) << text;
    EXPECT_FLOAT_EQ(pos.x, all.at(text).x) << text;
  }
}

// ── Lazy context menus ───────────────────────────────────────────────────────

class LazyMenuTest : public ImguiClipTest {
 protected:
  void SetUp() override {
    ImguiClipTest::SetUp();
    map_ = bdg::wish::import_json(R"({"type":"VerticalLayout","children":{
        "b":{"type":"Button","label":"Target","width":100,"height":30},
        "m":{"type":"ContextMenu","lazy":true}}})");
    (*map_["m"])["__wish_id"_key] = "lazy_menu"_key;
    frame(*map_[""]);
  }

  void right_click() {
    ImGui::GetIO().AddMousePosEvent(30.0f, 20.0f);
    frame(*map_[""]);
    ImGui::GetIO().AddMouseButtonEvent(1, true);
    frame(*map_[""]);
    ImGui::GetIO().AddMouseButtonEvent(1, false);
    frame(*map_[""]);
  }

  void fill() {
    auto item = bdg::wish::ui_element_ptr::create("wish"_key, "MenuItem"_key);
    (*item)["label"_key] = std::string{"Delete"};
    dynamic_ptr children{bdg::bison::key_t{0U}, {}};
    (*children)["item"_key] = dynamic_ptr{item};
    (*map_["m"])["children"_key] = children;
    map_["m"]->refresh_children_order();
  }

  bool popup_open() const { return ctx_->OpenPopupStack.Size > 0; }

  decltype(bdg::wish::import_json("")) map_;
};

TEST_F(LazyMenuTest, AsksForItsItemsAndOpensOnceItHasThem) {
  right_click();
  ASSERT_EQ(events("opening"_key), 1);
  EXPECT_EQ(sess_->pending_events.back().id.id, ("lazy_menu"_key).id);
  frame(*map_[""]);
  EXPECT_FALSE(popup_open());
  fill();
  frame(*map_[""]);
  EXPECT_TRUE(popup_open());
  frame(*map_[""]);
  EXPECT_TRUE(popup_open());
  EXPECT_EQ(events("opening"_key), 1);
}

TEST_F(LazyMenuTest, LateItemsDoNotOpenIt) {
  right_click();
  ImGui::GetIO().DeltaTime = 5.0f;
  frame(*map_[""]);
  fill();
  frame(*map_[""]);
  EXPECT_FALSE(popup_open());
}

TEST_F(LazyMenuTest, AnotherClickDropsTheRequest) {
  right_click();
  ImGui::GetIO().AddMouseButtonEvent(0, true);
  frame(*map_[""]);
  ImGui::GetIO().AddMouseButtonEvent(0, false);
  fill();
  frame(*map_[""]);
  EXPECT_FALSE(popup_open());
}

// ── Colors ───────────────────────────────────────────────────────────────────

TEST(ParseHexColor, ReadsBothFormsAndFallsBackToWhite) {
  auto same = [](ImVec4 a, ImVec4 b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; };
  EXPECT_TRUE(same(bdg::wish::parse_hex_color("#FF0000"), ImVec4(1, 0, 0, 1)));
  EXPECT_TRUE(same(bdg::wish::parse_hex_color("#00ff0000"), ImVec4(0, 1, 0, 0)));
  for (const char* bad : {"", "#", "FF0000", "#FF00", "#GG0000", "#FF00000", "#FF000000FF", "#-F0000"})
    EXPECT_TRUE(same(bdg::wish::parse_hex_color(bad), ImVec4(1, 1, 1, 1))) << bad;
}
