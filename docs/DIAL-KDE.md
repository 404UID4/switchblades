# Mouse Dial on Linux

## Left Hold on Fedora KDE Wayland

With Switchblade running in the background, hold the primary button still for 300 ms. Release in place to keep the wheel open, or aim at a tool after it appears and release to choose it. An ordinary click or a drag begun before activation leaves the launcher hidden. The original application still receives pointer events, including on a recognized hold. Avoid holding over an item whose own click or drag would cause an unwanted action.

**Left Hold** is the default for new layouts. Set the delay under **Settings → General → Mouse Dial → Left Hold Delay**. Saved button selections, including **Off**, stay in effect until you change them.

KWin delivers button transitions through the [Switchblade Left Hold desktop effect](../assets/linux/kwin/left-hold/README.md). This small native extension runs inside the compositor. It is inactive until Switchblade subscribes, uses no mouse grab and requires no button remap or portal shortcut. KWin checks the [effect plugin version](https://github.com/KDE/kwin/blob/v6.8.4/src/effect/effectloader.cpp#L275-L283) when it loads. Build the effect on the target Fedora release using the [matching development package](https://packages.fedoraproject.org/pkgs/kwin/kwin-devel/index.html).

### Install from the launcher RPM and effect source RPM

Run these commands in the directory containing both packages. The [builddep command](https://dnf5.readthedocs.io/en/latest/dnf5_plugins/builddep.8.html) installs build dependencies. Build as your regular user.

```sh
sudo dnf install rpm-build dnf5-plugins
sudo dnf builddep ./switchblade-kwin-left-hold-1.0-1.src.rpm
rpmbuild --rebuild --define "_rpmdir $PWD/rpms" ./switchblade-kwin-left-hold-1.0-1.src.rpm
sudo dnf install ./switchblade-0.1.0-linux-x64.rpm ./rpms/x86_64/switchblade-kwin-left-hold-1.0-1*.x86_64.rpm
```

If an earlier local build already has the same version and release, use `sudo dnf reinstall ./switchblade-0.1.0-linux-x64.rpm` to replace it. Start a fresh Plasma session and run `switchblade --background`. Select **Left Hold** if your previous configuration used another trigger. If KWin cannot load the effect, use **Open Mouse Dial**, your configured shortcut or `switchblade ctl dial`. After an incompatible KWin upgrade, rebuild the companion with updated headers and reinstall it.

### Check the gesture

1. Check that quick clicks, double clicks and dragging a file work normally while Switchblade stays hidden.
2. Hold on empty desktop space, release after the wheel appears and click a tool. Try near a monitor edge at different display scales.
3. Hold again, move eight logical points before the delay expires and stop. The wheel should stay closed until a fresh press.
4. Choose **Off**, then **Left Hold**. Check that Escape cancels a visible wheel and that locking the session cancels a pending hold.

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
