# WXR on Windows 8.1 with Second System: what changed

Base: `wxr-main` (Windows 7 SP1 x64 + VxKex, layer 0.4.0). This build: `0.4.0-w81`.

## VxKex → Second System

| Windows 7 (VxKex) | Windows 8.1 (Second System) |
|---|---|
| `KexCfg.exe /EXE:<wxrsvc.exe> /ENABLE:1` (IFEO entry, HKLM, admin) | Profile `WXR` written to `HKCU\Software\LSC\SecondSystem\WXR_Config`, `WXR_Modulex64`, `WXR_Modulex86`, and the value `<root>\Layer\wxrsvc.exe = WXR` (per user, no admin) |
| broker inherits VxKex from IFEO | broker relaunches itself through `SecondSystem.exe WXR <wxrsvc.exe> ...` when it is not already under Second System |
| apps inherit VxKex from the broker | apps inherit Second System from the broker; each app exe gets the `WXR` profile on first start unless the user set another one (`Passive` = off) |
| `wxrrun`: "enable VxKex for the app exe" | `wxrrun` relaunches itself under Second System and waits for that copy (job object) |
| `KexDll.dll` loaded = VxKex active | `ntdlx.dll` / `p_ntb.dll` loaded = Second System active |
| setup check: Win7 SP1, Platform Update, VxKex 1.2.1.2229 | setup check: Windows 8.1 (real version from KUSER_SHARED_DATA, since Second System spoofs RtlGetVersion), d3d11 ≥ 6.3, Second System installed for this user |
| purge: `KexCfg /ENABLE:0` | purge: the profile keys and the broker's value (footprint `REGKEY` / `REGVALUE`) |

Shared code: `src/common/wxr_ss.h` (detection, profile lookup/recording, launch through `SecondSystem.exe` with job-based wait, argument fallback when `SecondSystem.exe` does not pass arguments on). The profile table is `src/wxrsetup/src/ss_profile.inc`.

## The WXR profile

Made from Second System 3.3.5's `DefaultConfig` without the substitutes that collide with what WXR does itself: user32/shcore/ntuser (`p_uses`), shell32 (`pwp_shs`), DirectWrite (`dwrit1`), DXGI/D3D11/DXCore, dwmapi, uxtheme, UI Automation, cfgmgr32, CoreMessaging, combase/WinRT core (`p_ols`), mmdevapi, mfplat, Vulkan, gdi32 and `msvcp_win → msvcp140`. Kept: ntdll + kernel32 wrappers (with every `api-ms-win-core-*` redirect), advapi32, bcrypt(primitives), crypt32, schannel/sspicli, winhttp, ws2_32, dnsapi, version, userenv, powrprof, netapi32. Reported version: 10.0.19045.

If an app works better with Second System's full set, switch its exe to `DefaultConfig` in Second System Config.

## Other Windows 8.1 changes

- Subsystem-version bypass: Win10 exes are reported to kernel32 as 6.3 (was 6.1). The hook now covers every module that imports `NtCreateUserProcess` (kernel32, KernelBase, Second System's `pwrs_k32`/`pwrb_k32`), and also matches imports already renamed to `ntdlx.dll`.
- `GetProcAddress` by ordinal: Second System's wrapper DLL names (`pwrs_k32`, `ntdlx`, `p_uses`, `p_advs32`, `p_ols`, ...) map back to the real DLL names for `Layer\ordmap`.
- PowerShell: WXR's Appx module is no longer put on `PSModulePath` (it would hide Windows 8.1's own `Add-AppxPackage`); setup adds **WXR > Tools > WXR PowerShell** instead and removes an old `PSModulePath` entry.
- Installer manifest declares Windows 8 / 8.1 support; text updated.

## What to test first (not verified on hardware)

1. `wxrsetup check` on a clean 8.1 with Second System; then the full GUI install.
2. Whether `SecondSystem.exe` passes the arguments after the exe path (if not, `WXR_SS_ARGS` covers it; `Logs\wxrsvc.log` shows the root).
3. Windows 8.1 already has `Windows.UI.dll`, `twinapi.appcore.dll`, `WinTypes.dll`, `Windows.Storage.dll`, `MrmCoreR.dll`, `bcp47langs.dll`, `combase.dll` (Windows 7 had none of these). WXR binds its modules to the image's copies, but 8.1's own combase and shell may load the 8.1 copies by name in the same process: watch `wxrrun.log` for two modules with the same name.
4. Hooks written against Windows 7 objects that 8.1 implements natively: D3D11 tear-offs (`wxrdx.inc`, 8.1 has 11.2), the IMMDevice/IAudioClient wrap (`wxraudio.inc`, 8.1 has IAudioClient2), the shell item `BindToHandler` patch (`wxrstorage.inc`), token pseudo-handles (`wxractivation.inc`).
5. Second System's kernel32 wrapper vs. the layer's forced functions (`g_wxr_forced` in `wxrldr.inc`): the layer's versions still win for WXR modules.

## Building

`./build.sh` (Linux, MinGW-w64 GCC 13 / msvcrt) or `.\build.ps1` (Windows, winlibs). Linux-only helpers: `tools/compat/msvcrt_wcstok.h` (3-argument `wcstok`, `E_BOUNDS`), `tools/compat/installer_res.rc` (Mono does not embed `app.manifest`, so the manifest and version resource are compiled with windres). The rtstub generator was fed `Windows.winmd` (Windows SDK union metadata from the `windows-bindgen` 0.52 crate) instead of the 19041 ISO's `System32\WinMetadata`.
