// MIT License © 2025 Binary Dice Games
/// @file tree.cpp
/// @brief Registers TreeNode and CollapsingHeader prototypes.
#include "src/bison/bison_object.hpp"

#include "ui_elements.hpp"

namespace bdg::wish {

using namespace bdg::bison;

void register_tree() {
  // TreeNode — collapsible node with an arrow; children are sub-tree content.
  {
    auto proto = dynamic_ptr{"TreeNode"_rkey, {}};
    proto->addField(
        "label"_rkey,
        field{
            std::string{},
            attr<DisplayName>("Label"),
            attr<Description>("Text shown next to the collapse arrow."),
            attr<Category>("Content")});
    proto->addField(
        "text_color"_rkey,
        field{
            std::string{},
            attr<DisplayName>("Text Color"),
            attr<Description>("\"#RRGGBB[AA]\" color of the icon and label; empty keeps the theme's. The arrow "
                              "and row buttons are not recolored."),
            attr<Category>("Appearance")});
    proto->addField(
        "open"_rkey,
        field{
            false,
            attr<DisplayName>("Open"),
            attr<Description>("Open/closed state. The initial value is applied once and ImGui "
                              "manages the state afterward; the renderer writes a user toggle back "
                              "into this field, and a later change to it expands/collapses the node."),
            attr<Category>("State")});
    proto->addField(
        "leaf"_rkey,
        field{
            false,
            attr<DisplayName>("Leaf"),
            attr<Description>("When true, renders as a leaf node without an arrow and does not show children."),
            attr<Category>("Behavior")});
    proto->addField(
        "selected"_rkey,
        field{
            false,
            attr<DisplayName>("Selected"),
            attr<Description>("Draws the node highlighted. Application-owned: set it from a 'clicked' "
                              "handler. A node that becomes selected is scrolled into view."),
            attr<Category>("State")});
    proto->addField(
        "open_on_arrow"_rkey,
        field{
            false,
            attr<DisplayName>("Open On Arrow"),
            attr<Description>("When true, only the arrow (or a double click) expands/collapses the node, "
                              "so a click on the label just emits 'clicked'; the node also spans the "
                              "available width."),
            attr<Category>("Behavior")});
    proto->addField(
        "double_click_toggles"_rkey,
        field{
            true,
            attr<DisplayName>("Double Click Toggles"),
            attr<Description>("With 'open_on_arrow', whether a double click on the label also "
                              "expands/collapses the node. Set false when a double click means "
                              "something else (it always emits 'activated'), e.g. a scene tree "
                              "whose double click frames the object."),
            attr<Category>("Behavior")});
    proto->addField(
        "icon"_rkey,
        field{
            std::string{},
            attr<DisplayName>("Icon"),
            attr<Description>("Image drawn between the arrow and the label, at text height and tinted "
                              "to the text color (e.g. \"res/icons/folder.png\"). Same security "
                              "contract as Image.src: a path relative to the session resource "
                              "directory; absolute paths are rejected unless the server has enabled "
                              "allow_absolute_paths, and a path escaping the sandbox draws no icon."),
            attr<Category>("Content")});
    proto->addField(
        "row_buttons"_rkey,
        field{
            false,
            attr<DisplayName>("Row Buttons"),
            attr<Description>("When true, Button children are drawn as compact buttons right-aligned "
                              "at the end of the node's own row (in child order), not as sub-tree "
                              "content -- e.g. per-row visibility/lock toggles of a scene tree. They "
                              "stay visible while the node is collapsed and emit their own 'clicked'; "
                              "a click on one does not select the node. Give icon-only buttons a "
                              "'tooltip'."),
            attr<Category>("Behavior")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("TreeNode"));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("A collapsible tree node with an arrow. "
                          "Emits 'toggled' with {open: bool} when the user expands or collapses it, "
                          "'clicked' with {ctrl, shift} when it is clicked without toggling, and "
                          "'activated' with {ctrl, shift} on a double click. drag_type/drop_type "
                          "and tooltip attach to the node row itself, a ContextMenu child opens "
                          "on a right click of the row, and with 'row_buttons' its Button children "
                          "sit at the right end of the row."));
    dynamic::addClass(
        "wish"_key, std::move(proto), "Element"_key, dynamic::make_factory<ui_tree_node>("wish"_key, "TreeNode"_key));
  }

  // CollapsingHeader — bold section header that collapses its children.
  {
    auto proto = dynamic_ptr{"CollapsingHeader"_rkey, {}};
    proto->addField(
        "label"_rkey,
        field{std::string{}, attr<DisplayName>("Label"), attr<Description>("Header text."), attr<Category>("Content")});
    proto->addField(
        "open"_rkey,
        field{
            true,
            attr<DisplayName>("Open"),
            attr<Description>("Expanded/collapsed state. Unlike TreeNode's 'open', this is forced "
                              "into ImGui every frame (ImGuiCond_Always): the server owns the state, "
                              "ImGui never drives it. Update this field in the 'toggled' handler to "
                              "keep the header responsive to clicks."),
            attr<Category>("State")});
    proto->addField(
        "icon"_rkey,
        field{
            std::string{},
            attr<DisplayName>("Icon"),
            attr<Description>("Image drawn between the arrow and the label, at text height and tinted to "
                              "the text color (e.g. \"res/icons/tune.png\"). Sandboxed like Image.src."),
            attr<Category>("Content")});
    proto->addField(
        "menu_button"_rkey,
        field{
            false,
            attr<DisplayName>("Menu Button"),
            attr<Description>("When true and the header has a ContextMenu child, a small '...' button at "
                              "the right end of the header opens that menu too (a property inspector's "
                              "per-component menu). The ContextMenu always opens on a right click of "
                              "the header and is never drawn as content."),
            attr<Category>("Behavior")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("CollapsingHeader"));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("A bold section header that toggles visibility of its children. "
                          "Emits 'toggled' with {open: bool} when expanded or collapsed. "
                          "Its 'open' field is server-authoritative (forced every frame). A "
                          "ContextMenu child opens on a right click of the header."));
    dynamic::addClass(
        "wish"_key,
        std::move(proto),
        "Element"_key,
        dynamic::make_factory<ui_collapsing_header>("wish"_key, "CollapsingHeader"_key));
  }
}

} // namespace bdg::wish
