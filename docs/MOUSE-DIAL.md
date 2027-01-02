# Mouse Dial

Run **Open Mouse Dial** or `switchblade ctl dial` to see eight shortcuts in the launcher. Press **F1** to practice a selection without running it.

[Watch Windows → Maximize](images/mouse-dial/mouse-dial.mp4?raw=true) · [Browse seven themes](#theme-packs) · [Add a theme](#add-a-theme)

## Hold a shortcut

1. In **Settings → Hotkeys**, assign **Open Mouse Dial** an unused key combination such as **Ctrl+Alt+D**. On macOS, try **Option+D**.
2. Press the shortcut, keep its modifiers down and move toward **Windows**. The inner mark follows your pointer and the nearest sector lights up. Continue outward to **Maximize**.
3. Release the modifiers to run the highlighted action. Move back to the center before releasing to cancel.

Tapping the shortcut leaves the dial open. Click a visible tool or action, drag outward, or hold **Shift** while aiming and release to choose. Sweep past a group’s last action to switch tools without returning to the center. **Esc** cancels. Typing or navigating with the keyboard disarms a pending release.

Switchblade uses its regular global shortcut registration and panel placement. On Plasma Wayland, approve the shortcut if prompted. A lone Shift works inside the dial. Global shortcuts follow the launcher’s recorder and desktop support. If the panel receives no modifier updates, use click or Return.

## Search and customize

Type to see up to eight launcher results. Press **Space** before typing to search files even when they’re excluded from general search. Clear the query to return to your layout and resume general search. If you’ve only pressed **Space**, press **Backspace** to leave file search.

Use **Tab**, **Shift+Tab** or **←/→** to cycle through available items, **↓** to enter related actions, **↑** to go back and **Return** to choose.

Use **Shift+arrow** to reach empty or unavailable slots. On macOS, substitute **Cmd** for **Ctrl** below.

| Action | Shortcut |
| --- | --- |
| Assign an app, command or file | Highlight a tool or outer action, type to search, select a result and press **Ctrl+Return**. |
| Restore one default | With the search empty, highlight the assignment and press **Ctrl+Backspace**. |
| Move a whole group | Highlight a tool and press **Ctrl+←/→**. |
| Change theme | Press **Page Up** or **Page Down**. |

Your theme and shortcuts live in [`mouse-launcher.tsv`](SYNC.md). Copy that file to another Switchblade config directory to transfer the layout. Unavailable targets keep their places. Older layouts load without the old mouse bindings. If another program edits the file, reopen the dial before saving.

## Theme packs

Arc is the default and the fallback when a saved theme is unavailable. Disc stays dark, Frost and Chrome stay light, and the other packs follow the system appearance. All packs respect [theme overrides](THEMES.md) and reduced motion. These examples show **Windows → Maximize**.

| Pack | Light background | Dark background |
| --- | :---: | :---: |
| **Arc**<br>Rounded wedges (default) | ![Arc, dark Windows wedge on light](images/mouse-dial/arc-light.webp) | ![Arc, light Windows wedge on dark](images/mouse-dial/arc-dark.webp) |
| **Disc**<br>Labeled sectors | ![Disc, mint selection on light](images/mouse-dial/disc-light.webp) | ![Disc, mint selection on dark](images/mouse-dial/disc-dark.webp) |
| **Frost**<br>Translucent ring | ![Frost, blue selection on light](images/mouse-dial/frost-light.webp) | ![Frost, blue selection on dark](images/mouse-dial/frost-dark.webp) |
| **Chrome**<br>Graduated bezel | ![Chrome, copper pointer on light](images/mouse-dial/chrome-light.webp) | ![Chrome, copper pointer on dark](images/mouse-dial/chrome-dark.webp) |
| **Outline**<br>Thin borders | ![Outline, dark strokes on light](images/mouse-dial/outline-light.webp) | ![Outline, light strokes on dark](images/mouse-dial/outline-dark.webp) |
| **Glow**<br>Illuminated selection | ![Glow, blue rim on light](images/mouse-dial/glow-light.webp) | ![Glow, blue rim on dark](images/mouse-dial/glow-dark.webp) |
| **Liquid Glass**<br>Glass hub and curved petals | ![Liquid Glass, light](images/mouse-dial/liquid-light.webp) | ![Liquid Glass, dark](images/mouse-dial/liquid-dark.webp) |

## Add a theme

Save a JSON array as `mouse-dial.json` beside `mouse-launcher.tsv` in [your config directory](SYNC.md). On Linux the default path is `~/.config/switchblade/mouse-dial.json`. Reopen the dial and press **Page Up** from Arc to try the last pack.

```json
[
  {
    "id": "lagoon",
    "name": "Lagoon",
    "metrics": { "shape": "liquid", "icon": 22, "gap": 3 },
    "colors": { "accent": "#176F74", "selected": "accent" },
    "dark": { "accent": "#77DAD6", "selected": "accent" }
  }
]
```

- Use a unique lowercase ID beginning with a letter, up to 32 letters, digits or hyphens. An existing ID replaces that pack. Glow uses `prism` because `glow` is reserved for older layouts.
- Start from the [bundled JSON](../assets/mouse-dial.json). Omitted metrics use the [shared defaults](../src/ui/design.blood). Set `mode` to `auto`, `light` or `dark`. In dark mode, `dark` replaces `colors` when present.
- Use `#RRGGBB` colors. You can also set `tile` to `hub`, `accent` to `ink` or `selected` to `accent`. Launcher color overrides still apply.
- Use a regular file of up to 64 KiB with at most 32 packs. If validation fails, the dial uses the bundled catalog and preserves the saved ID.

To change the bundled themes, edit [assets/mouse-dial.json](../assets/mouse-dial.json) and run `blood run tools/gen_dial_skins.blood`. Local themes need no build.

## Check a change

To open a hidden panel, use `switchblade ctl dial` or `switchblade run cmd:mouse_dial --reveal`. A plain `run` keeps the panel hidden. While the dial is open, `ctl inspect` reports `selected` as `null` until a tool is selected. For a related action, the index identifies its parent tool.

After a Linux build, run these checks from the checkout.

```sh
./scripts/test.sh src/dial/*_tests.blood
./scripts/test-linux-host.sh
./.build/switchblade --demo --motion-trace mouse_dial
./.build/switchblade --demo --light --headless-card dial-actions-arc --headless-render .build/arc-light.png
```

For the [gallery](#theme-packs), use the pack ID, such as `liquid` for Liquid Glass or `prism` for Glow. Use `--dark --headless-card dial-actions-arc-dark` for the dark variant. Save each capture as lossless WebP.
