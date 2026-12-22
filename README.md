# GTA 3 Map

A full-screen map mod for **GTA III, Steam version**, as an ASI plugin (`SteamMapIII.asi`). It needs no downgrade to 1.0.

## Features

- Press **M** to open or close a full-screen map of Liberty City. The game pauses while the map is open.
- The map is built from the game's own radar textures. The unused northern land, with developer names, is hidden.
- Your position is shown with the radar arrow, turned the way you or your car face.
- Mission markers, contacts, safehouses, shops and mission cars and people are shown with the game's own radar icons and colours.
- You can place your own marker. It also appears on the minimap.
- Pickups are marked with icons: weapons (on the street and in Ammu-Nation), health, body armour, police bribes and hidden packages. A legend in the bottom-left corner shows how many of each are on the map. An icon disappears when the pickup is taken and comes back when it respawns. Hidden packages are off by default.
- The clock, wanted stars and other HUD text are hidden over the map.

## Controls

| Action | Mouse | Keyboard |
|---|---|---|
| Open / close the map | | M |
| Move the cursor | move the mouse | |
| Pan the map | hold the left button and drag | WASD / arrow keys |
| Zoom | mouse wheel (zooms around the cursor) | Q / E, + / -, PgUp / PgDn |
| Place a marker | left click | Enter / Space (at the cursor) |
| Remove the marker | right click | Backspace / Delete |
| Centre on the player | | C / Home |
| Show / hide a pickup kind | click its row in the legend | 1 weapons, 2 health, 3 armour, 4 bribes, 5 packages |

## Installation

1. Copy `SteamMapIII.asi` into the GTA III folder, next to `gta3.exe`. The game loads `.asi` files itself through its `Mss32.dll`, so no ASI loader is needed.
2. Start the game from Steam.

SilentPatch is recommended alongside it, but not required.

The plugin checks the game version at startup. On any exe other than the Steam one it does nothing. It writes a short log, `SteamMapIII.log`, next to itself.

## Building

You need Visual Studio 2022 Build Tools with the C++ workload. Run:

```
build.bat
```

This builds a 32-bit `SteamMapIII.asi`.

## How it works

- The game addresses for the Steam executable come from [plugin-sdk](https://github.com/DK22Pac/plugin-sdk) (MIT). The plugin does not link to plugin-sdk; the addresses are hard-coded in `SteamMapIII.cpp`.
- All 64 radar tiles are kept loaded by replacing `CRadar::StreamRadarSections`.
- The map is drawn after the HUD, by redirecting the call to `CDarkel::DrawMessages`. If that call is missing, the `CRadar::DrawBlips` call is used instead.
- The TXD pool and `RsGlobal` are not in plugin-sdk for the Steam build. A background thread finds them in memory after the game starts.
- Pickups are read from `CPickups::aPickUps` (336 entries). The kind comes from the model index in `default.ide` and `generic.ide`. The legend uses a small built-in pixel font, because the Steam build has no known `CFont` addresses.
- Mouse input comes from a low-level mouse hook, because the game reads the mouse through DirectInput.
