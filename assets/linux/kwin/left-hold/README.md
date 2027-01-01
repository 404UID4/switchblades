# Mouse Dial left hold on KDE Wayland

Switchblade loads this KWin effect on demand. The effect is disabled in KWin's default configuration. It observes primary-button transitions without holding up the press. The default subscription preserves normal delivery. An experimental subscription lets a cooperating native Wayland client cancel its click when the wheel opens. Switchblade handles hold timing, motion tolerance, and display placement.

## Build on Fedora KDE

Use a Fedora build environment with the same KWin and Qt 6 packages as the deployment target. The default build targets KWin 6.8.4. KWin checks the native effect's factory identifier against its own version when loading the binary. Rebuild and package the effect for each supported KWin version.

```sh
sudo dnf install gcc-c++ cmake extra-cmake-modules pkgconf-pkg-config kwin-devel \
  qt6-qtbase-devel qt6-qtdeclarative-devel kf6-kcoreaddons-devel \
  wayland-devel libX11-devel libxcb-devel libepoxy-devel libdrm-devel vulkan-loader-devel
rpm -q kwin kwin-devel
kwin_wayland --version
mkdir -p -m 0700 .build/kwin-left-hold
cmake -S assets/linux/kwin/left-hold -B .build/kwin-left-hold \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
  -DKDE_INSTALL_USE_QT_SYS_PATHS=ON -DSWITCHBLADE_KWIN_VERSION=6.8.4 -DBUILD_TESTING=ON
cmake --build .build/kwin-left-hold --parallel
ctest --test-dir .build/kwin-left-hold -V
```

The subscriber identity test creates a private install tree beside the test executable to check file identity, permissions and launcher replacement. If you reuse a build directory, it must belong to the user running the test and deny write access to the group and others.

The seat test uses a private Wayland socket, a real KWin seat and an unmapped cooperating client. It scripts focus transitions and button timestamps for a click, a drag, the hold and the first click afterwards. The full effect and individual app toolkits still need checking in Plasma.

For a local install, run `sudo cmake --install .build/kwin-left-hold`. For an RPM, stage with `DESTDIR` and package the resulting `switchbladelefthold.so` under the system Qt 6 plugin directory at `kwin/effects/plugins/`. Depend on the matching KWin package version. Switchblade and the effect run in the user's session after install. After replacing the effect, start a new Plasma session so KWin loads the new version.

## Session interface

The `org.kde.KWin` session-bus service hosts `org.anomalyco.Switchblade.LeftHold` at `/org/anomalyco/Switchblade/LeftHold`. `Watch()` and `WatchWithHandoff()` accept one caller with the compositor's user ID and a running executable whose device and inode match the installed `/usr/bin/switchblade`. The executable and each directory in its path must be root-owned and writable only by root. Restart Switchblade after upgrading the launcher package to subscribe with the current executable. The subscriber's unique name is the sole recipient. Only that subscriber can call `Unwatch()` to detach, and its disconnect clears the subscription.

The effect sends directed `Report(string)` calls to `org.anomalyco.Switchblade.Dial` at `/org/anomalyco/Switchblade/Dial`. The payload is `left-down`, `left-up`, or `left-cancel`. Locking, loss of session activity, pressing another mouse button, or adding a modifier cancels a pending hold. Input delivery stays with KWin throughout.

## Optional click cancellation

The launcher requests `WatchWithHandoff(string appIds)` only when `SWITCHBLADE_KDE_CANCEL_CLICK_APPS` contains exact, comma-separated KWin `resourceClass` values. To return to passive operation, restart the launcher without the variable. A client can activate on press, ignore a leave or synthesize a release. Test each app on a harmless control before using this option.

For an eligible press the effect reports `left-down\t<id>`. After the input filters run it records the seat's real button serial. Once the wheel has a usable surface, the same subscriber can send a one-way `Handoff(string id)`. Matching requires a single unmodified left press, unchanged pointer enter and button serials, and a live implicit grab. Travel of eight logical points from the start disqualifies the press even if the pointer returns. The host controls the adaptive delay.

The effect calls [KWin's pointer focus path](https://github.com/KDE/kwin/blob/v6.8.4/src/pointer_input.cpp#L634-L652) to send a standalone leave. The [seat](https://github.com/KDE/kwin/blob/v6.8.4/src/wayland/seat.cpp#L706-L744) still receives the physical release and clears its implicit grab. KWin then recomputes pointer focus. No synthetic release, button grab or cursor warp is involved.
