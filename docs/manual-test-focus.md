# Manual tests: summoned panel keyboard focus (#74)

The launcher panel is a non-activating `NSPanel` that still becomes key (Spotlight / Raycast
style): showing it no longer depends on macOS activating Switchblade, so the app you came from stays
the active app and keeps its menu bar. One main-runloop turn after every show Switchblade checks
`isKeyWindow`; a panel that is not key gets `makeKeyAndOrderFront:` once more and the retry is
written to the in-memory log. Until that check has run, losing focus does not dismiss the panel.

## What is not proven yet

None of this can be proven headlessly: the unit tests cover the retry state machine and pin the
native code, but no test creates a window. Three things rest on how macOS behaves and are only
settled by the checks below. Each fails in a recognisable way, so please note which one you see.

| Assumption | Checked in | If it is wrong you see |
|---|---|---|
| macOS lets a non-activating panel take key while another app holds Secure Event Input (a focused password field). | §1 | The panel is on screen but typing goes to the password field, and the log has a `key=false` line. |
| When the first attempt misses, one more `makeKeyAndOrderFront:` a runloop turn later takes key. | §2 | A `key=false` line in the log, and the panel hides by itself shortly after appearing. |
| Hiding the panel hands key back to the previous app's text field in time for paste-back (70 ms). | §3 | The panel hides but nothing is pasted, or the paste lands somewhere else. |

Run these on a real Mac with a signed build (`./scripts/build.sh`, then `./scripts/run.sh`),
Accessibility granted.

Read the log at any point with:

```sh
./.build/switchblade ctl logs --limit 20
```

A normal summon writes nothing. A summon whose first attempt did not take key writes exactly one
line:

```
switchblade: panel not key on next runloop turn; retried makeKeyAndOrderFront (key=true)
```

`key=false` means the retry did not take key either; the panel then hides itself once the 180 ms
summon grace ends, as any panel without key does.

## 1. Password fields (Secure Event Input)

Check that Secure Event Input is really on before each case: with the password field focused, this
prints a line (it prints nothing when secure input is off):

```sh
ioreg -l -w 0 | grep kCGSSessionSecureInputPID
```

Two limits to know before judging the results:

- Secure Event Input switches the #156 key hold off, because Switchblade cannot see keys while it
  is on. Letters pressed after the hotkey but before the panel is on screen still go to the
  password field. That is expected; the fix is about keys pressed once the panel is up.
- If the hotkey does not summon the panel at all from a password field, macOS is withholding the
  hotkey, which is a different problem from #74. Note it, set a hotkey that includes `⌘` in
  Settings, and repeat.

- [ ] **Safari:** focus a login page's password field, press the summon hotkey, wait until the
      panel is on screen, then type `safari`. Every letter is in Switchblade's search field, no
      bullet was added to the password field, and Safari's menu bar is still the one on screen.
- [ ] **1Password:** focus the account password field on the lock screen (or an item's password
      field while editing), summon, wait for the panel, type a query, press `Esc`. All keys went to
      Switchblade and focus is back in the same 1Password field.
- [ ] **Another app (such as Chrome or System Settings):** focus a password field, summon, wait for
      the panel, type a query, move with `↑` / `↓`, dismiss with the summon hotkey. Nothing leaked
      into the password field.
- [ ] Repeat one of the above five times in a row. Focus lands in Switchblade every time. Then
      read the log: no `key=false` line.
- [ ] Now press the hotkey and type `safari` with no pause at all. Count the bullets that reached
      the password field: zero is ideal, one or two typed before the panel appeared are the limit
      described above. Letters still reaching the field after the panel is up is the #74 bug.

## 2. Slow summon

- [ ] In TextEdit (no secure input), press the summon hotkey and type `calc` with no pause. All
      four letters arrive in order, none doubled, none in TextEdit.
- [ ] Keep typing for a few seconds after the panel is up. Typing stays snappy: the key hold ends
      as soon as the panel is key instead of lingering.
- [ ] Summon while the Mac is busy (a large build running, or right after waking from sleep), ten
      times. Typing lands in Switchblade each time and the panel never hides by itself. Then read
      the log: zero lines, or one `retried makeKeyAndOrderFront (key=true)` line per slow summon,
      and never more than one per summon.
- [ ] Summon and dismiss quickly ten times with the hotkey. The panel never ends up visible
      without focus and never hides by itself right after appearing.

### Forcing the retry

A real miss is hard to produce on demand, so force one with a throwaway change. In
`libs/ui/mac/shell_mac.m`, in `blood_ui_set_visible`, make the first show of a summon only order
the panel front, leaving the key attempt to the retry:

```diff
         } else if (s->is_panel && !s->activating) {
-            focus_nonactivating_panel(s);
+            if (was_visible) focus_nonactivating_panel(s);
+            else [s->window orderFrontRegardless];
         } else {
```

Build and run (`./scripts/build.sh && ./scripts/run.sh`), then:

- [ ] Summon and type. The panel takes typing, and the log has exactly one
      `retried makeKeyAndOrderFront (key=true)` line for that summon.
- [ ] Summon five more times: one new line each, the panel stays up every time.
- [ ] Summon from a password field (§1): still one `key=true` line and typing lands in
      Switchblade.

Then drop the change: `git checkout libs/ui/mac/shell_mac.m && ./scripts/build.sh`.

