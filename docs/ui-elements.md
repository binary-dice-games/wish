# wish UI Elements Reference

A complete reference for every built-in wish UI element: what it's for,
its fields, and the events it emits — plus how windows/layouts work, the
JSON/YAML template schema, and how to use the `editor` tool to preview a
UI from a JSON or YAML file without writing any client code.

This document is self-contained: it exists so a human or an AI agent can
write a correct wish UI JSON template from this file alone, without
reading `src/ui/ui_elements/*.cpp`. If a field or event listed here ever
looks wrong, the source under `src/ui/ui_elements/`, `src/ui/plot_elements/`,
and `src/ui/plot3d_elements/` (`addField`/`addMethod` calls) plus the
matching `render_*` function in `src/imgui/imgui_*_renderer.cpp` (for event
payloads) is authoritative — file update requests against those, and this
document if it has drifted.

## 1. The object model in brief

A wish UI is a tree of typed objects (bison RMI classes registered in the
`"wish"` namespace). Every element:

- has a `type` (its registered class name, e.g. `"Button"`),
- has zero or more **fields** (typed properties, set via JSON or
  `proxy.set({...})`),
- may have a `children` map (named or numerically-indexed nested elements),
- may emit named **events** (`clicked`, `changed`, ...) that a client
  subscribes to with `proxy.onEvent(name, handler)`.

Every element class ultimately derives from the base `Element` class, which
contributes these fields to every widget (not repeated per element below):

