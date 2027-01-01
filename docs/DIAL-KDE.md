# Mouse Dial on KDE Plasma

With Switchblade running, **Open Mouse Dial** and `switchblade ctl dial` work without a mouse binding. For a global trigger, go to **Settings → General → More → Mouse Dial** and choose **Left Hold** or a [dedicated button](#dedicated-buttons).

[Gestures and themes](MOUSE-DIAL.md) · [Other desktops](MOUSE-DIAL.md#desktop-support)

## Left Hold on Fedora KDE Wayland

Left Hold needs the package-installed `/usr/bin/switchblade` and the [desktop effect](../assets/linux/kwin/left-hold/README.md) built for your KWin version. The effect checks the running executable against the root-owned launcher. It listens only while Switchblade subscribes. No button remap or shortcut approval is needed.

### Install from the launcher RPM and effect source RPM

Use a directory containing one launcher RPM and the effect source RPM. Run `rpmbuild` as your regular user. To build directly from a checkout, follow the [effect build instructions](../assets/linux/kwin/left-hold/README.md#build-on-fedora-kde).

```sh
sudo dnf install rpm-build dnf5-plugins
sudo dnf builddep ./switchblade-kwin-left-hold-1.1-2.src.rpm
rpmbuild --rebuild --define "_rpmdir $PWD/rpms" ./switchblade-kwin-left-hold-1.1-2.src.rpm
sudo dnf install ./switchblade-*-linux-x64.rpm ./rpms/x86_64/switchblade-kwin-left-hold-1.1-2*.x86_64.rpm
```

Start a new Plasma session, run `switchblade --background` and select **Left Hold**. Restart Switchblade after upgrading the launcher. If a KWin upgrade breaks the effect, rebuild it with matching `kwin-devel` headers and reinstall it.

### Check the gesture

Quick clicks, double-clicks and drags should leave the dial closed. On empty desktop space, hold still for 300 ms, release, then click a tool. Test near an edge on each display. Press Escape to cancel.

### Check window actions

Assign **Restore** to an outer slot. Try **Windows → Maximize**, then **Restore** on two windows from the same app. Each should recover its own frame. Display moves should use the destination’s work area and act on the window captured when the gesture began.

### Cancel a click in selected apps

**Experimental and off by default.** The app receives the press immediately. Once the wheel opens, the 1.1 effect can ask a native Wayland app to cancel the click by temporarily clearing pointer focus. This cannot undo a press or long-press action. Some apps still activate on release. Use a shortcut or dedicated button if that matters.

1. Run the command below, click the target window and copy its `resourceClass`.

   ```sh
   busctl --user call org.kde.KWin /KWin org.kde.KWin queryWindowInfo
   ```

2. Quit Switchblade. Replace the example with the exact, case-sensitive ID. Separate multiple IDs with commas and no spaces.

   ```sh
   SWITCHBLADE_KDE_CANCEL_CLICK_APPS=org.example.TestApp switchblade --background
   ```

3. Test a harmless button that acts on release. Hold until the dial opens, release in place, then press Escape. The button should stay idle and the next click should work once. If it activates or stays pressed, remove that ID and restart.

Only listed top-level native Wayland windows qualify. XWayland, popups, subsurfaces, decorations, constrained pointers and active drags keep normal input. To disable cancellation, quit and restart with `env -u SWITCHBLADE_KDE_CANCEL_CLICK_APPS switchblade --background`.

## Dedicated buttons

**Middle**, **Back** and **Forward** reserve the chosen button across apps. Switchblade leaves existing Plasma assignments alone.

1. Approve **Switchblade Dial (dedicated mouse button)** in Plasma and keep **Ctrl+Shift+F9**.
2. Within 30 seconds of the prompt, hold the chosen button, move the pointer visibly and release. A failed trial restores the button. Repeat after restarting Switchblade or changing buttons.

## Requirements and diagnostics

Check the session, KWin, the shortcut portal and the configuration tools.

```sh
printf '%s %s\n' "$XDG_SESSION_TYPE" "$XDG_CURRENT_DESKTOP"
command -v kreadconfig6 kwriteconfig6
busctl --user status org.kde.KWin
busctl --user status org.freedesktop.portal.Desktop
switchblade --doctor
```

If Plasma declines the shortcut, check **System Settings → Keyboard → Shortcuts**. Assign **Ctrl+Shift+F9** if available, then select **Off** and re-enable the button in Switchblade.

## Restore a dedicated button

Select **Off** or quit Switchblade. After an interrupted session, Switchblade retries cleanup on the next activation using `${XDG_STATE_HOME:-$HOME/.local/state}/switchblade/dial-kde.lock`. It preserves newer Plasma mappings.

For manual recovery, quit Switchblade and check the button named in that journal. Substitute `BackButton` or `ForwardButton` for `MiddleButton` as appropriate.

```sh
kreadconfig6 --file kcminputrc --group ButtonRebinds --group Mouse --key MiddleButton
```

Only if the journal names that button **and** the value is still `Key,Ctrl+Shift+F9`, remove the stale assignment.

```sh
kwriteconfig6 --file kcminputrc --group ButtonRebinds --group Mouse --key MiddleButton --delete --notify
```
