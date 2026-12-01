// MIT License © 2025 Binary Dice Games
/// @file button.cpp
/// @brief Registers the Button prototype in the "wish" bison namespace.
#include "src/bison/bison_object.hpp"

#include "ui_elements.hpp"

namespace bdg::wish {

using namespace bdg::bison;

void register_button() {
  auto proto = dynamic_ptr{"Button"_rkey, {}};
  proto->addField(
      "label"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Label"),
          attr<Description>("Button caption text. A '&' before a letter or digit marks it as the "
                            "access key (\"&Save\": S is underlined, Alt+S clicks); \"&&\" shows a "
                            "literal '&'."),
          attr<Category>("Content")});
  proto->addField(
      "icon"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Icon"),
          attr<Description>("Image drawn left of the label, at text height and tinted to the text "
                            "color (e.g. \"res/icons/settings.png\"). With an empty label the "
                            "button is a square icon-only button -- give it a 'tooltip'. "
                            "Same security contract as Image.src: a path relative to the session "
                            "resource directory; absolute paths are rejected unless the server has "
                            "enabled allow_absolute_paths, and a path escaping the sandbox draws no "
                            "icon."),
          attr<Category>("Content")});
  proto->addField(
      "icon_size"_rkey,
      field{
          0.0f,
          attr<DisplayName>("Icon Size"),
          attr<Description>("Edge length in pixels the icon is drawn at; 0 uses the text line height. "
                            "For thumbnail buttons whose picture should fill the button."),
          attr<Category>("Appearance")});
  proto->addField(
      "icon_color"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Icon Color"),
          attr<Description>("Optional \"#RRGGBBAA\"/\"#RRGGBB\" tint for 'icon'; empty uses the "
                            "current theme's text color."),
          attr<Category>("Appearance")});
  proto->addField(
      "shortcut"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Shortcut"),
          attr<Description>("Optional keyboard shortcut that clicks the button while its window has "
                            "focus, e.g. \"Ctrl+S\" or \"F5\" (same syntax as Shortcut.keys). Shown in "
                            "the hover tooltip as \"<tooltip or label> (Ctrl+S)\". For an Alt+letter "
                            "access key, mark the letter in the label instead (\"&Save\")."),
          attr<Category>("Behavior")});
  proto->addField(
      "shortcut_scope"_rkey,
      field{
          std::string{"window"},
          attr<DisplayName>("Shortcut Scope"),
          attr<Description>("Where the shortcut is active: \"window\" (the default) while the window "
                            "containing it has keyboard focus, like a Windows accelerator; \"app\" while "
                            "any window of the same app (session) has focus -- for a tool split into "
                            "several docked panels."),
          attr<Category>("Behavior")});
  proto->addField(
      "checked"_rkey,
      field{
          false,
          attr<DisplayName>("Checked"),
          attr<Description>("Draws the button in its pressed (active) color -- a toggle button, "
                            "e.g. the selected tool of a toolbar group. Purely display: the "
                            "renderer never changes it; the owner sets it from 'clicked'."),
          attr<Category>("Appearance")});
  proto->addField(
      "enabled"_rkey,
      field{
          true,
          attr<DisplayName>("Enabled"),
          attr<Description>("When false the button is grayed out and cannot be clicked (its "
                            "shortcut is ignored too)."),
          attr<Category>("Behavior")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Button"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A clickable button that emits a clicked event."));
  dynamic::addClass(
      "wish"_key, std::move(proto), "Element"_key, dynamic::make_factory<ui_button>("wish"_key, "Button"_key));
}

} // namespace bdg::wish
