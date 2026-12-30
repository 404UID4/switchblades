# Mouse Dial on Linux

On Fedora KDE Plasma Wayland, start the resident launcher with `switchblade --background`. The mouse binding starts **Off**. Choose Middle, Back or Forward in **Settings → General → Mouse Dial**. While enabled, the selected button is reserved for Switchblade across the desktop, including its usual browser or middle-click behavior.

Approve the **Switchblade Dial (dedicated mouse button)** global shortcut in the Plasma dialog and keep its proposed **Ctrl+Shift+F9** assignment. When Switchblade asks you to test the binding, hold the selected button, move the pointer visibly, then release. The trial ends after 30 seconds. Switchblade restores the button if the trial fails and reports a reason on standard error. A new resident process or a change of button starts a new trial.

After the binding is ready, tap to open the wheel for a click, or hold and move to choose a wedge. Pull outward for the second ring and release to choose an action. Type to search from the wheel and press Escape to dismiss the dial. The ring fits within the current monitor's work area and maintains its pointer offset when positioned near an edge. The center, left, right and maximize actions target the foreground window captured when the gesture began.

## Requirements and diagnostics

The KDE integration uses `xdg-desktop-portal-kde` for the global shortcut, KWin’s [button remapping](https://github.com/KDE/kwin/blob/master/src/plugins/buttonrebinds/buttonrebindsfilter.cpp) for the dedicated button, and the [KWin scripting API](https://develop.kde.org/docs/plasma/kwin/api/) for cursor and work area coordinates. The [bundled QML helper](../assets/linux/kwin/Dial.qml) talks to Switchblade over Plasma’s [session bus](https://github.com/KDE/plasma-workspace/blob/master/components/dbus/dbusconnection.h). Use the following checks to confirm that the active session and tools are available.

```sh
printf '%s %s\n' "$XDG_SESSION_TYPE" "$XDG_CURRENT_DESKTOP"
command -v kreadconfig6 kwriteconfig6
busctl --user status org.kde.KWin
busctl --user status org.freedesktop.portal.Desktop
switchblade --doctor
```

The helper is bundled in Switchblade. It loads into KWin only while the binding is active and samples the cursor during a held gesture. A button already assigned in Plasma System Settings is left in place. If the portal declines the chord, check its global shortcut entry in **System Settings → Keyboard → Shortcuts**, assign **Ctrl+Shift+F9** if available, then select **Off** and re-enable your button in Switchblade.

**Open Mouse Dial** opens the dial from Switchblade's command list on desktops where a global mouse binding is unavailable. X11 uses a passive mouse button grab and works independently of the Plasma portal.

## Restore a button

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
