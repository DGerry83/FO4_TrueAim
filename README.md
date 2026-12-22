# TrueAim

TrueAim aligns the player's third-person weapon and upper-body aim with the camera crosshair in Fallout 4.

## When it applies

- Third-person aiming down sights.
- Third-person hip fire while the weapon is in its forward, ready pose.
- Entry and exit transitions are eased.

TrueAim does not adjust first-person aim, relaxed weapon poses, or grenade throws. Power armor is currently excluded.

## Requirements

- Fallout 4 runtime **1.10.163** with [F4SE 0.6.23](https://github.com/ianpatt/f4se/releases/tag/v0.6.23), or runtime **1.11.240** with F4SE 0.7.9

The same TrueAim DLL supports both game runtimes.

## Settings

[Dear Modding UI](https://github.com/Dear-Modding-FO4/DearModdingUI) is optional and provides independent global, ADS, and hip-ready toggles, plus diagnostic logging. Settings persist between game sessions.

Without Dear Modding UI, edit `Documents/My Games/Fallout4/F4SE/TrueAim_settings.ini` while the game is closed:

```ini
[TrueAim]
globalEnabled=1
adsEnabled=1
hipFireEnabled=1
debugLogging=0
```

Use `1` for enabled and `0` for disabled. By default, global and ADS correction are enabled; hip-ready correction and diagnostic logging are disabled.

## Building

Run `pwsh -File ./build.ps1` in a configured MSVC C++20 environment. The build downloads the pinned F4SE headers from upstream when they are missing and verifies their hashes. Output is written to `dist/F4SE/Plugins/`.

## License

TrueAim is licensed under [GPL-3.0](LICENSE). This matches the GPL-3.0 DearModdingUI API headers included in `vendor/dearmoddingui-api/`.

F4SE is a separate upstream dependency with its own terms; its files are not redistributed in this repository.
