# Sand3 Configuration Reference

This guide documents the configuration system in Sand3, including `config.ini` (global application configuration) and `set_config.ini` (per-material-set configuration).

---

## Table of Contents
1. [Delta-Only Saving](#delta-only-saving)
2. [Global Configuration: `config.ini`](#global-configuration-configini)
   - [[Window] Settings](#window-settings)
   - [[Advanced] Settings](#advanced-settings)
   - [[UI] Settings](#ui-settings)
   - [[Shortcuts] Keyboard Customization](#shortcuts-keyboard-customization)
   - [Mouse & Canvas Controls](#mouse--canvas-controls)
   - [[Colors] Theme Colors](#colors-theme-colors)
3. [Per-Set Configuration: `set_config.ini`](#per-set-configuration-set_configini)
   - [File Location](#set-file-location)
   - [Supported Properties](#supported-properties)
   - [Dynamic Physics Attributes](#dynamic-physics-attributes)
   - [Attribute Equations & Cell Badges](#attribute-equations--cell-badges)
   - [Dynamic Neighborhood Expansion](#dynamic-neighborhood-expansion)
   - [Rule Groups & Material File Format (`.mat`)](#rule-groups--material-file-format-mat)
   - [Material Attribute Color Modifiers](#material-attribute-color-modifiers)
   - [[Heatmap] Heatmap Gradient](#heatmap-section-set-wide-heatmap-gradient)
   - [[Shortcuts] Per-Material Shortcuts](#shortcuts-section-per-material-shortcuts)
4. [Example Configurations](#example-configurations)

---

## Delta-Only Saving

Sand3 uses a **delta-only serialization** approach for all configuration files:

- **Unchanged defaults are omitted**: If a setting retains its default value, it is **never written** to `config.ini` or `set_config.ini`.
- **Minimal file size**: Instead of dumping hundreds of default values (such as ~55 theme color tokens or 37 shortcut entries), the file contains only your custom overrides.
- **Clean defaults evolution**: Future updates that adjust default values will automatically apply to your client unless you have explicitly overridden that specific setting.
- **Omitted sections**: If an entire section contains no overrides, its section header (e.g. `[Colors]`) will not be written to disk.
- **Restoring defaults**: Resetting a shortcut or color in the Settings UI (or deleting the corresponding line from the `.ini` file) will automatically revert it to default and remove it from the file on the next save.

---

## Global Configuration: `config.ini`

### [Window] Settings

Controls the initial placement and display state of the application window.

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `x` | Integer | `-1` | Window X coordinate on screen in pixels (`-1` = auto-centered by OS/SDL). |
| `y` | Integer | `-1` | Window Y coordinate on screen in pixels (`-1` = auto-centered by OS/SDL). |
| `width` | Integer | `1600` | Window width in pixels. |
| `height` | Integer | `900` | Window height in pixels. |
| `maximized` | Boolean | `false` | Whether the window should start maximized. |
| `fullscreen` | Boolean | `false` | Whether the window should start in borderless fullscreen mode. |

---

### [Advanced] Settings

Controls simulation execution, multi-threading, frame rate targets, synchronization, and neighborhood safety limits.

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `vsync` | Boolean | `false` | Enable or disable vertical synchronization with the display. |
| `target_fps` | Integer | `500` | Target simulation and rendering frame rate cap (FPS). Set to 500 for Unlimited. |
| `processing_mode` | Integer (`0` or `1`) | `0` | Simulation backend:<br>• `0`: CPU Multithreaded (SIMD/threaded)<br>• `1`: GPU Compute (Vulkan Compute Shader) |
| `thread_count` | Integer | Auto | Number of worker threads utilized when running in CPU mode. Defaults to half the vertical chunk strips or CPU hardware concurrency. |
| `prevent_downclock`| Boolean | `true` | Runs a continuous background heartbeat loop during low-load frames to prevent modern GPUs from downclocking to power-saving clocks, preventing unpause frame drops. |

---

### [UI] Settings

Controls layout, scaling, typography, and styling of the Dear ImGui interface.

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `sidebar_x` | Integer | `0` | Horizontal pixel offset of the main sidebar (`0` = docked flush to left edge). |
| `sidebar_y` | Integer | `0` | Vertical pixel offset of the main sidebar (`0` = docked flush to top edge). |
| `sidebar_width` | Integer | `380` | Width of the main sidebar panel in pixels (adjustable via draggable bar). |
| `material_list_height` | Integer | `150` | Height of the materials list adjustable via draggable bar. |
| `set_list_height` | Integer | `150` | Height of the sets list adjustable via draggable bar. |
| `save_list_height` | Integer | `180` | Height of the saves list adjustable via draggable bar. |
| `stamp_list_height` | Integer | `180` | Height of the stamps list adjustable via draggable bar. |
| `compact_x` | Integer | `2` | Horizontal pixel offset of the compact UI overlay. |
| `compact_y` | Integer | `2` | Vertical pixel offset of the compact UI overlay. |
| `compact_width` | Integer | `280` | Width of the compact UI overlay in pixels. |
| `compact_height`| Integer | `400` | Height of the compact UI overlay in pixels. |
| `font_size` | Float | `16.0` | Base font size in pixels. Requires application restart to reload font atlas. |
| `show_fps` | Boolean | `true` | Display real-time FPS counter in the header. |
| `show_active_cells`| Boolean| `true` | Display active simulated cells count in the header. |
| `zoom_to_cursor` | Boolean | `false` | When enabled, zooming focuses on mouse cursor. When disabled (default), zooming centers on screen center. |
| `base_spacing` | Float | `5.0` | Master base spacing in pixels. Changing this scales all derived UI spacings and paddings. |
| `window_padding_x` | Float | `12.0` | Horizontal window padding in pixels (Base + 6.0). |
| `window_padding_y` | Float | `12.0` | Vertical window padding in pixels (Base + 6.0). |
| `frame_padding_x` | Float | `8.0` | Horizontal frame/button padding in pixels (Base + 2.0). |
| `frame_padding_y` | Float | `5.0` | Vertical frame/button padding in pixels (Base - 1.0). |
| `item_spacing_x` | Float | `8.0` | Horizontal spacing between items/widgets in pixels (Base + 2.0). |
| `item_spacing_y` | Float | `6.0` | Vertical spacing between items/widgets in pixels (Base + 0.0). |
| `item_inner_spacing_x` | Float | `6.0` | Horizontal inner spacing between components of composite widgets (Base + 0.0). |
| `item_inner_spacing_y` | Float | `6.0` | Vertical inner spacing between components of composite widgets (Base + 0.0). |
| `cell_padding_x` | Float | `4.0` | Table cell horizontal padding in pixels (Base - 2.0). |
| `cell_padding_y` | Float | `2.0` | Table cell vertical padding in pixels (Base - 4.0). |
| `indent_spacing` | Float | `21.0` | Tree node / header indent spacing in pixels. |
| `scrollbar_size` | Float | `14.0` | Width/height of scrollbars in pixels. |
| `grab_min_size` | Float | `10.0` | Minimum size of slider/scrollbar grab handles in pixels. |
| `window_rounding` | Float | `6.0` | Corner rounding radius for windows. |
| `child_rounding` | Float | `4.0` | Corner rounding radius for child panels and workshop cards. |
| `frame_rounding` | Float | `4.0` | Corner rounding radius for buttons, toggle pills, and input fields. |
| `popup_rounding` | Float | `4.0` | Corner rounding radius for popup windows and tooltips. |
| `scrollbar_rounding`| Float | `4.0` | Corner rounding radius for scrollbars. |
| `grab_rounding` | Float | `4.0` | Corner rounding radius for slider grab handles. |
| `tab_rounding` | Float | `4.0` | Corner rounding radius for tabs. |
| `window_border_size`| Float | `1.0` | Border thickness for windows. |
| `child_border_size` | Float | `1.0` | Border thickness for child windows and cards. |
| `popup_border_size` | Float | `1.0` | Border thickness for popup windows. |
| `frame_border_size` | Float | `0.0` | Border thickness for frames and buttons. |
| `tab_border_size` | Float | `0.0` | Border thickness for tabs. |
| `button_size` | Integer | `32` | Default button size / height in pixels. |
| `icon_size` | Integer | `16` | Preferred icon size in pixels inside buttons and toggle pills. |
| `background_color` | Color Hex (`#RRGGBB` / `#RRGGBBAA`) | `#000000FF` | Color of the canvas viewport outside of the simulation grid. |
| `selection_box_color`| Color Hex | `#4B9CD3FF` | Border outline color for the selection box. |
| `selection_box_fill` | Color Hex | `#4B9CD333` | Translucent fill color inside the selection box. |
| `tutorial_highlight_color` | Color Hex | `#E05252FF` | Highlight marking border color for the tutorial. |
| `tutorial_completed` | Boolean | `false` | Whether the interactive onboarding tutorial modal has been completed or dismissed. |

---

### [Shortcuts] Keyboard Customization

All keyboard shortcuts can be customized either directly in `config.ini` under `[Shortcuts]` or through the in-game UI.

#### Key Combination Syntax
Key combinations can include zero or more modifiers separated by `+`, followed by a key name:
- **Modifiers**: `Ctrl+`, `Shift+`, `Alt+` (case-insensitive)
- **Standard Keys**: Letters (`A`-`Z`), digits (`0`-`9`)
- **Arrow Keys**: `Up`, `Down`, `Left`, `Right`
- **Function Keys**: `F1` through `F12`
- **Keypad**: `Keypad +`, `Keypad -`, etc.

#### Complete List of Shortcut Action Identifiers

| Action Key | Default Binding | Category | Description |
| :--- | :--- | :--- | :--- |
| `toggle_simulation` | `Space` | Simulation | Toggle simulation running / paused |
| `step_frame` | `F` | Simulation | Step simulation by 1 frame when paused |
| `clear_grid` | `R` | Simulation | Clear / reset the entire simulation grid |
| `camera_up` | `W` | Camera | Pan camera up (Hold `Shift` for 2.5x speed) |
| `camera_left` | `A` | Camera | Pan camera left (Hold `Shift` for 2.5x speed) |
| `camera_down` | `S` | Camera | Pan camera down (Hold `Shift` for 2.5x speed) |
| `camera_right` | `D` | Camera | Pan camera right (Hold `Shift` for 2.5x speed) |
| `zoom_in` | `PageUp` | Camera | Zoom camera in |
| `zoom_out` | `PageDown` | Camera | Zoom camera out |
| `toggle_compact` | `G` | General | Toggle compact UI overlay |
| `cycle_display_mode` | `H` | General | Cycle display mode between normal material colors and attribute heatmaps |
| `undo` | `Ctrl+Z` | General | Undo last canvas / selection action |
| `redo` | `Ctrl+Y` | General | Redo last action (also accepts `Ctrl+Shift+Z`) |
| `fullscreen` | `F11` | General | Toggle fullscreen mode |
| `cancel_or_quit` | `Escape` | General | Cancel selection/move/paste, or quit |
| `tool_brush` | `B` | Tools & Selection | Switch to Drawing Brush tool |
| `tool_select` | `C` | Tools & Selection | Switch to Selection / Transform tool |
| `tool_attribute` | `V` | Tools & Selection | Switch to Attribute Brush tool (disabled if current set has no attributes) |
| `increase_attr_value` | `]` | Tools & Selection | Increase attribute value or delta on Attribute tool (Hold `Shift` for 5x step) |
| `decrease_attr_value` | `[` | Tools & Selection | Decrease attribute value or delta on Attribute tool (Hold `Shift` for 5x step) |
| `copy` | `Ctrl+C` | Tools & Selection | Copy selected area to clipboard |
| `cut` | `Ctrl+X` | Tools & Selection | Cut selected area to clipboard |
| `paste` | `Ctrl+V` | Tools & Selection | Paste clipboard at cursor position |
| `fill` | `Ctrl+F` | Tools & Selection | Fill selected box with active material |
| `delete` | `Delete` | Tools & Selection | Delete cells inside selected box |
| `rotate_cw` | `Q` | Tools & Selection | Rotate active selection 90° clockwise |
| `rotate_ccw` | `E` | Tools & Selection | Rotate active selection 90° counter-clockwise |
| `toggle_transparent` | `Alt+T` | Tools & Selection | Toggle selection transparency mode |
| `brush_shape` | `T` | Brush | Cycle brush shape (Square / Circle) |
| `toggle_brush_option` | `O` | Brush / Tools | Toggle Overwrite setting on Brush tool / Switch between Add and Set modes on Attribute tool |
| `toggle_air_mask` | `U` | Brush | Toggle Air Mask painting (empty cells only) |
| `nudge_left` | `Left` | Tools & Selection | Nudge selection box left (Shift for 10 cells) |
| `nudge_right` | `Right` | Tools & Selection | Nudge selection box right (Shift for 10 cells) |
| `nudge_up` | `Up` | Tools & Selection | Nudge selection box up (Shift for 10 cells) |
| `nudge_down` | `Down` | Tools & Selection | Nudge selection box down (Shift for 10 cells) |
| `quick_select_1` .. `quick_select_9` | `1` .. `9` | General | Quick select material slot 1 through 9 |

---

### Mouse & Canvas Controls

These controls operate directly on the simulation canvas, viewport, and floating toolbar:

| Control | Action | Description |
| :--- | :--- | :--- |
| `Left Mouse Button` | Paint / Select / Apply Attribute | • **Brush**: Paint with active material<br>• **Select**: Create or drag selection box<br>• **Attribute Tool**: +Delta or Apply Target Value (single-stroke or continuous accumulation if enabled) |
| `Right Mouse Button` | Erase / Deselect / Subtract Attribute | • **Brush**: Erase cells (draw empty material)<br>• **Select**: Deselect current selection<br>• **Attribute Tool**: -Delta or Reset to default value |
| `Middle Mouse Drag` | Pan Camera | Drag to pan the camera viewport across the grid |
| `Middle Mouse Click` | Eyedropper | Sample material from the cell under cursor |
| `Mouse Scroll Wheel` | Brush Size | Adjust simulation brush size / attribute brush diameter |
| `Ctrl + Scroll Wheel`| Fast Brush Size | Rapidly adjust brush size (4x step size) |
| `Shift + Scroll Wheel`| Zoom Viewport | Smoothly zoom canvas in or out centered at cursor |
| `Shift + Left / Right Drag` | Draw Straight Line | Draw straight lines with brush or apply attribute across a line |
| `Shift + Alt + Click` | Flood Fill | Flood fill connected region of matching cells |
| `Shift + W/A/S/D` | Fast Camera Pan | Pan camera across canvas at 2.5x speed |
| `Arrow Keys` | Nudge Selection | Nudge active selection box 1 cell (Hold `Shift` for 10 cells) |

---

### [Colors] Theme Colors

All UI colors can be customized interactively in the UI or manually via `[Colors]` in `config.ini`.

#### Color Value Formats
Colors can be written in either `#RRGGBB` or `#RRGGBBAA` hex notation (e.g. `#1A1A1AFF` or `#FF5500`).

#### Active Curated Color Tokens

| Color Token | Category | Description |
| :--- | :--- | :--- |
| `Text` | Text & Selection | Primary text color across all windows and widgets |
| `TextDisabled` | Text & Selection | Disabled, placeholder, and dimmed text |
| `TextSelectedBg` | Text & Selection | Background highlight for selected text in input fields |
| `WindowBg` | Windows & Backgrounds | Main background for sidebar, editor, and floating windows |
| `ChildBg` | Windows & Backgrounds | Background for scrollable child frames and list panels |
| `PopupBg` | Windows & Backgrounds | Background for popups, modals, dropdown menus, and tooltips |
| `Border` | Windows & Backgrounds | Outer border line color for windows and frames |
| `MenuBarBg` | Windows & Backgrounds | Menu bar background |
| `Button` | Buttons & Accent | Normal button background |
| `ButtonHovered` | Buttons & Accent | Button background when hovered by cursor |
| `ButtonActive` | Buttons & Accent | Button background when pressed / active |
| `Header` | Buttons & Accent | Background for active headers, list items, and selected materials |
| `HeaderHovered` | Buttons & Accent | Collapsing headers and selectable items when hovered |
| `HeaderActive` | Buttons & Accent | Collapsing headers and selectable items when clicked |
| `FrameBg` | Inputs & Sliders | Background for text inputs, number fields, and sliders |
| `FrameBgHovered` | Inputs & Sliders | Input field background when hovered |
| `FrameBgActive` | Inputs & Sliders | Input field background when clicked / focused |
| `CheckMark` | Inputs & Sliders | Checkmark tick color inside checkboxes and toggle pills |
| `SliderGrab` | Inputs & Sliders | Knob / grabber handle on sliders |
| `SliderGrabActive` | Inputs & Sliders | Slider grabber handle when actively dragged |
| `Tab` | Tabs | Inactive tab background |
| `TabHovered` | Tabs | Tab background when hovered |
| `TabActive` | Tabs | Currently active / selected tab background |
| `TabUnfocused` | Tabs | Tab background when window is unfocused |
| `TabUnfocusedActive` | Tabs | Active tab background when window is unfocused |
| `Separator` | Dividers & Scrollbars | Subtle divider and separator lines |
| `ScrollbarBg` | Dividers & Scrollbars | Scrollbar track background |
| `ScrollbarGrab` | Dividers & Scrollbars | Scrollbar thumb handle color |
| `ScrollbarGrabHovered`| Dividers & Scrollbars | Scrollbar thumb when hovered |
| `ScrollbarGrabActive` | Dividers & Scrollbars | Scrollbar thumb when actively dragged |
| `TutorialHighlight`   | Modals & Highlights   | Bounding box marking border color for the tutorial |

---

## Per-Set Configuration: `set_config.ini`

### Set File Location
Each material set has its own folder inside `sets/<set_name>/` containing optional set metadata, attribute definitions, and custom material shortcuts:
```
sets/thermodynamics/
├── set_config.ini
├── metadata.json
├── hot_iron.mat
├── cold_water.mat
├── empty.mat
└── saves/
```

### Supported Metadata Properties

All properties in `set_config.ini` are optional:

| Property | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `author` | String | `""` | Name or handle of the author / set creator. |
| `description` | String | `""` | Description of the material set, simulation mechanics, or rules. |
| `width` | Integer | `0` | Recommended canvas width in cells (`0` = inherit global setting). |
| `height` | Integer | `0` | Recommended canvas height in cells (`0` = inherit global setting). |
| `target_fps` | Integer | `0` | Target simulation FPS for this set (`0` = inherit global setting). |
| `processing_mode` | Integer | `-1` | Recommended simulation mode (`-1` = inherit, `0` = CPU, `1` = GPU). |
| `prevent_downclock` | Boolean | `true` | Prevents GPU downclocking while simulating this set. |

---

### Dynamic Physics Attributes

Sets can define up to **8 continuous or integer physics attributes** (such as Temperature, Electrical Charge, Pressure, or Velocity) alongside **up to 65,535 materials** (`MaterialID`). Sand3 dynamically allocates memory only for the active attributes in the set:

- **Dynamic Storage Layout**:
  - **CPU Simulation**: `2` bytes per cell (`MaterialID`) plus `4 × attr_count` bytes per cell (`float`, `0` attribute bytes when a set has no attributes).
  - **GPU Compute (Vulkan)**: `(1 + attr_count) × 4` bytes per cell (`uint32_t` words).
  - **Saves, Stamps & Undo Snapshots**: Sub-byte bit-packing (`1, 2, 4, 8, or 16` bits per cell for materials) and `attr_count` floats per cell prior to Zlib compression.
- **Real-Time Heatmaps**: Inspect continuous attributes visually across the canvas using customizable multi-stop color gradients. Configurable per-set in `set_config.ini` under `[Heatmap]` or adjusted on-the-fly via the toolbar heatmap popup. Toggle instantly with `H`.
- **Attribute Tool (`V`)**: Paint attribute values or deltas onto the grid. Adjust brush value with `[` and `]`.

---

### Attribute Equations & Cell Badges

Material rule actions (`THEN`) can execute custom mathematical expressions to update continuous attributes (such as calculating thermal conduction, pressure distribution, or electrical potential).

#### Interactive Equation System
- **Cell Picking**: When editing an attribute equation in the cell's `THEN` popup, simply click on any cell in either the **WHEN** or **THEN** grid. The cell's coordinate reference is immediately appended to the equation.
- **Uneditable Badges**: Cell references are displayed as clean, uneditable visual badges embedded directly inside the equation text field:
  - **Absolute Badges (`[dx, dy]`)**: By default, cell references are absolute. When copying a cell or using `Shift + Left Click` to paint rules across multiple cells, absolute cell references remain unchanged.
  - **Relative Badges (`~[dx, dy]`)**: Right-click any badge directly inside the box to toggle it into relative mode. Relative badges shift dynamically when the cell is copied (e.g. shifting by `(+1, 0)` shifts `~[0, 1]` to `~[1, 1]`).
  - **Remove Badge**: `Shift + Click` on any badge to remove it from the formula.
  - **In-Place Typing**: Click on the equation box to edit operators, numbers, and functions directly on your keyboard.
- **Operators & Functions**:
  - **Arithmetic**: `+`, `-`, `*`, `/`, `%`, `^` (power)
  - **Basic Math**: `abs(x)`, `min(a, b)`, `max(a, b)`, `clamp(val, lo, hi)`, `floor(x)`, `ceil(x)`, `round(x)`, `sign(x)`, `fract(x)`, `lerp(a, b, t)` / `mix(a, b, t)`
  - **Trigonometry (radians)**: `sin(x)`, `cos(x)`, `tan(x)`, `asin(x)`, `acos(x)`, `atan(x)`, `atan2(y, x)`
  - **Roots, Exponentials & Logarithms**: `sqrt(x)`, `exp(x)`, `ln(x)` (natural log), `log(x)` / `log10(x)` (base-10), `log2(x)` (base-2)
  - **Random Numbers** (CPU & Vulkan GPU):
    - Float: `rand()` (`[0, 1)`), `rand(max)` (`[0, max)`), `rand(min, max)` (`[min, max)`) — alias `randf(...)`
    - Integer: `randi()` (`0` or `1`), `randi(max)` (`[0, max]` inclusive), `randi(min, max)` (`[min, max]` inclusive) — alias `randint(...)`
  - **World Position**: `x`, `y` (or explicit `world.x`, `world.y`, `world_x`, `world_y`) evaluate to the current cell's grid coordinates. If a set defines a custom attribute literally named `x` or `y`, the attribute takes precedence for bare `x`/`y` while `world.x`/`world.y` always return world coordinates.
  - **Constants**: `pi` (`3.14159...`), `tau` (`6.28318...`), `e` (`2.71828...`)
  - **Cross-attribute & symbolic references**: `self` / `s` / `val`, `center` / `c`, `min` / `max`, `[dx,dy].attrName` (or `~[dx,dy].attrName`) reads another attribute from that cell; `[L,0]`, `[R,0]`, `[0,T]`, `[0,B]` (and corners like `[R,B]`) reference the far edge of a dynamically expanded rule.
  - **Symmetries**: Automatic rule symmetries (`sym_x`, `sym_y`, rotations) symmetrically transform both absolute and relative coordinates.

---

### Dynamic Neighborhood Expansion

Rules can expand any side (**Left**, **Right**, **Top**, **Bottom**) dynamically at runtime using a formula evaluated from the center cell's attributes (ideal for moving particles with velocity, fast-spreading liquids, or variable-range beams):

- **Infinite-Matrix UI**: Click the `⋯` / `⋮` toggle button next to `+` / `-` on any side of the **WHEN** grid to enable dynamic expansion on both **WHEN** and **THEN**. The grid displays matrix brackets `[ ... ]` with an ellipsis band (`⋯`, `⋮`, `⋱`, `⋰`) for the in-between cells and a far-edge band (`L`, `R`, `T`, `B`).
- **Expansion Formula Popup**: Click any ellipsis cell to edit the side's formula (e.g. `vy`, `abs(vx)`, `min(speed, 16)`).
  - Bare attribute names evaluate on the center cell `(0,0)`; neighbor attributes (`[0,1].attr`) and all math functions are supported.
  - Negative or non-finite results reject the rule; `0` collapses the side (rejecting if any active dynamic check/action overlaps the fixed box).
- **Optional In-Between Cells**: By default, ellipsis cells act as **Wildcard** (not checked in `WHEN`) and **Unchanged** (not modified in `THEN`). Assigning materials or attribute conditions/equations to an ellipsis cell checks or updates every cell strictly between the fixed neighborhood and the far edge (`1..d-1`), with `self` and `~[dx,dy]` evaluated relative to each in-between cell.
- **Performance Note**: Checking or modifying large dynamic spans evaluates every in-between cell per tick on both CPU and Vulkan GPU.
In material files (`.mat`, JSON format), enabled dynamic sides are stored inside each rule under `"expand"`:
```json
"expand": {
    "bottom": {
        "formula": "vy",
        "max_distance": 16
    }
}
```
Active cells in `"when"` and `"then"` use sparse coordinate keys such as `"[0,0]"`, `"[1,0]"`, `"[R...,0]"` (in-between span), and `"[R,0]"` (far edge), referencing materials and attributes by name.

---

### Rule Groups & Material File Format (`.mat`)

Rules inside a material execute top-to-bottom. To run competing rules without order bias (for example, moving a particle along X or Y with equal priority), place them inside a **Rule Group**:

- **`order`**: `"random"` (default — shuffles all rules in the group uniformly every step) or `"sequential"` (top-to-bottom).
- **`match`**: `"first"` (default, omitted when default — stops evaluating the group once a rule matches) or `"all"` (runs every matching rule in the group).
- **`continue_to_next`**: When `true`, continues evaluating rules and groups below this group even after a match.
- **`chance` / `enabled`**: Optional group-level probability (`0.000001`–`100`) and enable toggle.
- **Inheritance**: Child materials inherit both standalone rules and Rule Groups (`{"inherited": <index>}`).

Sand3 saves `.mat` files in a concise, human-readable JSON format using full English keys, named materials, named attributes, sparse `"when"` / `"then"` cell maps, and `0–255` integer RGBA color modifier stops (omitting defaults, disabled color modifiers, and unused attributes). Legacy `.mat` files remain fully supported when loading.

```json
{
    "name": "particle",
    "id": 1,
    "color": [255, 255, 255],
    "default_attributes": {
        "dx": 2,
        "dy": 2
    },
    "rules": [
        {
            "group": "Movement",
            "order": "random",
            "rules": [
                {
                    "bounds": { "left": 0, "right": 0, "top": 0, "bottom": 0 },
                    "expand": {
                        "right": { "formula": "dx" }
                    },
                    "when": {
                        "[R,0]": { "materials": ["empty"] }
                    },
                    "then": {
                        "[0,0]": { "material": "empty" },
                        "[R,0]": {
                            "material": "particle",
                            "expressions": { "dx": "[0,0]", "dy": "[0,0]" }
                        }
                    }
                },
                {
                    "bounds": { "left": 0, "right": 0, "top": 0, "bottom": 0 },
                    "expand": {
                        "bottom": { "formula": "dy" }
                    },
                    "when": {
                        "[0,B]": { "materials": ["empty"] }
                    },
                    "then": {
                        "[0,0]": { "material": "empty" },
                        "[0,B]": {
                            "material": "particle",
                            "expressions": { "dx": "[0,0]", "dy": "[0,0]" }
                        }
                    }
                }
            ]
        }
    ]
}
```

---

### Material Attribute Color Modifiers

Materials can dynamically modify their display colors based on attribute values (e.g. glowing incandescent red as temperature rises, or turning frosty blue below freezing).

Each material can enable a color modifier gradient (up to **8 stops** each) on any attribute defined in the set (up to 8 attributes).

#### Color Modifier Properties
- **Interactive Multi-Stop Gradient**: Define up to 8 color stops positioned along the attribute's valid range (`min_val` to `max_val`).
- **Alpha Blending**: Each gradient stop includes an alpha channel (`[r, g, b, a]` in `0–255`), controlling how it composites over the material's base color:
  - `a = 0`: Completely transparent — displays the material's underlying base color unchanged.
  - `a = 255`: Completely opaque — replaces the material's base color with the gradient color.
  - `0 < a < 255`: Smoothly blends the gradient color over the material's base color.
- **Gradient Editor Controls**:
  - **Select Stop**: Left-click a stop handle to select it and edit its RGBA color.
  - **Move Stop**: Drag a stop handle horizontally. Stops have a drag delta threshold (4px) to prevent accidental movement when simply clicking to select.
  - **Add Stop**: Left-click an empty area on the gradient bar to create a new stop sampled from the current gradient (up to 8 stops).
  - **Remove Stop**: Right-click any stop handle to delete it (minimum 1 stop).

In material files (`.mat`, JSON format), only enabled color modifiers for existing attributes are stored under `"color_modifiers"`, keyed by attribute name with `0–255` integer RGBA arrays:
```json
"color_modifiers": {
    "temp": [
        { "position": 0, "color": [0, 102, 255, 255] },
        { "position": 273, "color": [0, 51, 255, 0] },
        { "position": 373, "color": [0, 0, 0, 0] },
        { "position": 5000, "color": [255, 0, 0, 255] },
        { "position": 10000, "color": [255, 255, 255, 255] }
    ]
}
```

---

### [Heatmap] Section: Set-Wide Heatmap Gradient

Material sets can configure a default multi-stop heatmap gradient for continuous attribute visualization. This is stored in `set_config.ini` under `[Heatmap]`:

```ini
[Heatmap_life]
stop_count = 5
stop0_pos = 0.0
stop0_color = 0,0,1,1
stop1_pos = 273.0
stop1_color = 0,0.8,1,1
stop2_pos = 373.0
stop2_color = 0,1,0,1
stop3_pos = 1500.0
stop3_color = 1,0.5,0,1
stop4_pos = 10000.0
stop4_color = 1,1,1,1
```

| Key | Type | Description |
| :--- | :--- | :--- |
| `stop_count` | Integer | Total number of gradient stops (up to 8 stops). |
| `stop<N>_pos` | Float | Position of stop `N` in attribute units (between attribute `min_val` and `max_val`). |
| `stop<N>_color` | Comma-separated Floats (`r,g,b,a`) | Normalized RGBA color values (`0.0` to `1.0`). |

---

### [Shortcuts] Section: Per-Material Shortcuts

You can assign custom keyboard shortcuts to any material in a set. These are saved in `set_config.ini` under `[Shortcuts]`:

```ini
[Shortcuts]
sand = 1
water = Shift+W
hot_iron = 4
empty = 0
```

#### Shortcut Sequencing Rule
- If a material is assigned a custom shortcut with a single number (e.g. `4`), the materials that follow it will automatically follow in order (`5`, `6`, `7`...).
- Materials without custom shortcuts are automatically assigned sequential quick-select numbers (`1`, `2`, `3`...).
- The `empty` material is placed at the end of the order, so selecting it follows after all other non-empty materials.
- Custom shortcuts can use any valid key combination (e.g. `G`, `Shift+1`, `Ctrl+M`).

---

## Example Configurations

### Minimal `config.ini`
In regular usage, `config.ini` only contains lines you changed from defaults:

```ini
[Window]
width = 1920
height = 1080
maximized = true

[UI]
sidebar_width = 420
button_size = 36
icon_size = 18
show_simulation_status = true

[Advanced]
processing_mode = 1
target_fps = 120

[Shortcuts]
step_frame = Space
toggle_simulation = P
toggle_compact = G
tool_attribute = V
cycle_display_mode = H
increase_attr_value = ]
decrease_attr_value = [

[Colors]
Button = #264E70FF
ButtonHovered = #3B7A8CFF
```

### Example `set_config.ini`
Inside `sets/maze/set_config.ini`:

```ini
author=Samuel
description=Procedural labyrinth maze generation automaton

[Shortcuts]
maze_maker = G
rat_spawner = N
rat = O
static_maze = M
```
