# HRCabbyCodes — project guide

A client-side mod for **Clive Barker's Hellraiser: Revival** — Steam app 1551980, build **26807486** (Unreal Engine 5.6.1,
Direct3D 12, a plain x64 exe) — cross-built on Linux with mingw-w64. It draws a Dear ImGui panel beside the game's **pause
menu**: God mode, Infinite ammo, Infinite suffering, No durability loss, Infinite lockpick durability, Infinite crafting
supplies (and an editor for each), the difficulty, the ten **pillars** that raise the maximum health and suffering, the
game's own **storage and merchant** opened anywhere, the **inventory's size**, an **Add items** list (everything but key
items, if there is room), and the **journal** (each entry, each collection, or all of it). `README.md` is the user doc
(`README_BBCode.txt` the same for forums - keep them in step, and neither says where the code came from); this file is how the
mod is put together and the rules for working on it; **`docs/engine.md` is what was reverse-engineered**.

## Build & deploy

```sh
make            # -> build/steam_api64.dll (config.mk sets GAME_DIR; gitignored)
make install    # rename the stock steam_api64.dll -> steam_api64_orig.dll (once), deploy ours atomically
make uninstall  # restore the stock DLL
make proxy      # regenerate steam_api64.def + src/proxy_exports.inc from the stock DLL's exports
make package    # dist/HRCabbyCodes_v<version>.zip (no VERSION file: 0.0.0)
```

**Always install after a change.** Once a change builds and its checks pass, run `make install` yourself (check
`pgrep -f Hellraiser-Win64-Shipping` first; if the game is running, say so and install as soon as it closes), confirm with
`cmp build/steam_api64.dll "$GAME_DIR/Engine/Binaries/ThirdParty/Steamworks/Steamv157/Win64/steam_api64.dll"`, and say in the
reply that it is installed. Installing is not a release: the version stays as it is.

The VERSION file is the user's: never create or change it, never run `make version`/`make rev`, never suggest a bump. The user
commits and pushes: do not `git commit`/`push` unless asked.

### Tests (offline, under Wine)

Each header in `tests/` gives its build line. Run them in a scratch prefix (never the user's) with
`HKCU\Software\Wine\Drivers, Graphics = null` and no DISPLAY or WAYLAND_DISPLAY.

| test | what it checks |
|---|---|
| `test_panel` | the panel, its window procedure and its requests over a made-up game, driven by clicks, keys and typing; `shots` draws it to pictures - look at them after a change to the layout |
| `test_present` | the built DLL in a stand-in for the game: the panel in the frames that are presented, D3D12, HDR10, D3D11, the DLL coming late, the overlay off |
| `test_adopt` | the game's DXGI factory and swap chains taken over: beside other tools' hooks and wrappers |
| `test_input` | the pointer and the keys kept from the game while the panel has them |
| `test_crash` | the crash logger; a fault in the mod's tick written out as it happens |
| `test_start` | the built DLL while an engine sets itself up, step by step: it waits at each, gives up at none |
| `test_proxy`, `test_load` | the exe's imports from steam_api64.dll, the original's exports; the DLL loaded and unloaded |
| `test_config`, `test_mem` | the ini and its write-back; the guarded copies |

`test_present` and `test_adopt` need a D3D12 device. They get one **on the CPU**, without a display and without touching the
graphics card: unpack Mesa's software Vulkan driver (the distribution's `vulkan-swrast` package) into a scratch folder, point
`VK_DRIVER_FILES` at its `lvp_icd` json, and run them once with Proton's `d3d11/d3d12/d3d12core/dxgi.dll` beside the exe
(`WINEDLLOVERRIDES=...=n`: what the game has on Linux) and once with Wine's own (`WINE_D3D_CONFIG=renderer=vulkan`: nearer to
Windows' DXGI).

The engine's side (`ue`, `game`, `gauges`, `cheats`, `inventory`, `journal`, `pillars`, `screens`) was run natively against a memory snapshot of the
running game, with the game's own code executing on a private copy of it: everything but the two screens' opening ran through. No pillar was loaded there: telling one was tried on other interactions.
The snapshot and its tools are not in the repo.

### Testing without playing

The user play-tests: never drive the game in their session, never send it input or take screenshots there, never write to
their saves. No headless run of the game on the graphics card without the user's word.

## ⛔ Rules

- **Never patch the exe**, on disk or in memory. The mod writes data, import slots, and vtables of its own.
- **No absolute addresses or offsets of the game's in the code.** Classes, fields, functions and parameters are found by name
  through the engine's reflection, the two globals by the shape of what they hold. The only constants are how Unreal 5.6 lays
  out its own bookkeeping (`ue.cpp`), and a self-check guards them.
