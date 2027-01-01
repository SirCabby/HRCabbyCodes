# HRCabbyCodes

A cheat panel for **Clive Barker's Hellraiser: Revival** on Steam (app `1551980`). Pause the game and a panel
appears beside the pause menu.

## What it does

**Cheats**
- **God mode** - you take no damage, and traps do not kill you. Two enemies have a blow that has to kill, or the game
  is stuck. The Sister of Mercy who hunts you in episode 4 does not notice you while this is on; if she already has when
  you switch it on, her blow does kill, and you go on from the checkpoint. When the Mingled Terror in episode 5 strangles
  you, you have 40 seconds to break free, not 4.
- **Infinite ammo** - firing uses no ammunition: there is no need to reload, and even an empty gun fires.
- **Infinite suffering** - telekinesis, pyrokinesis and hellchains cost no suffering, and the bar is kept full.
- **No durability loss** - melee weapons do not wear out or break, takedowns included. The game hides their durability
  bar while this is on.
- **Infinite lockpick durability** - lockpicks do not wear out or break, however long you force a lock, and none is used
  up. You still need one to begin a lock.
- **Infinite crafting supplies** - chemicals, cloth, coils, gunpowder, herbs and scraps are kept at 10, the most the
  game lets you carry. While it is off, an editor for each of them.
- **Difficulty** - switch between Easy, Normal, Hard and Hellraiser on the spot. On Hellraiser a manual save takes a
  Save Token, and the game removes all of yours when you leave it. There are no autosaves on Hard and Hellraiser.

**Health & suffering** - the game's ten pillars, five that raise your maximum health and five that raise your maximum
suffering, in the order you come to them. Each gives 10. Tick one to have it without going there, untick it to give the
10 back, and you can use the pillar yourself again. Or tick all five of a kind. Pyrokinesis raises the maximum suffering
to 70 and Hellchains to 100, whatever it was, so the pillars before them add nothing once you have the power; the panel
says when that is so.

**Storage & merchant** - opens the game's own storage or the merchant's shop, wherever you are. The pause menu closes
and the game's screen opens, as it would at a storage box or at the merchant. Before you have met the merchant the
stock is the first one. Not during a cutscene, a puzzle, or while you are dead.

**Inventory size** - choose how many of the merchant's capacity upgrades you have. Each adds a column: from 4 x 8 with
none to 8 x 8 with the four the merchant sells, and 10 x 8 with six, the most the game takes. A column with something
in it is not taken away: move it out first.

**Add items** - puts items into your inventory if there is room for them: ammo, healing, tools, guns, melee weapons,
weapon upgrades, recipes, coins and the treasures the merchant buys. They are under tabs, with a search box; tick as
many as you like, say how many of each, and add them with one confirmation. The game finds each its place; what has no
room is not added, and the panel says so. The guns, upgrades and recipes you have are listed too, greyed out: the game
allows only one of each. So are Save Tokens unless you play on Hellraiser: on the other difficulties the game takes them
away. The Nailer is listed if your game is the Deluxe Edition. Key items are never offered.

**Journal** - all 89 entries, notes and tapes, under the journal's own 16 collections, with a search box. Tick an entry
to have it in your journal, untick it to take it out again - or tick a whole collection, or all of them. Taking out more
than one asks first.

**F7** hides or shows the panel beside the pause menu; it is back by itself the next time you pause. In play, F7 opens
the panel over the game. Out of a game (the main menu) there is no panel. The cheat switches are remembered between
starts, and so are the panel's place, its size and what you folded in it.

## Install

Works the same on Windows and on Linux (Proton), with no launch options.

1. Open the game's folder (in Steam: right-click the game > Manage > Browse local files), and in it
   `Engine/Binaries/ThirdParty/Steamworks/Steamv157/Win64`.
2. Rename **steam_api64.dll** to **steam_api64_orig.dll**.
3. Copy this mod's **steam_api64.dll** in beside it.

To uninstall: delete steam_api64.dll and rename steam_api64_orig.dll back.

It is made for the current Steam version of the game (build 26807486). It looks everything up by name as the game
starts, so a later version may well work; what it does not find, it leaves alone, and the panel says so.

### If it does not work

The mod says why - in a message box as the game starts, or in the panel (F7). A game update or Steam's "Verify
integrity of game files" puts the game's own steam_api64.dll back: do steps 2 and 3 again. If the game does not start,
delete steam_api64_orig.dll, verify the game's files in Steam (Properties > Installed Files), then do steps 2 and 3.
Otherwise send **HRCabbyCodes.log** and **HRCabbyCodes.prev.log** from the folder the DLL is in.

## Please read before using

- Changes to your inventory, pillars, journal and difficulty are saved with your game. Back up your saves first:
  `%LOCALAPPDATA%\Hellraiser\Saved\SaveGames`.
- Steam achievements stay on, and the game counts what you add: having all the recipes or five guns can unlock the
  achievements for them. Pillars ticked in the panel do not count towards theirs: untick one to use it yourself.

## Config

`HRCabbyCodes.ini` beside the DLL (written with every option documented on the first start):

```ini
ToggleKey                  = 0x76  ; the key that hides/shows the panel (0x76 = F7)
GodMode                    = 0     ; each cheat's state when the game starts - the panel writes changes back here
InfiniteAmmo               = 0
InfiniteSuffering          = 0
NoDurabilityLoss           = 0
InfiniteLockpickDurability = 0
InfiniteCraftingSupplies   = 0
```

Beside it the mod keeps `HRCabbyCodes.log` (what it found and did) and `HRCabbyCodes.imgui.ini` (the panel's place and
size, and what is folded).

## Building from source

Cross-compiled on Linux with mingw-w64:

```sh
cp config.mk.example config.mk   # set GAME_DIR to your game folder
make                             # build/steam_api64.dll
make install                     # renames the stock DLL once, then installs the mod
make uninstall                   # puts the stock DLL back
```

`tools/gen_proxy.py` generates the Steam exports; `tests/` has the offline tests, run under Wine.

## License

GPL-3.0 - see [LICENSE](LICENSE). Dear ImGui (`contrib/imgui`) is MIT-licensed.
