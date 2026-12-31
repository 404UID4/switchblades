Name:           switchblade-kwin-left-hold
Version:        1.1
Release:        1%{?dist}
Summary:        Primary button hold support for Switchblade on Plasma Wayland
License:        MIT
URL:            https://github.com/anomalyco/switchblade
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc-c++
BuildRequires:  cmake >= 3.25
BuildRequires:  extra-cmake-modules
BuildRequires:  kwin-devel
BuildRequires:  qt6-rpm-macros
BuildRequires:  qt6-qtbase-devel
BuildRequires:  qt6-qtdeclarative-devel
BuildRequires:  kf6-kcoreaddons-devel
BuildRequires:  kf6-kconfig-devel
BuildRequires:  kf6-kwindowsystem-devel
BuildRequires:  libX11-devel
BuildRequires:  libxcb-devel
BuildRequires:  libdrm-devel
BuildRequires:  libepoxy-devel
BuildRequires:  wayland-devel
BuildRequires:  vulkan-loader-devel
BuildRequires:  vulkan-headers

%description
An on-demand KWin effect for Switchblade Mouse Dial. It observes primary
button transitions and supports opt-in click cancellation for native
Wayland clients after the wheel opens.
Rebuild against the installed KWin after a change to its effect API.

%prep
%autosetup

%build
kwin_version=$(rpm -q --queryformat '%%{VERSION}' kwin-devel)
%cmake -DBUILD_TESTING=ON -DKDE_INSTALL_PLUGINDIR=%{_qt6_plugindir} -DSWITCHBLADE_KWIN_VERSION="$kwin_version"
%cmake_build

%install
%cmake_install

%check
%ctest

%files
%license LICENSE
%doc README.md
%{_qt6_plugindir}/kwin/effects/plugins/switchbladelefthold.so
