[size=6][b]HRCabbyCodes[/b][/size]

A [b]cheat panel[/b] for [b]Clive Barker's Hellraiser: Revival[/b] on Steam. Pause the game and a panel appears beside the pause menu.

This mod is open source! Check it out at [url=https://github.com/SirCabby/HRCabbyCodes]https://github.com/SirCabby/HRCabbyCodes[/url]

[size=5][b]What it does[/b][/size]
[list]
[*][b]God mode[/b] - you take no damage, and traps do not kill you. Two enemies have a blow that has to kill, or the game is stuck. The Sister of Mercy who hunts you in episode 4 does not notice you while this is on; if she already has when you switch it on, her blow does kill, and you go on from the checkpoint. When the Mingled Terror in episode 5 strangles you, you have 40 seconds to break free, not 4.
[*][b]Infinite ammo[/b] - firing uses no ammunition: there is no need to reload, and even an empty gun fires.
[*][b]Infinite suffering[/b] - telekinesis, pyrokinesis and hellchains cost no suffering, and the bar is kept full.
[*][b]No durability loss[/b] - melee weapons do not wear out or break, takedowns included. The game hides their durability bar while this is on.
[*][b]Infinite lockpick durability[/b] - lockpicks do not wear out or break, however long you force a lock, and none is used up. You still need one to begin a lock.
[*][b]Infinite crafting supplies[/b] - chemicals, cloth, coils, gunpowder, herbs and scraps are kept at 10, the most the game lets you carry. While it is off, an editor for each of them.
[*][b]Difficulty[/b] - switch between Easy, Normal, Hard and Hellraiser on the spot. On Hellraiser a manual save takes a Save Token, and the game removes all of yours when you leave it. There are no autosaves on Hard and Hellraiser.
[*][b]Health & suffering[/b] - the game's ten pillars, five that raise your maximum health and five that raise your maximum suffering, in the order you come to them. Each gives 10. Tick one to have it without going there, untick it to give the 10 back, and you can use the pillar yourself again. Or tick all five of a kind. Pyrokinesis raises the maximum suffering to 70 and Hellchains to 100, whatever it was, so the pillars before them add nothing once you have the power; the panel says when that is so.
[*][b]Storage & merchant[/b] - opens the game's own storage or the merchant's shop, wherever you are. The pause menu closes and the game's screen opens, as it would at a storage box or at the merchant. Before you have met the merchant the stock is the first one. Not during a cutscene, a puzzle, or while you are dead.
[*][b]Inventory size[/b] - choose how many of the merchant's capacity upgrades you have. Each adds a column: from 4 x 8 with none to 8 x 8 with the four the merchant sells, and 10 x 8 with six, the most the game takes. A column with something in it is not taken away: move it out first.
[*][b]Add items[/b] - puts items into your inventory if there is room for them: ammo, healing, tools, guns, melee weapons, weapon upgrades, recipes, coins and the treasures the merchant buys. They are under tabs, with a search box; tick as many as you like, say how many of each, and add them with one confirmation. The game finds each its place; what has no room is not added, and the panel says so. The guns, upgrades and recipes you have are listed too, greyed out: the game allows only one of each. So are Save Tokens unless you play on Hellraiser: on the other difficulties the game takes them away. The Nailer is listed if your game is the Deluxe Edition. Key items are never offered.
[*][b]Journal[/b] - all 89 entries, notes and tapes, under the journal's own 16 collections, with a search box. Tick an entry to have it in your journal, untick it to take it out again - or tick a whole collection, or all of them. Taking out more than one asks first.
[*][b]F7[/b] hides or shows the panel beside the pause menu; it is back by itself the next time you pause. In play, F7 opens the panel over the game. Out of a game (the main menu) there is no panel. The cheat switches are remembered between starts, and so are the panel's place, its size and what you folded in it.
[/list]

[size=5][b]Install[/b][/size]

Works the same on Windows and on Linux (Proton), with no launch options. Open the game's folder (in Steam: right-click the game > Manage > Browse local files), and in it [b]Engine/Binaries/ThirdParty/Steamworks/Steamv157/Win64[/b]:
[list=1]
[*]Rename [b]steam_api64.dll[/b] to [b]steam_api64_orig.dll[/b]
[*]Copy this mod's [b]steam_api64.dll[/b] in beside it
[/list]

To uninstall: delete steam_api64.dll and rename steam_api64_orig.dll back.

It is made for the current Steam version of the game (build 26807486). It looks everything up by name as the game starts, so a later version may well work; what it does not find, it leaves alone, and the panel says so.

[size=5][b]If it does not work[/b][/size]

The mod says why - in a message box as the game starts, or in the panel (F7). A game update or Steam's "Verify integrity of game files" puts the game's own steam_api64.dll back: do the install steps again. If the game does not start, delete steam_api64_orig.dll, verify the game's files in Steam (Properties > Installed Files), then do the install steps. Otherwise send [b]HRCabbyCodes.log[/b] and [b]HRCabbyCodes.prev.log[/b] from the folder the DLL is in.

[size=5][b]Please read before using[/b][/size]
[list]
[*]Changes to your inventory, pillars, journal and difficulty are saved with your game. Back up your saves first: %LOCALAPPDATA%\Hellraiser\Saved\SaveGames.
[*]Steam achievements stay on, and the game counts what you add: having all the recipes or five guns can unlock the achievements for them. Pillars ticked in the panel do not count towards theirs: untick one to use it yourself.
[/list]

[size=5][b]Config[/b][/size]

[code]
ToggleKey                  = 0x76  ; the key that hides/shows the panel (0x76 = F7)
GodMode                    = 0     ; each cheat's state when the game starts - the panel writes changes back here
InfiniteAmmo               = 0
InfiniteSuffering          = 0
NoDurabilityLoss           = 0
InfiniteLockpickDurability = 0
InfiniteCraftingSupplies   = 0
[/code]

Lives in [b]HRCabbyCodes.ini[/b] beside the DLL (created on the first start).
