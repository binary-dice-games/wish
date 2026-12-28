// MIT License © 2025 Binary Dice Games
/// @file selectable.cpp
/// @brief Registers the Selectable prototype.
#include "src/bison/bison_object.hpp"

#include "ui_elements.hpp"

namespace bdg::wish {

using namespace bdg::bison;

void register_selectable() {
  auto proto = dynamic_ptr{"Selectable"_rkey, {}};
  proto->addField(
      "label"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Label"),
          attr<Description>("Text shown inside the selectable area."),
          attr<Category>("Content")});
  proto->addField(
      "ellipsis"_rkey,
      field{
          bool{false},
          attr<DisplayName>("Ellipsis"),
          attr<Description>("When true, a label too wide for the item is cut to what fits, followed by "
                            "\"...\", instead of being clipped."),
          attr<Category>("Appearance")});
  proto->addField(
      "selected"_rkey,
      field{
          false,
          attr<DisplayName>("Selected"),
          attr<Description>("Whether the item appears highlighted/selected."),
          attr<Category>("State")});
  proto->addField(
      "rounding"_rkey,
      field{
          0.0f,
          attr<DisplayName>("Rounding"),
          attr<Description>("Corner radius of the selection/hover highlight in pixels; 0 (the "
                            "default) draws ImGui's square highlight. When positive, children are "
                            "laid out side by side, vertically centered and inset from the edge "
                            "(a list row: e.g. an Image badge and a Label); use leaf children."),
          attr<Category>("Appearance")});
  proto->addField(
      "width"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Width"),
          attr<Description>("Width in pixels. 0 fills the available width."),
          attr<Category>("Layout")});
  proto->addField(
      "height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Height"),
          attr<Description>("Height in pixels. 0 uses the default line height."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Selectable"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A highlight-on-hover item suitable for building list boxes or menus. "
                        "Emits 'changed' with {selected: bool} on click."));
  dynamic::addClass(
      "wish"_key, std::move(proto), "Element"_key, dynamic::make_factory<ui_selectable>("wish"_key, "Selectable"_key));
}

} // namespace bdg::wish