- **Game memory and calls from the tick only** (`dispatch.cpp`: the game's thread). The panel runs on the thread that
  presents: it reads snapshots and posts requests. `ue::Args::call` refuses anywhere else.
- **Guarded copies for every read** (`mem.h`), never `VirtualQuery` per read: under Wine it scans the page table and once took
  a game from 120 fps to 30.
- **Ask before adding a call of the game's functions** that is not in the list below.
- Never an item that does not stack beyond its MaxCount (the game throws the held ones out), never `bForceIntoInventory`.
- Key items stay out of the Add list. What the list offers is what the game gives a player (`src/items.h`; what was left out
  and why: `docs/engine.md`).
- Moments noted for later go through `stamp.h`, never a bare `GetTickCount() | 1`.

### The game's functions the mod calls

Approved by the user on 2026-12-29, asked with this list by feature ("Yes, copy saves first"):

- **Cheats**: `AddLooseGameplayTags`, `RemoveLooseGameplayTags`; `SetDifficulty`. (Reads: `GetAbilitySystemComponent`,
  `GetGameplayTagCount`.)
- **Journal**: `NoteFound`, `AudioTapeFound`.
- **Inventory**: `SetCorrectItemForGenesisConfiguration`, `CanPlaceItemsInsideGrid`, `ConstructAndInitializeItem`,
  `AddItemInInventory`, `RemoveItem`, `SetStackableCount`, `GetValueAtLevel`, `MakeSoftObjectPath`,
  `Conv_SoftObjPathToSoftObjRef`, `LoadAsset_Blocking`, `RepaintWidget`.
- **Screens**: `ClosePauseMenuScreen`, `CloseTabMenuScreen`, `OpenStorageScreen`, `OpenShopScreen`,
  `GetShopItemAvailability`, `SetShopItemAvailability`. (Reads: `GetCurrentUIState`, `CanOpenPauseMenuScreen`.)

Approved the same day, the second list, asked with what each does ("Yes, copy saves first"):

- **Pillars**: `Client_AddAttributeAmount` (used since to fill the bar for Infinite suffering as well), `SetTaskState`,
  `OnTaskStateLoaded`, `PushToSaveGame`. (Read: `GetValueAtLevel`.)
- **Durability**: `SetDurability`.

Written directly, without a call: the journal's and the save's lists when an entry is taken out, and the save's
`ManualSavesLeft` when Hellraiser is left; the player's three suffering costs while Infinite suffering is on; the limit of
the lock being picked while Infinite lockpick durability is on (and its seconds, once, when that is switched off there); the
time the Mingled Terror strangles for while God mode is on; and
for the length of one `PushToSaveGame` a loaded task's number, states and counts (`write_record` in `pillars.cpp`), put back
right after.

## Why steam_api64.dll

The engine loads it itself, by its full path, on every system; it is not a Wine builtin, so Proton takes ours with no launch
option; and dxgi, d3d12, dwmapi, version, winmm, xinput and dinput8 stay free for other mods. The proxy (`src/proxy.cpp`,
exports generated by `tools/gen_proxy.py`) forwards every function through a jump and the one data export through a PE
forwarder to `steam_api64_orig.dll`. A missing original, or one without a function the exe imports, stops the game with a
message box that says what to do. The mod's log, ini and layout file are beside the DLL, in the engine's Steamworks folder.

## How it works

- **DllMain** (`dllmain.cpp`): the original, the crash logger, the ini, the exe's import slots (DXGI factories, key state and
  pointer, ClipCursor, the crash filter), then the mod thread. The mod thread looks for the engine, then for the game's
  classes and functions (about 0.1 s), and watches that the panel gets on screen.
- **Nothing is looked up too early**: the mod thread runs beside the engine setting itself up, when a class can be there
  without its functions. The engine counts as found once its default objects are being made (`self_check` in `ue.cpp`), the
  game's classes are looked up after the next tick, and the ticks leave the game alone until that is done
  (`dispatch::start`). On 2026-12-29 the mod took a half-made engine for an unknown one and stayed off for the session.
- **The tick** (`dispatch.cpp`): each frame presented posts one registered message to the game's window; the mod's window
  procedure takes it, on the game's thread, at the start of the engine's next frame. One at a time, however many frames are
  presented (frame generation). It reads where the game is (`game::run`, a dozen reads), applies the panel's requests, keeps the
  cheats up, and publishes a snapshot. With `Disable = overlay` the mod thread asks for the ticks.
- **The panel** (`overlay.cpp`, `overlay_d3d.cpp`): drawn in the swap chain's Present. The swap chain is adopted as the game's
  factory makes it, each with a vtable of its own, below any frame-generation layer; the class's vtable is the fallback after
  10 s. It is laid out in the window's pixels and drawn to the back buffer's scale; on an HDR swap chain its white is about 200
  nits.
- **When it shows**: by itself at the pause menu; F7 hides and shows it there, and it is back the next time. In play F7 opens it
  over the game. Out of a game there is none - unless the mod cannot see the game, when F7 opens it to say why.