| Field | Type | Default | Description |
|---|---|---|---|
| `visible` | `bool` | `true` | Whether the element is rendered. |
| `children` | map/list | `{}` | Nested child elements. |
| `order` | `int32` | `0` | Render order within the parent's children; lower renders first. |
| `font_path` | `string` | `""` | Path to a TTF font file (sandboxed; see `CLAUDE.md`'s security section). |
| `font_size` | `float` | `0.0` | Font size in pixels; `0` uses the default font. |
| `tooltip` | `string` | `""` | Text shown via `ImGui::SetTooltip()` while the element is hovered. See "Tooltips" below. |
| `drag_type` | `string` | `""` | Opaque type tag; non-empty makes this element a drag source. See "Drag and drop" below. |
| `drag_payload` | `string` | `""` | Opaque payload bytes carried by a drag started from this element. |
| `drop_type` | `string` | `""` | Comma-separated type tags; non-empty makes this element a drop target that accepts drags whose `drag_type` matches one of them exactly. |

Children are addressed by **dot-path**: a child keyed `"ok"` under a window
named at the root is `"ok"`; nested further, `"row.ok"`. Numerically-indexed
children (an array under `children`) are addressed by integer index instead
and are not given a name.

### Tooltips

Any element shows a hover tooltip by setting a non-empty `tooltip` string.
`imgui_renderer::render_node()` calls `handle_tooltip()`
(`src/imgui/imgui_renderer.cpp`) for every element after its own dispatch: if
the field is non-empty and the element is hovered
(`ImGui::IsItemHovered()`), the text is shown via `ImGui::SetTooltip()`.
Implemented once, generically, so it works on any element without extra
wiring.

**Only meaningful on a leaf element** whose render function draws exactly one
top-level ImGui item (`Button`, `Label`, `Image`, `Checkbox`, ...) — like
drag-and-drop, `handle_tooltip()` attaches to "whatever item was drawn last,"
so setting `tooltip` on a container/layout element attaches to its
last-rendered child instead of the container itself. `render_table()` also
calls `handle_tooltip()` directly for each `TableRow`, since `TableRow`
children never go through `render_node()`.

### Keyboard navigation, access keys and shortcuts

Every wish UI can be driven without a mouse, following Windows conventions.
Navigation is Dear ImGui's own keyboard nav, on for every renderer:

| Key | Action |
|---|---|
| `Tab` / `Shift+Tab` | Next / previous control in the focused window (across layouts, splitter panes and tabs) |
| Arrow keys | Move between controls; open a menu-bar menu (`Down`), walk a menu, open (`Right`) / close (`Left`) a submenu |
| `Space` / `Enter` | Press the focused button, toggle a checkbox, open a combo; `Enter` on a text field starts editing |
| `Esc` | Close the open popup/menu, leave a text field |
| `Alt` (press and release) | Highlight the window's menu bar; then arrows + `Enter` |
| `Ctrl+Tab` | Switch window |

**Access keys.** A `&` before a letter or digit in a label marks that
character as the access key: `"&File"` shows *F*ile and `Alt+F` opens it;
`"&OK"` makes `Alt+O` press the button. Inside an open menu the bare letter
works (`"&Save"` -> `S`). `&&` shows a literal `&`; any other `&` (e.g.
`"Save & Exit"`) stays as typed. The underline is hidden until `Alt` is held
or the keyboard is used to navigate, and always shown inside open menus.
Supported on `Button`, `MenuButton`, `Checkbox` (also `style: "switch"`),
`RadioButton`, `Menu`, `MenuItem`, `TabItem` (no underline drawn) and the
labelled inputs (`InputText`, `InputInt`/`InputFloat`, `SliderFloat`/
`SliderInt`, `DragFloat`/`DragInt`, `Combo`, `ColorEdit`), where it focuses
the field. Window titles, `Label`, `Selectable`, `TreeNode` and table cells
are shown verbatim.

**Shortcuts.** `MenuItem.shortcut`, `Button.shortcut`, `MenuButton.shortcut`
and the invisible [`Shortcut`](#shortcut) element take a key combination:
modifiers `Ctrl`/`Control`, `Shift`, `Alt`, `Super`/`Win`/`Cmd`, joined by
`+` to one key: `A`-`Z`, `0`-`9`, `F1`-`F24`, `Enter`, `Esc`, `Tab`,
`Space`, `Backspace`, `Del`, `Ins`, `Home`, `End`, `PgUp`, `PgDn`,
`Up`/`Down`/`Left`/`Right`, `Plus`/`Minus` or a punctuation key such as
`-`, `=`, `,`, `.`, `/`, `;`, `[`, `]`, or a numeric-keypad key: `Num0`-`Num9`,
`NumPlus`, `NumMinus`, `NumMul`, `NumDiv`, `NumDot`, `NumEnter`. Case does
not matter (`"ctrl+shift+n"`). List alternatives with commas: `"5, Num5"`,
`"Ctrl+Y, Ctrl+Shift+Z"` (`"Ctrl+,"` is the comma key itself). An invalid
combination binds nothing. A shortcut fires while its window (or a window docked into it)
has keyboard focus, like a Windows accelerator, or, with `scope`/
`shortcut_scope` `"app"`, while any window of the same app has focus (never
another app's window on a shared `wish desktop`). A `MenuItem`'s fires while
its menu is closed, and not when it or its `Menu` is disabled. Combinations
with `Ctrl`/`Alt`/`Super`, and function keys, also fire while a text field is
being edited, except the editing keys the field uses itself (`Ctrl+A`/`C`/
`V`/`X`/`Z`/`Y`, `Ctrl`+arrows/`Home`/`End`/`Backspace`/`Del`/`Ins`); bare
keys and `Shift`+key never do. A `Button`'s
shortcut is shown in its tooltip, Windows-style: `"Save (Ctrl+S)"`. As in a
Windows dialog, a button bound to `Enter` (or `Space`) is the default button:
it fires unless `Enter` has just pressed the control the keyboard has focused.
Keys are matched by key, not by the character it types, so a
shifted symbol such as `+` is `Shift+=` on a US layout; prefer the keypad
names or a letter key where layouts differ.

Limitations: `Alt+letter` access keys are ignored while a text field is
being edited (ImGui treats them as typed characters; press `Esc` or `Tab`
first). When two controls share an access key or shortcut, the first one
wins. In the browser renderer, chords the browser reserves (`Ctrl+W`,
`Ctrl+T`, ...) never reach wish.

### Drag and drop

Any element becomes a **drag source** by setting a non-empty `drag_type`
(plus, usually, `drag_payload`); any element becomes a **drop target** by
setting a non-empty `drop_type`. A drop is accepted only when one of the
comma-separated tags in a target's `drop_type` exactly matches the dragged
element's `drag_type` — there is no wildcard matching. On a successful drop (release while
hovering a matching target), the target's own widget id fires a `"dropped"`
event with payload `{"type": <the matched type tag>, "payload": <the
source's drag_payload, verbatim>}`.

Both fields are generic and domain-agnostic (wish itself attaches no
meaning to the tag or payload strings — an application defines its own
type-tag/payload convention, e.g. `"<asset class>|<path>"`) and are
implemented once, generically, via `handle_drag_drop()`
(`src/imgui/imgui_renderer.cpp`) rather than per element class, so they work
on any element without extra wiring.

**Only meaningful on a leaf element** whose render function draws exactly
one top-level ImGui item (`Button`, `Image`, `Label`, `Checkbox`, ...) —
`BeginDragDropSource`/`BeginDragDropTarget` attach to "whatever item was
drawn last," so setting these fields on a container/layout element attaches
to its last-rendered child instead of the container itself. This mirrors
the same "leaf widgets only" caveat `src/automation/DESIGN.md` documents for
hit-test rects. `imgui_renderer::render_node()` calls `handle_drag_drop()`
for every element after its own dispatch; `render_table()` additionally
calls it directly for each `TableRow` right after that row's hit-test
`Selectable()`, since `TableRow` children never go through `render_node()`
themselves (only their cells do) — see `TableRow`'s own field table above.

## 2. Windows and layouts

### `Window`

Every top-level UI is rooted in a `Window` — it's the only element that
gets its own OS/browser-canvas frame; every other element must live inside
one (directly or via nested layouts).

**Description:** "A top-level window container."

| Field | Type | Default | Description |
|---|---|---|---|
| `title` | `string` | `""` | Window title bar text. |
| `width` | `int32` | `0` | Window width in pixels (0–16384). The initial size, unless `imgui.ini` remembers one the user picked; changing `width`/`height` later resizes the window. A `NoResize` window (without `AlwaysAutoResize`) always takes this size. |
| `height` | `int32` | `0` | Window height in pixels (0–16384). See `width`. |
| `pos_x` | `int32` | `-1` | Horizontal position in pixels. `-1` (with `pos_y`) leaves the window unpositioned: a modal centers on the viewport, a normal dockable window docks into the ambient dockspace (the server's fullscreen host window, or a `DockSpaceViewport`'s), and either falls back to ImGui's own placement when neither applies. A user drag is remembered by `imgui.ini` regardless. |
| `pos_y` | `int32` | `-1` | Vertical position in pixels. See `pos_x` for the `-1` (unpositioned) behavior. |
| `closable` | `bool` | `false` | Show a close button (X) on the title bar; clicking it emits `closed`. |
| `dock_target` | `string` | `""` | The `id` of a `DockSpaceViewport` (e.g. one built with `dock::viewport()`). On first use, an unpositioned window docks into that dockspace's **central node** — the node an empty `DockArea` on the far side of a `DockLayout` split reserves — instead of the ambient dockspace. For windows an app creates at runtime, e.g. one per opened document. Ignored when that viewport is not rendered. See [docs/dock-layout.md](dock-layout.md). |
| `focus_request` | `int32` | `0` | Change the value (e.g. increment it) to bring the window to the front and focus it; a docked window's tab becomes the selected one. |
| `flags` | `int32` (flags) | `0` | Bitmask, combine names with `\|`: `NoTitleBar`, `NoResize`, `NoMove`, `NoScrollbar`, `NoScrollWithMouse`, `NoCollapse`, `AlwaysAutoResize`, `NoBackground`, `NoSavedSettings`, `NoMouseInputs`, `MenuBar`, `HorizontalScrollbar`, `NoFocusOnAppearing`, `NoBringToFrontOnFocus`, `AlwaysVerticalScrollbar`, `AlwaysHorizontalScrollbar`, `NoNavInputs`, `NoNavFocus`, `UnsavedDocument`, `NoDocking`, and composites `NoNav`, `NoDecoration`, `NoInputs`. |

**Events:**
- `closed` — fired when the user clicks the close button (requires
  `closable: true`); no payload. The client is expected to tear down the
  window's objects (or hide it) in response.
- `focused` — fired when the window, or one of its child windows (e.g. a
  `TextEditor`), gains keyboard focus — including when its dock tab is
  clicked. No payload. Lets an app track which of several document windows
  is the current one.

### `Layout`, `VerticalLayout`, `HorizontalLayout`

Layouts are ordinary nodes in the object tree, not a separate concept —
nest them freely to build rows, columns, and grids.

`Layout` is a common base (not instantiated directly) that adds:

| Field | Type | Default | Description |
|---|---|---|---|
| `spacing` | `float` | `0.0` | Space between child elements in pixels (0–256). |
| `card` | `bool` | `false` | Draws the children on a rounded, filled, bordered panel (like the grouped rows of macOS System Settings), inset by `padding`. Colors follow the theme. |
| `padding` | `float` | `12.0` | Inner margin of a `card`, in pixels; included in the layout's measured size. Ignored unless `card` is set. |
| `rounding` | `float` | `10.0` | Corner radius of a `card`, in pixels. Ignored unless `card` is set. |
| `width` | `float` | `0.0` | Column width hint used when this element is a direct child of a `HorizontalLayout`: `0` sizes to content; a positive value reserves that many fixed pixels; a negative value makes it a stretch column, sharing whatever width remains after fixed columns and spacing, weighted by its magnitude relative to other stretch columns (mirrors ImGui's `ImGuiTableColumnFlags_WidthStretch` weight convention). Ignored outside a `HorizontalLayout`. |
| `height` | `float` | `0.0` | Row height hint used when this element is a direct child of a `VerticalLayout` — the same convention as `width`, on the height axis. An auto (`0`) row's previous frame's measured height is reserved for this frame's stretch-row sizing, so a fixed header/footer plus one stretch-filling body works regardless of child order. Ignored outside a `VerticalLayout`. |

- **`VerticalLayout`** — stacks children top-to-bottom. Adds:

  | Field | Type | Default | Description |
  |---|---|---|---|
  | `scroll` | `bool` | `false` | When `true`, children render inside a vertically-scrolling child region sized to the space this layout was given (a stretch/fixed `height`, else the available height), so overflowing content scrolls here instead of clipping or ratcheting the enclosing window. Give it `height: -1` (or a fixed height) so its parent hands it a bounded box; its own children should be auto/fixed height, not stretch. |
- **`HorizontalLayout`** — places children left-to-right. Adds:

  | Field | Type | Default | Description |
  |---|---|---|---|
  | `align` | `string` | `"left"` | `"left"` (default) or `"right"`. Right alignment flushes children to the content edge; every child needs an explicit `width` for this to work. `Spring` (below) is the more flexible alternative — it also handles centering and space-between. |

Neither layout emits events.

### `WrapLayout`

Arranges children left to right and wraps them onto new lines to fit the
available width -- a file browser's tile view. A child's cell width is its
`width` field when positive, else its last rendered width. A
`VerticalLayout` child is a **tile**: its own children stack in a plain
group (no nested layout pass), so give it a `width`; the next cell starts a
full cell width further even when a tile draws narrower. Inside another
layout, give the `WrapLayout` itself `width: -1` so it gets the full width.

| Field | Type | Default | Description |
|---|---|---|---|
| `spacing` | `float` | `-1` | Gap between cells on a line, in pixels; negative uses the theme's item spacing. |

No events.

### `Spring`

An expandable, invisible space that shares whatever room is left over in a
`HorizontalLayout`'s or `VerticalLayout`'s stretch pool — the same pool
`Layout.width`/`Layout.height`'s negative-value convention draws from — with
sibling stretch children and other `Spring`s, weighted by its `weight`
field. Placed among a layout's children, it gives CSS-flexbox-style control
over alignment without needing every child to have an explicit width:

| Field | Type | Default | Description |
|---|---|---|---|
| `weight` | `float` | `1.0` | Share of the layout's leftover space this `Spring` claims, relative to sibling `Spring`s/stretch children. `0` claims no share at all -- the `Spring` collapses, flushing its neighbor to that edge (CSS `flex-grow`'s convention). Negative values clamp to `0`. |

Does not emit events. Ignored (renders as zero-size) outside a
`HorizontalLayout`/`VerticalLayout`.

```json
{
  "type": "HorizontalLayout",
  "children": {
    "s1": { "type": "Spring" },
    "btn": { "type": "Button", "label": "Centered", "width": 100 },
    "s2": { "type": "Spring" }
  }
}
```

Two `Spring`s around one child centers it; a `Spring` between two children
pushes them to opposite edges ("space-between"); unequal `weight` values
bias the split (e.g. `weight: 1` and `weight: 2` splits leftover space 1:2).

### `Splitter`

Arranges its children as resizable panes separated by user-draggable bars
([dear imgui issue #319](https://github.com/ocornut/imgui/issues/319)'s
technique, built on the public `InvisibleButton` API — no `imgui_internal.h`
dependency). All panes but the last get an explicit pixel size, stored in
that child's own `width` field (`orientation: "vertical"`) or `height`
field (`orientation: "horizontal"`) — the same field `HorizontalLayout`/
`VerticalLayout` already read as a column/row-size hint on any child, so a
pane's current size is readable/settable the same way as any other layout
child's. A pane left unset (`0`, the default) splits the remaining space
evenly with its unset siblings on first render. The **last** pane is never
stored — it always fills whatever space remains after the others and the
bars' thickness, so leave it unset for the common "fixed sidebar + filling
content" case. For 3+ panes, nest a `Splitter` inside another `Splitter`'s
last pane, exactly like #319's own 3-pane demo calls `Splitter()` twice.

| Field | Type | Default | Description |
|---|---|---|---|
| `orientation` | `string` | `"vertical"` | `"vertical"` draws a vertical drag bar and arranges panes side by side (sizes go in each pane's `width`). `"horizontal"` draws a horizontal drag bar and stacks panes top to bottom (sizes go in each pane's `height`). |
| `thickness` | `float` | `4.0` | Pixel thickness of each draggable bar (1–64). |
| `min_pane_size` | `float` | `20.0` | Minimum pixel size any pane can be dragged down to. |

**Events:** `resized` — fired when a drag bar is released; payload
`{pane_index: int, size1: float, size2: float}` where `size1`/`size2` are
the post-drag sizes of the pane before and after that bar.

```json
{
  "type": "Splitter", "thickness": 6,
  "children": {
    "sidebar": { "type": "TreeNode", "label": "Files", "width": 220 },
    "content": { "type": "Label", "text": "Select a file" }
  }
}
```

### Docking

`DockSpaceViewport` (full-viewport dockspace host — nested `Window` children
become independently dockable), `DockSpace` (an inline dockspace inside an
existing window), and `DockLayout` / `DockSplit` / `DockArea` (a declarative
default arrangement seeded once, then owned by `imgui.ini`) are covered in
§4's docking section below; they're listed here only as a pointer since
they're conceptually part of the window/layout system.

## 3. The JSON/YAML template schema

A template is a tree of `{ "type": ..., ...fields, "children": {...} }`
objects, parsed by `import_json`/`import_yaml` (server-side) or the
client-side descriptor parser used by `register_template_from_json`/
`_yaml`. Example:

```json
{
  "type": "Window",
  "title": "Confirm",
  "width": 300,
  "height": 120,
  "closable": true,
  "children": {
    "msg":    { "type": "Label",  "text": "Delete file?" },
    "row": {
      "type": "HorizontalLayout",
      "spacing": 8,
      "children": {
        "ok":     { "type": "Button", "label": "OK" },
        "cancel": { "type": "Button", "label": "Cancel" }
      }
    }
  }
}
```

Rules:

- `type` — required. The registered class name (`"Window"`, `"Button"`,
  `"Plot"`, `"PlotLine"`, ...) — see the catalog in §4.
- Every other top-level key besides `type`/`children` is a field on that
  class (see the field tables below). An unknown field name is silently
  ignored by the importer, so a typo does not raise an error — double-check
  spelling against the tables here.
- `children` — a JSON object maps a **name** (string key) to a child
  descriptor, giving that child a dot-path name (`"row.ok"` above). A JSON
  array instead gives children **numeric** indices (no name, not addressable
  by dot-path — used rarely, e.g. dynamically generated table rows).
- Nesting is unbounded — layouts, tabs, trees, tables, and plots all accept
  `children` the same way.
- The root node's own `type` is usually `"Window"`, but a template's root
  can be any element — useful when instantiating a fragment into an existing
  window rather than a whole new one.
- Registering: `client.register_template_from_json(name, jsonText)` (or
  `_from_yaml`) stores the template on the server; `instantiate_template(name,
  prefix)` creates a fresh, independent object tree from it, rooted at dot-path
  `prefix`. Building object-by-object in code (`client.instantiate(ns, type)`
  + `.set({...})`) is the equivalent lower-level API and produces the same
  tree shape.

## 4. UI element catalog

Fields below omit the common `Element` fields listed in §1
(`visible`/`children`/`order`/`font_path`/`font_size`) — they apply to every
element in this catalog too.

### Basic controls

#### `Button`
A clickable button.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Button caption text; `"&Save"` marks an [access key](#keyboard-navigation-access-keys-and-shortcuts). |
| `icon` | `string` | `""` | Image drawn left of the label, at text height and tinted to the text color (e.g. `"res/icons/settings.png"`, one of the built-in icons listed in [resources/README.md](../resources/README.md)). With an empty `label` the button is a square icon-only button — give it a `tooltip`. Sandboxed like `Image.src`. |
| `icon_color` | `string` | `""` | Optional `"#RRGGBBAA"`/`"#RRGGBB"` tint for `icon`; empty uses the theme's text color. |
| `shortcut` | `string` | `""` | [Keyboard shortcut](#keyboard-navigation-access-keys-and-shortcuts) that clicks the button, e.g. `"Ctrl+S"`, `"F5"`; shown in the tooltip as `"<tooltip or label> (Ctrl+S)"`. |
| `shortcut_scope` | `string` | `"window"` | `"app"` makes `shortcut` work from any window of the same app, not just the button's own. |
| `checked` | `bool` | `false` | Draws the button in its pressed (active) color: a toggle button, e.g. the selected tool of a toolbar group. Display only; the owner sets it from `clicked`. |
| `enabled` | `bool` | `true` | When `false` the button is grayed out, cannot be clicked and its `shortcut` is ignored. |

**Events:** `clicked` — button pressed (by mouse, `Space`/`Enter`, access key or shortcut); no payload.

#### `Label`
Read-only static text; no events.

| Field | Type | Default | Description |
|---|---|---|---|
| `text` | `string` | `""` | Displayed text content. |
| `text_color` | `string` | `""` | Optional `"#RRGGBBAA"`/`"#RRGGBB"` text color override; empty uses the current theme's text color. |
| `text_color_light` | `string` | `""` | Overrides `text_color` while the session's active theme is light-based; re-evaluated every frame, so it follows a theme change made after this Label was created. Ignored when empty. |
| `text_color_dark` | `string` | `""` | Same as `text_color_light`, used instead while the active theme is dark-based. Ignored when empty. |
| `wrap` | `bool` | `false` | When true, wraps text to the available width instead of overflowing/clipping on one line. |

#### `Checkbox`
A toggleable checkbox with a label.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Checkbox caption text. |
| `value` | `bool` | `false` | Current checked state. |
| `style` | `string` | `""` | `"switch"`: drawn as a sliding on/off switch (macOS style, accent color when on) instead of a check box. Same value and events. |

**Events:** `changed` — `{ value: bool }`.

#### `SliderFloat` / `SliderInt`
A draggable slider bound to a float or int value.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Slider label text. |
| `value` | `float`/`int32` | `0.0` / `0` | Current value, clamped to `[min, max]`. |
| `min` | `float`/`int32` | `0.0` / `0` | Minimum selectable value. |
| `max` | `float`/`int32` | `1.0` / `100` | Maximum selectable value. |
| `format` | `string` | `"%.2f"` | (`SliderFloat` only) printf format for the displayed value. |
| `width` | `float` | `0.0` | Width in pixels; `0` = ImGui default, `-1` = fill remaining width. |

**Events:** `changed` — `{ value: float|int32 }`.

#### `InputText`
A single-line text field.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Input field label. |
| `value` | `string` | `""` | Current text value. |
| `hint` | `string` | `""` | Placeholder shown when empty. |
| `focus_request` | `int32` | `0` | Change the value (e.g. increment it) to move keyboard focus into the field, e.g. for a Rename command. |
| `max_length` | `int32` | `256` | Max characters (1–65536). |
| `width` | `float` | `0.0` | Width in pixels; `0` = ImGui default, `-1` = fill remaining width. |
| `flags` | `int32` (flags) | `0` | ImGuiInputTextFlags bitmask; e.g. `"EnterReturnsTrue"` (`64`) makes `changed` fire only on Enter instead of every keystroke. |
| `multiline` | `bool` | `false` | When true, renders as a resizable multi-line box (`ImGui::InputTextMultiline`) instead of a single-line field. `hint` is ignored in this mode. |
| `height` | `float` | `0.0` | Box height in pixels when `multiline` is true; `0` uses ImGui's default (a few lines). |

**Events:** `changed` — `{ value: string }`, fired on edit (or only on
Enter if `flags` includes `EnterReturnsTrue`).

#### `ColorEdit`
A color swatch that opens a picker popup when clicked.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Caption to the left of the swatch. |
| `value` | `float[3\|4]` | `[1,1,1,1]` | Current color as `[r,g,b]` or `[r,g,b,a]` components in `[0,1]`. The component count (3 or 4) selects `ColorEdit3` vs. `ColorEdit4`. |
| `flags` | `int32` (flags) | `0` | ImGuiColorEditFlags bitmask (e.g. `NoAlpha=2`, `NoInputs=32`, `PickerHueWheel=16777216`). |
| `width` | `float` | `0.0` | Width in pixels; `0` = ImGui default, `-1` = fill remaining width. With `NoInputs` (32) in `flags` and a non-zero width, the control is a swatch that wide (no numeric inputs) opening the picker on click -- a property inspector's color field. |

**Events:** `changed` — `{ value: float[] }` (same component count as the
current `value`).

#### `InputInt` / `InputFloat`
A numeric field with +/- step buttons.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Caption to the left of the box. |
| `value` | `int32`/`float` | `0` | Current value. |
| `step` | `int32`/`float` | `1` / `0.0` | Amount added/subtracted per +/- click. `InputFloat`: `0` hides the buttons. |
| `step_fast` | `int32`/`float` | `100` / `0.0` | Step amount while Ctrl is held. `InputFloat`: `0` falls back to `step`. |
| `format` | `string` | `"%.3f"` | (`InputFloat` only) printf display format. |
| `width` | `float` | `0.0` | Width in pixels; `0` = ImGui default, `-1` = fill remaining width. |
| `flags` | `int32` (flags) | `0` | (`InputInt` only) ImGuiInputTextFlags bitmask: `EnterReturnsTrue=64` (fire `changed` only on Enter/deactivation, not every keystroke -- useful when `changed` triggers an expensive owner-side reaction), `ReadOnly=512`, `AutoSelectAll=4096`. |

**Events:** `changed` — `{ value: int32|float }`.

#### `DragInt` / `DragFloat`
Click-and-drag to change; double-click to type a value directly.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Caption to the left of the widget. |
| `value` | `int32`/`float` | `0` | Current value. |
| `speed` | `float` | `1.0` | Change per pixel dragged. |
| `min` | `int32`/`float` | `0` | Lower clamp; when `min == max`, unclamped. |
| `max` | `int32`/`float` | `0` | Upper clamp; when `min == max`, unclamped. |
| `format` | `string` | `"%.3f"` | (`DragFloat` only) printf display format. |

**Events:** `changed` — `{ value: int32|float }`.

`DragFloat` also takes `width` (`0` = ImGui default, `-1` = fill).

#### `DragFloatN`
A 2-4 component float vector editor: one drag field per component, each
behind a colored axis tag (X red, Y green, Z blue, W gray), as in Godot and
Unity property inspectors.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Optional caption right of the fields. |
| `value` | `float[2..4]` | `[0,0]` | Current components; the count decides how many fields are shown. |
| `speed` | `float` | `0.1` | Change per pixel dragged. |
| `min` / `max` | `float` | `0` | Clamp; `min == max` is unclamped. |
| `format` | `string` | `"%.2f"` | printf display format of every component. |
| `axis_labels` | `string` | `"X\nY\nZ\nW"` | Newline-separated tag per component; an empty line draws none. |
| `width` | `float` | `0.0` | Total width; `-1` fills the available width. |
| `live` | `bool` | `false` | `true`: `changed` on every edit while dragging. `false`: once per committed edit (release, Enter, focus loss) -- one undo step per drag. |

**Events:** `changed` — `{ value: float[] }`.

#### `Combo`
A drop-down selection list.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Caption to the left of the dropdown. |
| `items` | `string` | `""` | Newline-separated option strings, e.g. `"A\nB\nC"`. |
| `value` | `int32` | `0` | Index of the selected item (0-based). |
| `width` | `float` | `0.0` | Width in pixels; `0` = ImGui default, `-1` = fill remaining width. |

**Events:** `changed` — `{ value: int32 (index), text: string }` (`text`
present only when `value` is within bounds of `items`).

#### `RadioButton`
A single radio circle. Build a group by placing several with the same
semantic purpose; the **server** (not the widget itself) is responsible for
maintaining mutual exclusivity — set `active: false` on the others in
response to `clicked`.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Caption beside the circle. |
| `active` | `bool` | `false` | Selected (filled) state. |

**Events:** `clicked` — no payload; the renderer does **not** update
`active` itself.

#### `Selectable`
A highlight-on-hover row, useful for building list boxes or custom menus.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Text shown inside the area. |
| `selected` | `bool` | `false` | Highlighted/selected state. |
| `width` | `float` | `0.0` | Width in pixels; `0` fills available width. |
| `height` | `float` | `0.0` | Height in pixels; `0` uses the default line height. |
| `rounding` | `float` | `0.0` | Corner radius of the selection/hover highlight; `0` draws ImGui's square highlight. When positive, `children` are laid out side by side, vertically centered and inset from the edge (a list row, e.g. an `Image` badge and a `Label`); use leaf children. |

**Events:** `changed` — `{ selected: bool }`.

If given `children`, they render as overlay content on top of the
Selectable's own clickable area instead of `label` — e.g. an `Image` plus a
caption `Label`, so clicking anywhere in the tile (not just the caption
text) fires `changed`. Give a childful `Selectable` an explicit nonzero
`width`/`height` covering the children's combined size: `0` falls back to
plain fill-width/single-line sizing, which won't cover taller content.

```json
{
  "type": "Selectable", "width": 84, "height": 108,
  "children": {
    "thumb": { "type": "Image", "src": "cat.png", "width": 84, "height": 84 },
    "caption": { "type": "Label", "text": "cat.png" }
  }
}
```

#### `ProgressBar`
Non-interactive horizontal progress indicator; no events.

| Field | Type | Default | Description |
|---|---|---|---|
| `value` | `float` | `0.0` | Fill fraction, `0.0`–`1.0`. |
| `label` | `string` | `""` | Optional text drawn on top of the bar. |
| `width` | `float` | `-1.0` | Bar width; `-1` fills available width. |
| `height` | `float` | `0.0` | Bar height; `0` uses default height. |

#### `Image`
Displays an image previously uploaded via the file service; no events.

| Field | Type | Default | Description |
|---|---|---|---|
| `src` | `string` | `""` (required) | Resource file name in the session sandbox folder. |
| `width` | `int32` | `0` | Display width; `0` uses the image's natural width (0–16384). |
| `height` | `int32` | `0` | Display height; `0` uses the image's natural height (0–16384). |
| `tint` | `string` | `""` | Optional `"#RRGGBBAA"`/`"#RRGGBB"` hex color multiplied over the whole image; empty draws it unmodified. |
| `tint_light` | `string` | `""` | Overrides `tint` while the session's active theme is light-based; re-evaluated every frame. Ignored when empty. |
| `tint_dark` | `string` | `""` | Same as `tint_light`, used instead while the active theme is dark-based. Ignored when empty. |
| `badge` | `string` | `""` | Optional `"#RRGGBB"` color: draws a rounded square of that color (`width` x `height`) with the image inset on it, like the category icons of macOS System Settings. Combine with a white `tint`. |

#### `Separator` / `SeparatorText`
Visual dividers; no events.

`Separator` has no fields (a plain horizontal rule). `SeparatorText` adds:

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Text shown inline with the rule. |

### Menus

#### `MenuBar`
Container for `Menu` children. Must be a direct child of a `Window`. No
fields, no events. A trailing `Label` child (e.g. a clock) is right-aligned
instead of flowing left-to-right.

#### `Menu`
A drop-down menu; children may be `MenuItem`, nested `Menu` (submenu), or
`Separator`. No events.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Text shown in the parent bar/menu; `"&File"` makes `Alt+F` open it from the bar (`F` inside an open menu). |
| `enabled` | `bool` | `true` | When `false`, grayed out and cannot open. |

#### `MenuItem`
A selectable leaf inside a `Menu`.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Item text; `"&New"` makes `N` activate it while its menu is open. |
| `shortcut` | `string` | `""` | [Keyboard shortcut](#keyboard-navigation-access-keys-and-shortcuts), shown on the right and active while the menu is closed: pressing it emits `clicked` (while the window owning the `MenuBar`/`MenuButton` has focus). Not fired when the item or its `Menu` is disabled. |
| `shortcut_scope` | `string` | `"window"` | `"app"`: `shortcut` fires while any window of the same app has focus (an editor's main menu whose Ctrl+Z must work from every docked panel), not only the window owning the `MenuBar`/`MenuButton`. |
| `checked` | `bool` | `false` | Shows a check mark. Purely display -- the renderer never modifies it; the form sets it explicitly (e.g. a radio-style submenu recomputing it from server state). |
| `enabled` | `bool` | `true` | When `false`, grayed out and cannot be clicked. |
| `copy_text` | `string` | `""` | When non-empty, clicking the item also copies this text to the OS clipboard (`ImGui::SetClipboardText`, on the render thread) -- a "Copy ..." action with no client round trip. |
| `icon` | `string` | `""` | Image drawn in the popup's icon column, left of the label, at text height and tinted to the text color (e.g. `"res/icons/copy.png"`). Labels of all items in a popup stay aligned whether or not each has an icon. Ignored for an item placed directly in a `MenuBar`. Sandboxed like `Image.src`. |

**Events:** `clicked` — `{ checked: bool }` (the field's current value,
unchanged by the click).

#### `MenuButton`
An ordinary button that opens a popup containing its own children
(`MenuItem`, `Menu`, or `Separator`) when clicked, rendered exactly as they
would be inside a `MenuBar`. Unlike `MenuBar`/`Menu`, it needs no
surrounding menu context of its own — it opens that context itself on
click — so it can appear anywhere an ordinary `Button` can (e.g. a
toolbar), not just inside a `Window`'s menu-bar strip or an already-open
`Menu`. No events of its own; its `MenuItem` children fire `clicked` the
same as they would inside a `Menu`.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Button caption text (`&` access key as in `Button`). |
| `shortcut` | `string` | `""` | Keyboard shortcut that opens the popup, as in `Button.shortcut` (also `shortcut_scope`). |
| `icon` | `string` | `""` | Same as `Button.icon`; an empty `label` gives a square icon-only button (e.g. a table row's `res/icons/more.png` actions menu). |

#### `MenuBarExtension`
Extends the server's own chrome menu bar with app-supplied content —
register as a top-level object (not nested under a `Window`); children are
`Menu`/trailing `Label`, same shape as `MenuBar`. Removed automatically on
session disconnect. No fields, no events.

#### `DesktopShell`
Turns the server's host window into a desktop (used by `wish desktop`, see
[cli.md](cli.md#wish-desktop)): wallpaper, desktop icons, and a bottom
taskbar with a Start menu (search, pin, power menu), pinned apps, open
windows, a tray (connected apps, light/dark toggle, clock with a calendar)
and a show-desktop strip. Register as a top-level object; children are the
Start menu tree: `DesktopApp` entries, `DesktopMenu` folders and
`Separator`s (more `DesktopApp`s registered as top-level objects of the same
session count too, as unlisted entries). While one is registered, un-positioned windows open floating
and cascaded instead of docked, a `DockSpaceViewport` becomes a floating app
frame, an app's main window (its frame, or a top-level `Window` of an app
without one) gets Windows-style minimize / maximize / close buttons and a
border, and Ctrl+Tab (or Ctrl+\`) switches windows. Removed automatically on
session disconnect.

| Field | Type | Default | Description |
|---|---|---|---|
| `wallpaper` | `string` | `""` | Background image, relative to the session's resource folder, drawn to cover the screen. Empty draws a built-in gradient. Sandboxed like `Image.src`. |
| `wallpaper_fit` | `string` | `"cover"` | How the wallpaper fills the screen: `"cover"` (fill, cropping), `"contain"` (whole image, centered), `"stretch"`, `"center"` (actual size) or `"tile"`. |
| `background` | `string` | `""` | Color (`"#RRGGBB"` / `"#RRGGBBAA"`) drawn instead of the built-in gradient, and around a wallpaper that doesn't cover the screen. Empty uses the gradient. |
| `user` | `string` | `""` | User name shown at the bottom of the Start menu. |
| `show_icons` | `bool` | `true` | Draws the apps whose `on_desktop` is true as icons on the wallpaper. |
| `clients` | `int` | `0` | Number of connected apps, shown in the tray. |
| `config_error` | `string` | `""` | Shown in red at the top of the Start menu (e.g. a configuration error). |
| `shutdown` | `bool` | `false` | Set to `true` to make the server hosting the shell shut down, once its operator confirms. Reset to `false` when seen. |
| `time_format` / `date_format` | `string` | `"%H:%M"` / `"%d/%m/%Y"` | `strftime()` formats of the tray clock's two lines. |

**Events:** `activate` — `{ id }` (a Start menu or power entry, the pinned
button of an entry that isn't running, a desktop icon double-click);
`pin` — `{ id, pinned }`; `desktop_icon` — `{ id, on_desktop }`; `theme` —
`{ preset }` (`"dark"` / `"light"`). The shell never changes
`pinned`/`on_desktop` itself: the owner sets the field in response.

#### `DesktopMenu`
A folder of a `DesktopShell`'s Start menu, drawn as a collapsible row.
Children are `DesktopApp`, nested `DesktopMenu` and `Separator` elements.

| Field | Type | Default | Description |
|---|---|---|---|
| `id` | `string` | `""` | Unique id; keeps the folder's expanded state across rebuilds. |
| `label` | `string` | `""` | Folder name. |
| `icon` | `string` | `""` | Icon image, tinted. |
| `tooltip` | `string` | `""` | Tooltip text. |
| `role` | `string` | `""` | `"power"`: its entries fill the Start menu's power button instead (hidden when there is none). |

#### `DesktopApp`
One Start menu entry of a `DesktopShell`: an app to start, or an action.

| Field | Type | Default | Description |
|---|---|---|---|
| `id` | `string` | `""` | Unique entry id, sent back in the shell's events. |
| `app` | `string` | `""` | The `"app"` its clients connect as (e.g. `"bdg/desktop/nano"`); ties their windows to the entry through `sessions`. Empty for an action. |
| `label` | `string` | `""` | Name shown in the Start menu, on the taskbar and under the desktop icon. |
| `tooltip` | `string` | `""` | Tooltip; also matched by the Start menu search. |
| `icon` | `string` | `""` | Icon image (e.g. `"res/icons/edit.png"`), tinted; empty uses a generic app icon. |
| `pinned` | `bool` | `false` | Shown on the taskbar while not running. |
| `on_desktop` | `bool` | `false` | Shown as a desktop icon. |
| `listed` | `bool` | `true` | Shown in the Start menu and usable as a pinned button or desktop icon. `false` for an app the owner can't start itself (e.g. a client-ABI app that connected on its own): it appears only on the taskbar, while running. |
| `sessions` | `int[]` | `[]` | Object groups of its running instances (a bridge's downstream session ids); maps windows to the app for their taskbar icon and the running indicator. |

No events of its own.

#### `ContextMenu`
A right-click popup. It draws nothing itself — it opens when the *previous
sibling* in the same parent is right-clicked, via
`ImGui::BeginPopupContextItem()` attaching to that sibling's last-drawn
ImGui item, the same way `MenuButton` attaches its popup to its own trigger
`Button`. Works after any normal widget reached through the generic child
dispatch (`Button`, `Checkbox`, ...). As a child of `TableRow` it is a
special case instead: `Table`'s renderer excludes it from column layout and
opens it on a right-click anywhere on that row (see `TableRow` below), since
a cell's `Label` content has no stable item id of its own to attach to.
Children should be `MenuItem`, `Menu` (submenu), or `Separator` elements,
rendered inside the popup exactly as they would inside a `MenuBar`. Its
`MenuItem` children fire `clicked` the same as they would inside a `Menu`.

| Field | Type | Default | Description |
|---|---|---|---|
| `lazy` | `bool` | `false` | The application fills the menu when it is asked for, instead of building every item in advance (a long list whose rows all have a menu). |

**Event:** `opening` (`lazy` only, no payload): the user asked for the menu.
Set its `children` in response; the menu opens on the next frame it has any.
Without an answer within two seconds, or after another click, it does not
open. Items may stay from the last time, in which case the menu opens at once
and the answer replaces them.

#### `Shortcut`
An invisible keyboard binding, for keys with no visible control (e.g. `F1`
for help, `F5` to refresh). Draws nothing and takes no layout space; place it
anywhere in the window it belongs to.

| Field | Type | Default | Description |
|---|---|---|---|
| `keys` | `string` | `""` | [Key combination](#keyboard-navigation-access-keys-and-shortcuts), e.g. `"F5"`, `"Ctrl+Shift+N"`. |
| `enabled` | `bool` | `true` | When `false`, the binding is ignored. |
| `scope` | `string` | `"window"` | `"window"`: fires while its window has keyboard focus. `"app"`: fires while any window of the same app (session) has focus -- for a tool made of several docked panels. |

**Events:** `pressed` — no payload.

### Tabs

#### `TabBar`
Container for `TabItem` children.

| Field | Type | Default | Description |
|---|---|---|---|
| `id` | `string` | `"##tabbar"` | ImGui identifier, unique within its window. |

No events.

#### `TabItem`
One page inside a `TabBar`.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Tab button text. |
| `closable` | `bool` | `false` | Show a close (×) button on the tab. |
| `scroll` | `bool` | `false` | Put the tab's content in its own scroll region filling the space below the tab row, so overflow scrolls inside the tab instead of scrolling the enclosing window (which would carry the tab row out of view). The region extends to the bottom of the current window — keep widgets that must stay pinned below the tabs in a different window. |

**Events:**
- `selected` — fired once on the transition to being the active tab; no payload.
- `closed` — fired when the × is clicked (requires `closable: true`); no payload.

### Tree / collapsing sections

#### `TreeNode`
A collapsible node with an expand arrow.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Text next to the arrow. |
| `text_color` | `string` | `""` | `"#RRGGBB[AA]"` color of the icon and label; empty keeps the theme's. The arrow and row buttons are not recolored. |
| `open` | `bool` | `false` | Open/closed state. The initial value is applied once and ImGui manages it afterward; a user toggle is written back to the field, and changing the field later expands/collapses the node (no `toggled` event). |
| `leaf` | `bool` | `false` | When `true`, renders without an arrow and hides children. |
| `selected` | `bool` | `false` | Draws the node highlighted. Application-owned (set it from a `clicked` handler); a node that becomes selected is scrolled into view. |
| `icon` | `string` | `""` | Image drawn between the arrow and the label, at text height and tinted to the text color (e.g. `"res/icons/folder.png"`). Sandboxed like `Image.src`: relative to the session resource directory. |
| `open_on_arrow` | `bool` | `false` | Only the arrow (or a double click) toggles the node, so a click on the label just emits `clicked`; the node also spans the available width. Use it for trees whose nodes are selectable (e.g. a folder tree). |
| `double_click_toggles` | `bool` | `true` | With `open_on_arrow`, whether a double click on the label also toggles the node. Set `false` when a double click means something else (it always emits `activated`), e.g. a scene tree whose double click frames the object. |
| `row_buttons` | `bool` | `false` | When `true`, `Button` children are drawn as compact buttons right-aligned at the end of the node's own row (in child order), not as sub-tree content. They stay visible while the node is collapsed, emit their own `clicked`, and a click on one does not select the node. Use icon-only buttons with a `tooltip` and `checked` for state, e.g. a scene tree's per-layer visibility/lock toggles. |

**Events:**
- `toggled` — `{ open: bool }`, when the user expands or collapses the node.
- `clicked` — `{ ctrl: bool, shift: bool }`, the node was clicked without toggling it (modifiers captured at click time, as for `Table.row_selected`, so the owner can implement multi-selection).
- `activated` — `{ ctrl: bool, shift: bool }`, a double click on the node. At most one of `clicked`/`activated` fires per frame.

`drag_type`/`drag_payload`/`drop_type` and `tooltip` attach to the node's own
row (not to its icon, label or children), and a `ContextMenu` child opens on
a right click of the row instead of rendering as a child -- so a tree can
offer drag-and-drop reparenting and per-node menus.

To fill a large tree lazily, create a node without children and add them in
its `toggled` handler (set `leaf` once a node turns out to have none).

#### `CollapsingHeader`
A bold section header toggling visibility of its children.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Header text. |
| `icon` | `string` | `""` | Image drawn between the arrow and the label, tinted to the text color. Sandboxed like `Image.src`. |
| `menu_button` | `bool` | `false` | With a `ContextMenu` child: a small "more" button at the right end of the header also opens that menu (a property inspector's per-component menu). |
| `open` | `bool` | `true` | Expanded/collapsed state. **Server-authoritative:** forced into ImGui every frame (`ImGuiCond_Always`), unlike `TreeNode.open`. Update this field in the `toggled` handler to keep the header responsive to clicks; leaving it stale pins the header regardless of user input. Rebuilding the header's subtree every frame is safe as long as `open` stays consistent. |

**Events:** `toggled` — `{ open: bool }`.

A `ContextMenu` child opens on a right click of the header and is never
drawn as content.

### Tables

#### `Table`
A multi-column table. Direct children of type `TableColumn` define columns;
other children (typically `TableRow`) provide data rows.

| Field | Type | Default | Description |
|---|---|---|---|
| `id` | `string` | `"##table"` | ImGui string identifier. |
| `columns` | `int32` | `1` | Number of columns (1–64). |
| `flags` | `int32` (flags) | `0` | ImGuiTableFlags bitmask, e.g. `Resizable=1`, `RowBg=64`, `Borders=1920`, `Sortable=8`. |
| `outer_width` | `float` | `0.0` | Outer container width; `0` fills available width. |
| `outer_height` | `float` | `0.0` | Outer container height; `0` = no clipping/scroll region. |
| `inner_width` | `float` | `0.0` | Width allocated to contents; `0` uses outer width. |
| `headers` | `bool` | `false` | Render a header row from `TableColumn` labels. When `flags` also includes `ScrollY`, the header row is pinned to the top of the scroll region instead of scrolling away with the body. |
| `auto_scroll` | `bool` | `true` | When `flags` includes `ScrollY` and this is true, automatically scroll to the newest row whenever the row count grows (e.g. a live log table following its latest entry). Set `false` to leave the scroll position alone as rows are appended. |
| `resize_pushes` | `bool` | `false` | With `Resizable` and `ScrollX` both in `flags`: dragging a column border changes only that column and pushes the following columns sideways (the table scrolls horizontally if they no longer fit), instead of taking the width from a neighbouring column. `WidthStretch` columns still fill the table's spare width until the user first resizes a column, then keep their width like any other. |
| `cell_tooltips` | `bool` | `false` | Hovering a `TableRow` cell that holds a `Label` shows the Label's full text as a tooltip -- for tables whose columns can be narrower than their content. A Label's own non-empty `tooltip` takes precedence. |

**Events:**
- `sorted` — fired when `flags` includes `Sortable` (`8`) and the sort spec
  changes (initial default sort, or a header click); `{ column_id: int32, ascending: bool }`
  (`column_id` echoes the clicked `TableColumn.column_id`). The owner is
  responsible for actually reordering rows.
- `row_selected` — single click on a `TableRow`; `{ index: int32, ctrl: bool,
  shift: bool }` (0-based row index, plus whether Ctrl/Shift were held at
  click time — captured the same frame as the click, since the event is only
  delivered later, by which point `ImGuiIO`'s own key state may have moved
  on). The owner is responsible for turning `ctrl`/`shift` into
  multi-selection: `ctrl` toggles just this row, leaving the rest of the
  selection untouched; `shift` selects the contiguous range between this row
  and whatever the owner considers the current anchor (typically the last
  plain click). Holding Shift while dragging across other rows re-emits
  `row_selected` for each newly hovered row (`shift: true`, deduped so a
  multi-frame hover over the same row only fires once) — the "group
  selection" drag gesture, gated on Shift so a plain click-drag stays free
  for a row's own `drag_type`/`drop_type` drag-and-drop.
- `row_activated` — double-click on a `TableRow`; same payload shape as
  `row_selected`. At most one of `row_selected`/`row_activated` fires per
  frame.

#### `TableColumn`
Defines one column; processed by the parent `Table` during setup, not
rendered independently. No events.

| Field | Type | Default | Description |
|---|---|---|---|
| `label` | `string` | `""` | Header text (shown when `Table.headers` is true). |
| `flags` | `int32` (flags) | `0` | ImGuiTableColumnFlags bitmask. |
| `init_width` | `float` | `0.0` | Initial width in pixels (or stretch weight). |
| `column_id` | `int32` | `0` | Stable ID echoed back in the parent `Table`'s `sorted` event payload — use it to map a sort click to a semantic field independent of column position. |

#### `TableRow`
A data row; each child occupies one column cell, left to right — except a
`ContextMenu` child (if present), which is excluded from column layout and
instead opens as a right-click menu for the whole row (see `ContextMenu`
under "Menus" above).

| Field | Type | Default | Description |
|---|---|---|---|
| `flags` | `int32` (flags) | `0` | ImGuiTableRowFlags bitmask, e.g. `Headers=1`. |
| `min_height` | `float` | `0.0` | Minimum row height; `0` uses default. |
| `selected` | `bool` | `false` | Renders the row highlighted, e.g. to show it is part of the current selection; the owner sets this per row, so multiple rows may be highlighted at once (multi-selection). |

No events of its own — `row_selected`/`row_activated` are emitted on the
**parent `Table`**, not on the row.

Unlike most elements, `TableRow` is rendered inline by `render_table()`
rather than through the generic per-element dispatch — but it still honors
its inherited `visible` field (see `Element` above): setting it `false`
skips the row entirely (no cells, no row-index bump for click events),
letting an owner hide/show already-buffered rows on the fly, e.g. to
implement a retroactive filter without re-adding rows.

Like any element, a `TableRow` may also set `drag_type`/`drag_payload`/
`drop_type` (see "Drag and drop" below) to act as a drag source and/or drop
target — `render_table()` checks these on the row's own hit-test item
directly, since `TableRow` children are rendered inline rather than through
the generic per-element dispatch the "Drag and drop" section otherwise
describes.

### Graph

#### `GraphNode`
Draws one row's local segment of a lane-based DAG graph (e.g. a git commit
graph): its own dot, plus every connector line touching that row, split
into a **top half** (row top → row center) and **bottom half** (row
center → row bottom) — the same top/bottom-split technique
`git log --graph`/gitk/magit use to render straight pass-through lines,
branch-out diagonals, and merge-in diagonals uniformly, meeting at each
row's dot in the middle.

Meant to sit as the leftmost cell of a `Table` row (a direct child of a
`TableRow`, alongside ordinary text-column cells): scrolling and row
selection (`row_selected`/`row_activated`) come from the surrounding
`Table` for free, so `GraphNode` is a pure drawing widget with **no
events of its own** and needs no click/hover handling. Not git-specific —
any lane-assigned DAG can drive it from the same field shape.

Colors are packed `0xRRGGBBAA` `int32` values (unlike `Label.text_color`/
`Image.tint`'s `"#RRGGBBAA"` hex-string convention), since the per-segment
arrays below need a field type usable inside `int32[]` — `bison::field`
has no `string[]` alternative (see `bison_common.hpp`'s `field_base`
variant) — and the single `color` field matches that for internal
consistency within this element.

| Field | Type | Default | Description |
|---|---|---|---|
| `lane` | `int32` | `0` | This row's own commit dot column (0-based). |
| `color` | `int32` | `0` | Packed `0xRRGGBBAA` color for this row's own dot. |
| `is_head` | `bool` | `false` | Draws a ring around the dot marking the current `HEAD`. |
| `is_working` | `bool` | `false` | Draws a hollow dot instead of filled — for a synthetic "uncommitted changes" row. |
| `top_from` / `top_to` / `top_color` | `int32[]` | `[]` | Parallel arrays: one entry per line segment in the row's top half, each segment's starting lane, ending lane (at the row's vertical center), and color. |
| `bottom_from` / `bottom_to` / `bottom_color` | `int32[]` | `[]` | Same shape, for the row's bottom half (starting at the vertical center). |
| `lane_width` | `float` | `16.0` | Pixel spacing between adjacent lanes (4–64). |
| `dot_radius` | `float` | `4.5` | Commit dot radius in pixels (1–16). |
| `row_height` | `float` | `0.0` | Total row height in pixels; `0` uses one text line height with spacing, matching an adjacent text cell's natural row height. |

A segment whose `from`/`to` lane match draws as a straight vertical line;
a lane-changing segment draws as a smooth cubic Bézier curve between the
two lanes. The element auto-sizes its reserved width to whichever lane
(its own dot, or any segment endpoint) sits furthest right, so a
branch-out/merge-in diagonal that fans wider than the row's own dot isn't
clipped. No events.

### Treemap

#### `Treemap`
A squarified treemap: a tree of weighted nodes drawn as nested rectangles
whose areas are proportional to their sizes — disk usage, memory, budgets,
anything where "what takes the space" is the question. Each node's children
tile its rectangle, kept as close to square as possible; a node with
children is drawn as a frame (titled with its label when `headers` is on and
it is large enough), a leaf as a filled tile.

The tree is given as flat parallel arrays rather than child elements, so a
few thousand nodes cost one field update instead of one object each. Node 0
is the root, and every other node must come after its parent:

```json
{ "type": "Treemap",
  "parents": [-1, 0, 0, 1, 1],
  "sizes":   [0, 60, 40, 45, 15],
  "labels":  "disk\nmedia\ndocs\nfilm.mkv\nsong.mp3" }
```

| Field | Type | Default | Description |
|---|---|---|---|
| `parents` | `int32[]` | `[]` | One entry per node: the index of its parent. Node 0's entry is ignored. A node whose parent does not precede it is not drawn, nor is its subtree. |
| `sizes` | `float[]` | `[]` | Parallel: each node's weight. Only the ratio between siblings matters — a parent's own size is not compared with the sum of its children. A node with size `0` is not drawn. |
| `colors` | `int32[]` | `[]` | Parallel: packed `0xRRGGBBAA` fill color of each leaf (same convention as `GraphNode`; alpha is ignored). A missing entry or `0` picks a color from a built-in palette, one per top-level branch. |
| `labels` | `string` | `""` | Newline-separated node names, parallel with `parents`. Drawn inside each rectangle large enough to hold it, and in the hover tooltip. |
| `details` | `string` | `""` | Newline-separated, parallel: extra text for each node's hover tooltip (e.g. a formatted size). |
| `selected` | `int32` | `-1` | Index of the node drawn with a highlight outline. Application-owned: set it from a `clicked` handler. |
| `width` / `height` | `float` | `-1` | Size in pixels; `0` or negative fills the available space. Inside a `Layout`, give a filling axis a negative `width`/`height` there too, as for `TextEditor`. |
| `padding` | `float` | `2.0` | Gap in pixels between a node's edge and its children (0–16). |
| `headers` | `bool` | `true` | Reserve a title strip at the top of every node that has children. |

Hovering a node outlines it and shows a tooltip with its path below the
root (its ancestors' labels joined by `/`) and its `details` line.

**Events** (both name the deepest node under the mouse):
- `clicked` — `{ index: int32 }`.
- `activated` — double click; `{ index: int32 }`. At most one of the two
  fires per frame.

### Docking

#### `DockSpaceViewport`
Full-viewport dockspace host; `Window` children nested under it become
independently dockable panels. Every other child except a `DockLayout`
(the `MenuBar`, a toolbar `HorizontalLayout`, `Shortcut`s) renders as a
**header strip** above the dockspace, which takes the remaining height -- a
fixed toolbar between the menu bar and the docked panels. A child `Window` with no explicit `pos_x`/
`pos_y` docks into this dockspace by default (see `Window.pos_x`); give it a
position or the `NoDocking` flag to keep it floating. Emits `closed` when
`closable` and its close button is clicked.

| Field | Type | Default | Description |
|---|---|---|---|
| `id` | `string` | `"demo_dockspace"` | Identifier for the host window and dockspace. |
| `flags` | `int32` (flags) | `0` | ImGuiDockNodeFlags bitmask. |
| `passthru` | `bool` | `false` | Let the central node pass through mouse/keyboard input. |
| `layout_reset_request` | `int32` | `0` | Change it (e.g. increment) to put the docked windows back in their default arrangement (the `DockLayout` child) on the next frame, re-docking windows that were dragged out. See [dock-layout.md](dock-layout.md#reset-layout). |
| `closable` | `bool` | `false` | When embedded (and as a desktop app frame), show a close button on the title bar; clicking it emits `closed`. `dock::viewport()` sets it: the frame's close button closes the app, its panels have none. |

#### `DockSpace`
An inline dockspace inside an existing window. No events.

| Field | Type | Default | Description |
|---|---|---|---|
| `id` | `string` | `"dockspace"` | String identifier hashed into the ImGui DockSpace ID. |
| `width` | `float` | `0.0` | Width; `0` fills available width. |
| `height` | `float` | `0.0` | Height; `0` fills available height. |
| `flags` | `int32` (flags) | `0` | ImGuiDockNodeFlags bitmask. |

#### `DockLayout`
A **declarative default docking arrangement**. Its single child is a
`DockSplit` / `DockArea` tree naming `Window` paths. The renderer realizes
the tree via ImGui's DockBuilder on first run, after `version` increases, or
when a sibling tool sharing the dockspace has rebuilt it — otherwise it
leaves the arrangement to `imgui.ini` like any user drag (see
[docs/dock-layout.md](dock-layout.md)). Draws nothing, no events. A
**no-op** if the host provides no ambient dockspace and `target` is empty.

`DockLayout` works anywhere a UI tree is carried:
- from a `wish::form` via `form::set_default_dock_layout()` (build the tree
  with the `bdg::wish::dock::` helpers in `src/ui/dock_layout_spec.hpp`);
- from a **client-registered template** — put a `{"type":"DockLayout", …}`
  node in the descriptor;
- as a `DockSpaceViewport` child in a hand-authored tree.

| Field | Type | Default | Description |
|---|---|---|---|
| `target` | `string` | `""` | Dockspace id to seed. Empty ⇒ the ambient host/viewport dockspace; non-empty is hashed like `DockSpace.id`. |
| `version` | `int32` | `1` | Layout revision. Applied once per distinct value; bump it to re-apply the default even after the user has rearranged. |

A window path is the `Window`'s `__path__`: its **form root key**
server-side (`internal_root_key_` and the secondary roots a multi-window
form stamps), or its **descriptor dot-path** in a template
(`demo_win`, `panels.logs`).

#### `DockSplit`
One binary split in a `DockLayout` tree. Exactly two ordered children (each
a `DockSplit` or `DockArea`): the **first child is the pane on the `dir`
side** and takes `ratio` of the space, the second fills the rest. Only
meaningful inside a `DockLayout`.

| Field | Type | Default | Description |
|---|---|---|---|
| `dir` | `string` | `"left"` | `"left"`, `"right"`, `"up"`, or `"down"` — which side the first child occupies. |
| `ratio` | `float` | `0.5` | Fraction (0..1) of the parent given to the first child. |

#### `DockArea`
A leaf of a `DockLayout` tree: one dock node holding one or more tabbed
`Window`s. Only meaningful inside a `DockLayout`.

| Field | Type | Default | Description |
|---|---|---|---|
| `windows` | `string` | `""` | **Newline-separated** list of `Window` paths, in tab order. (A string, not a JSON array — the template descriptor importer drops array-valued fields.) Empty leaves the node empty: on the far side of a split it is the dockspace's central node, which survives empty and is where a `Window` with `dock_target` docks. |
| `focused` | `string` | `""` | Which of `windows` starts as the active tab. Empty ⇒ the first. |

Descriptor example (a client template):

```json
{
  "type": "DockSpaceViewport", "id": "main",
  "children": {
    "explorer": { "type": "Window", "title": "Explorer" },
    "editor":   { "type": "Window", "title": "Editor" },
    "output":   { "type": "Window", "title": "Output" },
    "layout": { "type": "DockLayout", "version": 1, "children": [
      { "type": "DockSplit", "dir": "left", "ratio": 0.25, "children": [
        { "type": "DockArea", "windows": "explorer" },
        { "type": "DockSplit", "dir": "down", "ratio": 0.3, "children": [
          { "type": "DockArea", "windows": "output" },
          { "type": "DockArea", "windows": "editor" }
        ] }
      ] }
    ] }
  }
}
```

See **[docs/dock-layout.md](dock-layout.md)** for a full tutorial.

### Text editing

#### `TextEditor`
A full-featured code/text editor (ImGuiColorTextEdit-backed) bound to a
sandboxed file path.

| Field | Type | Default | Description |
|---|---|---|---|
| `file_path` | `string` | `""` (required) | Path to edit, sandboxed to the session resource dir (relative) or requiring `set_allow_absolute_paths(true)` (absolute). |
| `language` | `string` | `"none"` | Syntax highlighting: `"cpp"` (or `"c++"` alias), `"c"`, `"cs"`, `"glsl"`, `"hlsl"`, `"lua"`, `"python"`, `"sql"`, `"json"`, `"yaml"` (`"yml"` alias), `"markdown"`, `"angelscript"`, `"log"` (plain-text log output: severity words such as `ERROR`/`WARN`/`INFO`, numbers and timestamps, double-quoted strings), `"none"`. |
| `read_only` | `bool` | `false` | When `true`, editing is disabled and `changed` never fires. |
| `auto_scroll` | `bool` | `false` | When `true`, scrolls to the last line each time the file is (re)loaded, i.e. whenever `file_path` changes. For append-style views such as logs; point `file_path` at a new file to show new content, since rewriting the same file does not trigger a reload. |
| `width` | `int32` | `0` | Width in pixels (0–8192); `0` fills available width. |
| `height` | `int32` | `400` | Height in pixels (0–8192); `0` fills available height. |
| `goto_line` | `int32` | `0` | 1-based line a go-to request moves to (see `goto_request`). |
| `goto_column` | `int32` | `0` | 0-based character (not byte) offset in `goto_line` where the go-to selection starts. |
| `goto_length` | `int32` | `0` | Characters to select from `goto_column`; `0` only places the caret. |
| `goto_request` | `int32` | `0` | Change it (e.g. increment) after setting the three fields above: the editor selects that range, scrolls it to the middle of the view and takes keyboard focus — once per change, the next time it renders. Used by nano's search results. |
| `wish_ui_schema` | `bool` | `false` | When `true` and `language` is `"json"` or `"yaml"`, enables cursor tracking (`cursor_moved` events) and autocomplete for wish UI element type names, field names, and enum values, sourced from the live class registry (see `src/ui/ui_schema_help.hpp`). Used by the `editor` module's source panel; off by default so unrelated `TextEditor` uses (e.g. nano) are unaffected. |

**Events:**
- `changed` — fired when text is edited (and `read_only` is `false`); the
  new content is written to disk first. `{ file_path: string }`.
- `saved` — fired on Ctrl+S while focused, signaling the client to
  `download_file`. `{ file_path: string }`.
- `cursor_moved` — fired on every caret move, only when `wish_ui_schema` is
  `true`. `{ line: int32, column: int32 }` (0-based; `column` counts
  characters, not visible columns).

## 5. 2D plotting (`src/ui/plot_elements/`)

`Plot` is the container; every series/annotation class below must be a
**direct child of a `Plot`**. All series/annotation classes carry a shared
`label` field (series name shown in the legend) from their common
`PlotItem` base, in addition to what's listed. None of the plotting
elements emit events.

The `PlotItem` base also carries the styling fields below (ImPlot's
per-item `ImPlotSpec`). Every default means "automatic", so a series that
sets none looks as ImPlot draws it by default. `PlotHeatmap`,
`PlotHistogram2D`, `PlotPieChart` and `PlotText` take their colours from
the plot's `colormap` or the theme and ignore them.

| Field | Type | Default | Description |
|---|---|---|---|
| `color` | `string` | `""` | Series colour, `"#RRGGBB"` or `"#RRGGBBAA"`, for its lines, fills and markers. Empty takes the next colour of the plot's colormap. |
| `fill_color` | `string` | `""` | Colour of filled areas (bar faces, shaded regions, surfaces). Empty uses `color`. |
| `line_weight` | `float` | `1.0` | Line thickness in pixels: lines, bar edges, marker edges (0–32). |
| `fill_alpha` | `float` | `-1.0` | Fill opacity 0–1. `-1` keeps the series type's own default. |
| `marker` | `int32` (enum) | `Default` | `None`, `Auto`, `Circle`, `Square`, `Diamond`, `Up`, `Down`, `Left`, `Right`, `Cross`, `Plus`, `Asterisk`. `Default` keeps the series type's own choice (markers on a scatter, none on a line). |
| `marker_size` | `float` | `0.0` | Marker radius in pixels. `0` keeps the automatic size (0–64). |

#### `Plot`
| Field | Type | Default | Description |
|---|---|---|---|
| `title` | `string` | `"##plot"` | Plot title; prefix with `##` to hide the title text but keep a stable ID. |
| `x_label` / `y_label` | `string` | `""` | Axis labels; empty = none. |
| `width` | `float` | `-1.0` | Plot width; `-1` fills available width (-1–8192). |
| `height` | `float` | `300.0` | Plot height (16–8192). |
| `flags` | `int32` (flags) | `0` | ImPlotFlags bitmask. |
| `x_flags` / `y_flags` | `int32` (flags) | `0` | ImPlotAxisFlags per axis; use `31` (`NoDecorations`) for pie charts. |
| `x_min` / `x_max` | `float` | `0.0` | Fixed X-axis limits, locked every frame; ignored (auto-fit) when `x_min == x_max`. |
| `y_min` / `y_max` | `float` | `0.0` | Fixed Y-axis limits, same auto-fit-when-equal rule. |
| `legend_location` | `int32` (flags) | `-1` | Legend placement (`ImPlotLocation`: `North`/`South`/`West`/`East`, the corners, or `Center`). `-1` keeps ImPlot's default (top-left, inside). |
| `legend_flags` | `int32` (flags) | `0` | `ImPlotLegendFlags` bitmask: `Outside` moves the legend out of the plot frame, `Horizontal` rows the entries, plus `NoButtons` / `NoMenus` / `Sort` / `Reverse`. |
| `colormap` | `int32` (enum) | `Default` | Colormap for this plot: the colours series take in turn when they set no `color`, and the scale of heatmaps / surfaces. `Deep`, `Dark`, `Pastel`, `Paired`, `Viridis`, `Plasma`, `Hot`, `Cool`, `Pink`, `Jet`, `Twilight`, `RdBu`, `BrBG`, `PiYG`, `Spectral`, `Greys`. `Default` leaves the current one (normally `Deep`). |

#### `PlotLine`, `PlotScatter`, `PlotStairs`, `PlotDigital`
Share `xs`, `ys` (`float[]`, one entry per data point) — a connected line,
scatter markers, a staircase line, and a 0/1 digital signal trace,
respectively.

#### `PlotStems`
`xs`, `ys` plus `ref` (`float`, default `0.0`) — vertical stems from the
`ref` baseline to each `(xs[i], ys[i])`.

#### `PlotShaded`
`xs`, `ys` plus `ys2` (`float[]`, default `{}`, second Y array for a band
between `ys`/`ys2`; leave empty to shade between `ys` and `ref` instead) and
`ref` (`float`, default `0.0`).

#### `PlotBars` / `PlotBarsH`
`xs` (positions; empty = placed at `0,1,2,...`), `ys` (heights/lengths),
`bar_size` (`float`, default `0.67`, width/height of each bar, 0–16).
`PlotBarsH` draws horizontal bars (length = `xs[i]`, position = `ys[i]`).

#### `PlotHistogram`
| Field | Type | Default | Description |
|---|---|---|---|
| `values` | `float[]` | `{}` | Sample values to bin. |
| `bins` | `int32` | `-1` | `-1`=Sturges, `-2`=Scott, `-3`=Rice, `-4`=Sqrt, `>0`=explicit count. |
| `cumulative` | `bool` | `false` | Render a cumulative distribution. |
| `density` | `bool` | `false` | Normalize bars to a probability density. |
| `range_min` / `range_max` | `float` | `0.0` | Sample range to include; equal values (default) auto-range. |

#### `PlotHistogram2D`
`xs`, `ys` (paired samples, must match in length) plus `x_bins`, `y_bins`
(`int32`, default `-1`, same sentinel values as `PlotHistogram.bins`) — a 2D
frequency heatmap of the sample pairs.

#### `PlotHeatmap`
| Field | Type | Default | Description |
|---|---|---|---|
| `values` | `float[]` | `{}` | Flattened row-major data, size `rows × cols`. |
| `rows` / `cols` | `int32` | `1` | Grid dimensions. |
| `scale_min` / `scale_max` | `float` | `0.0` / `1.0` | Value range mapped to the colormap. |
| `format` | `string` | `"%.1f"` | printf format for per-cell labels; empty disables labels. |
| `x_min`/`x_max`/`y_min`/`y_max` | `float` | `0.0`/`1.0`/`0.0`/`1.0` | Heatmap bounds in plot coordinates. |

#### `PlotPieChart`
| Field | Type | Default | Description |
|---|---|---|---|
| `labels` | `string` | `""` | Newline-separated slice labels, one per `values` entry. |
| `values` | `float[]` | `{}` | Slice magnitudes. |
| `x` / `y` | `float` | `0.5` | Pie center in plot units [0,1] (0–1). |
| `radius` | `float` | `0.4` | Pie radius in plot units (0–1). |
| `normalize` | `bool` | `false` | Normalize slices to sum to 1. |
| `label_fmt` | `string` | `"%.1f%%"` | printf format for per-slice labels. |
| `angle0` | `float` | `90.0` | Start angle in degrees (0° = 3 o'clock), 0–360. |

Place inside a `Plot` with `x_flags`/`y_flags` set to `31` and axis limits
`[0,1] x [0,1]` for correct scaling.

#### `PlotText`
`text` (`string`), `x`/`y` (plot coordinates), `offset_x`/`offset_y`
(pixel offset after projection) — a text label at a plot coordinate.

#### `PlotInfLines`
`values` (`float[]`, axis positions) plus `horizontal` (`bool`, default
`false`) — infinite reference lines; vertical at each X value by default,
or horizontal at each Y value when `horizontal: true`.

## 6. 3D plotting (`src/ui/plot3d_elements/`)

`Plot3D` is the container; series/mesh/annotation classes must be direct
children. They share a `label` field via `Plot3DItem`, plus the same
styling fields as 2D series (`color`, `fill_color`, `line_weight`,
`fill_alpha`, `marker`, `marker_size` — see section 5; `Plot3DText` ignores
them). No events.

#### `Plot3D`
| Field | Type | Default | Description |
|---|---|---|---|
| `title` | `string` | `"##plot3d"` | Plot title; `##` prefix hides the title bar. |
| `x_label`/`y_label`/`z_label` | `string` | `""` | Axis labels. |
| `width` | `float` | `-1.0` | Plot width; `-1` fills width (-1–8192). |
| `height` | `float` | `400.0` | Plot height (16–8192). |
| `flags` | `int32` (flags) | `0` | ImPlot3DFlags bitmask. |
| `x_flags`/`y_flags`/`z_flags` | `int32` (flags) | `0` | ImPlot3DAxisFlags per axis. |
| `colormap` | `int32` (enum) | `Default` | Same names and meaning as `Plot.colormap`. |

#### `Plot3DLine` / `Plot3DScatter`
`xs`, `ys`, `zs` (`float[]`, one entry per point) — a connected line or
unconnected markers through 3D points.

#### `Plot3DSurface`
| Field | Type | Default | Description |
|---|---|---|---|
| `xs`/`ys`/`zs` | `float[]` | `{}` | Flattened `x_count × y_count` grid coordinates/heights (row-major). |
| `x_count`/`y_count` | `int32` | `2` | Grid dimensions (2–4096). |
| `scale_min`/`scale_max` | `float` | `0.0` | Z-to-colormap range; both `0` triggers auto-range. |

#### `Plot3DTriangle` / `Plot3DQuad`
`xs`, `ys`, `zs` — flat vertex arrays whose length must be a multiple of 3
(triangles) or 4 (quads); each consecutive group forms one filled shape.

#### `Plot3DMesh`
`xs`, `ys`, `zs` (per-vertex coordinates) plus `indices` (`int32[]`, flat
list of vertex indices, length a multiple of 3, one triangle per group) —
an indexed triangle mesh.

#### `Plot3DText`
`text`, `x`/`y`/`z` (anchor position), `angle` (rotation degrees, -360–360),
`offset_x`/`offset_y` (pixel offset after projection) — a text label at a
3D coordinate.

## 7. Built-in forms (higher-level, not raw widgets)

These are pre-built composite dialogs/apps with server-side logic, not
plain layout primitives — instantiate them directly rather than
reconstructing their internals. Full detail (internal structure, save
semantics, error handling) is in `src/ui/forms/DESIGN.md`; summarized here:

#### `FileDialog`
A modal file picker (Open or Save As, via `confirm_label`).

- Fields: `title` (default `"Open File"`), `files` (list of `{name, type}`,
  client repopulates on navigation), `filename` (two-way), `filters` (list
  of `{label, regex?}`), `confirm_label` (default `"Open"`, set `"Save"`
  for Save As), `path` (two-way, editable path bar).
- Events: `on_open` `{path}`, `on_navigate` `{name, type: "dir"|"file"|"path"}`,
  `on_cancel` (no payload).

#### `ProgressBox`
A modal progress dialog for a long-running operation the client performs
(typically a command-line tool it shells out to, or a file transfer): the
operation's caption, a progress bar, a scrolling output log and a Cancel button.
Open as soon as it is instantiated.

- Field: `title` (default `"Working"`), settable at `instantiate()` time.
- Methods: `update({command, phase, lines})` — caption, seconds elapsed
  (animates the bar) and new output lines to append; reopens the dialog if an
  earlier `finish` closed it. Optional `fraction` (0..1) makes the bar
  determinate, with optional `detail` text overlaid (e.g. `"1.2 MB / 3.4 MB"`). `finish({error})` — an empty `error` closes the
  dialog; a non-empty one keeps it open, showing the error and the log, until
  the user presses Close.
- Events: `cancel_requested` (the Cancel button; the dialog stays up until
  `finish`), `closed` (the dialog left the screen; the object stays usable).

Call `update` from a worker thread, never from an event handler that is
itself running the operation — a blocked handler freezes the whole UI. The
`bdg/dev` modules and `mc` share a ready-made driver,
`modules/bdg/common/command_worker.hpp`.

#### `Nano`
A multi-file, syntax-highlighted text editor (module, off by default —
`WISH_MODULE_BDG_DESKTOP_NANO`). One closable `TabItem` per open file; a
tab's label gets a `" *"` suffix while it has unsaved changes. Each tab also
has its own language `Combo` above the editor, seeded from the file's
extension but freely overridable — picking a language only changes
highlighting and does not mark the file dirty.

- Methods: `open_file(path, title?)`, `confirm_close(save)`.
- Events: `on_request_open`, `on_request_new`, `on_file_opened {path,title}`,
  `on_file_closed {path}`, `on_file_saved {path}` (Ctrl+S, or the "Save"
  button for the active tab), `on_confirm_close {paths}` (window closed with
  unsaved files — call `confirm_close(save)` with the user's answer, or
  don't call it at all to cancel the close and leave the window open),
  `on_error {message}`, `closed`.

#### `ObjectInspector`
Unlike the forms above, `ObjectInspector` is a plain nestable `Element` (an
ordinary tree child, not a modal/top-level dialog) — but like them, its
content is server-side-built, not something you construct field-by-field.
Set its `target` field to a `dynamic_ptr` and call its `set_target` method
(a plain `set()` on `target` alone does **not** rebuild it) to reflect over
`target`'s registered class and render a two-column field table plus a
description panel — the Unity/Visual-Studio-style property inspector. Full
detail (the field → widget dispatch table, the `Hidden`/`Order`/
`ColorField`/`Multiline`/`DropTarget` attributes it reads, and why it needs
`set_target()` rather than self-populating) is in
[docs/object-inspector.md](object-inspector.md).

#### `Top`
A read-only top/htop-style monitor (module, off by default —
`WISH_MODULE_BDG_DESKTOP_TOP`).

- Method: `update_snapshot(cpu_percent, per_core_percent, mem_total_bytes,
  mem_used_bytes, processes[])`.
- Events: `closed`.

## 8. The `editor` tool: previewing a UI from a JSON or YAML file

wish ships a live JSON/YAML UI mock editor as an optional module
(`WISH_MODULE_BDG_DEV_EDITOR`, off by default) — the fastest way to iterate
on a hand-written or agent-generated UI template without writing any client
code or doing a build/re-run cycle for every change.

### Build and run

```sh
cmake -S . -B build -DWISH_MODULE_BDG_DEV_EDITOR=ON
cmake --build build --target wish-standalone   # or wish-client / wish-cli

# Edit (and create, if missing) a local JSON or YAML file:
build/app/wish-standalone --run=editor -- path/to/ui.json
build/app/wish-standalone --run=editor -- path/to/ui.yaml
```

The importer, syntax highlighting, schema-aware autocomplete, and the
cursor-tracked Help panel described below are all chosen from the file
extension: `.yaml`/`.yml` is treated as YAML, anything else as JSON. Both
formats get the same feature set.

`wish client --run=editor -- path/to/ui.json` works the same way against a
separately-running `wish server`. `standalone` is the simplest choice for
solo iteration since it needs no separate server process.

### Ready-made examples

`examples/ui/json/` and `examples/ui/yaml/` contain one file per tab of the
`demo` app — `basics`, `sliders`, `inputs`, `selection`, `tree`, `misc`,
`tables`, `plots`, `plot3d`, `files`, `forms`, `icons` — each a
self-contained `Window`. Open any of them in the editor as a starting point:

```sh
build/app/wish-standalone --run=editor -- examples/ui/yaml/tables.yaml
```

### What it shows

A window split into:
- a **filename label** showing the local path and a `[MODIFIED]` marker
  once there are unsaved edits,
- a syntax-highlighted **source panel** (a `TextEditor` bound to the source
  file, JSON or YAML) — edit here directly,
- an **error banner**, shown only when the current source fails to parse
  (invalid JSON/YAML or an unknown element `type`); the last
  successfully-parsed preview stays on screen unchanged while the banner is
  up, so a syntax typo never blanks the preview,
- a live **preview window** — the actual instantiated UI the source
  describes, re-parsed and swapped in on every edit,
- an **event log** table — every event any preview widget fires is appended
  as `"<dot-path> <event> {payload}"`, e.g. `"row.ok clicked"` — useful for
  confirming a widget's events/payloads match this document without writing
  a client at all.

### Editing workflow

1. Type JSON (or YAML) in the source panel; the preview re-parses and
   updates on every keystroke (a failed parse only updates the error
   banner, per above).
2. Interact with the live preview (click buttons, drag sliders, ...) — each
   interaction appends a row to the event log, letting you verify field
   names, event names, and payload shapes empirically.
3. Press **Ctrl+S** inside the source panel to persist changes back to the
   local file on disk (in-editor edits update the preview immediately but
   are **not** written to disk until saved — matching wish's nano save
   contract).
4. If the local file changes outside the tool (e.g. another process/agent
   edits it), the editor picks up the change and re-parses automatically.
5. Closing the window with unsaved edits shows a Yes / No / Cancel
   `MessageBox` ("Save changes … before closing?") instead of closing
   immediately — Yes saves then closes, No discards and closes, Cancel
   keeps editing.

### Why this is useful for an AI agent

Because the preview and event log are driven by the exact same importer and
renderer that any real wish client uses, the editor is a fast way to
validate a hand-authored template's syntax and behavior — confirm which
widgets rendered, which fields took effect, and which events an interaction
produced — before wiring up real application logic behind it. For an
end-to-end automated check (screenshots, programmatic clicks, assertions on
widget state) instead of a human-driven preview, use the automation module
described in `CLAUDE.md`'s "Automation" section.

## See also

- [`CLAUDE.md`](../CLAUDE.md) — automation-driven UI debugging/testing
  workflow, and the security rules for file-accessing widget fields.
- [`docs/ai-assisted-development.md`](ai-assisted-development.md) — the
  `wish-module`/`wish-ui` AI-agent skills that build on this catalog.
- [`src/ui/forms/DESIGN.md`](../src/ui/forms/DESIGN.md) — full detail on
  built-in forms (§7 above) and the form/session architecture.
- [`DESIGN.md`](../DESIGN.md) — overall architecture, object model, and how
  to add a new UI element class.
