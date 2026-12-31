# Mouse Dial interaction specification

**Goal** — Reach one of eight familiar tools in a single gesture, or explore it safely before reserving a mouse button. The wheel is the first interactive surface.

## Evidence and decisions

These observations come from published product materials. The decisions in the right column are specific to Switchblade.

| Reference | Documented behavior | Switchblade decision |
| --- | --- | --- |
| [Qark](https://getqark.com/) and the [author’s release notes](https://www.reddit.com/r/macapps/comments/1yvsfh8/qark_200_your_trackpad_can_now_open_a_whole/) | Hold and release or tap and click, grouped controls and hover labels. | Offer both gestures on the same button. Label the highlighted choice and allow one outer fan with up to three actions. |
| [Radial usage](https://getradial.app/docs/getting-started/basic-usage) and [release notes](https://getradial.app/changelog) | Distinct held and toggled activation, keyboard confirmation, directional alignment options. | Reuse the command shortcut to toggle. Keep the existing eight directions stable during animation. |
| [Pieoneer](https://apps.apple.com/us/app/pieoneer/id6739781207) and [its designer’s notes](https://appahead.studio/news/2025-02-pieoneer-form-follows-fun) | Full keyboard operation, adjustable feedback and a side-by-side Settings preview. | Make the preview useful for learning with a full-size practice session. Retain reduced motion and spoken selection feedback. |
| [WheelPad](https://wheelpad.app/) and its [theme overview](https://alternativeto.net/software/wheelpad/about/) | A segmented wheel with distinct surface treatments. | Offer a pale translucent plate in Frost and a dark labeled wheel in Disc. Keep the same controls and command assignments across packs. |

## Interaction contract

1. **Open.** Observe an unmodified primary press while hidden. Wait 300 ms by default, adjustable from 150 to 1,500 ms. Add 5 ms per logical point of travel for the first 100 ms, then 20 ms per point, capped at 200 ms extra. Keep the launcher hidden without a prompt, marker, or progress ring during this interval. Cancel at eight points of displacement or on early release. Rebase on opening so a stationary release leaves the wheel open. Deliver the primary press immediately. On KDE Wayland, an opted-in native surface may receive a standalone pointer leave once the dial opens. Preserve normal delivery by default. Dedicated buttons start drawing immediately and use the existing 160 ms tap or six-point drag threshold. Commands and shortcuts open directly.
2. **Aim.** Keep slot centers at 22.5° + 45° × slot, clockwise from twelve. Shared boundaries govern drawing and picking. Expansion leaves at least 3° of clearance around every resting centerline. Pull outward for a single fan, sweep to choose, retreat to return.
3. **Navigate.** Arrows and Tab cycle through available positions. Down enters the first available child, Up returns and Return confirms. Typing searches the launcher. A key selection or query edit disarms an outstanding pointer release.
4. **Finish once.** Validate the target again before dispatch through the existing command and confirmation paths. Hover, stale releases, vanished targets, Escape, focus loss and a return to the hub or a move outside the wheel followed by release must never run an action.
5. **Rehearse.** Try Dial works with the binding off. Use the current skin, assignments, pointer logic and navigation. Report the choice or cancellation back in the editor without executing, editing the query or storing settings.

## Release checks

- Replay all 64 transitions in every registered pack, including intermediate frames and reduced motion. Cover sparse layouts, duplicate releases, keyboard takeover, hotkey toggling and practice isolation.
- On [Fedora KDE Wayland](DIAL-KDE.md), check primary click delivery, drag rejection, a canceled hold followed by another click in an opted-in test client, lock cancellation, the helper being absent, a mixed-scale monitor edge and foreground targeting. For dedicated buttons check portal approval, refusal and timeout, then restoration after choosing Off. Keep command access available independently of the binding.
- A new skin may change paint, typography, validated dimensions and timing. It cannot remap actions or change how a press commits.

Keep per-application layouts and deeper nesting out of this iteration. If contextual actions become necessary, first test one opt-in fan with the foreground application captured on press and the saved global layout as fallback.
