# Mouse Dial

Mouse Dial puts eight shortcuts around your pointer. To maximize a window, open the dial, aim at **Windows**, slide outward to **Maximize** and release.

Start with **Settings → General → More → Mouse Dial → Try Dial**. Practice shows your selection without running it. Press Escape to return to Settings.

## Open the dial

- **Left Hold** is the default for new layouts. With Switchblade running in the background, hold the left button still for **300 ms**. Nothing appears during the wait. Small movements extend it and a drag cancels it. Near a screen edge, the dial shifts just enough to fit.
- **Keyboard or command** — run **Open Mouse Dial**, assign it a shortcut in **Settings → Hotkeys**, or use `switchblade ctl dial`. These work with the mouse trigger set to **Off**.
- **Middle, Back or Forward** — tap to open, or hold and aim immediately. This reserves the button across apps. Choose **Off** or **Left Hold** to restore its usual behavior.

The app under the pointer receives the left press immediately and may still act on it. For actions where that matters, use a shortcut or dedicated button. [KDE click cancellation](DIAL-KDE.md#cancel-a-click-in-selected-apps) is experimental and off by default.

## Choose an action

| To | Do this |
| --- | --- |
| Run a primary action | Aim at a wedge and release. For click selection, release in place when the dial opens, then click a wedge. |
| See related actions | Move farther out to reveal up to three choices. Release on one to run it. |
| Search | Type to show up to eight launcher results. Clear the query to restore your layout. |
| Navigate by keyboard | Cycle with ←/→ or Tab/Shift+Tab. Press ↓ for outer actions, ↑ to go back and Return to confirm. |
| Cancel | Press Escape, switch focus, or move back to the center after aiming and release. |

<details>
<summary>Watch Clipboard → Paste Deck in slow motion</summary>

![Moving through Clipboard reveals three actions. The pointer selects Paste Deck.](images/mouse-dial/clipboard.gif)

</details>

## Make it yours

Open **Settings → General → More → Mouse Dial**. Select a wedge in the preview, choose **Primary** or an outer position, then search for an app, file or command.

- **Use Default** clears one assignment. **Move Left** and **Move Right** move the whole wedge. **Reset Layout** keeps your trigger, delay and theme.
- **Left Hold Delay** adjusts in 25 ms steps from 150 to 1,500 ms. Saved triggers, including **Off**, stay in effect.
- Tiny movements add 5 ms per logical point in the first 100 ms and 20 ms after that, up to 200 ms extra. Moving eight points from the press cancels the hold.
- [`mouse-launcher.tsv`](SYNC.md) stores the layout. Missing targets keep their positions so they work again when available.

## Desktop support

| Desktop | Mouse activation |
| --- | --- |
| KDE Plasma on Wayland | Left Hold needs the [matching KWin effect and installed launcher](DIAL-KDE.md). [Dedicated buttons](DIAL-KDE.md#dedicated-buttons) need Plasma shortcut approval. |
| Other Wayland sessions | Use the command or a desktop shortcut. The compositor may control placement. |
| X11 | Left Hold requires XInput 2.1 and `libxcb-xinput.so.0`. A dedicated button can conflict with another binding. |
| macOS | Dedicated buttons require Accessibility permission. |
| Windows | Left Hold uses Raw Input. Dedicated buttons use a mouse hook. |

## Theme packs

Use the **Theme Pack** arrows to preview each style. Disc stays dark. Frost and Chrome stay light. The rest follow the system appearance. All eight support [theme colors](THEMES.md) and reduced motion.

[Watch the 19-second demo](images/mouse-dial/mouse-dial.mp4?raw=true) with sample data and a simulated pointer. Each image below shows **Windows → Maximize**.

| Pack | Light background | Dark background |
| --- | :---: | :---: |
| **Arc**<br>Rounded wedges (default) | ![Arc, dark Windows wedge on light](images/mouse-dial/arc-light.png) | ![Arc, light Windows wedge on dark](images/mouse-dial/arc-dark.png) |
| **Orbit**<br>Circular buttons | ![Orbit, violet Windows button on light](images/mouse-dial/orbit-light.png) | ![Orbit, violet Windows button on dark](images/mouse-dial/orbit-dark.png) |
| **Tiles**<br>Color-coded shortcuts | ![Tiles, dark selection ring on light](images/mouse-dial/tiles-light.png) | ![Tiles, light selection ring on dark](images/mouse-dial/tiles-dark.png) |
| **Disc**<br>Labeled sectors | ![Disc, mint selection on light](images/mouse-dial/disc-light.png) | ![Disc, mint selection on dark](images/mouse-dial/disc-dark.png) |
| **Frost**<br>Translucent ring | ![Frost, blue selection on light](images/mouse-dial/frost-light.png) | ![Frost, blue selection on dark](images/mouse-dial/frost-dark.png) |
| **Chrome**<br>Graduated bezel | ![Chrome, copper pointer on light](images/mouse-dial/chrome-light.png) | ![Chrome, copper pointer on dark](images/mouse-dial/chrome-dark.png) |
| **Outline**<br>Thin borders | ![Outline, dark strokes on light](images/mouse-dial/outline-light.png) | ![Outline, light strokes on dark](images/mouse-dial/outline-dark.png) |
| **Glow**<br>Illuminated selection | ![Glow, blue rim on light](images/mouse-dial/glow-light.png) | ![Glow, blue rim on dark](images/mouse-dial/glow-dark.png) |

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

For the [gallery](#theme-packs), substitute the lowercase pack name. Use `--dark --headless-card dial-actions-arc-dark` for the dark variant. Crop each 1500 × 920 frame to 720 × 680 at (440, 92) and save it under [images/mouse-dial](images/mouse-dial/).
