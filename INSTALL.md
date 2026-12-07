# Terraria 3D mod v0.5.8: install guide

Terraria 3D is a Luma3DS plugin (a `.3gx` file) that adds real stereoscopic 3D to
Terraria on the Nintendo 3DS. This guide takes about five minutes.

The mod contains no game files. You need your own legally owned copy of Terraria.

## What you get

- Real per-layer stereo 3D: sky far back, walls behind tiles, particles and HUD in front.
- Depth presets, default "Terrarium Window", plus Diorama, Pop-out, Tight walls,
  Cinematic, Caves, Builder and Combat.
- 2x zoom (hotkey L + R).
- C-stick aiming for weapons, tools, the grapple and blocks.
- A cheat console (L + R + Y) and a Creative mode menu: Godmode, Fullbright,
  Instant mining, Long reach, Flight (experimental) and more.
- "Colour booster (fake OLED)": Normal, OLED (deep blacks) or OLED vivid.
- **New in v0.5.7:** sort the inventory or a chest (hold A + D-pad Down), bigger stacks
  (everything stackable up to 9999, coins stay 100), and a world map memory fix: the map
  can no longer crash the game for lack of memory. OLED modes are 18% gentler.

## Requirements

- A New 3DS / New 2DS XL running custom firmware with **Luma3DS v13.0 or newer**.
  The plugin loader is built into Luma3DS, so nothing else is needed.
  - This guide is for the New 3DS. On an Old 3DS, Old 3DS XL or 2DS, follow
    [INSTALL_OLD_3DS.md](INSTALL_OLD_3DS.md) instead.
- **Terraria USA** (`000400000016A900`), update **v5.6.0**, or
  **Europe/Australia** (`000400000016A600`), update **v6.6.0**.

Other regions or versions are refused by the plugin's version check. It shows a red
notice and applies no patches, so nothing is broken, but nothing works either.

## Install

Use `<title ID>` = `000400000016A900` for USA or `000400000016A600` for
Europe/Australia in every path below. EUR/Australia requires a
[build from this source](plugin/BUILDING.md); the existing release downloads
are USA-only.

1. Copy `Terraria3D.3gx` to this exact path on your SD card, creating any missing
   folders:

   ```
   SD:/luma/plugins/<title ID>/Terraria3D.3gx
   ```

2. Enable the plugin loader. Open the Rosalina menu with
   **L + D-pad Down + SELECT**, choose "Plugin loader: [Disabled]" and press **A**
   so it reads Enabled. Luma remembers this setting.
3. Launch Terraria. A green "Terraria 3D mod loaded" notice appears.
4. Press **SELECT** to open the mod menu.

## Controls

- **ZR**: use / mine / place at the C-stick aim point
- **ZL**: switch the C-stick style. **Spring** (default) auto-digs with a tool on a hard push; **Cursor** holds the aim where you leave it and is full manual mining (tools only mine on ZR). A short notice names the style
- **A**: interact and grappling hook (stock). "ZL = grapple" is still in the menu
  (ZL button, or the "New 3DS, ZL grapple" preset)
- **Y**: stock behaviour (smart-cursor stock/break when the C-stick is centred)
- **C-stick**: aim; with a pickaxe, axe or hammer, a half push auto-tunnels in that
  direction ("C-stick tool mode": Auto-tunnel or Precise)
- **D-pad**: stock cursor, or walking if "D-pad walking" is on (Controls menu)
- **Inventory and chests**: tap to move items (tap a stack, then tap a slot to place, swap
  or merge; works across the chest / inventory tabs)
- **L + R**: 2x zoom; **SELECT**: mod menu; **L + R + Y**: cheat console
- **A + D-pad Down** with the inventory or a chest open (either order): sort it. An item A
  picked up is put back first

## Using the menu

- **Stereo 3D**: enable/disable, per-layer depth, Depth preset, Depth strength,
  Pop-out effects, Invert depth, Diagnostics.
- **2x zoom hotkey**: L + R by default.
- **Controls**: Control preset, ZL / ZR buttons, C-stick aiming, C-stick style (Spring or
  Cursor; ZL switches it in play), C-stick tool mode (Auto-tunnel or Precise), Y button,
  Cursor speed, Cursor auto-hide, D-pad walking, Circle pad: interact only, C-stick debug.
- **Colour booster (fake OLED)**: Normal / OLED / OLED vivid. It uses the display
  hardware, so it costs no FPS.
- **Cheats**: cheat console hotkey (L + R + Y) or open it from the menu.
- **Creative mode**: toggles for godmode, no spawns, fullbright, infinite items, and more.
- **Performance**: FPS display, 3D slider value, and the performance log.
- **Sort inventory / chest**, **Sort hotkey**, **Bigger stacks (9999)** and **Free world map
  memory when closed** (New 3DS: only when memory runs low, so the map opens instantly).
  Bigger stacks apply to items made from then on; return to the title and reload to
  update everything. Saves stay readable without the mod.

## Updating

Replace `Terraria3D.3gx` with the new file. Nothing else to do.

## Uninstalling

Delete `Terraria3D.3gx`, or turn off "Plugin loader" in the Rosalina menu.

## Using a console from another region

Luma3DS lets out-of-region games run, and you can install your own USA dump on, for
example, a Japanese console. For English text and correct behaviour:

1. Hold **SELECT** while booting to open the Luma config, and enable
   **"Enable game patching"**.
2. Create a text file at `SD:/luma/titles/000400000016A900/locale.txt` containing:

   ```
   USA EN
   ```

For a EUR/Australia copy, use `SD:/luma/titles/000400000016A600/locale.txt`
containing `EUR EN` instead.

Do **not** region-change the console's firmware. It is not needed and it is risky.

## Troubleshooting

- **No green notice at startup**: the plugin loader is off, or the file is in the
  wrong folder. Re-check the path above, including the title ID folder.
- **Red "unsupported version" notice**: install update v5.6.0 (USA) or v6.6.0 (EUR/Australia).
- **Eye strain or double vision**: lower the 3D slider, or choose the **Builder**
  depth preset (shallow and precise).
- **Crash**: please send us `SD:/luma/plugins/<title ID>/t3d_log.txt` and any
  `SD:/luma/dumps/arm11/*.dmp` files, along with what you were doing.

## Log file

The plugin writes a performance log, one line per second, to
`SD:/luma/plugins/<title ID>/t3d_log.txt`. Turn it off in the mod menu under
Performance ("Log performance to SD").

## Credits

- [CTRPluginFramework](https://gitlab.com/thepixellizeross/ctrpluginframework)
- [Luma3DS](https://github.com/LumaTeam/Luma3DS)
- [devkitPro](https://devkitpro.org/)

## Legal

Terraria 3D is a fan mod. It is not affiliated with Re-Logic, 505 Games or Nintendo.
Terraria is a trademark of its respective owners. No game files are included or
distributed; you must own the game.
