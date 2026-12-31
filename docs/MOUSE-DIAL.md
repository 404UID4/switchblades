# Mouse Dial

**Hold the left mouse button still for 300 ms** while the resident launcher is hidden. When the wheel opens, release in place to leave it open and click a tool. You can also keep holding, aim, and release on a tool. The wheel is the first surface you see.

Change the delay in **Settings → General → Mouse Dial → Left Hold Delay**. Use the minus and plus controls for 25 ms steps from 150 to 1,500 ms. New layouts use **Left Hold**. Saved trigger choices, including **Off**, are preserved.

- Each logical point of pointer travel adds 5 ms during the first 100 ms and 20 ms thereafter. The extra wait is capped at 200 ms. A one-point nudge on each axis at 60 ms makes a 300 ms hold take 310 ms.
- Moving eight points from the press cancels the candidate until the next press. Travel and displacement both use the sum of absolute horizontal and vertical distances. Quick releases never bring up the launcher.
- The app underneath receives the primary press immediately. On KDE Wayland you can [request click cancellation in selected apps](DIAL-KDE.md#cancel-a-click-in-selected-apps) once the wheel opens. A dedicated button avoids conflicts with apps that act on press or long press.

You can also run **Open Mouse Dial**, assign it a shortcut in **Settings → Hotkeys**, or run `switchblade ctl dial`. These paths work with mouse activation off. Press the same shortcut again to dismiss the wheel.

Use **Settings → General → Mouse Dial → Try Dial** to rehearse selection with your layout and appearance. Practice starts immediately, ignores search input and reports the choice in the editor without executing it. Escape returns to the editor. See the [interaction specification and design references](MOUSE-DIAL-SPEC.md).

## Desktop support

| Desktop | Activation |
| --- | --- |
| Fedora KDE Plasma on Wayland | Left Hold requires the [matching KWin effect](DIAL-KDE.md). Middle, Back and Forward use a separately approved Plasma shortcut. |
| X11 | Left Hold uses the XInput extension. The dedicated buttons use a passive grab that can conflict with another binding. |
| Other Wayland sessions | Use **Open Mouse Dial** or bind the control command in the desktop. The compositor controls placement when pointer coordinates are unavailable. |
| macOS | Left Hold uses AppKit mouse monitors. Dedicated buttons need Privacy & Security → Accessibility permission. |
| Windows | Left Hold uses a passive Raw Input listener. Dedicated buttons use a mouse hook. |

Selecting **Middle**, **Back** or **Forward** reserves that button across applications, including its normal use for middle-click paste, browser tabs or navigation. Select **Off** or **Left Hold** to release it.

### Choose an action

- Tap a dedicated button to leave the wheel open. Click a tool or press and drag from the center.
- With a dedicated button, start moving right away. With Left Hold, wait for the wheel to appear. Aim toward a wedge. The highlighted wedge expands, and the center describes what will run. Release on the wedge for its primary action.
- Pull farther outward to reveal up to three additional actions. Sweep across them and release, or move back toward the center to return to the primary action.
- After aiming, release in the center or beyond the outer ring to cancel. Escape and focus loss also cancel. Hover alone never runs anything.
- Type to replace the wedges with the first eight ranked launcher results. Typing disarms a held mouse release. Clear the query to restore your layout. Press Return to choose the first result or the current selection.
- Use Left and Right or Tab and Shift+Tab to cycle through available choices. Down selects the first available outer action and Up returns to the inner ring. A keyboard selection disarms a held pointer release. Press Return to confirm.

### Make it yours

Click a wedge in the Settings preview. Choose **Primary** or one of its three outer positions, then search for an app, file or command. Pinned Favorites come first in the unfiltered picker. **Use Default** clears the selected override. Changing the primary gives you that item's contextual actions in any unassigned outer positions.

| Direction | Tool | Primary | Outer actions |
| --- | --- | --- | --- |
| NNE | Clipboard | Open clipboard history | Snippets, Paste Deck, New Snippet |
| ENE | Windows | Center the window | Left Half, Maximize, Right Half |
| ESE | Media | Play or pause | Previous, Mute, Next |
| SSE | Scratchpad | Open Scratchpad | New Snippet, Translate, Dictionary |
| SSW | Files | Search files | Copy Latest, Open Latest, Trash |
| WSW | Emoji | Browse emoji | GIFs, Pick Color, Screen OCR |
| WNW | Timer | Start a 25-minute timer | 5 min, Timers, 45 min |
| NNW | Search | Open the full launcher | Dictionary, Calc History, Quicklinks |

Scratchpad and Emoji are the two starting positions for personal favorites. All eight wedges are editable. **Move Left** and **Move Right** carry the primary and its actions together. **Reset Layout** keeps the selected trigger, hold delay and skin.

The launcher saves exact catalog identifiers under `mouse-launcher.tsv` in the Switchblade configuration directory. Files and commands can be machine-specific. A missing item retains its position until it returns or you choose a replacement. The v2 file adds the activation delay. The first successful edit of a v1 file saves it as v2. The loader rejects malformed layouts and future schema versions. Saving checks for an intervening edit. Demo and headless sessions keep edits in memory.

## Appearance and extension points

**Glow** uses a dark selection with cyan and amber light along the rim. **Outline** uses contrasting borders, fewer graduations, tighter corners and shorter motion. Both follow Switchblade's light or dark appearance and [theme colors](THEMES.md). Reduced motion snaps the geometry into place.

The implementation lives in [src/dial](../src/dial). Keep new skins on the presentation side of these boundaries.

| Module | Responsibility |
| --- | --- |
| `dial_skin` | Resolve a `DialSkinKind` and the active palette into `DialSkin`. Validate the metrics and choose readable foregrounds. |
| `dial_geometry`, `dial_gesture`, `dial_hold` | Project moving boundaries and action arcs in logical points, hit-test the same sectors, and track ownership of the press. |
| `dial_paint`, `view_dial` | Encode arcs, glows, ticks, text and icons for the panel and the Settings preview. The native icon atlases cache rotated label masks. |
| `dial_config`, `dial_catalog`, `dial_model` | Store overrides, resolve stable targets and snapshot labels and available actions when opening or searching. |
| `dial_input`, `dial_navigation`, `dial_app` | Translate host events, check the selected target again and hand it to Switchblade's existing action and confirmation handlers. |
| `dial_settings`, `dial_settings_view`, `dial_inspect` | Edit and preview the layout, publish control-socket targets and exercise motion at 120 Hz. |

To add a built-in skin, define a new kind and a resolver branch in [dial_skin.blood](../src/dial/dial_skin.blood). Start with `DialMetrics {}` and override the desired radii, angular span, gutters, corners, typography, icon weight, tick spacing, glow, borders and spring durations. Primary wedges expand to at most 84° so neighbors retain at least 3° of clearance around their resting directions. The outer fan can span up to 90°. Keep the radii ordered and the action ring inside the panel's safe area. Invalid metrics fall back to the defaults. Add a stable serialization key, a Settings option and coverage in the geometry, contrast and persistence tests. A future pack reader can populate this same data structure. This version accepts color overrides in `theme.toml` and ships both layout styles in the binary.

The desktop adapters implement `Input.dial_bind` and `Panel.dial_panel`. Press, movement, release and cancellation carry the gesture generation. Positions arrive as signed logical offsets from the actual center after placement. The final release includes its own point so coalesced movement cannot change the result. A stale release cannot take ownership of a new gesture.

## Check a change

Use the normal build command for the host, then run the following from the checkout on Linux.

```sh
./scripts/test.sh src/dial/*_tests.blood
./scripts/test-linux-host.sh
./.build/switchblade --demo --motion-trace mouse_dial
./.build/switchblade --demo --headless-card dial-actions --headless-render /tmp/dial.png
./.build/switchblade --demo --headless-card dial-search --headless-query clipboard --headless-render /tmp/dial-search.png
./.build/switchblade --demo --headless-mode settings --settings-page mouse-dial --headless-render /tmp/dial-settings.png
```

Other fixtures include `dial`, `dial-tool`, `dial-timer`, `dial-practice`, `dial-actions-dark` and `dial-actions-outline`. The fixtures use synthetic data on an opaque proof background. Live panels use the desktop host's transparent surface.
