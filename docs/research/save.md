---
kind: system
system: save
owns:
  functions:
    - "0x00155308"
    - "0x0015baa0"
    - "0x0015be00"
    - "0x0015c2c0"
    - "0x0041fcc8"
    - "0x004215d8"
    - "0x00421638"
    - "0x00421708"
    - "0x004219d0"
    - "0x00421ad0"
    - "0x00421d98"
    - "0x00421e68"
    - "0x00421f98"
    - "0x00422358"
---
# Profiles, options and saving

Verified against: `SLUS_212.15` (SHA1 `e9cb2cc4...`) and Xbox `default.xbe` (SHA1 `fe246a74...`), both NTSC-U.

The PS2 is the reference for every behaviour on this page; the Xbox sections describe the Xbox build's save, which the
importer reads.

## Purpose

What a **profile** is (the record the game keeps per player name), what the STORY screens write into it, how the
options change the game, and how the **save system** puts profiles on the memory card: the file layout, the
load / save / autosave flow and the card dialogs. The screens' look and their transitions are on
[Front end](frontend.md#profile-manager); the start-up card check on [Front end](frontend.md) (mode 6) and
[Boot](boot.md); what happens after `Menu.startGame` on [Front end](frontend.md#story-start) and
[Scripts](scripting.md#run-next-mission); the inventory, unlockables and statistics on
[Inventory, unlockables and statistics](player-state.md).

In short: a profile is a **1,284-byte record** (version `0x11`, an 8-character name, the unlockables, the per-mission
best scores, the Rumble data, the banked money, the options and 128 script flags). Six of them make the one save file,
`BASLUS-21215/BASLUS-21215` (7,704 bytes), beside `WARR.ICO` and `icon.sys`. There is **no checksum**. The game
saves only by **autosave**: right after a new profile is made, at the end of each mission, and from the hub.

## Original structure

`Warriors/W_SaveSystem.cpp` (the profile slots and the record), `Warriors/W_PS2SaveSystem.cpp` (the card files, a state
machine), `Device/ps2/memorycard/mcbase.cpp` (the card library wrapper, [below](#card-library)),
`GameModes/Gm_MemoryCard.cpp` (mode 6, the dialogs), `GUI/ProfileManagementGUI/PM_*.cpp` (the screens),
`GUI/TextEntryPad.cpp` (name entry), `GUI/OptionMenu.cpp` (the in-game options). Names are ours.

| Address | Name | Role | Evidence |
| --- | --- | --- | --- |
| `0x006fe2f8` | `g_PS2SaveSystem` | the save system (pointer at `0x00515024`; vtable at `+0x128` = `0x00545fa0`) | confirmed (code) |
| `0x00421348` | `SaveSystem_Init` (slot `+0x14`) | measures the record, builds the template and the six-slot image | confirmed (code) |
| `0x00421708` | `Profile_Write(ss, file, slot)` | serialises the game state into one slot | confirmed (code) |
| `0x00421ad0` | `Profile_Read(ss, file, slot)` | the reverse, applying each option | confirmed (code) |
| `0x00421638` / `0x004219d0` | `ProfileHeader_Write` / `_Read` | the 16-byte slot header | confirmed (code) |
| `0x00421e68` | `Profile_Create(ss, slot, name)` (slot `+0x4c`) | a new profile from the template | confirmed (code) |
| `0x00421f98` / `0x00422028` | `Profile_Delete` (slot `+0x54`) / `Profile_UndoDeletes` (slot `+0x5c`) | | confirmed (code) |
| `0x00421d98` | `SaveSystem_WriteCurrent` | all six headers, then the current slot's record | confirmed (code) |
| `0x0041fcc8` | `PS2Save_CheckFileSizes` | the three save files' sizes, before a load | confirmed (code) |
| `0x0041ff68` | `PS2Save_Service` (slot `+0x1c`) | one step of the card state machine | confirmed (code) |
| `0x00420060` / `0x00420570` / `0x004206a0` | `PS2Save_CreateStep` / `_LoadStep` / `_SaveStep` | states 4, 5, 6 | confirmed (code) |
| `0x00155308` | `Autosave_Request` | pushes mode 6 in save mode | confirmed (code) |
| `0x0015baa0` / `0x0015be00` / `0x0015c2c0` | mode 6 `Enter` / `Update` / `Exit` | the card dialogs | confirmed (code) |
| `0x00418a88`, `0x00418aa8`, `0x00418ac8`, `0x0041a410` | the per-pad and global option setters ([below](#options)) | | confirmed (code) |
| `0x001b4838` | `Gamma_Set(level)` | the brightness | confirmed (code) |

## Data

### The profile record {#record}

Confirmed (code) at the addresses cited unless a line says otherwise.

`Profile_Write` (`0x00421708`) writes these fields in this order, little-endian; `Profile_Read` (`0x00421ad0`) reads
them back the same way. The record size is measured, not fixed: `SaveSystem_Init` writes a fresh game state into a
scratch memory file and keeps its length (`ss + 0x108`), **0x504 = 1,284 bytes** (PCSX2 read the same). Confirmed
(code) for the order; the runtime dump of a new profile matched every offset.

| Offset | Size | Field | Live copy | Default (new profile) |
| --- | --- | --- | --- | --- |
| `0x000` | 4 | version, always `0x11` | | `0x11` |
| `0x004` | 8 | the name, no terminator when 8 characters long | slot `+0x04` | the typed name |
| `0x00c` | 4 | "story finished on HARDCORE SOLDIER" (unlocks the fourth difficulty, [below](#story-screens)) | slot `+0x28` | 0 |
| `0x010` | 0x168 | the per-mission best records: 30 × 12 bytes, indexed by the level record's mission byte (`+0x0c`): `+0` best score, `+4` a running total (the statistics screen shows it as the mission's time in seconds, `GameStats_FormatTime`, [Front end](frontend.md#game-stats)), `+8` a grade byte, `+9` a percentage byte | stats object `0x006fe490 + 0x300` (`0x00423098`, `0x004231b8`) | zeros |
| `0x178` | 0x50 | the unlockables' **locked** bits, 640 (a set bit is locked) | `0x006fe8f8` | all ones |
| `0x1c8` | 0x50 | a second 640-bit set of the unlockables (the "new" marks, inferred) | `0x006fe948` | zeros |
| `0x218` | 0x254 | the Rumble custom-gang store ([Front end](frontend.md#rumble-gangs); written and read by `0x00202fc0` / `0x00203040`, confirmed (code)) | `0x0063ef80` | zeros |
| `0x46c` | 0x40 | the store's first 512 bits (the owned character types) again, packed per word | `0x0063ef80` | zeros |
| `0x4ac` | 4 | the **banked money** | `W_GameState + 0x480` | 0 |
| `0x4b0` | 0x14 | the option block: `+0x04` brightness byte, `+0x08` SoundFX volume, `+0x0c` Music volume (floats); `+0x00`, `+0x10` unidentified | `W_GameState + 0x57a0` | 0, 40, 0.9, 0.9, 0 |
| `0x4c4` | 4 × 3 × 2 | per pad (P1 then P2): invert camera, auto-adjust camera, vibration | `W_GameState + 0x440 + pad × 4`, `+0x448 + pad × 4`, byte `+0x56de + pad` | 0, 1, 1 |
| `0x4dc` | 4 | 2P split-screen merge | `W_GameState + 0x450` | 1 |
| `0x4e0` | 4 | subtitles | `W_GameState + 0x438` | 0 (English) |
| `0x4e4` | 4 | Pro Logic II (stored inverted in the menu) | sound manager `0x0050aa84 + 0x3faa8` | 0 |
| `0x4e8` | 4 | the Video setting, Normal or Wide | device slot `+0xd4`; applied on leaving the profile manager | 0 |
| `0x4ec` | 4 | difficulty (stored as a byte) | `W_GameState + 0x43c` | 1 |
| `0x4f0` | 4 | the low 32 bits of the 64-bit game-hint flag word ([HUD messages](hud-messages.md#hint-flags)); bits 32-63 are not saved, and a load leaves them as they were | `W_GameState + 0x00` | 0 |
| `0x4f4` | 0x10 | the script flags 1-128 (`SetLUASaveDataBool`) | `W_GameState + 0x572c` | zeros |

**Not saved**, confirmed (code) by their absence from `Profile_Write`: the checkpoint (`W_GameState + 0x33a`), the
inventories (only the money banked at the end of each mission, below), the running statistics, the eight
`SetLUASaveDataFloat` slots (`W_GameState + 0x570c`), the language (`+0x120`). Story progress is the unlockables:
completing a level unlocks its `(level, 0, 0)` records ([Scripts](scripting.md#level99)), and `runNextMission` picks the
next mission from them; a loaded profile always starts that mission at checkpoint 1 (inferred from
`runNextMission(1)`).

**The money bank.** Mode 0xb's `Update` (`0x0015d160`), after a mission, adds each player's money (inventory item 2,
`0x0041e420(inv, player, 2)`) to `W_GameState + 0x480` (`0x0041e398`); `0x0041ef38` adds to it as well. Confirmed
(code).

### The save system's slots {#slots}

Confirmed (code) at the addresses cited unless a line says otherwise.

The save system holds six 0x2c-byte slot records at `ss + 0x00` (cleared by `0x00421dd0`), the record length
(`+0x108`), the image length (`+0x10c` = 6 × `+0x108`), a memory file of the whole image (`+0x110`), the template
(`+0x114`, the record of a fresh game state), the current slot (`+0x118`), a "bad version" flag (`+0x11c`) and
**saving enabled** (`+0x124`). Confirmed (code) at `0x00421348`; PCSX2 read: `+0x108` = `0x504`,
`+0x10c` = `0x1e18`.

| Slot offset | Meaning | Accessors (vtable slot) |
| --- | --- | --- |
| `+0x00` | used | `+0x64` |
| `+0x04` | name, 8 bytes, `+0x0c` always 0 | `+0xbc` |
| `+0x0d` | the name before a delete, for undo | |
| `+0x16` | 6 bytes, a date and time (`0x0041f730` turns the console clock from BCD) | `+0xc4` |
| `+0x1c` | created since the last save | `+0x6c` / `+0x8c` |
| `+0x20` | deleted | `+0x74` / `+0x84` |
| `+0x24` | not loadable (the header is skipped on load; `PM_Load` sends it to `PM_Delete`) | `+0x7c` / `+0x94` |
| `+0x28` | the fourth-difficulty unlock | `+0xac` (any slot) |

Other calls: `+0x9c` the number of used slots, `+0xa4` the first free slot (0 when all six are used), `+0xb4` sets
`+0x28` of the current slot when saving is enabled, the difficulty is 2 and every story level (mission bytes 1-23) is
unlocked (`0x00424540`), `+0xcc` loads a slot into the game state (`Profile_Read`). Confirmed (code).

### The containers players have {#import-containers}

None of this is the game's code, which reaches the card through Sony's `libmc` ([The card library](#card-library)). The
layout below is inferred from the formats as the open-source card tools (mymc, uLaunchELF) and PCSX2 read and write
them. The numbers the run recorded are confirmed (runtime), run r-20261118-ps2-card-save, on a card
the game formatted and saved to in PCSX2 and that a separate script read back: a card file of 8,650,752 bytes, 512-byte
pages, two to a cluster, 8,192 clusters, the allocation offset 41, the root directory at cluster 0 with 3 entries, the
indirect FAT cluster 8, and the save folder's 5 entries with the data file (7,704 bytes), the icon (79,128) and
`icon.sys` (964). The other values (the erase block, the backup blocks, the end of allocation, the bad block list, the
card type and flags, the entry modes, times and attributes) are inferred from those tools. A player's save of the game
is the folder `BASLUS-21215` with its data file of the same name, in one of these containers:

| Container | What it is | How it is told apart |
| --- | --- | --- |
| PCSX2 card file (`Mcd001.ps2`) | the whole card, page by page: 512 bytes of data and 16 of error-correction spare each, 8,650,752 bytes for 8 MB | starts with the 28 bytes `Sony PS2 Memory Card Format` and a space; size = pages × 528 |
| Card dump (MemCard PRO, SD2PSX, card tools; `.mc2`, `.bin`, `.ps2`) | the same pages without the spares, 8,388,608 bytes for 8 MB | the same magic; size = pages × 512 |
| PCSX2 folder card | a folder per card: `_pcsx2_superblock`, PCSX2's index files, and one plain folder per save holding its files | a folder with `_pcsx2_superblock` |
| A copied save folder | `BASLUS-21215/` copied off a card (uLaunchELF to USB), alone or in a copy of the card's root | a folder holding the data file, or `BASLUS-21215/` with it |
| PSU export (`.psu`: EMS, uLaunchELF, mymc) | one save: the folder's directory entry, its `.` and `..` entries, then per file its entry and bytes padded to 1,024 | 512-byte entries, the first a folder's, the second `.` |
| The data file alone | `BASLUS-21215`, 7,704 bytes | its size |

**The card file system.** Little-endian. The superblock is page 0: the magic (28 bytes), a version string (12), the page
size `+0x28` (u16, 512), pages per cluster `+0x2a` (2, so 1,024-byte clusters), pages per erase block `+0x2c` (16),
clusters on the card `+0x30` (u32, 8,192 for 8 MB), the allocation offset `+0x34` (the first allocatable cluster, 41 on
the card of the run), the end of allocation `+0x38`, the root directory's first cluster `+0x3c` (counted from the
allocation offset), the two backup blocks `+0x40`, `+0x44`, the indirect FAT cluster list `+0x50` (32 words, cluster
numbers counted from the card's start, 0 after the last) and the bad block list `+0xd0`; the card type `+0x150` (2) and
flags `+0x151`. The FAT is reached in two steps: for allocatable cluster *c*, word *c* / 256 / 256 of the list names an
indirect cluster, its word (*c* / 256) % 256 names a FAT cluster, and that cluster's word *c* % 256 is the entry. An
entry with bit 31 set is in use and its low 31 bits name the next cluster, all ones for the end of the chain; one
without it is free. A directory is a chain of 512-byte entries: mode `+0x00` (u16: `0x8000` exists, `0x0020` folder,
`0x0010` file, `0x0001`-`0x0004` read, write, run), length `+0x04` (a file's bytes, a folder's entries), creation time
`+0x08` (8 bytes), first cluster `+0x10`, the entry's place in its parent `+0x14`, modification time `+0x18`, attributes
`+0x20`, the name `+0x40` (32 bytes, zero-terminated). The root's first entry, `.`, holds the root's entry count; a
folder's own `.` entry holds 0, so its count is read from its entry in the root. On the card of the run the root held
`.`, `..` and `BASLUS-21215` (5 entries: `.`, `..` and the three files of [The save file on the card](#card-files)) and
the indirect FAT list named cluster 8.

**What Coney does not read**: CodeBreaker (`.cbs`, compressed and enciphered), Action Replay MAX (`.max`, LZARI
compressed), SharkPort and X-Port (`.sps`, `.xps`) and the PS3's `.psv` exports; a player converts one to a PSU with a
card tool first. Whether the PAL and Japanese builds' saves (another folder name) hold the same record is not known
([Open questions](#open-questions)).

### The Xbox build's save {#xbox-save}

The Xbox build keeps the same profile, laid out a little differently, in a save of the console's own kind: one save
folder per profile, each signed. Every claim in this section and the next two is about the Xbox build (the NTSC-U
`default.xbe`); the PS2 stays the reference for what a profile holds.

**Where it lives.** The game's saves are the console's: the title folder `UDATA/5454009b` (the XBE certificate's title
id `0x5454009b`) on the hard disk's data partition (`E:`, which the game reaches as `U:`) or on a memory unit (`F:` to
`M:`), and in it one folder per save, named by twelve upper-case hexadecimal digits that the Xbox library makes from
the save's name. A save folder holds the dashboard's `SaveMeta.xbx` (UTF-16 with its byte-order mark, a line `Name=`
and the save's name) and the game's data file `profile.dat`; the title's `TitleMeta.xbx`, `TitleImage.xbx` and
`SaveImage.xbx` sit in the title folder beside the save folders. The game's load (Xbox `0x0033efe0`) walks the drive's
saves with `XFindFirstSaveGame` and `XFindNextSaveGame`, at most six, opens each with `XCreateSaveGame` (Xbox
`0x00347324`) and reads its `profile.dat` into the next of the six slots, naming the slot after the save (its first
eight characters); the save step (Xbox `0x0033f510`) creates the save under the slot's name and writes the slot's record
there (Xbox `0x0033f360`). Confirmed (code) at those Xbox addresses. Confirmed (runtime), run
r-20261119-xbox-profile-save-signature: on the Xbox in xemu, a save made by calling the save step for slot 0 named
`CONEY` gave a folder of twelve hexadecimal digits under `UDATA/5454009b` holding a 26-byte `SaveMeta.xbx` (the
byte-order mark, `Name=CONEY` and a line break) and a 1,230-byte `profile.dat`.

**The data file** is the record ([below](#xbox-record)) followed by a 20-byte signature: the HMAC-SHA1 of the record,
keyed by the title's signature key, as the Xbox library's `XCalculateSignatureBegin(0)` (a roamable signature, so a
save copied to another console still loads), `XCalculateSignatureUpdate` and `XCalculateSignatureEnd` make it. The
Xbox load (Xbox `0x0033eda0`) refuses a file whose size is not the record's and 20 more, reads the record, signs it
again and compares the 20 bytes; a save that fails either check is marked **not loadable** (slot `+0x1f`), and its slot
keeps the save's name. Confirmed (code) at Xbox `0x0033eda0` and `0x0033f360`. Confirmed (runtime), run
r-20261119-xbox-profile-save-signature: the Xbox save's last 20 bytes equalled the HMAC-SHA1 of the 1,210 bytes before
them under the kernel's key.

**The key is the console's, not the XBE's.** The Xbox library's `XCalculateSignatureBegin` (Xbox `0x00346e2f`,
`0x00346c57`) keys the HMAC with the Xbox kernel's exported `XboxSignatureKey` (its thunk at Xbox `0x0040fcac`), 16
bytes, or with one of the `XboxAlternateSignatureKeys` for another title id. Confirmed (code) at those Xbox addresses.
That key is not the 16 bytes of the XBE certificate's signature key (certificate `+0xd0`, Xbox `0x00010254`): in xemu
the two differed in all 16 bytes, confirmed (runtime), run r-20261119-xbox-signature-key-source. The Xbox kernel makes
the key from the certificate's when it starts the game, with a key of its own (the HMAC-SHA1 of the certificate's key
under the kernel's `XboxCERTKey`, inferred from the console's public documentation; the step is in the kernel, which
the XBE does not hold). So the key cannot be read from the player's XBE alone.

**The slots.** The Xbox save system (Xbox `0x005ba518`, vtable Xbox `0x00447148`, built by the static initialiser at
Xbox `0x0035c820`) keeps six slot records of `0x1d` bytes (used `+0x04`, the name `+0x05`, not loadable `+0x1f`, the
fourth-difficulty unlock `+0x20`), the record length (`+0xb4`), the six-slot image (`+0xb8`, its memory file `+0xbc`)
and the drive (`+0xcc`, an index into `UFGHIJKLM`). After the load, the Xbox `SaveSystem_ReadHeaders` (Xbox
`0x0033c3f0`) runs `ProfileHeader_Read` (Xbox `0x0033bc60`) on each slot not marked not loadable: version `0x11`, or
else the "bad version" flag (`+0xc8`); then the record's name over the save's, the slot **used when the name's first
byte is not zero**, and the unlock byte. Confirmed (code) at those Xbox addresses. Confirmed (runtime), run
r-20261119-xbox-profile-record-size: on the Xbox in xemu, `+0xb4` read 1,210, `+0xb8` 7,260 and `+0xcc` 0 (`U:`, the
hard disk).

#### The Xbox record {#xbox-record}

Confirmed (code) at the Xbox addresses cited unless a line says otherwise.

The Xbox `Profile_Write` (Xbox `0x0033bae0`) and `Profile_Read` (Xbox `0x0033bcf0`) write and read the PS2's fields in
the PS2's order, with three differences: the fourth-difficulty unlock and the options are one byte each, not words; the
Rumble store's gangs are 4 bytes shorter; and there is no Video setting. The record is **1,210 bytes** (`0x4ba`),
measured as on the PS2, by the Xbox `SaveSystem_BuildTemplate` (Xbox `0x0033c2d0`); confirmed (runtime), run
r-20261119-xbox-profile-record-size.

| Offset | Size | Field | On the PS2 ([The profile record](#record)) |
| --- | --- | --- | --- |
| `0x000` | 4 | version, `0x11` | the same |
| `0x004` | 8 | the name | the same |
| `0x00c` | 1 | story finished on HARDCORE SOLDIER | a word |
| `0x00d` | 0x168 | the per-mission best records (Xbox `0x005ba300`) | the same |
| `0x175` | 0x50 + 0x50 | the unlockables' locked and "new" sets, twenty words each (Xbox `0x0033e650`) | the same |
| `0x215` | 0x22c | the Rumble store (Xbox `0x004fbdc8`, below) | 0x254 bytes |
| `0x441` | 0x40 | the store's first 512 bits, packed (Xbox `0x0012c6d0`) | the same |
| `0x481` | 4 | the banked money (`W_GameState + 0x458`) | the same |
| `0x485` | 0x14 | the option block (`W_GameState + 0x5e80`): the brightness byte `+0x04` (`Gamma_Set`, Xbox `0x000ddd50`), the two volumes `+0x08` and `+0x0c` | the same |
| `0x499` | 3 × 2 | per pad, P1 then P2: invert camera (Xbox `0x00334eb0`), auto-adjust camera (Xbox `0x00334ed0`), vibration (Xbox `0x00335cc0`) | words |
| `0x49f` | 1 | 2P split-screen merge (Xbox `0x00334ef0`) | a word |
| `0x4a0` | 1 | subtitles (`W_GameState + 0x422`) | a word |
| `0x4a1` | 1 | a sound manager setting (Xbox `0x00026610`, `+0x423e8`) in the PS2's Pro Logic II place; its name in the Xbox menu is not traced | a word |
| | | no Video setting | a word |
| `0x4a2` | 4 | difficulty (a byte, `W_GameState + 0x423`) | the same |
| `0x4a6` | 4 | `W_GameState + 0x00` | the same |
| `0x4aa` | 0x10 | the script flags 1-128 (`W_GameState + 0x56e8`) | the same |

**The unlockables' bit order.** The Xbox `Unlockables_Write` (Xbox `0x0033e650`) packs unlockable *w* × 32 + *b* into
bit *b* of word *w*, so in the little-endian record unlockable *i* is byte *i* / 8, bit *i* % 8; the Rumble store's
packed bits (Xbox `0x0012c6d0`) are laid out the same way. Confirmed (code) at those Xbox addresses. That the PS2's
`Unlockables_Write` (`0x00424a20`) packs them the same way is inferred from the two builds sharing the record's fields
and order ([Open questions](#open-questions)).

**The Xbox Rumble store** (the store's functions at Xbox `0x0012c330`-`0x0012c5c0`): the 512 owned bits (`+0x000`), ten
gangs of `0x30` bytes from `+0x040` (in use, a byte, `+0x00`; the name, 10 characters at `+0x01` and `+0x0b` = 0; the
nine members' character types, words from `+0x0c`, `0x160` for none), the gang being edited `+0x220`, the member being
edited `+0x224` and "changed" `+0x228` (a byte, cleared after each write). The PS2's gang is the same with a word for
"in use" and the name at `+0x04` ([the store](frontend.md#rumble-gangs)), so every field has its place in the other.

### The Xbox containers players have {#xbox-containers}

None of this is the game's code, which reaches the disk through the Xbox kernel. A player's Xbox save of the game is
the title folder `UDATA/5454009b` with its save folders, in one of these containers:

| Container | What it is | How it is told apart |
| --- | --- | --- |
| A copied save folder | save folders copied off the console (FTP from a modded console, a memory-unit tool): one save's folder, the title folder `5454009b`, or `UDATA` or the whole `E:` above it | a folder holding `profile.dat` or `SaveMeta.xbx`, or `5454009b` (alone or under `UDATA`) |
| `profile.dat` alone | one save's data file | 1,230 bytes starting with the version `0x11` |
| xemu's hard-disk image (`xbox_hdd.qcow2`) | the console's whole 8 GB disk in QEMU's copy-on-write format | starts with `QFI` and `0xfb` |
| A raw hard-disk image | the same disk byte for byte (a dump of a console's disk, or xemu's converted) | a FATX volume at `0xabe80000` |
| A FATX volume image | one partition, or a memory unit's 8 MB | starts with `FATX` |

The values the run recorded are confirmed (runtime), run r-20261119-xbox-hdd-fatx-layout, read from an xemu copy's own
disk image on which the Xbox game had made its title folder: a qcow2 image of version 3 with 64 KB clusters and an 8 GB
disk; at `0xabe80000` the data partition, `0x131f00000` bytes, a FATX volume of 32 sectors per cluster (16 KB), its
root at cluster 1, 313,280 clusters with 4-byte FAT entries and a FAT of `0x132000` bytes; `UDATA` holding four title
folders, and `5454009b` its `TitleMeta.xbx` (50 bytes), `TitleImage.xbx` (10,240) and `SaveImage.xbx` (4,096). The
rest of this section is inferred from the formats as QEMU and the open-source Xbox disk tools read them.

**FATX.** Little-endian. A volume starts with a 4 KB superblock: the magic `FATX`, a volume id `+0x04`, sectors per
cluster `+0x08` (512-byte sectors), the root folder's first cluster `+0x0c`. The FAT follows at `0x1000`, one entry per
cluster of the volume (its size divided by the cluster size), 16-bit while there are fewer than `0xfff0` clusters and
32-bit from there, padded to a multiple of 4 KB; cluster 1 starts right after it. An entry of 0 is free, the highest
values (from `0xfff0`, or `0xfffffff0`) end a chain, and any other names the next cluster. A folder is a chain of
64-byte entries: the name's length `+0x00` (`0xe5` a deleted entry, `0x00` or `0xff` the end of the folder), attributes
`+0x01` (`0x10` a folder), the name `+0x02` (up to 42 characters, compared ignoring case), the first cluster `+0x2c`,
the size `+0x30`, then three dates and times. The retail hard disk's partitions are at fixed places, and the data
partition (`E:`) is at `0xabe80000`, `0x131f00000` bytes, on every disk.

**qcow2.** Big-endian. The header: the magic, the version `+0x04` (2 or 3), a backing file's name `+0x08` (its offset)
and `+0x10` (its length), the cluster bits `+0x14`, the disk's size `+0x18`, the encryption method `+0x20`, the L1
table's entries `+0x24` and offset `+0x28`; version 3 adds incompatible feature bits `+0x48` (bit 0 not closed cleanly,
1 corrupt, 2 an external data file, 3 a compression type, 4 extended L2 entries). A disk cluster's place in the file is
found in two steps: L1 entry *c* / (cluster size / 8) gives an L2 table's offset (bits 9-55), and that table's entry
*c* % (cluster size / 8) the cluster's offset (bits 9-55; bit 62 marks a compressed cluster, and bit 0 in version 3 a
cluster of zeros). An offset of 0 at either step is a cluster never written, which reads as zeros. Internal snapshots
keep tables of their own and leave the current disk's alone.

## Behaviour

### A new profile: what each STORY screen writes {#story-screens}

Confirmed (code) at the addresses cited unless a line says otherwise.

Every write below is confirmed (code); the values on a fresh boot were also read in PCSX2.

1. **`PM_Profile`** (init `0x0020be68`, accept `0x0020c588`): with no profiles it offers only CREATE NEW PROFILE (code
   1) and RELOAD PROFILES (code 3, calls `Menu.reloadProfiles`); with some, USE EXISTING PROFILE (0), CREATE (1, left
   out when all **six** slots are used) and DELETE PROFILE (2, sets `0x0050f5a0` = 1, which makes `PM_Load` lead to
   `PM_Delete`).
2. **`PM_Create`** (init `0x002050f0`, the pad's callback `0x002054a0`): stores the first free slot in `0x0050f594`
   and opens a text-entry pad (`TextEntryPad_Setup`, `0x001cc2f0`) whose text starts as the pending name at `0x0063f1d8`
   (**empty** on a fresh
   boot; it keeps the last name typed, and triangle on this screen clears it). Name entry, `0x001cca80`:
   - **Keys**: the characters of global string `0x97` in order, A-Z, 1-9, 0, `_`, `!`, `?`, `.`, then five blank
     spacers, then OK (string `0x99`) and DEL (`0x9a`): 47 keys on a 12-column grid. `_` types a **space**.
   - **Length**: at most **8**; a key when full plays cue `0xe` and does nothing; the eighth character moves the
     cursor to OK. DEL removes the last character (cue `0xc`); a character plays cue 10.
   - **OK**: refused (cue `0xe`) when the name is empty or only spaces; otherwise cue `0xb` and the callback, which
     compares the name with every used slot's name **case-sensitively** (`strcmp`) and, on a match, shows global
     string `0x86` and stays; else copies the name to `0x0063f1d8` and returns 0 (→ `PM_Difficulty`).
   - At runtime the pad started empty with a limit of 8 (`pad + 0x7c`), the eighth key jumped to OK, and the name was
     kept at `0x0063f1d8`.
3. **`PM_Difficulty`** (init `0x002067d8`, accept `0x00206d88`): items SUCKER (`0x90`), BOPPER
   (`0x91`), HARDCORE SOLDIER (`0x92`), and UNLEASH THE FURY (`0x93`) only when some slot has `+0x28` set. The cursor
   starts on BOPPER, or on the fourth item when it is there. Cross writes the **cursor index** to the byte
   `W_GameState + 0x43c` (0 easy, 1 normal, 2 hard, 3 fury, as `GetProfileDifficulty` reports) and plays cue 9.
4. **`PM_Light`** (init `0x00208510`, commands `0x00208cc0`, setter `0x00208c18`): a bar from 0 to 100 that **always
   starts at 40**; left and right step it by 5 (cue 6). Every step calls `Gamma_Set(value)` ([Brightness](#brightness)),
   so the picture changes while the bar moves; the screen also shows a test picture and global string `0x118`. Cross
   sets **saving enabled** (`ss + 0x124` = 1) and plays cue 9. At runtime: 40, one step right made `+0x57a4` 45, one
   left 40 again; cross set `+0x124` to 1.
5. **`PM_Subtitles`** (init `0x0020cab8`, accept `0x0020cf30`): ON (`0x95`) and OFF (`0x96`); the cursor starts on OFF
   when the language (`W_GameState + 0x120`) is 0, English, else on ON. Cross writes `W_GameState + 0x438` = 1 for ON,
   0 for OFF, plays cue 9 and sets three flags: `0x0050f5b4` ("a new game was started", read by the autosave
   request), `0x0050f598` ("create the pending profile") and `0x0050f5b0` (**the profile manager is done**).

**How the flow ends** (the open item on [Front end](frontend.md#story-start)): no screen empties the screen flow. A
screen that starts a game sets the done flag `0x0050f5b0`; the controller's update (`0x00204ba0`) returns it, and
mode 0x12's `Update` (`0x0015e238`) then queues a fade to black (`ScreenFx_Queue(1.0, 1)`); when the fade is over
(`0x005fdeb8 + 0x1d4` clear) it stops the music (`0x0010fba8`, inferred) and returns 0, so the loop pops the mode.
`PM_Subtitles` does this for a new profile;
`PM_Load_OnCommand` (`0x002098b0`) and `PM_Continue_OnCommand` (`0x00203800`) do it for a saved one, after loading the
chosen slot into
the game state (slot `+0xcc`) and setting saving enabled. Confirmed (code); at runtime the done flag was set on the
cross and mode 0x12 was gone 0.65 s later.

**Mode 0x12's `Exit`** (`0x0015e130`): if `0x0050f598` is set, `Profile_Create(slot 0x0050f594, name 0x0063f1d8)`
(`0x00421e68`): mark the slot used and created, copy the name, copy the **template** into the slot, write its header,
load the slot into the game state, then put back the difficulty, brightness and subtitles chosen on the screens. So a
new profile is a fresh game with the three choices. Then `Menu.startGame` (when the controller finished normally and
Rumble mode was not chosen) and the Video setting is applied (`0x00194e28`). Confirmed (code); at runtime slot 0 held
the name, used = 1, created = 1.

### Brightness {#brightness}

Confirmed (code) at the addresses cited unless a line says otherwise.

`Gamma_Set(level)` (`0x001b4838`) clamps the level to 255, stores it in the byte `W_GameState + 0x57a4`, and sets the
light manager's **brightness offset** `+0x90` to `(level / 255, level / 255, level / 255, 1)` through `0x0017ec38`,
which adds the change to the colour of every ambient and directional light the manager holds (`0x0017ed60`). The
manager's constructor (`0x0017d640`) sets the same offset to 40 / 255, so 40 is the brightness of a game that never
touched the setting. The other offset, `+0xa0`, belongs to the script call `SetGammaOffset` (`0x0017ec80`). How the
offset lights the world: [The streamed world](world.md#lighting). Confirmed (code); PCSX2: `+0x90` read
0.1569 (40/255) and 0.1765 (45/255) as the bar moved, `+0xa0` stayed 0.

### The other options {#options}

Confirmed (code) at the addresses cited unless a line says otherwise.

The in-game options menu (`0x001d86a8`) shows Lighting (the brightness bar), Camera (Invert P1 / P2 Cam, Auto Adjust
P1 / P2 Cam, 2P Split Screen Merge, left out in level 102), Vibration (P1 / P2 Controller), Subtitles, Video (Normal,
Wide), Audio (Music and SoundFX sliders, Pro Logic II) and Restore Default. Each writes the live copy in the record
table above through a setter that also updates the code's own global: invert `0x00418a88` (and `0x0050b1f8 + pad`, the
camera's pitch inversion), auto-adjust `0x00418aa8` (`0x0050b240 + pad`), merge `0x00418ac8` (`0x0050b1c4`), vibration
`0x0041a410` (turning it on gives a short rumble), SoundFX `0x00110638` (sound manager `+0x3fa20`), Music `0x001105b0`.
**Restore Default** (`0x001d80e0`) sets brightness 40, both volumes 0.9, invert off, auto-adjust on, merge on,
vibration on, subtitles off, Pro Logic II off and the half-word `W_GameState + 0x454` to 0. Confirmed (code).

### The save file on the card {#card-files}

Confirmed (code) at the addresses cited unless a line says otherwise.

| Path | Size | What |
| --- | --- | --- |
| `BASLUS-21215/` | | the save directory |
| `BASLUS-21215/BASLUS-21215` | 7,704 | six profile records, slot *n* at *n* × 1,284 |
| `BASLUS-21215/WARR.ICO` | 79,128 | the icon, copied from the disc's `WARR.ICO` |
| `BASLUS-21215/icon.sys` | 964 | the standard `PS2D` header: title "The Warriors", all three icons `WARR.ICO` (`0x0014ad90`) |

Confirmed (code) at `0x00420060`; in PCSX2 the card image after the first save held exactly these three
files with these sizes, every slot header was version `0x11`, slot 0 held the typed name, difficulty 1, brightness 40
and the defaults above, slots 1-5 were empty records. A string `BASLUS-21215/bugstar.dat` (`0x0041f8b0`,
`0x0041f960`) is a 20-byte debug file the shipped game does not write on this path (it was absent).

**Integrity**: no checksum or CRC. Loading checks the three files' sizes (`PS2Save_CheckFileSizes`, `0x0041fcc8`:
`WARR.ICO` 79,128, `icon.sys` 964, the data file the image length; any other size is "corrupt"; with no card present it
reports nothing wrong) and each header's version (`0x11`; another sets `ss + 0x11c`).

**Which slots hold a profile.** After the load step has read the whole image (a short read leaves the save system idle
with no profiles, `0x00420570`), `SaveSystem_ReadHeaders` (`0x004215d8`) runs `ProfileHeader_Read` (`0x004219d0`) for
slots 0-5 in turn. For a slot not already marked not loadable (`+0x24`) it reads the version word at the slot's offset
(slot × record length); with `0x11` it copies the 8-byte name into the slot record, terminates it, marks the slot
**used when the name's first byte is not zero**, and reads the next word into `+0x28` (the fourth-difficulty unlock).
Another version leaves the slot unused and sets the "bad version" flag. So an empty slot is any record whose name starts
with a zero byte, which a new card's zeroed data file and the template's empty name both give. Confirmed (code) at
`0x004219d0` and `0x004215d8`. **Space**: a new save needs `round_up_5(ceil(7,704 / 1024) + 83)` = **95 KB** free (`0x0041fb78`);
the check is made only when the directory is absent. Confirmed (code).

**The card state machine** (`ss + 0x184`, one step per frame from `PS2Save_Service`): 1 idle; 2 detect (after slot
`+0xf4`); 3 format (slot `+0x11c`); 4 **create**: make the directory, write a zeroed data file, read `WARR.ICO` from the
disc and write it, write `icon.sys` (sub-steps 0-11 in `+0x188`); 5 **load**: read the data file into the image and
parse the six headers; 6 **save**: write the whole image over the data file, then `icon.sys` again. Confirmed (code);
at runtime the first save ran format (1.6 s), detect, create (1.3 s) and save (0.4 s).

### The card library {#card-library}

Confirmed (code) at the addresses cited unless a line says otherwise.

`Device/ps2/memorycard/mcbase.cpp` (`0x00149f30`-`0x0014b9d0`) wraps Sony's `libmc` for the save system's state
machine above: a card record `{port, slot, type, free, format, changed, present}`, ten file records handed out from a
queue, and each call retried up to six times while the library reports it busy, then (on the blocking path) waited
for with `sceMcSync` and its error printed. `PS2Save_CreateStep`, `_LoadStep` and `_SaveStep` use the asynchronous
calls (`0x0014b3d0`-`0x0014b9d0`) one step per frame; detection, the size checks and the `bugstar.dat` debug file use
the blocking ones. A second, asynchronous card library (`0x001520b0`-`0x00153258`: format, directory, list, size,
find, read, delete, run by an operation number) has no caller in this build (inferred unused). Confirmed (code):

| Address | Name | Role | Evidence |
| --- | --- | --- | --- |
| `0x00149f30` | `MCBase_InitLibrary` | `InitLibrary`: the `Queue<MC_FILE *>` of 10 free file records (`0x005df190`, 8 bytes each: card, descriptor), then `sceMcInit` up to six times, printing the library's error (old `mcserv.irx` or `mcman.irx`, failure) when it fails | confirmed (code) |
| `0x0014a188` | `MCCard_Clear` | a card record `{port, slot, type, free, format, changed, present}`: all unknown (-1), not present | confirmed (code) |
| `0x0014a1a8` | `MCCard_Copy` | copies a 28-byte card record | confirmed (code) |
| `0x0014a1e8` | `MCCard_ApplyInfo` | reads `sceMcGetInfo`'s result: present when the type is 2 (a PS2 card) and the result above -10; changed when it is negative (another card); free space × 1024 | confirmed (code) |
| `0x0014a228` | `MCCard_Detect` | `iFindFirstPS2MemoryCard`: `sceMcGetInfo` (up to six tries) and waits; 0 no card, 1 a new card, 2 the same card | confirmed (code) |
| `0x0014a358` | `MCCard_StartDetect` | the same request without waiting | confirmed (code) |
| `0x0014a440` | `MCCard_Init` | a card record for `port`, `slot`, then a detection, waiting or not | confirmed (code) |
| `0x0014a4b8` | `MCBase_FileOpen` | `fopen(card, name, mode)`: `rb` read, `wb` create and write, `we` write, `rw` both; waits and takes a free file record (the descriptor), or prints the error | confirmed (code) |
| `0x0014a758` | `MCBase_FileDelete` | `sceMcDelete`, waiting; true on success | confirmed (code) |
| `0x0014a7f0` | `MCBase_FileClose` | `sceMcClose`, waiting; returns the record to the queue | confirmed (code) |
| `0x0014a8d8` | `MCBase_FileRead` | `fread`: `sceMcRead`, waiting; the bytes read, or -1 with the error printed | confirmed (code) |
| `0x0014aa78` | `MCBase_FileWrite` | `fwrite`: `sceMcWrite`, waiting; 1, or 0 with the error printed | confirmed (code) |
| `0x0014ac50` | `MCBase_AsciiToSjis` | the icon title to Shift-JIS: letters `0x82xx`, space `0x8140`, brackets; returns the line-break offset (`\n`) | confirmed (code) |
| `0x0014ad90` | `MCBase_BuildIconSys` | `icon.sys`: `PS2D`, the line break, background colours and light vectors, the title, the three icon names | confirmed (code) |
| `0x0014b158` | `MCBase_GetDir` | `iGetDir`: `sceMcGetDir` up to six tries and waits; the entry count, 0 on failure (card removed below -9) | confirmed (code) |
| `0x0014b2a8` | `MCBase_GetFileAttributes` | one directory entry's attributes, -1 when the file is missing | confirmed (code) |
| `0x0014b310` | `MCBase_IsSubdirectory` | attribute bit `0x08` set | confirmed (code) |
| `0x0014b360` | `MCBase_GetFileSize` | one entry's size, -1 when missing | confirmed (code) |
| `0x0014b3d0` | `MCBase_FileOpenStart` | `fopen` without waiting (the asynchronous path) | confirmed (code) |
| `0x0014b4c8` | `MCBase_IsOpenComplete` | `isfopenAsyncComplete`: polls `sceMcSync`; on success takes a file record, else prints the error | confirmed (code) |
| `0x0014b6b0` | `MCBase_FileCloseNoWait` | `sceMcClose` without waiting; returns the record | confirmed (code) |
| `0x0014b770` | `MCBase_FileReadStart` | `sceMcRead` without waiting | confirmed (code) |
| `0x0014b7f8` | `MCBase_FileWriteStart` | `sceMcWrite` without waiting | confirmed (code) |
| `0x0014b880` | `MCBase_FormatStart` | `sceMcFormat` without waiting | confirmed (code) |
| `0x0014b8e8` | `MCBase_MakeDirectory` | `MakeDirectory`: `sceMcMkdir`; an existing directory is a warning | confirmed (code) |
| `0x0014b9d0` | `MCBase_PollResult` | `sceMcSync` without waiting; 1 and the result when the request is done | confirmed (code) |
| `0x001520b0` | `McAsync_Reset` | ends the current operation: kept as the previous one, cleared, the request block reset from defaults (`0x0054d650`) | confirmed (code) |
| `0x001521b8` | `McAsync_Finish` | records an operation's result (ok, error) in a 12-byte log and resets | confirmed (code) |
| `0x00152208` | `McAsync_Format` | operation 2: `sceMcFormat` | confirmed (code) |
| `0x001522b8` | `McAsync_CountFiles` | operation 5: `sceMcGetDir("/<dir>/*")`, the entries less `.` and `..` | confirmed (code) |
| `0x001523d8` | `McAsync_MakeDirectory` | operation 4: `sceMcMkdir`, only on a formatted card | confirmed (code) |
| `0x001524c8` | `McAsync_DirectoryExists` | operation 3: `sceMcGetDir` of the directory itself | confirmed (code) |
| `0x001525c0` | `McAsync_DirectorySize` | operation 7: the directory's size in KB (each file rounded up, plus the entries' clusters and 2) | confirmed (code) |
| `0x00152740` | `McAsync_ListDirectory` | operation 6: reads the directory 16 entries at a time into the caller's buffer | confirmed (code) |
| `0x001529a0` | `McAsync_FindFile` | operation 8: a file's directory entry by name | confirmed (code) |
| `0x00152bf0` | `McAsync_CheckFile` | operation 11: checks the names (directory 9 characters, file 32), the directory and then the file | confirmed (code) |
| `0x00152f78` | `McAsync_ReadFile` | operation 10: change directory, open, read into the caller's buffer, close | confirmed (code) |
| `0x00153118` | `McAsync_DeleteFile` | operation 9: `sceMcDelete("/<dir>/<file>")` | confirmed (code) |
| `0x00153258` | `McAsync_Update` | the dispatcher: polls `sceMcSync`, watches the card (`sceMcGetInfo`), runs the current operation's step; no code calls it | confirmed (code) |

### Mode 6: load, save and the dialogs {#mode-6}

Confirmed (code) at the addresses cited unless a line says otherwise.

Mode 6 (`0x005e5810`) runs in one of two kinds, `0x005e5d80`: **1 load** (the boot, and `SSMC_StartLoadSequence`) and
**0 save** (`Autosave_Request`, `SSMC_StartSaveSequence`, and with `0x0050c700` set `SSMC_StartDeleteSequence`). In save
kind `Enter` first writes the current game into the current slot of the image (`0x00421d98`). Each frame `Update`
services the save system and, when it is idle, runs the next step (a function pointer at `0x0050c734`). The steps,
confirmed (code); each dialog is a message box (`0x001c7128`) whose cursor starts on the choice given (the "default"):

| Card state | Load kind | Save kind |
| --- | --- | --- |
| no card | string `0x9c` + 95 + `0x9e`: Yes (start anyway) / Retry, default Yes | `0x9c` + 95 + `0x9d`: Continue without saving / Retry, default **Retry** |
| a different card than before | | `0xa1`-`0xa4` (enable autosave?): Yes / Continue without saving |
| unformatted | finish quietly (no profiles) | `0xac` (format?): Yes / Continue without saving, default **Continue**; Yes → `0xad` (sure?): Yes / No, default **No**; Yes formats (`0xae` for 3 s) and starts again |
| formatted, no save, too little space | `0xaf` + 95 + `0xb1`: Yes / Retry, default Retry | `0xaf` + 95 + `0xb0`: Continue without saving / Retry, default Retry |
| formatted, no save, space | finish (no profiles) | create (`0xa9` "Autosaving..." for 2 s), then save |
| a save | sizes wrong: `0xb2`: Yes / Retry, default Yes (Yes deletes and recreates it at the next save); else load (`0xaa` for 3 s) | save (`0xa9` for 2 s) |

"Continue without saving" skips this save only: saving stays enabled and the next autosave asks again. A failure
shows `0xb7` (save), `0xb8` (load), `0xb9` (delete) or `0xb6` (format) with Continue without saving / Retry (the card
dialog `0x0015b918`). The texts are in `config_strings_en.lua`. At runtime, with the unformatted card, the boot
finished quietly, the first autosave showed `0xac` with the cursor on Continue without saving, and choosing Yes twice
formatted the card and saved.

**When it saves** (`Autosave_Request`, `0x00155308`): when saving is enabled (`ss + 0x124`), the current level index
(`W_GameState + 0x56dc`) is not 0 or a new game was started (`0x0050f5b4`), and mode 6 is not already on top. It is
called by mode 0xb after every mission (and so right after a new profile, [Front end](frontend.md#story-start)), by
the Rumble menu's `Exit` (`0x0015ea40`) when its data changed (`0x0063f1d0`), by the hub's `SSMC_StartSaveSequence`,
and through `0x00154f28` (from the gameplay loop `0x00158728` and two GUI callers, not traced). Confirmed (code); at
runtime mode 6 was pushed 0.65 s after the cross on `PM_Subtitles`, with `level99` selected but not yet loaded.

**Too many profiles, no space**: `PM_TooManyProfiles` and `PM_NoSpace` are reachable only through `PM_Greet`'s
results 1 and 2, which `PM_Greet` never returns (`0x00207e28`); a full card is handled by mode 6 and six profiles by
hiding CREATE NEW PROFILE. Confirmed (code); that the two screens are left from the Xbox flow is speculative
([q-xbox-profile-screens](#q-xbox-profile-screens)): their being unreachable here says nothing about where they came
from.

### Script bindings {#bindings}

Confirmed (code) at the addresses cited unless a line says otherwise.

[`GetProfileDifficulty`](../references/bindings/level.md#getprofiledifficulty) (`+0x43c`),
[`CfgSubtitles`](../references/bindings/config.md#cfgsubtitles) (`+0x438`),
[`SetLUASaveDataBool`](../references/bindings/level.md#setluasavedatabool) /
[`GetLUASaveDataBool`](../references/bindings/level.md#getluasavedatabool) (flags 1-128 saved),
[`SetLUASaveDataFloat`](../references/bindings/level.md#setluasavedatafloat) (not saved),
[`UM_Unlock`](../references/bindings/level.md#um_unlock) (the saved locked bits),
[`SSMC_StartSaveSequence`](../references/bindings/level.md#ssmc_startsavesequence),
[`SSMC_StartLoadSequence`](../references/bindings/level.md#ssmc_startloadsequence),
[`SSMC_StartDeleteSequence`](../references/bindings/level.md#ssmc_startdeletesequence),
[`SSMC_detect`](../references/bindings/level.md#ssmc_detect), [`SSMC_format`](../references/bindings/level.md#ssmc_format),
[`ShowProfileManager`](../references/bindings/hud.md#showprofilemanager).

### Game-state functions {#warriors-functions}

Confirmed (code) at the addresses cited unless a line says otherwise.

Functions of the game-state module (`0x00417af0`-`0x00424e50`: inventory, statistics, flags, configuration
workers) that belong to this page, by address; each is confirmed (code) at its address unless its row says
otherwise.

| Address | Name | What it does | Evidence |
| --- | --- | --- | --- |
| `0x0041e3a8` / `0x0041e3b0` | `Value_Get` / `Value_Set` | read / write the first word of a record; used by `Profile_Read`, `Profile_Write` and the Rumble soldier price (`0x00424d60`, `RMBuySoldiers_SetupPrice`) | confirmed (code); the field's meaning inferred |
| `0x0041f6b0` | `PS2SaveSystem_Construct` | from the static initialiser: the base (`0x004212c0`), the card state `+0x180`-`+0x190` zeroed, vtable `0x00545fa0` at `+0x128`, the card record at `+0x148` cleared | confirmed (code) |
| `0x0041f700` | `PS2SaveSystem_InitLibrary` | vtable slot: initialises the card library and sets the state `+0x184` = 1 (idle) | confirmed (code) |
| `0x0041f730` | `PS2SaveSystem_GetDate` | vtable slot: the console clock, BCD to binary, into 6 bytes (the slot's date) | confirmed (code) |
| `0x0041f848` | `PS2SaveSystem_HasSaveDirectory` | vtable slot: opens card 1 and tests for the `BASLUS-21215` directory | confirmed (code) |
| `0x0041fa38` | `PS2SaveSystem_StartDetect` | vtable slot: opens card 1 for a check and sets the state to 2 (detect), sub-step 0 | confirmed (code) |
| `0x0041faa8` | `PS2SaveSystem_IsCardFormatted` | vtable slot: opens the card and returns whether it is present and formatted (`+0x144`, `+0x140`) | confirmed (code) |
| `0x0041fb08` | `PS2SaveSystem_HasRoom` | vtable slot: true when the directory exists already, else when the free space (`+0x158`) holds the needed KB (slot `+0x134`) × 1024 | confirmed (code) |
| `0x0041fbb8` | `PS2SaveSystem_StartFormat` | vtable slot: starts a format and sets the state to 3 | confirmed (code) |
| `0x0041fc28` | `PS2SaveSystem_FilesExist` | vtable slot: whether both the data file and `WARR.ICO` are in the save directory (their attributes kept at `+0x194`) | confirmed (code) |
| `0x0041fd60` / `0x0041fdc8` / `0x0041fed0` | `PS2SaveSystem_StartLoad` / `PS2SaveSystem_StartCreate` / `PS2SaveSystem_StartSave` | vtable slots: open the data file for reading and set state 5 / make the directory and set state 4 / delete `icon.sys`, open the data file for writing and set state 6 | confirmed (code) |
| `0x0041fe20` | `PS2SaveSystem_DeleteFiles` | vtable slot: deletes `icon.sys`, `WARR.ICO` and the data file | confirmed (code) |
| `0x0041fe78` | `PS2SaveSystem_RunToIdle` | vtable slot: services the state machine (slot `+0x1c`) until it reports idle (slot `+0x24`) | confirmed (code) |
| `0x00420928` | `PS2Save_IconLoaded` | the completion of the create step's read of the disc's `WARR.ICO`: copies its 79,128 bytes from the file manager's buffer into `+0x190` and moves to the next sub-step | confirmed (code) |
| `0x004209a0` | `PS2SaveSystem_StaticInitStub` | `PS2SaveSystem_StaticInit(1, 0xffff)` | confirmed (code) |
| `0x004212c0` | `SaveSystem_Construct` | base save system: vtable `0x00546198`, the six slot dates cleared, the record length, image file, template, bad-version flag and saving-enabled flag (`+0x108`, `+0x110`, `+0x114`, `+0x11c`, `+0x124`) zeroed | confirmed (code) |
| `0x004214c0` | `SaveSystem_BuildTemplate` | writes the current (fresh) game state with `Profile_Write` into a 5 KB memory file, keeps the length as the record length (`+0x108`), allocates `+0x114` of that size and copies the bytes in: the template a new profile starts from. Called by `SaveSystem_Init` | confirmed (code) |
| `0x00421578` / `0x004215d8` | `SaveSystem_WriteHeaders` / `SaveSystem_ReadHeaders` | `ProfileHeader_Write` / `_Read` for slots 0-5 in turn; the writer runs from `SaveSystem_WriteCurrent`, the reader from the card load step | confirmed (code) |
| `0x004221a0` | `SaveSystem_CountUsedSlots` | vtable `+0x9c`: how many of the six slots answer "used" (`+0x64`) | confirmed (code) |
| `0x00422208` | `SaveSystem_FirstFreeSlot` | vtable `+0xa4`: index of the first unused slot, 0 when all six are used | confirmed (code) |
| `0x004222a0` | `SaveSystem_MarkHardcoreDone` | vtable `+0xb4`: when saving is enabled, the profile difficulty (`W_GameState + 0x43c`) is 2 and every story level is unlocked, sets the current slot's `+0x28` (the fourth difficulty) | confirmed (code) |
| `0x00422358` | `SaveSystem_LoadSlot` | vtable `+0xcc`: makes the slot current (`+0x118`) and reads it from the image file into the game state (`Profile_Read`); returns 1 | confirmed (code) |
| `0x00422380` / `0x004223b0` | `Script_SSMCDetect` / `Script_SSMCFormat` | the `SSMC_detect` / `SSMC_format` bindings: start the card detect (vtable `+0xf4`, `PS2SaveSystem_StartDetect`) or format (`+0x11c`, `PS2SaveSystem_StartFormat`) on `g_PS2SaveSystem` | confirmed (code) |
| `0x004223e0` | `SaveSystem_InitHook` | empty; the first call of `SaveSystem_Init` | confirmed (code) |
| `0x00423050` | `Stats_GetLevelBest` | copies the 12-byte best record of a level-table index (its mission byte, record `+0x0c`, picks one of the 30) from stats `+0x300` | confirmed (code) |
| `0x00423098` | `Stats_UpdateLevelBest` | on entering play after a mission (`Gm_InGame_Enter`): for a mission byte below 30, the two players' summed score; if over the stored best it becomes the best, with player 1's bonus percentage (`+9`) and rank (`+8`); returns 1 for a new best | confirmed (code) |
| `0x004231b8` | `Stats_AddLevelTotal` | adds a value to the current mission's running total (`+4` of its best record); from `Gm_Level_Suspend` | confirmed (code) |
| `0x00423200` / `0x00423280` / `0x00423300` | `Stats_WriteBests` / `Stats_ReadBests` / `Stats_BestsSize` | write / read the 0x168-byte best records (`0x006fe790`) to or from the profile file (from `Profile_Write` / `Profile_Read`); the size is 0x168 | confirmed (code) |
| `0x00424a20` / `0x00424b90` | `Unlockables_Write` / `Unlockables_Read` | write / read the locked set then the new set, twenty 32-bit words each, to or from the profile file | confirmed (code) |

## In Coney {#coney}

Coney keeps each profile as one file in its own versioned save format ([The save format](#save-format)), in the
platform's per-user data folder. Without mods a file holds exactly the fields of the record above and nothing else;
the format adds room for what the original has no place for: mod missions' progress by mission id and one section per
mod. Coney writes a profile whenever the original would autosave, and has no format, space or icon dialogs. Files that
earlier Coney builds wrote (the bare 1,284-byte record) still load.

### What Coney stores instead of a memory card {#coneys-implementation}

- [`SaveGame`](repo:src/warriors/save_game.h) writes and reads the save format (the frame and the steps between
  versions in `save_game.cpp`, the current version's section codecs in `save_sections.cpp`); a file it cannot read
  (damaged, or made by a newer Coney) is listed as a damaged ("not loadable") profile under the name it holds.
  [`ProfileRecord`](repo:src/warriors/profile_record.h) stays the codec of the original's record, field by field: the
  migration from version 0 reads Coney's older files with it, and the importer reads the players' PS2 saves with it
  ([Importing a PS2 save](#import)).
  `SavedProgress` holds the fields with no other home in Coney's game state (`GameState::saved`), with the money bank's
  add and the unlock and script-flag bits.
- [`DiskProfileStore`](repo:src/warriors/disk_profile_store.h) is the save system: six slots, `profile-1.sav` to
  `profile-6.sav` in one folder. `create` makes a profile from the template with the three screen choices and writes
  it at once (the autosave after a new game); `save` is the autosave (only while saving is enabled); `remove` deletes
  the file, with no undo. A save rewrites the faithful sections from the game state and keeps the story entries and mod
  sections the file already held; `create` writes a new profile with none, even over a slot that held a modded save.
- The folder ([`profileFolder`](repo:src/platform/profile_folder.h)) is `--profiles DIR`, else `profiles` in SDL's
  per-user data folder; test mode without `--profiles` keeps the profiles in memory for the run
  (`SessionProfileStore`). The start-up flow picks the store; the mission-complete mode (0xb) autosaves after its pop.
- Mode 6 ([`MemoryCardMode`](repo:src/gamemodes/memory_card_mode.h)) has the load kind, at boot and for RELOAD
  PROFILES (`SSMC_StartLoadSequence`): the store's `reload()` reads the folder again. After PM_Delete,
  `SSMC_StartDeleteSequence` pushes it with nothing to write (the file is already gone). Either way it shows one black
  frame, and the menus below fade in and re-open the screen on top so it lists the profiles held (Coney's choice).
- `SSMC_StartSaveSequence` (the hub) autosaves through the store when a profile is in use and the level is not the
  front end; **stand-in**: it writes at once, with no mode 6 on top, and the "new game just started" case is not
  applied. `SetLUASaveDataBool` and `GetLUASaveDataBool` use the saved script flags 1-128; other numbers are kept
  for the run only (the original's fields past the saved words are not named).
- The pause menu's Options screen ([Pause menu](pause.md#coneys-implementation)) writes its values into the game
  state as the setters above do (`storeOptionValues` in `repo:src/gamemodes/pause_mode.h`), so the autosave keeps them.
- Not implemented: the money bank's adds (Coney has no inventories); the `modded/` folder and writing the running
  mods' sections (the mod loader, [Mods](../guides/studio/mods.md#saves-replays)); writing the story section
  ([#1303](issue:1303)).
- **Coney's choices**: bit *i* of the unlockable and script-flag sets is byte *i* / 8, bit *i* % 8 (the little-endian
  layout of 32-bit words, inferred); the three bytes after the brightness byte are written as zero in a version-0
  record; the date and time a slot keeps (`+0x16`) are not stored; the fourth-difficulty unlock (slot `+0xb4`) leaves
  the "every story level unlocked" test to its caller until the unlockables have records.

### The save format {#save-format}

Coney's own design ([#1179](issue:1179)), with no counterpart in the original; what it carries without mods is the
record's field set above, confirmed (code) at `Profile_Write` (`0x00421708`). The original's record has no room to
grow, no place for a mod and no check against damage, so Coney keeps the fields and replaces the container.

**Rules.**

- **The faithful field set is unchanged.** A save made with no mod running holds exactly what `Profile_Write` stores,
  one field for one field ([the mapping](#save-mapping)), and nothing it does not: no checkpoint, no inventories, no
  running statistics, no `SetLUASaveDataFloat` slots. Faithful play reads and writes what the PS2 does.
- **Named sections, one version.** The file is a list of named sections. One format version covers them all; a change
  to any section's layout raises it and adds one migration step.
- **The frame never changes.** The header, a section's frame, the trailer and the name at the start of the `profile`
  section stay the same in every version, so any Coney can list a newer file under its name, though it cannot load it.
- **A section the session does not own is kept.** A save keeps the story entries and the mod sections the file
  already held, so a save made without a mod keeps that mod's section and its missions' progress.

**Layout.** Little-endian throughout; a string is a one-byte length and that many bytes, with no terminator.

| Part | Bytes | What |
| --- | --- | --- |
| Header | 16 | the magic `CONEYSAV` (8 bytes), the format version (u32, now **1**), the section count (u32, at most 1,024) |
| Each section | 1 + *n* + 4 + *length* | its name (a string of 1-64 bytes: `a`-`z`, `0`-`9`, `-`, `:`), the payload's length (u32), the payload |
| Trailer | 4 | the CRC-32 (zlib's) of every byte before it |

The writer puts the sections in the order of the table below, then `story` when it has entries, then the mod
sections by name. The reader takes them in any order, each name once.

#### Sections of version 1 {#save-mapping}

Every field of the record is in exactly one section, and the seven faithful sections (`profile` to `script-flags`)
hold nothing else; the `missions` count byte is the format's own, not a field of the record. A flag is one byte, 0 or
1 (the record keeps it in a word, which `ProfileRecord::parse` reads as true when it is not 0); the brightness and the
difficulty are one byte each, as the game state keeps them.

| Section | Field, in order | Bytes | Record offset |
| --- | --- | --- | --- |
| `profile` | the name (a string of 0-8 bytes) | 1 + *n* | `0x004` |
| | story finished on HARDCORE SOLDIER | 1 | `0x00c` |
| | difficulty | 1 | `0x4ec` |
| | the game-hint flag word's low half (`W_GameState + 0x00`) | 4 | `0x4f0` |
| `missions` | the count, 30; then per mission byte: best score (u32), total (u32), grade, percentage, the two bytes after them | 1 + 30 × 12 | `0x010` |
| `unlockables` | the locked bits, then the "new" bits | 80 + 80 | `0x178`, `0x1c8` |
| `rumble` | the custom-gang store, then its packed first 512 bits | 0x254 + 0x40 | `0x218`, `0x46c` |
| `bank` | the banked money (u32) | 4 | `0x4ac` |
| `options` | the option block's `+0x00` (u32), brightness, SoundFX volume (f32), Music volume (f32), the block's `+0x10` (u32); per pad, P1 then P2: invert camera, auto-adjust camera, vibration; split-screen merge, subtitles, Pro Logic II, Wide video | 4 + 1 + 4 + 4 + 4 + 6 + 4 | `0x4b0`-`0x4c0`, `0x4c4`, `0x4dc`, `0x4e0`, `0x4e4`, `0x4e8` |
| `script-flags` | flags 1-128, flag *n* at byte (*n* - 1) / 8, bit (*n* - 1) % 8 | 16 | `0x4f4` |
| `story` (optional) | the count (u32); per mod mission, sorted by id: its id (a string, `<mod>.<id>`: a mod's name, a `.`, then the mission's own id of `a`-`z`, `0`-`9`, `-` and `_`), complete, the rank records (u32, bit *k* - 1 for record (*level*, 0, *k*), *k* 1-32), and a best record with the original's fields: best score (u32), total (u32), grade, percentage | 4 + per entry 1 + *n* + 15 | none |
| `mod:<name>` (optional, one per mod) | the mod's version (a string), its package hash (SHA-256, 32 bytes), then its data (u32 length, bytes) | 1 + *n* + 32 + 4 + *length* | none |

The record's version word (`0x000`, always `0x11`) becomes the format's version; the three bytes after the brightness
byte are not kept (Coney writes them as zero in a version-0 record, [above](#coneys-implementation)).

#### Story and mod sections {#save-mods}

The story section is the one place for a mod mission's progress, keyed by its id ([Mission mods:
Progress](../guides/studio/mission-mods.md#graph-progress)): complete or not, the rank records
`MissionCompleteUnlocks` gives it, and a best record; no checkpoint, as for original missions. Nothing of a mod mission
goes into the 640 unlock bits or the 30 best records, which stay the original missions'. A mod's section names it by
name, version and package hash ([Modded saves](../guides/studio/mods.md#saves-replays)), so a load can name each
difference, and holds the mod's own bytes. A save with any story entry or mod section is a modded save and belongs in
`modded/`, never over the faithful profile; a session with no mod running that saves it keeps its sections and writes
it back there. `DiskProfileStore` serves one folder, and which of the two a slot's file lives in is the mod loader's
choice ([Modded saves](../guides/studio/mods.md#saves-replays)).

During a session the story entries live in the game state (`GameState::modStory`, `ModStoryProgress`): `load` puts the
slot's entries there, `create` empties them and the autosave writes them back with the slot's mod sections, so a
mission of a mod the session does not run keeps its entry. `UM_Unlock` and `UM_IsLevelComplete` fill and ask them on a
mod level's number ([Story progress: In Coney](story-progress.md#coney)).

#### Versions and migrations {#save-versions}

| Version | What | Migration to the next |
| --- | --- | --- |
| 0 | the original's record, 1,284 bytes, first word `0x11`, no magic: what Coney wrote before this format, and what the importer reads | `ProfileRecord::parse`, each field into its section of the mapping; no story entries, no mod sections |
| 1 | the format above | (current) |

A file is read by running the steps from its version up to the current one; Coney writes only the current version, so
an older file is rewritten at its next save and is not touched before. A step works on the sections of the version
before it, so it never has to read the newest layout. Each older version keeps a test fixture that must load.

#### Not loadable {#save-damaged}

A file is listed as a damaged profile (slot `+0x24`, which PM_Load sends to PM_Delete), under the name it holds when
that can be read, when: it has neither the magic nor the size and version of a record; its CRC-32 does not match; it
ends early or runs past its sections; its version is newer than this Coney's (the message says so); a section is
missing, repeated, unknown or of the wrong length, or holds a flag that is not 0 or 1; or a name or a story id breaks
its rules. The name is read from the `profile` section when the frame can be read (a wrong CRC-32 or a newer version
still has it); a file with the magic whose frame cannot be read (cut short, bytes before the CRC-32, a section name
outside the rules) has no name, and only a file without the magic is listed under a record header's name
(`SaveGame::nameOf`). Deleting it is the player's choice, as on the PS2.

### Importing a PS2 save {#import}

A player brings a profile over from a PS2 save once: the importer reads the save, never writes it, and makes each
profile a new Coney save in a free slot. The Xbox build's save comes in the same way ([Importing an Xbox
save](#xbox-import)).

- **Reading.** [`readOriginalSave`](repo:src/warriors/save_import.h) takes a path (a file or a folder) and tells the
  [container](#import-containers) apart by its content; [`Ps2MemoryCard`](repo:src/fileio/ps2_memory_card.h) reads a
  card image of any size its superblock describes, with or without the spares (not checking the error-correction
  bytes), and `readPsuExport` a PSU, whose last file may lack its padding. Every chain is followed through the FAT,
  and one that loops, leaves the card or meets a free cluster before the file's length is refused as a damaged card.
  **Coney's limit**: no file larger than a 64 MB card with its spares (69,206,016 bytes; PCSX2 makes cards of 8, 16,
  32 and 64 MB) is read at all, as the profile screen scans the import folder each time it opens.
- **The data file** is read as the game loads it ([Which slots hold a profile](#card-files)), in `readPs2DataFile`:
  refused unless it is 7,704 bytes (`PS2Save_CheckFileSizes`); a slot whose name starts with a zero byte is empty; a slot
  of another version is left out and named. `ProfileRecord::parse` reads each used record. **Coney's choice**: the
  icons (`WARR.ICO`, `icon.sys`) are not needed and their sizes are not checked, so a data file copied on its own
  imports.
- **Writing.** `importProfile` puts the record into the store's first free slot as a Coney save with no story entries
  and no mod sections, what the [version-0 migration](#save-versions) makes of a record, without loading it. A name a
  slot already holds is refused, as PM_Create refuses it (`strcmp`, case-sensitive), so two profiles never share one;
  so is a store with all six slots used.
- **Refusals** name the problem: not a save Coney knows (none of the containers), a card or export with no
  `BASLUS-21215` (naming the saves it holds), a damaged card, a data file of the wrong size, a save with no loadable
  profile (naming why each slot was left out).
- **Where.** `coney --import-save PATH [--profiles DIR]` imports every profile of one save
  ([Importing a save](../guides/running.md#import-save)); in the front end, PM_Profile offers IMPORT PROFILE when
  the `import` folder beside the profiles holds something ([PM_Import](frontend.md#pm-import)).

### Importing an Xbox save {#xbox-import}

A player brings a profile over from the Xbox build the same way, once: the importer reads the save, never writes it, and
makes each profile a new Coney save in a free slot, with `importProfile` and the same rules as a PS2 profile
([Importing a PS2 save](#import)).

- **Reading.** `readOriginalSave` tells the Xbox [containers](#xbox-containers) apart by their content
  ([`xbox_save.h`](repo:src/warriors/xbox_save.h)): a folder through `readXboxFolder` (one save's folder, the title
  folder, `UDATA` or a copy of `E:` above it), a disk image through `readXboxImage`, read on demand whatever its size
  ([`Qcow2Image`](repo:src/fileio/qcow2_image.h) for xemu's, [`FatxVolume`](repo:src/fileio/fatx_volume.h) for the
  file system), and `profile.dat` alone by its size and version. Every chain is followed through the FAT, and one that
  loops, leaves the volume or meets a free cluster before the file's size is refused as a damaged volume, and so is a
  folder whose chain runs past 256 KB (4,096 entries, **Coney's choice**: it bounds what a crafted FAT can cost); a
  qcow2 image whose header or L1 table the file cuts short is refused before anything is allocated for it; a qcow2 image
  with a backing file, encryption, an external data file, extended L2 entries or the corrupt mark is refused, and a
  compressed cluster fails the read that reaches it (xemu writes none).
- **The save folders** are read one profile each, as the game's load reads them (`readXboxSaveFolders`), in name
  order (**Coney's choice**: the game's load at Xbox `0x0033efe0` takes them in the order the console's save search,
  `XFindFirstSaveGame` and `XFindNextSaveGame`, returns them, confirmed (code) there; the order only changes the label
  of each profile's place): a save whose `profile.dat` is missing or not 1,230 bytes, whose record is of another
  version, or whose profile has no name is left out and named, by its `SaveMeta.xbx` name when it has one. **Coney's choice**:
  every save folder is read, where the game's load takes the first six the drive lists; and a record of another
  version is left out, where the game's header read (Xbox `0x0033bc60`) raises its "bad version" flag (`+0xc8`) and
  keeps the slot listed under the save's name, confirmed (code) there.
- **The record** (`parseXboxRecord`) becomes the PS2's [record](#record) field for field: the bytes of the options
  become its flags, the Rumble store's gangs move to the PS2 store's places (`0x30` to `0x34` bytes each), and the
  Video setting, which the Xbox does not save, is Normal (**Coney's choice**). What is written is then the same Coney
  save a PS2 profile makes.
- **Stand-in: the signature is not checked.** The game refuses a save whose 20-byte signature does not match its
  record, but the key is the Xbox kernel's, made from a key of the console's ([The Xbox build's save](#xbox-save)),
  and Coney has neither; the importer checks the size and the version instead, so a damaged or edited record that keeps
  its size imports. Open question: [q-xbox-signature](#q-xbox-signature).
- **Where.** `coney --import-save PATH` takes any of the containers
  ([Importing a save](../guides/running.md#import-save)), and the front end's `import` folder lists them beside PS2
  saves ([PM_Import](frontend.md#pm-import)); a profile's line says which save folder it came from.

## Open questions

- The PAL and Japanese builds' save folders, and whether their records match the NTSC-U one: the importer reads
  `BASLUS-21215` only.
- The option block's `+0x00` and `+0x10`: what they hold. (The record's `W_GameState + 0x00` word is the game-hint
  flag word's low half, [HUD messages](hud-messages.md#hint-flags).)
- The second 640-bit unlockables set (`0x006fe948`): that it marks new unlocks is inferred.
- The bit order of the unlockable and script-flag sets in the PS2 record (byte *i* / 8, bit *i* % 8 is inferred; the
  Xbox build's unlockables are packed so, confirmed (code) at Xbox `0x0033e650`, [The Xbox record](#xbox-record)).
- The Xbox record's sound byte (Xbox `0x00026610`, the PS2's Pro Logic II place): what the Xbox options menu calls it.
- Which message a slot-1 card change shows (`0xa1`-`0xa4`) in each case, not traced.

### Where the importer reads more loosely than the game {#q-import-choices}

The importer ([Importing a PS2 save](#import)) differs from the game's load on purpose in two places: it does not
check the icon files' sizes (`PS2Save_CheckFileSizes`, `0x0041fcc8`), so a data file copied on its own imports, and it
names a slot of another version in a message instead of raising the "bad version" flag (`ProfileHeader_Read`,
`0x004219d0`). Whether a save with wrong icon sizes should be refused as the game would refuse it is open; no player
save with such icons has been seen.

### The Xbox save's signature {#q-xbox-signature}

The importer reads an Xbox save without checking its signature ([Importing an Xbox save](#xbox-import)), because the
key is the Xbox kernel's, made from the XBE certificate's key with a key of the console's (confirmed (runtime) that it
is not the certificate's key, run r-20261119-xbox-signature-key-source; the derivation inferred from the console's
public documentation). Checking it as the game does would need that key from the player's own console files (the
kernel in the flash BIOS image xemu is given). Whether that is worth doing, and whether a save whose signature fails
should then be refused as the game refuses it, is open.

### The two unreachable profile screens {#q-xbox-profile-screens}

Whether `PM_TooManyProfiles` and `PM_NoSpace`, unreachable on the PS2 (`PM_Greet` never returns 1 or 2), are the Xbox
version's screens: testable by finding `PM_Greet` in the Xbox executable and checking whether it returns 1 and 2 there
(speculative until then).

### Loading an empty or damaged slot {#q-load-empty-slot}

`SaveSystem_LoadSlot` (`0x00422358`) makes the slot current and reads it with `Profile_Read`, then returns 1 whatever
the slot held (confirmed (code)). Whether the profile screens ever load an empty or damaged slot is not traced
(speculative that they never do). Coney's `DiskProfileStore::load` refuses one: a stand-in until this is known.

### UM_GetUnlockablesByType's edges {#q-unlock-list-edges}

With no unlockables table (`0x006fe998` zero) `UM_GetUnlockablesByType` (`0x004237a8`) writes nothing, and
`Unlockables_ListByType` (`0x00423eb0`) writes a 33rd match past its 32 entries (confirmed (code)). What the binding's
caller then hands the script, and whether any script lists more than 32 records of one type, are not studied
(speculative). Coney sets all 32 slots of the script's table in both cases and drops matches past 32: stand-ins.

## How this was checked

The Xbox sections were read in a Ghidra project of `default.xbe` (the open-source XBE loader, as on [Xbox
executable](xbox-executable.md)) and checked in xemu 0.8.139 on an XISO of the maintainer's own disc: the save
system's record length read at the intro (run r-20261119-xbox-profile-record-size), the kernel's key compared with the
certificate's by a script that printed only the count of equal bytes (run r-20261119-xbox-signature-key-source), and a
save made by calling the game's own save step through xemu's debugger stub, then read from the copy's disk image by a
read-only script (runs r-20261119-xbox-profile-save-signature and r-20261119-xbox-hdd-fatx-layout). No key, save or disk
image left the scratch folder.

The Xbox importer read that same save on the copy's own disk image: `coney --import-save xbox_hdd.qcow2` found its one
save folder through the qcow2 and FATX readers, named it by its `SaveMeta.xbx` (`CONEY`), and left it out because its
record's name is empty (the save step wrote the blank template record; only the save's name had been set), as the
Xbox's `ProfileHeader_Read` (Xbox `0x0033bc60`) marks a slot with no name unused, confirmed (code) there. A copy of the
folder in scratch with `CONEY` written into the record's name imported as profile 1.

The importer was checked against a real card as well as the synthetic ones its tests build: the card of run
r-20261118-ps2-card-save (copied to scratch, never committed) read with `coney --import-save` gave its one profile, with
the bank word the run wrote (1,234) and script flag 5 set.

The runtime observations were made in PCSX2 2.9.94 (2026-10-06) from a fresh boot with a new, unformatted 8 MB card in
slot 1 (no other card), driving the pad over PINE (the `scripted-pad` patch, written before the pad code first ran)
through STORY → CREATE NEW PROFILE → a typed name → the default difficulty, brightness and subtitles, reading memory
over PINE and listing the card image afterwards.
