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
9. [Report a problem](#9-report-a-problem)
10. [Build from source](#10-build-from-source)
11. [Credits](#11-credits)
12. [License](#12-license)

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
- **Share as One File**: writes the save as one file, `PS5/FLAN-SAVES/Shared/<Title ID>_<save>_<date>.zip`, to send to
  someone. It holds the same folders as **Export to USB**; its `info.txt` leaves out the owner's user name and Account IDs. To install a
  shared file, copy it into `PS5/FLAN-SAVES/` on a USB drive, connect the drive and press **Square** to refresh: the
  save shows up with the other saves on the USB drive. Pick it and use **Install on This Console**. A .zip of an
  exported folder made on a computer works the same way.
- **Bring In Files (Experimental)**: puts files from somewhere else into this game's saves, such as the save files of the
  game's PC version or of its PS4 version. See [Saves from a PC or a PS4](#saves-from-a-pc-or-a-ps4-experimental).
- **Copy to Another Account**: lists the users on the console with their Account IDs. Pick one to sign a copy of
  the save for that user and install it for them. Pick **Enter an Account ID** and type the 16-digit ID to sign a
  copy for an account on another console: the copy is written to `PS5/FLAN-SAVES/` on a USB drive, for that console.
  A user who isn't signed in to PSN gets a copy without an Account ID, the way their own saves are made.
- **Install on This Console** (a save on a USB drive): lists the users on the console. Pick one to sign the save
  for that user and install it. Flan Saves finds the saves in `PS5/FLAN-SAVES/` (from **Export to USB** or a copy for
  another account) and in `PS5/SAVEDATA/GARLIC/`. The USB drive is left as it is.
- **Change Region**: lists every other region's copy of the game (US / Americas, Europe / UK / Australia, Japan,
  Asia and so on) and installs a copy of the save for it. Pick **Enter a Title ID** to type one in.
- **Delete**: moves the save to the Trash. See [Trash and replaced saves](#trash-and-replaced-saves).
- **Save a Log for Support**: see [Report a problem](#9-report-a-problem).

A save that a copy would replace is kept first: **Bring Back a Replaced Save** swaps it back.

Every game is listed under its store name, also after the game is deleted.

### Saves from a PC or a PS4 (experimental)

This is experimental: a game may not load files from its PC or PS4 version. Every file replaced is backed up first.

1. Play the game on the PS5 until it saves, so the PS5 save is there to take the files.
2. Put the files where Flan Saves finds them:
   - on a USB drive, in `PS5/FLAN-SAVES/Bring In/`: a folder with the files (for example the game's `SaveGames`
     folder from the PC), or the files themselves;
   - from a computer: open the web UI, open the save and press **Bring In Files**, then **Choose Files** or **Choose a
     Folder**;
   - a PS4 save of the game installed on this console or on a USB drive is offered as it is.
3. Select a save of the game, press **Options** and pick **Bring In Files**, then the folder or PS4 save.
4. Flan Saves lists which file goes where. Press **Bring In**.

Each file goes in place of the file with the same name. For an Unreal Engine game, the PC's `<slot>.sav` goes into the
PS5 save named `<slot>`, for every save of the game at once. A PC save kept as one `.sl2` file is unpacked into the
files the PS5 save keeps. A file that isn't the same kind as the file it would replace is left out, and the list
says why. Every file replaced is backed up first: **Restore a Backup** in the save's editor puts it back.

### Everything at once

On the home screen, press **Options** away from a save:

- **Back Up Everything**: pick **To a Computer** or **To a USB Drive**.
  - **To a USB Drive** copies every save on the console, for every user, to `PS5/FLAN-SAVES/` on a USB drive, each
    the way **Export to USB** copies one. The console's own backups (`sdimg_sce_bu_` saves) are left out.
  - **To a Computer** sends every save to a computer on your network as one .zip file. See
    [Back up to a computer](#back-up-to-a-computer).
- **Install Everything from a Computer**: pick a user, then a computer, then the backup .zip on that computer. See
  [Back up to a computer](#back-up-to-a-computer).
- **Install Everything from USB**: lists the users on the console. Pick one to install every save on the USB drive
  for that user. When a save was exported more than once, that user's own export is installed, or else the newest.
- **Trash**: the saves deleted from this console. Pick one to put it back, or pick **Empty the Trash**.
- **Bring Back a Replaced Save**: the saves an install, a copy or **Bring In Files** replaced. Pick one to swap it back in.
- **Save a Log for Support**: see [Report a problem](#9-report-a-problem).

### Back up to a computer

The PS5 can send every save to a computer on your network, and put them back from it. Nothing needs to be installed
on the computer: it uses a web browser.

The first time, the PS5 shows these steps:

1. On a computer on the same network as the PS5, open a web browser and go to the address the PS5 shows
   (`http://<PS5 IP address>:8082/pc`).
2. Give the computer a name, choose **Connect** and leave the page open.
3. On the PS5, choose **Check Again**, then pick the computer and **Back Up**.

The backup downloads to the computer as `Flan Saves Backup <date> <time>.zip`, wherever the browser saves downloads.
If the browser asks whether to keep the file, choose **Keep**. Saves of a game that's running are left out and listed
in the .zip's read-me. Press Circle on the PS5, or **Stop** on the page, to stop a backup.

Next time, open the page on the computer and pick it on the PS5. The page can also start a backup itself with
**Back Up Now**.

- To keep backups in the cloud, put the .zip in a Google Drive, OneDrive, Dropbox or iCloud Drive folder, or set the
  browser to ask where to save each download and pick a folder there.
### Put saves back from a computer

1. Open the Flan Saves page on the computer, as above.
2. On the PS5, press **Options** on the home screen and choose **Install Everything from a Computer**.
3. Pick the user to install the saves for, pick the computer, and choose **Continue**.
4. On the computer, choose **Choose Backup** and pick a backup .zip Flan Saves made.

The PS5 shows the backup coming in, then installs every save in it for that user, signed for their account. When a
save is in the backup more than once, that user's own copy is installed, or else the newest. A save already on the
PS5 with the same name is kept first, so **Bring Back a Replaced Save** can swap it back. A .zip made again with the
computer's own zip tool works too.

To use a USB drive instead, unzip the backup onto a drive formatted exFAT (the drive gets a `PS5/FLAN-SAVES` folder),
connect it to the PS5 and use **Install Everything from USB**, or open one save from the USB drive and use
**Install on This Console**.

### Trash and replaced saves

- A save deleted from the console (with **Delete**, or from the web UI) goes to the Trash first, with its icon and its
  place in the console's save list. The Trash keeps each save for 30 days, and the 40 newest saves (every save deleted in the last day stays). A save on a USB
  drive is deleted as it is.
- **Put Back** writes the save where it was. A save there now with the same name is kept as a replaced save first.
- A save that an install, a copy or **Bring In Files** replaced is kept in `/data/flan-saves/replaced/` (the last 5 of
  each save). **Bring Back** swaps it with the save there now, which is kept the same way.
- Close the game first: Flan Saves won't delete or put back a save while its game is running.
- In the web UI, the Trash and the replaced saves are in **Settings**.

### Languages

The app shows its menus, messages and buttons in the console's language when it is Spanish, French, German, Italian
or Portuguese, and in English for every other language. Value names come from the save and stay as the game wrote
them.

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
| Options | On a save: save options. Elsewhere: back up or install everything, or save a log | |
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
- **States and checkpoints**: in Unreal Engine saves, a value the game keeps as a gameplay tag (a mission's state, the
  current checkpoint) is picked from the states the save already uses, such as Unlocked or Completed.
- **Game settings**: settings files kept inside a save (graphics, audio, controls, field of view) are listed setting by
  setting.
- **Save Data**: every value of every file in the save, in the order the game stores it. **Search All Files**, at the
  top of the file list, finds a value or a group by its name or its value in every file; pick a result to go to it.

- **Find a Value**: works on any save. Enter a number you see in the game (money, ammo, a count) and press Triangle.
  Change the number in the game, save there, and search again for the new number until one place is left. Then set the
  value you want. Compressed and encoded saves are searched as their unpacked data and packed again after a change.
  **Kind of Number** sets the size of the number; the big-endian kinds are for games that store a number's bytes the
  other way round. A change is written only where the last search found the number, so after the game saves again,
  search again first.
  - For a value the game doesn't show as a number (a health bar, a meter), turn on **Search Without a Number** and press
    Triangle. Change the value in the game, save there, come back, pick how it changed in **Since the Last Search** (went
    up, went down, changed, stayed the same) and press Triangle. Repeat until few places are left, then set the value.
  - For a number the game rounds or shows as a bar, enter the lowest it could be in **Search For** and the highest in
    **Up To**. Decimals match to two places.
  - When another save of the same game holds a different number for the same thing, pick that save in **Compare With
    Another Save** and enter its number in **Its Value in That Save**. Only the places holding both numbers stay.
  - Once 16 places or fewer are left, enter a name in **Remember It As** (for example, Money) and press Triangle.
- **Remembered Values**: the values you named, shown in every save of that game. Change one like any other value.
  Each value is found again by the bytes around it, also after the game moves it in the file. **Forget a Value** takes
  one off the list. **Copy the List to USB** writes the list to `FLAN-SAVES/values/<Title ID>.values.txt` on a USB drive
  to share it, and **Add the List on USB** adds a list from there. The lists are kept in `/data/flan-saves/values/`.
- **About This Save**: what each file in the save is.

## 7. Backups

- Before any file changes, a copy goes to `/data/flan-saves/game_backups/<title ID>/` on the console. The files of
  the 10 newest changes to each save are kept.
- To undo a change, open the save, go to **Backups**, pick a time in **Restore a Backup** and press **Save**. The files
  as they are now are kept first, so a restore can be undone the same way.
- To keep a copy of every save off the console, use **Back Up Everything** (to a computer or a USB drive). See
  [Everything at once](#everything-at-once).
- A deleted save stays in the Trash for 30 days, and a replaced save is kept too. See
  [Trash and replaced saves](#trash-and-replaced-saves).

## 8. Web UI

While Flan Saves runs, open `http://<PS5 IP address>:8082` in a browser on the same network. From there you can browse
saves, download and upload save files, export and import saves, and back them up to USB or an FTP server.
`http://<PS5 IP address>:8082/pc` is the page for [Back up to a computer](#back-up-to-a-computer).

When a new version of Flan Saves is out, the web UI shows it next to the version number. Once a day, when the page
opens, your browser asks GitHub for the newest release. Turn this off in **Settings** with **Check for a new version
of Flan Saves**.

## 9. Report a problem

When a save doesn't show up or a change fails, save a log and send it with your report:

- On the home screen, press **Options** away from a save and pick **Save a Log for Support**. With a USB drive connected, the log
  is written to it as `flan-saves-log.txt`. Without one, Flan Saves shows an address to open on a phone or computer on
  the same network.
- When an action fails, its message has a **Save a Log** button.
- In the web UI, select **Download Support Log** above the log panel, or open
  `http://<PS5 IP address>:8082/api/diag`.

The log lists the console's firmware and free space, each user's save folders and files, the save databases, USB
drives, the saves the app doesn't show, and what Flan Saves did in this run, the run before, and the last run that
ended without stopping. User names, user and Account IDs, the cloud backup server and IP addresses are replaced
before the log leaves the console. Flan Saves keeps at most 1.5 MB of logs on the console, in
`/data/flan-saves/logs/`.

## 10. Build from source

1. Install the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) and the PS5 native app toolchain.
2. Set `PS5_PAYLOAD_SDK`, `PS5_NATIVE_TOOLCHAIN`, `PS5_CLANG` and `LLVM_CONFIG`.
3. Run `release/make_release.sh <version>`, for example `release/make_release.sh 1.5.0`.

The script builds the app, builds the payload with the app inside it, and writes `flan-saves.elf`, `SHA256SUMS`,
`payloads.json` and `icons.json` to `release/out/<version>/`.

- `backend/build.sh` builds the payload alone. `FLAN_APP_TAR` points it at the app to carry.
- `save-editor/build.sh` builds the app alone.
- `backend/tests/` holds the host tests: golden tests against Save Garage, and fuzzing under ASan and UBSan.

## 11. Credits

Based on Save Garage by NotHGM (https://github.com/NotHGM/save-garage), modified.

- [Save Garage](https://github.com/NotHGM/save-garage) by NotHGM (GPL-3.0 with its additional terms, in its notice
  and credits files in `backend/`)
- [garlic-savemgr](https://github.com/earthonion/garlic-savemgr) by earthonion, the save handling the payload is built
  on (GPL-3.0)
- vgmstream's HE-VAG table, used to play the UI sounds (`ui/NOTICE`)
- [PlayStation-Titles](https://github.com/andshrew/PlayStation-Titles) by andshrew, the game names and regions
  (MIT, `save-editor/packs/NOTICE`)
- The vehicle pictures from Save Garage, included with its author's permission (`save-editor/packs/NOTICE`)

## 12. License

GPL-3.0 (`LICENSE`), with Save Garage's additional terms for the parts based on it.