- **Input**: what is typed into a field and clicked on the panel does not reach the game; Escape and every key's release always
  do. Raw mouse packets stop only while the pointer is over the panel.
- **The pointer**: the mod never shows or hides the system's cursor. ImGui draws one only while the game's is hidden and the
  pointer is on the panel, or the panel was opened over play. At the pause menu the game's `SetCursorPos` is answered as done
  and left undone while the mouse was moved in the last 1.5 s; a gamepad's menu goes on as it is. A `ClipCursor` to the
  rectangle already in place is not passed on (under Proton two merged ones let the pointer go for good).
- **The pillars** (`pillars.cpp`): used or not is in the save's records of tasks, what they gave is in the two maximums; a tick
  changes both and reads the records again to see that it took. The records are emptied at an episode's end, so for earlier
  episodes the mod remembers, or works it out from the maximum. Three powers put a floor under the suffering: what a tick
  changes is the difference between two sums (`expected`). Looked at while the panel is up; otherwise once a second, and only
  in a playthrough the panel changed.
- **Blows that have to kill** (`watch_fights` in `cheats.cpp`): the game gets stuck when the player lives through the Sister of
  Mercy's (where she hunts, episode 4) or the Mingled Terror's strangling (episode 5). With God mode on she does not notice the
  player (a second tag, only while she is there), and the strangling leaves ten times the time. Where the blow is due all the
  same, God mode steps aside until it is over: never let a player survive one.
- **Suffering**: the game's tag for it does nothing. The powers are made free (`keep_costs` in `cheats.cpp`: 0 into the three
  costs on the character), and the bar is filled at most once a second: a bar filled while a power drains it would play the
  HUD's "full" sound over and over. Reading and changing health and suffering is in `gauges.cpp`, for this and the pillars.
- **Durability**: the game's tag covers hits, not takedowns: the weapon in hand is looked at every tick, a lost point is given
  back, and none stays at its last point.
- **Lockpicks**: the game's tag only keeps them from being used up; they would wear down and snap all the same. The lock being
  picked is found through the camera, and the seconds a pick lasts in it are put out of reach (`keep_lockpick`), again each
  time the lock begins. Its class comes with the levels, so it is not among what the mod looks up at the start.
- **The Add list** shows every item there is, those the player has too (the user asked for that): what cannot be added now is
  greyed out and says why (`not_now` in `overlay.cpp`). MaxCount is 1 for the guns, the upgrades and the recipes, and there
  is no limit on anything else.
- **Adding many**: one item or stack a tick, so a long list is no hitch. What does not fit is named under the list.

## Windows (checked offline; never run there)

- Everything the proxy imports is in every Windows; d3d11, d3d12, dxgi and d3dcompiler are loaded at run time.
- The Steam overlay patches the start of the functions a swap chain's vtable points to: the mod's entries for the class's
  vtable open the way Windows' own do. Tools with swap chains of their own (UEVR, Special K, OptiScaler) are in `test_adopt`.
- Swapped mouse buttons are read physically. ASLR: nothing is an address. Files are replaced whole, with retries while a virus
  scanner holds them.
- Paths are ANSI: a game folder with characters outside the system's code page gets no log and no ini.

## To check in the game

- The panel at the pause menu, with the mouse and with a gamepad: its pointer, the game's menu underneath, Escape.
- No panel at the main menu, while loading, or after quitting to the menu.
- God mode at the Sister of Mercy in episode 4: she walks past, whatever the player does; the obstacles can be pushed and the
  way goes on; switched on after she has noticed, her blow kills and the checkpoint loads. The enemies after the arena notice
  the player again, and the boss she is later fights. The Mingled Terror's strangling in episode 5: got out of at leisure, and not at all (its slam
  kills after 40 s).
- God mode and Infinite ammo through a load and a death. Supplies while crafting, with the crafting screen open.
- Infinite suffering: each of the three powers leaves the bar as it is, with no sound going off again and again; they cost
  something again once it is off; through a load; and the hellchains' tutorial in episode 4.
- Add: one of each kind; one from a later episode (its asset is loaded from disk then); the inventory full; a stack over
  several cells; in the save after a reload.
- The size up and down; the storage and the merchant from the pause menu, from play, and before the first meeting.
- No durability loss: hits, takedowns with a weapon at its last point, and the bar back when it is switched off.
- Infinite lockpick durability: a lock forced for long, with a new pick and a worn one: it stays whole; the lock opened, and
  left and begun again; the pick wearing and breaking again once it is off.
- The pillars: one ticked beside it (its light goes out, it no longer answers) and unticked (it can be used, and gives its
  10); one of an episode ahead, still used there; both bars' lengths; after a save and a load, and in the next episode; the
  suffering when pyrokinesis or hellchains is gained.
- The journal: ticked entries readable, unticked ones gone, also after a save and a load.
- The difficulty from and to Hellraiser: the Save Tokens, the manual saves after it.
