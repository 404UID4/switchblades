# Mouse Dial on Linux

## Left Hold on Fedora KDE Wayland

With Switchblade running in the background, hold the primary button still for 300 ms. Release in place to keep the wheel open, or aim at a tool after it appears and release to choose it. An ordinary click or a drag begun before activation leaves the launcher hidden. By default the foreground app receives the press and release. You can [opt in to click cancellation](#cancel-a-click-in-selected-apps) for specific native Wayland apps.

The pointer stays unchanged during the wait. The first visible frame contains the wheel without a rectangular launcher background. On monitors with enough room for the ring, Switchblade centers it on the pointer even when the transparent window margins extend past an edge.

**Left Hold** is the default for new layouts. Set the delay under **Settings → General → More → Mouse Dial → Left Hold Delay**. Saved button selections, including **Off**, stay in effect until you change them.

KWin delivers button transitions through the [Switchblade Left Hold desktop effect](../assets/linux/kwin/left-hold/README.md). This small native extension runs inside the compositor. It is inactive until Switchblade subscribes, uses no mouse grab and requires no button remap or portal shortcut. KWin checks the [effect plugin version](https://github.com/KDE/kwin/blob/v6.8.4/src/effect/effectloader.cpp#L275-L283) when it loads. Build the effect on the target Fedora release using the [matching development package](https://packages.fedoraproject.org/pkgs/kwin/kwin-devel/index.html).

Choose a style in **Settings → General → More → Mouse Dial → Theme Pack**. [Arc and seven other packs](MOUSE-DIAL.md#theme-packs) are built in. Use the arrows to switch and **Try Dial** to practice.

### Install from the launcher RPM and effect source RPM

For Left Hold, run the package-installed `/usr/bin/switchblade`. The effect checks that the running executable matches this root-owned file. Restart the launcher after an upgrade. If you run a portable build, use **Open Mouse Dial**, a keyboard shortcut or a dedicated mouse button.

Run these commands in the directory containing both packages. The [builddep command](https://dnf5.readthedocs.io/en/latest/dnf5_plugins/builddep.8.html) installs build dependencies. Build as your regular user.

```sh
sudo dnf install rpm-build dnf5-plugins
sudo dnf builddep ./switchblade-kwin-left-hold-1.1-2.src.rpm
rpmbuild --rebuild --define "_rpmdir $PWD/rpms" ./switchblade-kwin-left-hold-1.1-2.src.rpm
sudo dnf install ./switchblade-0.1.0-linux-x64.rpm ./rpms/x86_64/switchblade-kwin-left-hold-1.1-2*.x86_64.rpm
```

If an earlier local build already has the same version and release, use `sudo dnf reinstall ./switchblade-0.1.0-linux-x64.rpm` to replace it. Start a fresh Plasma session and run `switchblade --background`. Select **Left Hold** if your previous configuration used another trigger. If KWin cannot load the effect, use **Open Mouse Dial**, your configured shortcut or `switchblade ctl dial`. After an incompatible KWin upgrade, rebuild the companion with updated headers and reinstall it.

### Cancel a click in selected apps

**Experimental, off by default.** KWin delivers the press immediately. Once Switchblade recognizes the hold and creates the wheel surface, it asks KWin to end pointer focus for that press. A cooperating app cancels its click. KWin processes the real release and restores pointer focus. Ordinary clicks and drags never wait for a decision, and Switchblade never replays a click.

1. Use the 1.1 effect and the matching launcher. With the target app open, run the following command, click its window and find `resourceClass` in [KWin's response](https://github.com/KDE/kwin/blob/v6.8.4/src/dbusinterface.cpp).

   ```sh
   busctl --user call org.kde.KWin /KWin org.kde.KWin queryWindowInfo
   ```

2. Quit the running Switchblade instance. Replace the example below with the exact, case-sensitive value and start a fresh instance. For several apps, separate IDs with commas and no spaces. IDs can contain ASCII letters, digits, dots, underscores and hyphens. There is no wildcard.

   ```sh
   SWITCHBLADE_KDE_CANCEL_CLICK_APPS=org.example.TestApp switchblade --background
   ```

3. Test on a harmless button that takes effect on release. Click it once, drag away, then hold still until the wheel appears. Release in the center and press Escape. The button should stay unpressed, and the next click should work once. Remove the app from the list if it activates or stays pressed. To turn off cancellation, quit Switchblade and restart it with `env -u SWITCHBLADE_KDE_CANCEL_CLICK_APPS switchblade --background`.

The [Wayland pointer protocol](https://github.com/wayland-mirror/wayland/blob/main/protocol/wayland.xml#L2212-L2224) describes clearing button state without activation on a standalone leave. Some apps generate their own release when the pointer leaves. Actions already taken on press or during a long press cannot be undone. A release that reaches KWin before the request still goes through. While focus is clear, the original app also stops receiving motion, scrolling and additional button events.

Only the original top-level surface of a listed native Wayland app is eligible. XWayland windows, subsurfaces, popups, decorations, pointer constraints and active drag-and-drop operations keep normal delivery. An older effect falls back to passive Left Hold. Use a dedicated button or a shortcut where accidental activation could matter.

### Check the gesture

1. Check that quick clicks, double clicks and dragging a file work normally while Switchblade stays hidden.
2. Hold on empty desktop space, release after the wheel appears and click a tool. Try near a monitor edge at different display scales.
3. Hold again, move eight logical points before the delay expires and stop. The wheel should stay closed until a fresh press.
4. Choose **Off**, then **Left Hold**. Check that Escape cancels a visible wheel and that locking the session cancels a pending hold.

### Check window actions

Assign **Maximize** and **Restore** to the dial. Maximize a window, then open the dial again and restore it. Each window keeps its own previous frame, even when two windows belong to the same app.

On a multi-monitor desktop, try **Next Display**, **Previous Display** and **Display Below**. The dial opens on the pointer's monitor. Window commands act on the window captured at the start of the gesture and respect the destination monitor's usable area.

## Dedicated buttons

Choose **Middle**, **Back** or **Forward** to reserve that button across the desktop, including its usual browser or middle-click behavior.

Approve the **Switchblade Dial (dedicated mouse button)** global shortcut in the Plasma dialog and keep its proposed **Ctrl+Shift+F9** assignment. When Switchblade asks you to test the binding, hold the selected button, move the pointer visibly, then release. The trial ends after 30 seconds. Switchblade restores the button if the trial fails and reports a reason on standard error. A new resident process or a change of button starts a new trial.

After the binding is ready, tap to open the wheel for a click, or hold and move to choose a wedge. Pull outward for the second ring and release to choose an action. Type to search from the wheel and press Escape to dismiss the dial. The ring fits within the current monitor's work area and maintains its pointer offset when positioned near an edge. The center, left, right and maximize actions target the foreground window captured when the gesture began.

## Requirements and diagnostics

The dedicated button integration uses `xdg-desktop-portal-kde` for the global shortcut, KWin’s [button remapping](https://github.com/KDE/kwin/blob/master/src/plugins/buttonrebinds/buttonrebindsfilter.cpp) for the dedicated button, and the [KWin scripting API](https://develop.kde.org/docs/plasma/kwin/api/) for cursor and work area coordinates. The [bundled QML helper](../assets/linux/kwin/Dial.qml) talks to Switchblade over Plasma’s [session bus](https://github.com/KDE/plasma-workspace/blob/master/components/dbus/dbusconnection.h). Use the following checks to confirm that the active session and tools are available.

```sh
printf '%s %s\n' "$XDG_SESSION_TYPE" "$XDG_CURRENT_DESKTOP"
command -v kreadconfig6 kwriteconfig6
busctl --user status org.kde.KWin
busctl --user status org.freedesktop.portal.Desktop
switchblade --doctor
```

The QML cursor helper is bundled in Switchblade. It loads into KWin only while the binding is active and samples the cursor during a held gesture. A button already assigned in Plasma System Settings is left in place. If the portal declines the chord, check its global shortcut entry in **System Settings → Keyboard → Shortcuts**, assign **Ctrl+Shift+F9** if available, then select **Off** and re-enable your button in Switchblade.

**Open Mouse Dial** opens the dial from Switchblade's command list on desktops where a global mouse binding is unavailable. X11 works independently of the Plasma portal. Left Hold requires XInput 2.1 and `libxcb-xinput.so.0`. Its dedicated mouse buttons use a passive grab.

## Restore a dedicated button

Select **Off** or quit Switchblade to return the button to its ordinary function. A process guard also restores Switchblade's binding after a launcher crash. If the whole user session exits abruptly before cleanup, the next time the binding is enabled Switchblade uses the journal at `${XDG_STATE_HOME:-$HOME/.local/state}/switchblade/dial-kde.lock` to retry. A newer Plasma mapping takes precedence during cleanup.

To check a suspected leftover assignment after quitting Switchblade, read the button named by the journal. For example, for Middle Button use the following command.

```sh
kreadconfig6 --file kcminputrc --group ButtonRebinds --group Mouse --key MiddleButton
```

If the journal names that button and it is still set to Switchblade's `Key,Ctrl+Shift+F9` assignment, you can restore it manually. Substitute `BackButton` or `ForwardButton` when appropriate.

```sh
kwriteconfig6 --file kcminputrc --group ButtonRebinds --group Mouse --key MiddleButton --delete --notify
```

`scripts/test-linux-host.sh` exercises the gesture stream, portal and binding restoration with headless fixtures.
