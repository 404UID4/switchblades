# Mouse Dial left hold on KDE Wayland

Switchblade loads this KWin effect on demand. The effect is disabled in KWin's default configuration. It observes logical primary-button edges inside KWin, while KWin continues delivering the original input to the surface with pointer focus. Switchblade handles hold timing, motion tolerance, and display placement.

## Build on Fedora KDE

Use a Fedora build environment with the same KWin and Qt 6 packages as the deployment target. The default build targets KWin 6.8.4. KWin checks the native effect's factory identifier against its own version when loading the binary. Rebuild and package the effect for each supported KWin version.

```sh
sudo dnf install gcc-c++ cmake extra-cmake-modules pkgconf-pkg-config kwin-devel \
  qt6-qtbase-devel qt6-qtdeclarative-devel kf6-kcoreaddons-devel \
  wayland-devel libX11-devel libxcb-devel libepoxy-devel libdrm-devel vulkan-loader-devel
rpm -q kwin kwin-devel
kwin_wayland --version
cmake -S assets/linux/kwin/left-hold -B .build/kwin-left-hold \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
  -DKDE_INSTALL_USE_QT_SYS_PATHS=ON -DSWITCHBLADE_KWIN_VERSION=6.8.4
cmake --build .build/kwin-left-hold --parallel
```

For a local install, run `sudo cmake --install .build/kwin-left-hold`. For an RPM, stage with `DESTDIR` and package the resulting `switchbladelefthold.so` under the system Qt 6 plugin directory at `kwin/effects/plugins/`. Depend on the matching KWin package version. Switchblade and the effect run in the user's session after install. After replacing the binary, start a new Plasma session so KWin loads the new version.

## Session interface

The `org.kde.KWin` session-bus service hosts `org.anomalyco.Switchblade.LeftHold` at `/org/anomalyco/Switchblade/LeftHold`. `Watch()` accepts one caller whose session-bus credentials identify the same user and a `switchblade` executable. The subscriber's unique name is the sole recipient. Only that subscriber can call `Unwatch()` to detach, and its disconnect clears the subscription.

The effect sends directed `Report(string)` calls to `org.anomalyco.Switchblade.Dial` at `/org/anomalyco/Switchblade/Dial`. The payload is `left-down`, `left-up`, or `left-cancel`. Locking, loss of session activity, pressing another mouse button, or adding a modifier cancels a pending hold. Input delivery stays with KWin throughout.