## 3. Paste-back

- [ ] In TextEdit type `Hello ` and leave the caret at the end. Copy the word `world` somewhere so
      it is in Clipboard History. Summon, open Clipboard History, pick `world`, press `↵`. The
      panel hides, TextEdit never stops being the frontmost app, and the document reads
      `Hello world`.
- [ ] Same with a snippet and with an emoji: both land at the caret in TextEdit.
- [ ] Paste-back into a second app (Notes or Safari's address bar) to check it is not
      TextEdit-specific.
- [ ] Preview a file with Quick Look from Switchblade (`⌘Y` on a file row), close it with `Space`
      or `⌘Y`, then paste a clip back into TextEdit. Quick Look took the keys, Switchblade has
      focus again after it closes, and the paste still lands. (Quick Look makes Switchblade the
      active app, so this is the one paste-back that has to hand activation back.)

## 4. Keyboard layouts and dead keys

Switchblade's search field takes characters as the current keyboard layout produces them. It does
not show an input method's composition or candidate window (Japanese, Pinyin and similar type their
raw Latin letters), so those are not part of this check. Run these from a normal text field, not a
password field: Secure Event Input restricts the input sources macOS offers.

- [ ] With the U.S. layout, summon and type `⌥E` then `e`. The search field shows `é`. Same for
      `⌥U` then `o` (`ö`) and `⌥N` then `n` (`ñ`).
- [ ] Switch to a non-U.S. layout (Spanish, German or French), summon and type a few letters that
      differ from U.S. (`ñ`, `ü`, `z` / `y`, `a` / `q`). They arrive as that layout types them.
- [ ] Dismiss, switch layout with the menu bar or `⌃Space`, summon again and type. The new layout
      applies on the first key, without clicking the panel first. Repeat for three summons.
- [ ] Dead keys still work on the second and later summons, again without clicking the panel.

## 5. ⌘Tab switcher

Turn on **Replace ⌘Tab Switcher** in Switchblade's Settings first.

- [ ] With Safari frontmost, hold `⌘`, press `Tab` until another app's window is highlighted,
      release `⌘`. Switchblade hides and that window is frontmost and takes typing.
- [ ] Open two windows in one app (two Safari or two TextEdit windows) and pick the one that is
      not in front. That exact window comes forward, not the app's other window.
- [ ] Switch to Finder and to TextEdit a few times. No new Finder window and no new untitled
      document opens as a side effect of switching.
- [ ] `⌘`+`` ` `` cycles the current app's windows and switches on release.
- [ ] `Esc` while holding `⌘` cancels: the panel hides and the window you started in keeps focus.
- [ ] Pick a minimised window and a window of a hidden app. Both come forward.

## 6. Dismissal and chrome

- [ ] Click another app's window while the panel is up: the panel hides.
- [ ] `⌘Tab` (system switcher, with **Replace ⌘Tab Switcher** off) while the panel is up: it hides.
- [ ] Close every Finder window, summon over another app, then `⌘Tab` (system switcher) to Finder,
      which now has no window to take focus. The panel still hides. Same with an app whose only
      window is minimised.
- [ ] Switch to another app and press the summon hotkey immediately after. The panel stays up; it
      does not flash and hide.
- [ ] In Settings toggle **Show Dock Icon** on and off. The panel keeps keyboard focus after each
      toggle.
- [ ] Open **Glass Settings**, click the color well and open the macOS Colors panel. It appears
      above Switchblade and picking a color updates the glass. Close it: typing goes to
      Switchblade's search field again, without clicking the panel.
- [ ] Summon over a full-screen app and on a second display. The panel appears there and takes
      typing.
- [ ] Open Switchblade from the menu bar icon and from the Dock icon (when shown), then `Esc`.
      Focus returns to the app you were in.

## AI selection

Use an unsent test draft in Slack and an X composer. Select just the middle of a sentence, run
**Fix Grammar** from the palette (also test immediately pressing Return), then repeat using a
custom `{selection}` command's global shortcut. The palette should give key back to the editor.
Only the selection should change; no progress UI should appear. Repeat and switch fields,
tabs, windows or apps before the answer. Nothing should be inserted into the new target.

For a failed capture on an installed build, run this **afterwards** in Terminal. It prints
only the last selection diagnostic from the past 15 minutes, with no app or window names,
IDs, arguments, paths, URLs or text. No live capture or relaunch needed.

```sh
/usr/bin/log show --last 15m --style compact --predicate 'subsystem == "com.anomaly.switchblade" AND category == "ai-selection"' | sed -n 's/^.*\(ai-selection launch=[a-z]* stage=[a-z-]* result=[0-9]*\)$/\1/p' | tail -1
```

For example, `ai-selection launch=palette stage=system-focus result=7` means the focus
links (including system-wide focus) couldn't resolve the editor. `start` means capture
couldn't start; `metadata`, `handoff`, `target` and `foreground` concern the original app.
`window`, `editor-window` and `pinned-focus` concern ownership; `editor-match` and
`selection-match` check the original target and selection. `launch=paste` is the fresh
check after the answer. Results: 0 unavailable, 4 secure, 5 permission, 6 timeout,
7 no focus, 8 unsupported, 9 changed, 10 incomplete, 11 too large. Successful reads
and ordinary empty selections don't produce a diagnostic.
