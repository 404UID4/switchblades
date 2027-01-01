# Mouse Dial

Run **Open Mouse Dial** or `switchblade ctl dial` to see eight shortcuts in the launcher. Press **F1** to practice a selection without running it.

[Watch the keyboard and pointer demo](images/mouse-dial/mouse-dial.mp4?raw=true) · [Browse the eight themes](#theme-packs)

## Hold a shortcut

1. In **Settings → Hotkeys**, assign **Open Mouse Dial** an unused key combination such as **Ctrl+Alt+D**. On macOS, try **Option+D**.
2. Press the shortcut and keep its modifiers down. Move to **Clipboard** for history, or continue outward to **Paste Deck**.
3. Release the modifiers to run the highlighted action. Move back to the center before releasing to cancel.

Tapping the shortcut leaves the dial open. Click a tool, drag to an outer action, or hold **Shift** while aiming and release to choose. **Esc** cancels. Typing or navigating with the keyboard disarms a pending release.

Switchblade uses its regular global shortcut registration and panel placement. On Plasma Wayland, approve the shortcut if prompted. A lone Shift works inside the dial. Global shortcuts follow the launcher’s recorder and desktop support. If the panel receives no modifier updates, use click or Return.

## Search and customize

Type to see up to eight launcher results. Press **Space** before typing to search files even when they’re excluded from general search. Use **Tab**, **Shift+Tab** or **←/→** to cycle through available items, **↓** to enter related actions, **↑** to go back and **Return** to choose. Clear the query to return to your layout.

Use **Shift+arrow** to reach empty or unavailable slots. On macOS, substitute **Cmd** for **Ctrl** below.

| Action | Shortcut |
| --- | --- |
| Assign an app, command or file | Highlight a tool or outer action, type to search, select a result and press **Ctrl+Return**. |
| Restore one default | With the search empty, highlight the assignment and press **Ctrl+Backspace**. |
| Move a whole group | Highlight a tool and press **Ctrl+←/→**. |
| Change theme | Press **Page Up** or **Page Down**. |

Your theme and shortcuts live in [`mouse-launcher.tsv`](SYNC.md). Copy that file to another Switchblade config directory to transfer the layout. Unavailable targets keep their places. Older layouts load without the old mouse bindings. If another program edits the file, reopen the dial before saving.

## Theme packs

Arc is the default. Disc stays dark, Frost and Chrome stay light, and the other packs follow the system appearance. All eight respect [theme overrides](THEMES.md) and reduced motion. These examples show **Windows → Maximize**.

| Pack | Light background | Dark background |
| --- | :---: | :---: |
| **Arc**<br>Rounded wedges (default) | ![Arc, dark Windows wedge on light](images/mouse-dial/arc-light.webp) | ![Arc, light Windows wedge on dark](images/mouse-dial/arc-dark.webp) |
| **Orbit**<br>Circular buttons | ![Orbit, violet Windows button on light](images/mouse-dial/orbit-light.webp) | ![Orbit, violet Windows button on dark](images/mouse-dial/orbit-dark.webp) |
| **Tiles**<br>Color-coded shortcuts | ![Tiles, dark selection ring on light](images/mouse-dial/tiles-light.webp) | ![Tiles, light selection ring on dark](images/mouse-dial/tiles-dark.webp) |
| **Disc**<br>Labeled sectors | ![Disc, mint selection on light](images/mouse-dial/disc-light.webp) | ![Disc, mint selection on dark](images/mouse-dial/disc-dark.webp) |
| **Frost**<br>Translucent ring | ![Frost, blue selection on light](images/mouse-dial/frost-light.webp) | ![Frost, blue selection on dark](images/mouse-dial/frost-dark.webp) |
| **Chrome**<br>Graduated bezel | ![Chrome, copper pointer on light](images/mouse-dial/chrome-light.webp) | ![Chrome, copper pointer on dark](images/mouse-dial/chrome-dark.webp) |
| **Outline**<br>Thin borders | ![Outline, dark strokes on light](images/mouse-dial/outline-light.webp) | ![Outline, light strokes on dark](images/mouse-dial/outline-dark.webp) |
| **Glow**<br>Illuminated selection | ![Glow, blue rim on light](images/mouse-dial/glow-light.webp) | ![Glow, blue rim on dark](images/mouse-dial/glow-dark.webp) |

## Appearance and extension points

Register a pack in [dial_skin.blood](../src/dial/dial_skin.blood). Define its `DialMetrics` in [design.blood](../src/ui/design.blood) and colors in [theme.blood](../src/ui/theme.blood). Rendering and hit testing share the same [geometry](../src/dial/dial_geometry.blood). Keep gesture handling independent of the pack.

## Check a change

After a Linux build, run these checks from the checkout.

```sh
./scripts/test.sh src/dial/*_tests.blood
./scripts/test-linux-host.sh
./.build/switchblade --demo --motion-trace mouse_dial
./.build/switchblade --demo --light --headless-card dial-actions-arc --headless-render .build/arc-light.png
```

For the [gallery](#theme-packs), substitute the lowercase pack name. Use `--dark --headless-card dial-actions-arc-dark` for the dark variant. Save each capture as lossless WebP.
