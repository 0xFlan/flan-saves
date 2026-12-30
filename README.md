<img src="screenshots/icon.png" width="128" alt="Flan Saves tile icon">

# Flan Saves

Flan Saves edits PS5 and PS4 game saves on the PS5 itself. It runs on a jailbroken PS5 on firmware 14.42.

Parts of this build are a modified version of
Save Garage. Support Save Garage: https://savegarage.dev/support

![Flan Saves home screen](screenshots/home.jpg)

## Contents

1. [What you need](#1-what-you-need)
2. [Install](#2-install)
3. [Update](#3-update)
4. [Edit a save](#4-edit-a-save)
5. [Controls](#5-controls)
6. [Save formats](#6-save-formats)
7. [Backups](#7-backups)
8. [Web UI](#8-web-ui)
9. [Build from source](#9-build-from-source)
10. [Credits](#10-credits)
11. [License](#11-license)

## 1. What you need

- A PS5 on firmware 14.42 with a userland jailbreak
- [Payload Manager](https://github.com/itsPLK/ps5-payload-manager)
- kstuff for your firmware
- [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus), which puts the Flan Saves tile on the home screen

## 2. Install

1. Open Payload Manager.
2. Go to **Settings → Manage Sources → Add Source**.
3. Enter `https://0xflan.github.io/flan-saves/payloads.json` and select **Add**.
4. Open the **Flan Saves** source and select **Install** on **Flan Saves**.
5. Load kstuff and ShadowMountPlus.
6. Load **Flan Saves**. It installs the app and starts the save service. A notification says when it is running.
7. Open **Flan Saves** from the home screen. The tile appears after ShadowMountPlus scans `/data/homebrew`.

To have Flan Saves ready after every jailbreak, turn on **Autoload** for it in Payload Manager.

## 3. Update

1. Payload Manager shows when a new version is available. Select **Update** on Flan Saves.
2. Load Flan Saves. It updates the app on the home screen at the same time.

## 4. Edit a save

1. Close the game you want to edit.
2. Open Flan Saves. The left column lists every game that has saves on the console or on a connected USB drive.
3. Select the game, then the save. When more than one user on the console has saves of a game, each save shows its
   user's name next to the date. Saves on a USB drive show **USB drive**.
4. Pick a group on the left (Money, Character, Inventory and so on), then pick a value on the right.

   ![Editor groups and values](screenshots/money.jpg)

5. Change the value. Numbers open a number pad, lists open a picker, switches turn on and off.

   ![Picking values from a list](screenshots/loadout.jpg)

6. Press **Triangle** to save. The footer shows how many changes are ready.

7. Start the game and load that save.

Flan Saves writes each change into the save's own files, reads every file back to check it, and keeps a backup of each
file before it changes.

### Save options

On the home screen, select a save and press **Options**:

- **Export to USB**: copies the save to `PS5/FLAN-SAVES/<Title ID>_<save>_<date>/` on a USB drive (exFAT or FAT32).
  The folder holds `encrypted/` (the save as the console stores it), `decrypted/` (its files) and `info.txt` (the
  game, the save's owner and Account ID, and the console's firmware). Send this folder when you report a problem
  with a save.
- **Copy to Another Account**: lists the users on the console with their Account IDs. Pick one to sign a copy of
  the save for that user and install it for them. Pick **Enter an Account ID** and type the 16-digit ID to sign a
  copy for an account on another console: the copy is written to `PS5/FLAN-SAVES/` on a USB drive, for that console.
- **Install on This Console** (a save on a USB drive): lists the users on the console. Pick one to sign the save
  for that user and install it. Flan Saves finds the saves in `PS5/FLAN-SAVES/` (from **Export to USB** or a copy for
  another account) and in `PS5/SAVEDATA/GARLIC/`. The USB drive is left as it is.
- **Change Region**: lists every other region's copy of the game (US / Americas, Europe / UK / Australia, Japan,
  Asia and so on) and installs a copy of the save for it. Pick **Enter a Title ID** to type one in.

A save that a copy would replace is kept in `/data/flan-saves/replaced/` first.

Every game is listed under its store name, also after the game is deleted.

### More screens

| | |
| --- | --- |
| ![Skills](screenshots/skills.jpg) | ![Completion](screenshots/completion.jpg) |
| ![Clothes](screenshots/wardrobe.jpg) | ![Character stats](screenshots/character.jpg) |
| ![Skills and abilities](screenshots/skills2.jpg) | ![Parts](screenshots/parts.jpg) |
| ![Add parts](screenshots/add-parts.jpg) | |

## 5. Controls

| Button | Home screen | Editor |
| --- | --- | --- |
| Cross | Open the game or save | Change the value |
| Circle | | Back |
| Triangle | Add a note to the save | Save the changes |
| Square | Refresh the save list | |
| L1 / R1 | | Previous / next group |
| Options | Save options: export to USB, copy to another account, change region | |
| Left stick | Move, like the D-pad | Move, like the D-pad |
| Right stick | Scroll up and down | Scroll up and down; push further to scroll faster |

In a number pad, Triangle sets the highest value and Square sets the lowest. In a picker, L1 and R1 switch tabs.

## 6. Save formats

Flan Saves reads the save files of any game in these formats:

- Unreal Engine 4 and 5 saves
- Unity saves: .NET BinaryFormatter, MessagePack and JSON, including Easy Save 3 files encrypted with its default
  password
- Godot saves: binary variants (`store_var`) and ConfigFile text
- GameMaker saves: ds_map and ds_list strings, INI and JSON
- RPG Maker MV and MZ saves
- Protocol Buffers messages
- SQLite databases
- JSON, XML, property lists (text and binary), INI, key=value and Lua tables
- zip archives: each file inside is edited like its own save
- any of these packed in gzip, zlib, Zstandard, LZ4, LZString, Unreal Engine compression, hex or base64,
  XOR-encoded, or behind the game's own file header

The values are listed by name in groups: Money, Character, Inventory, Progress, Stats, World and Settings.

- **Item names**: in Unreal Engine saves, items, outfits, characters and maps are picked by name from a list. Flan
  Saves reads the list once from your installed copy of the game, the first time the game runs after you open one of
  its saves.
- **Game settings**: settings files kept inside a save (graphics, audio, controls, field of view) are listed setting by
  setting.
- **Save Data**: every value of every file in the save, in the order the game stores it.

- **Find a Value**: works on any save. Enter a number you see in the game (money, ammo, a count) and press Triangle.
  Change the number in the game, save there, and search again for the new number until one place is left. Then set the
  value you want. Compressed and encoded saves are searched as their unpacked data and packed again after a change.
  - For a value the game doesn't show as a number (a health bar, a meter), turn on **Search Without a Number** and press
    Triangle. Change the value in the game, save there, come back, pick how it changed in **Since the Last Search** (went
    up, went down, changed, stayed the same) and press Triangle. Repeat until few places are left, then set the value.
- **About This Save**: what each file in the save is.

## 7. Backups

- Before any file changes, a copy goes to `/data/flan-saves/game_backups/<title ID>/` on the console.
- When a save has snapshots, open it, go to **Backups** and select one to restore it.

## 8. Web UI

While Flan Saves runs, open `http://<PS5 IP address>:8082` in a browser on the same network. From there you can browse
saves, download and upload save files, export and import saves, and back them up to USB or an FTP server.

## 9. Build from source

1. Install the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) and the PS5 native app toolchain.
2. Set `PS5_PAYLOAD_SDK`, `PS5_NATIVE_TOOLCHAIN`, `PS5_CLANG` and `LLVM_CONFIG`.
3. Run `release/make_release.sh <version>`, for example `release/make_release.sh 1.5.0`.

The script builds the app, builds the payload with the app inside it, and writes `flan-saves.elf`, `SHA256SUMS`,
`payloads.json` and `icons.json` to `release/out/<version>/`.

- `backend/build.sh` builds the payload alone. `FLAN_APP_TAR` points it at the app to carry.
- `save-editor/build.sh` builds the app alone.
- `backend/tests/` holds the host tests: golden tests against Save Garage, and fuzzing under ASan and UBSan.

## 10. Credits

Based on Save Garage by NotHGM (https://github.com/NotHGM/save-garage), modified.

- [Save Garage](https://github.com/NotHGM/save-garage) by NotHGM (GPL-3.0 with its additional terms, in its notice
  and credits files in `backend/`)
- [garlic-savemgr](https://github.com/earthonion/garlic-savemgr) by earthonion, the save handling the payload is built
  on (GPL-3.0)
- vgmstream's HE-VAG table, used to play the UI sounds (`ui/NOTICE`)
- [PlayStation-Titles](https://github.com/andshrew/PlayStation-Titles) by andshrew, the game names and regions
  (MIT, `save-editor/packs/NOTICE`)
- The vehicle pictures from Save Garage, included with its author's permission (`save-editor/packs/NOTICE`)

## 11. License

GPL-3.0 (`LICENSE`), with Save Garage's additional terms for the parts based on it.
