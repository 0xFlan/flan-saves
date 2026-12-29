# Flan Saves

Save editor for PS5 and PS4 game saves, running on the console. Firmware 14.42.

Based on Save Garage by NotHGM (https://github.com/NotHGM/save-garage)

The GTA VI editor is a modified version of Save Garage, not the official one. Support the original:
https://savegarage.dev/support

## What it does

Flan Saves is one payload. Load it and it:

- installs the Flan Saves app on the home screen, and updates it whenever the payload is newer
- runs the save service the app uses: it mounts your saves, decrypts them, edits them and re-encrypts them, all on
  the console

The app lists the saves found on your console by game and opens each one in its editor.

### Games

- **GTA VI**: money, health and armour, stats and attributes, weapons and attachments, wardrobe and saved outfits,
  character looks, garage cars and properties, completion (compendium, challenges, gyms, robberies), map reveal,
  radio, contacts and cheats.
- **Ready or Not**: profile, achievements, traits, missions and grades, squad members, and loadouts with every gun,
  attachment, piece of gear and cosmetic in the game.
- **Dragon's Dogma 2**: gold and rift crystals, the Arisen and the main pawn (level, vocation, stats), weapon skills and
  augments, and the inventory by item name.
- **Armored Core VI**: pilot name, COAM, every OS tuning level and unlock, and the parts you own, by name.
- **Every other game**: the universal editor reads the formats games save in:
  - Unreal Engine saves (UE4 and UE5), with item references as name lists from the game's own files and settings files
    kept inside the save edited setting by setting
  - Unity saves: .NET BinaryFormatter, MessagePack, JSON
  - RPG Maker MV and MZ saves
  - SQLite databases
  - JSON, XML, property lists (text and binary), INI, key=value and Lua tables
  - any of these packed in gzip, zlib, LZ4, LZString or base64

  It lists the values by name in groups (Money, Character, Inventory, Progress, Stats, World, Settings) and shows every
  value of every file in Save Data. Find a Value searches any save for a number you know and changes it.

### How it works

- Values are changed in place in the save's own files. Each file is read back before it is written and must match
  what was asked for; otherwise the original stays.
- Every file is backed up to `/data/flan-saves/game_backups` before it changes. GTA VI saves also keep snapshots you
  can restore from the app.
- Checksums inside save files (CRC32, Adler-32, MD5, SHA-1, SHA-256) are updated with the data.
- Game item lists are read once from your own installed game and kept in `/data/flan-saves/catalogs`.
- The web UI at `http://<PS5 IP>:8082` does the save work from a browser: browse, export, import and back up saves.

## Install

You need Payload Manager, kstuff, and ShadowMountPlus for the home screen tile.

1. In Payload Manager, open **Settings → Manage Sources → Add Source** and add
   `https://0xflan.github.io/flan-saves/payloads.json`
2. Install **Flan Saves**.
3. Load **Flan Saves**. The first load installs the app; the tile shows up once ShadowMountPlus scans
   `/data/homebrew`.
4. Open Flan Saves from the home screen.

Add Flan Saves to Payload Manager's autoload to have it ready after every jailbreak. New versions show up in Payload
Manager; loading one updates the app too.

To edit: close the game, open its save in Flan Saves, change what you want, save, then start the game.

## Build

- `release/make_release.sh VERSION` builds the app, the payload that carries it, its SHA-256, and the Payload
  Manager source (`payloads.json`, `icons.json`).
- `backend/build.sh` builds the payload with the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk)
  (`PS5_PAYLOAD_SDK`, `LLVM_CONFIG`; `FLAN_APP_TAR` for the app inside it).
- `save-editor/build.sh` builds the app with the PS5 native app toolchain (`PS5_NATIVE_TOOLCHAIN`, `PS5_CLANG`).
- `backend/tests/` has the host tests: golden tests against Save Garage, and fuzzing under ASan/UBSan.

## Credits

- [Save Garage](https://github.com/NotHGM/save-garage) by NotHGM: the GTA VI editor's logic and data (GPL-3.0 with its
  additional terms, see `backend/GTA6-NOTICE.txt` and `backend/GTA6-CREDITS.md`).
- [garlic-savemgr](https://github.com/earthonion/garlic-savemgr) by earthonion: the save handling the payload is built
  on (GPL-3.0).
- [The Grand Archives' ARMORED CORE VI table](https://github.com/The-Grand-Archives/ARMORED-CORE-VI-CT-TGA)
  (GPL-3.0): Armored Core VI field offsets, OS tuning levels and part names.
- Dragon's Dogma 2 names: xyzkljl1's MyDD2Mod item tables, the HamboneGames equipment reference and the Fextralife
  wiki.
- vgmstream's HE-VAG table for the UI sounds (`ui/NOTICE`).

## License

GPL-3.0 (`LICENSE`), with Save Garage's additional terms for the parts based on it.
