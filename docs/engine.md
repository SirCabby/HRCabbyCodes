# What the mod knows about the game

Clive Barker's Hellraiser: Revival, Steam app 1551980, build **26807486** (`Version.txt`:
`1.3.0.228270_HellraiserGame_Shipping_30967_ReleasePatch3_Test`). Unreal Engine 5.6.1, a Shipping build with file
logging, compiled with VC++ 19.38. No packer, no DRM wrapper, no anti-cheat. Addresses are for this build with the
image at 0x140000000 and are **notes only**: the mod finds everything at run time, by name or by shape.

`Hellraiser.exe` in the game's folder is the engine's launcher; the game is
`Hellraiser/Binaries/Win64/Hellraiser-Win64-Shipping.exe` (200,253,384 bytes, image 0xC35D000). Saves, settings and the
game's log are in `%LOCALAPPDATA%\Hellraiser\Saved` (`SaveGames`, `Config`, `Logs/Hellraiser.log`).

## The engine (`src/ue.cpp`)

| what | where | how the mod finds it |
|---|---|---|
| names (FNamePool) | 0x14B4AF580 | `.data`: a page-aligned block that begins with "None", "ByteProperty" |
| objects (GUObjectArray) | 0x14B593770 | `.data`: four counts that agree, a first chunk whose objects know their places |
| ProcessEvent | vtable slot 76 (+0x260) | the slot whose code tests FunctionFlags for Native and HasOutParms |
| GEngine | 0x14B728C80 | not used: the first live object of the class GameEngine |

- **Names**: id = block << 16 | offset / 2; an entry is a 2-byte header (bit 0 wide, length from bit 6) and its text.
  FName is {id, number}, no display index; compared without case.
- **Objects**: chunks of 65,536 items of 24 bytes. UObjectBase: +8 flags, +0xC index, +0x10 class, +0x18 name,
  +0x20 outer.
- **UStruct**: +0x40 super, +0x48 children (functions, next +0x28), +0x50 properties (next +0x18), +0x58 size.
- **FProperty**: +0x8 class, +0x20 name, +0x30 ArrayDim, +0x34 ElementSize, +0x38 flags, +0x44 offset, its type from +0x70
  (a struct, a class, an element; a map's value and an array's element at +0x78).
- **UFunction**: +0xB0 flags, +0xB4 count and +0xB6 size of its parameters, +0xD8 native body.
- **TSet/TMap**: data, num, max; which places are in use at +0x10 (up to 128 bits) or on the heap (+0x20).
- **UDataTable**: the rows (TMap<FName, row*>, 24-byte elements) are not reflected; they lie right behind `RowStruct`.
- **FGameplayTagContainer**: two TArray<FName>, the tags and their parents. FSoftObjectPath 0x20, TSoftObjectPtr 0x28.
- An **interface's function** is called with ProcessEvent on an object of a class that has the interface.
- A self-check at start compares the layout with things that never change (Class > Struct > Field > Object; Vector is X, Y,
  Z; Guid; `KismetMathLibrary.Add_IntInt`'s parameters - only read, never called). If it fails the mod says so and does
  nothing.
- **The order of the start**, all on the game's thread and in one go, within about half a second: every native class is
  registered (objects 1 to 6,157), then each gets its functions and fields (to 33,995), then the default objects are made,
  the engine's first (34,054 to 41,537). An object's place in the array tells when it was made. `KismetMathLibrary` is number
  2,090, its `Add_IntInt` 21,199, its default object 34,863: the self-check waits for the last.

The engine pumps its window's messages once a frame, at its start, on the game thread: a message posted by the thread that
presents is handled there, outside any other game code. That is the mod's tick.

It installs a vectored exception handler only with the D3D debug layers on, and its threads run inside
`__try/__except(ReportCrash)`: a crash on them never reaches a top-level filter, so the mod writes out a hard fault in its
own tick itself (`crash.cpp`, `watch_tick`).

## Where the game is (`src/game.cpp`)

GameEngine `.GameInstance` > `.LocalPlayers[0]` > `.PlayerController` > `AcknowledgedPawn` (PlayerCharacter, live class
`CH_FirstPersonPlayable_C`) and `MyHUD` (InfernoHUD, live `HUD_Default_C`); `.GameViewport.World.GameState`
(CoreGameState) `.ItemManagerReference` (ItemManager, live `COMP_ItemManager_C`). All of the game's own classes are native, in
`/Script/Project`, with Blueprint classes on top.

The HUD holds each screen as a HostWidget: `MainMenuScreenWidget`, `PauseMenuScreenWidget`, `TabMenuScreenWidget` (in it
`InventoryScreenWidget`, `CraftingScreenWidget`), `StorageScreenWidget`, `ShopScreenWidget`. Whether one is open is a byte
of the HostWidget (+0x371) that reflection does not list; the mod reads its place out of the code of `HostWidget.IsOpen`
(`movzx eax, byte ptr [rcx+disp32]`).

A game is being played while those objects are there and the main menu's screen is not open.

## The cheats (`src/cheats.cpp`)

The developers' cheats are gameplay tags on the player, and the shipping build still honours them:

| tag | what it does |
|---|---|
| `Cheats.Character.Invulnerable` | **God mode**: no damage; traps do not kill |
| `Cheats.Character.infiniteAmmo` | **Infinite ammo**: a shot takes nothing out of the clip, an empty one fires, the "no ammo" warning stays away |
| `Cheats.Character.infiniteDurability` | **No durability loss**, all but takedowns (below); the loadout hides the durability bar |
| `Cheats.Character.InfiniteSuffering` | nothing: no code and no Blueprint asks for it (below) |
| `Cheats.Character.LockpickHack` | **Infinite lockpick durability**, one half (below): no lockpick is used up, a worn one is whole again as a lock is begun |
| `Cheats.Character.Invisible` | no enemy notices the player: used against one (below) |

They are added and removed as loose tags (`AbilitySystemBlueprintLibrary.AddLooseGameplayTags` / `RemoveLooseGameplayTags`).
Loose tags are counted: the mod adds one only at a count of 0, looks once a second and at once for a new character (a load
makes one), and removes only its own. The game's cheat manager would do the same and send telemetry; it is not used. (The
game's telemetry does record whether the first two tags are set.)

**Blows that have to kill**: the game has nothing for a player who lives through these two, and the fight stands still for
good. God mode sees to both (`watch_fights`). The world's living enemies are `EnemyManagerSubsystem.AliveEnemies`.
- *The Sister of Mercy who hunts* (episode 4, `Scenario_Stealth_Arena_Sister_Of_Mercy`; her `EnemyType` is
  `Enemies.SisterOfMercy.Types.Stealth`, and `.Types.Boss` when she is fought later). When she notices the player her
  `EnemyState` becomes 3, Combat. The level's script (`SUB_Stealth_Arena_Gameplay`) then disables the three obstacles the
  player has to push aside, and only one of them is ever enabled again; and her behaviour tree (`BT_SOM_StealthEncounter`)
  puts `Enemies.SisterOfMercy.StealtKillPlayer` on her, which nothing takes off: she grabs the player, once, for 2970
  damage, and does nothing more. Seen in play on 2026-12-31.
- So she is kept from noticing. While the player has `Cheats.Character.Invisible`,
  `CoreAIController.ShouldReactToStimulus` is false for all that an enemy sees and hears, and `ForceActorAwareness` (being
  attacked) does nothing, because the tag is in every enemy's `EnemySettings.StopPerceptionTags`. Nothing in the arena waits
  for her to notice: it goes on by what the player walks into and uses. The mod has the tag on only while she is among the
  living; at the arena's end the script kills her (`DestroySoM`, about 9 s). The story uses the tag as well
  (`GE_InvisiblePlayer`, episodes 1 and 5). If she has noticed all the same, both of the mod's own tags come off, and the
  blow kills.
- *The Mingled Terror strangling the player* (episode 5, `GA_MingledTerror_Strangle_C`; read in the scripts, not seen in
  play). Once the player is held a timer runs, `TimeToStrangleKill` (a ScalableFloat: `Value`, 1, times 4 s). They get free
  with two stabs, or 15 damage by gun. Otherwise comes a slam for 9999, and the player's side of it
  (`GA_PC_BeingStrangledByMt_C`) has no way out for a survivor. The mod puts 10 into `Value`, which makes it 40 s. It is not
  put out of reach, as the limit of a lock is: the gun cannot be loaded or changed there, so who has shot it empty would be
  held for ever. After 20 s, or when the timer began with the game's own time, God mode's tag comes off until it is over.
  (`TimerStrangleKilled` is not 0 while the timer runs; `bIsActive`, on the ability, covers the slam.)
- Looked at and fine for a survivor: the other grapples, the Chatterer's chases, the gas chamber, the tower, deadly falls,
  the room filling with blood in the epilogue. Not settled: the epilogue's six kill zones (`BP_TASK_KillPlayer`): a survivor
  is where the game did not mean anyone to be.

**Suffering**: what a power takes comes from three values on the player, `PlayerCharacter.SufferingCostTelekinesis`,
`SufferingCostPyrokinesis` and `SufferingCostHellchains` (ScalableFloats: `Value`, 1, times a row of
`CharacterAttributesInitter`: 10, 20, 100). Everything that asks goes through them - whether a power may be used, what it
takes, what the HUD marks off, the sound of having too little - and nothing writes them, nor are they in the save. The mod
puts 0 into each `Value`, and back when it is switched off.
- Filling the bar would not do by itself: hellchains sets it 20 times a second while it lasts (down from what was there by
  its cost, both noted at its start), and the HUD (`W_SufferingMeter`) has a sound for every time it gets from below 100 to
  100. It is filled all the same, as a pillar fills it, because the HUD offers the hellchains at 100: 2 s after a load, then
  looked at once a second.
- `bIgnoreSufferingCost` is the story's: set and cleared in episodes 1 and 3 and when a boss staggers, and hellchains drains
  the bar with it all the same. Not used.
- The tag above belongs to an effect of the cheat manager's (`GE_AddInfiniteSufferingCheat`).
- One other thing in the game takes suffering: the hellchains' tutorial (episode 4, `SUB_EP_4_HubArea_Gameplay`) begins with
  -100. It goes on by its waves of enemies and by the hellchains being used, not by the bar; and the one task that waits for
  the bar (`BP_TASK_OnHellchainsUsable`, in `SUB_EP_4_SexDungeon_Gameplay`) waits for enough in it, not for too little.

**Wear**: a melee weapon's points are `ItemInfoMeleeWeapon.Durability` (at most 5 to 10; the knife has none), and the one in
hand is `PlayerCharacter.CurrentEquipmentItemInfo`. A hit (`GA_Melee_C`) asks for the tag right before it takes a point and
looks for a break. A takedown (`GA_Special_SyncMelee_C`) takes one without asking, and with the last point the weapon breaks
in the same step. So the mod looks at the weapon in hand at every tick: what is gone is given back with
`DurabilityItemInfoInterface.SetDurability` (it writes the save's entry and tells the HUD), and a weapon at its last point
gets a second. One at 0 is left alone: it is breaking, or never had any. Nothing else in the game wears the player's weapons.

**Lockpicks**: every lock in the game is one Blueprint, `BP_EnvPuzzleBaseActor_LockpickPuzzle_C`, and nothing else wears
them. It adds up the seconds in which the pick is forced at a wrong angle (`ScrewdriverPressureTotal`) and shows them as a
share of a limit (`ScrewdriverPressureLimitTime`) in the pick's `ItemInfoLockpick.Durability`, 100 when whole. Past the limit
the pick breaks: one is removed, and a second later the lock begins again. At each beginning the limit is set anew, by the
lock's difficulty (`LockConfig`: 2.4, 2 or 1.7 s), and the seconds are worked out from the pick's durability.
- The tag is asked for where a pick is taken away (a break, a lock that keeps its pick, the inventory closed while at a
  lock), where a lock begins again with none left, and at the beginning, which then makes the pick whole. With the tag alone a
  pick still wears down and snaps. So the mod also puts the limit of the lock being picked out of reach, at the first tick
  after each beginning. Switched off at a lock, it puts the lock's own limit back and the seconds to 0.
- That lock is found through the camera: `GA_BaseInteractFocusEnvPuzzle_C` moves the view to the lock's task
  (`BP_TASK_FocusEnvPuzzle_C`; half a second in `PlayerCameraManager.PendingViewTarget`, then in `ViewTarget`), and the task's
  `PuzzleActorRef` is the lock. These classes come with the levels: they are known by their fields when met, not looked up
  at the start.
- What is locked asks for one lockpick in the inventory before the lock is shown, tag or no tag.

**Difficulty**: `DifficultySubsystem.CurrentDifficulty`, 0 Easy, 1 Normal, 2 Hard, 3 Hellraiser; changed with
`SetDifficulty`, as the options screen does. The item manager listens and removes every Save Token unless the new one is
Hellraiser. Damage -0.25/0/0.3/0.5, enemies' health -0.25/0/0.5/0.5, autosaves yes/yes/no/no, manual saves
unlimited/unlimited/unlimited/5. The count of manual saves left is `SaveGameSubsystem.SaveDataCache.ManualSavesLeft`
(-1: no limit), set only when a game is begun: the mod writes -1 when Hellraiser is left, or the rest of the five would go on
running out.

## Items (`src/inventory.cpp`, `src/items.h`)

`ItemManager.ItemsInfos` is a set of ItemInfoBase objects: `Item` (a data asset under `/Game/Gameplay/Items`), `Owner`,
`ItemPos` (the grid's cell), `ItemRot` (odd: turned), `bIsInStash` (in the storage), and for what stacks
`StackableCount`. What the player holds is every info whose owner is the player.

- `Item.InventoryType`: 0 none (coins), 1 items (the grid), 2 crafting (supplies, recipes), 3 special (**key items** - never
  offered). `MaxCount`: how many one may have, `MaxStackSize`.
- **Adding** goes the merchant's way: `PlayerCharacter.SetCorrectItemForGenesisConfiguration` (weapons have a second form
  while the Genesis Configuration is carried), `ItemManager.CanPlaceItemsInsideGrid`, `ConstructAndInitializeItem`,
  `AddItemInInventory`. The counts given to the second: Capacity = MaxCapacity = AmmoInClip = StackableCount = Durability =
  n, StartUsedCount 0, bIsUnlocked 1, the rest 0. n is the clip (Pistol 7, Shotgun 6, SMG 30, Revolver 6, Assault Rifle 30),
  100 for a lockpick, 5 for a fuel canister, a melee weapon's `MaxDurability` at level 0 (6 to 10,
  `CoreAbilitySystemGlobals.GetValueAtLevel`), or the number of pieces of a stack.
- **Never** add an item that does not stack while the player has its MaxCount: the game throws the held ones out.
  `bForceIntoInventory` = 1 throws other items out to make room. `ShopSystem.TryToBuyItem` takes the money: not used.
- An asset that is not in memory is loaded with `KismetSystemLibrary.MakeSoftObjectPath`, `Conv_SoftObjPathToSoftObjRef`,
  `LoadAsset_Blocking`.
- **Supplies** (Chemicals, Cloth, Coils, Gunpowder, Herbs, Scraps): one stack of at most 10 each. A stack is changed with
  `StackableItemInfoInterface.SetStackableCount`, which writes the save's entry too; 0 is `RemoveItem`.
- **The grid** is 4 columns and one more for every 8 units of the item `InventoryGridSizeUpgradeItem`, by 8 rows; at most 48
  units (6 upgrades). The merchant sells 4. The storage is 8 x 8.
- `RepaintWidget()` redraws an open inventory, crafting or storage screen.
- **The Nailer** (`Item_Nailbat`) is the Deluxe Edition's: the merchant's row is marked for it and its pickups ask
  `ExtraContentSubsystem.GetIsDeluxeEdition`. The mod offers it where that subsystem's `bIsDeluxe` is set.
- **Not in the Add list**: key items, and what is no inventory item (InventoryType 0): food, what is carried in the hand
  (bottles, stones, wooden boards), the flashlight, the knife. Nor second looks of what is in it (`Item_Bandage`,
  `Item_MedKitClean`), the weapons' Genesis forms (chosen by the game), and the makers' placeholders. Everything else under
  `/Game/Gameplay/Items` is; nothing the maps hold or the bosses drop is missing.
- **Achievements**: adding counts towards "Librarian" (13 recipes held) and "Guns, Lots of Guns" (5 guns held). Of the 29
  achievements' tags no other is used by anything the mod calls; the journal has none.

## The journal (`src/journal.cpp`, `src/journal_titles.h`)

`JournalSubsystem` (one per world) has `FoundNotes`/`FoundAudioTapes` (tag containers) and beside them `NewNotes`/
`NewAudioTapes` (one flag per entry: not looked at yet); `SaveGameSubsystem.SaveDataCache` has a copy of all four, which the
next save writes. The entries are the rows of its data table `Collections` (`CollectionData.CollectiblesIDs`): 16
collections, 89 entries, a tape's tag beginning with `VideoTape.`. Two tapes belong to no collection and are left out (Bruno's
Final Tape, Some Young Adonis).

Finding one is `JournalSubsystemFunctions.NoteFound` / `AudioTapeFound` (tag, no notification). There is no opposite: the
mod takes the tag and its flag out of both pairs of lists, and clears the parents' list with the last one.

## The pillars (`src/pillars.cpp`)

`BP_TASK_LabyrinthReward` (a TASK_Interaction, a TASK_BaseActor), `RewardType` 0 health, 1 suffering: ten of them, five of
each. At the end of its animation `GiveReward` sets the maximum to 10 more and fills the bar, and notes the pillar in the
achievements' lists ("There Are No Limits", "Pain and Pleasure"). The maximums are `PlayerAttributeSet.MaxHealth` and
`.MaxSuffering`, 100 and 30 at the start on every difficulty; both are in the save.

- **Used or not** is in the save's records of tasks, `SaveGameSubsystem.SaveDataCache.TaskSaveData` (a map by Guid; state 0
  disabled, 1 enabled, 2 completed). A pillar used has two entries, its task's and its interaction's; one that is as it
  starts out has none. The game empties the records at an episode's end, and makes a new SaveDataCache at every load. So of
  an earlier episode's pillars nothing says which were used: the mod remembers what it saw, or else takes the
  achievements' lists (every playthrough's) and matches them to the maximum there is.
- **The powers** set a floor under the suffering (`PlayerCharacter.SufferingTier1/2/3` at level 0): telekinesis 40,
  pyrokinesis 70, hellchains 100, when they are gained and again at every load. In the game's order: 30, telekinesis 40, S1
  50, S2 60, pyrokinesis 70, S3 80, S4 90, hellchains 100, S5 110. Health ends at 150. So S1 and S2 count for nothing once
  pyrokinesis is there, nor S1 to S4 with hellchains. What a tick changes is the difference between two such sums, and never
  goes below the floor.
- **A tick** sets the maximum with `CoreCharacter.Client_AddAttributeAmount` and the effects of `CoreAbilitySystemGlobals`
  (`SetMaxHealthClass`, `SetMaxSufferingEffectClass`, `SetHealthEffectClass`, `AddSufferingEffectClass`): all instant. Raised,
  the bar is filled; lowered, it keeps what fits. Less health this way is no hit: no sound, no flinch.
- **A pillar that is loaded** is told with `COMP_Task.SetTaskState`: it writes its entries and answers accordingly; that sends
  OnMainTaskCompleted and OnInteractStopped, or HandleTaskStart and OnMainTaskEnabled, never the event its animation and
  reward start from. `OnTaskStateLoaded(2)` puts its light out.
- **One that is not loaded** gets its entry from `COMP_Task.PushToSaveGame`, which writes a task's own: some loaded task is
  given the pillar's number and state for that one call. A task that is as it starts out has its entry removed.
- An entry for a pillar ahead goes with the rest at the episode's end. While the panel had a hand in a playthrough (it
  changed something, or there are entries no game makes), the mod looks once a second and writes them again, and brings the
  maximum to its sum 2 s after a power is gained.
- Nothing in the levels waits for a pillar but checkpoints and one room's lights. `bUsedHPPillarReward` only picks the longer
  first animation: left alone.

| | episode | where |
|---|---|---|
| health 1 to 5 | 2, 3, 4, 4, 5 | the labyrinth; Charlotte's labyrinth; the labyrinth's portals; the club's VIP rooms; Bruno's private rooms |
| suffering 1 to 5 | 2, 2, 3, 4, 5 | after the falling ceiling; before the jail; Charlotte's labyrinth; the labyrinth's blade traps; the labyrinth |

## The storage and the merchant (`src/screens.cpp`)

The HUD's own events: `ClosePauseMenuScreen` / `CloseTabMenuScreen`, then `OpenStorageScreen()` or
`OpenShopScreen(bShowTutorial, InShopActor)` (no actor). The shop refuses while the tab menu is open. The mod waits for the
menu to close, asks `UIAPI.GetCurrentUIState` (0 default, 1 menu, 2 death, 3 cinematic, 4 puzzle, 5 minimalistic, 6
labyrinth) and `CanOpenPauseMenuScreen`, opens the screen, and watches its open flag; each wait is 3 s at most.

The merchant's stock grows with the story: `ShopFunctions.GetShopItemAvailability`, -1 before the first meeting. The mod
sets it to 0, the first stock, when it is.

## The window, the pointer, the graphics

- Direct3D 12 by default (`-dx11` for 11), window class `UnrealWindow`. The exe imports `CreateDXGIFactory` and
  `CreateDXGIFactory1` and asks GetProcAddress for `CreateDXGIFactory2`; the swap chain is made with
  `CreateSwapChainForHwnd`, by the game or by Streamline 2.9.0 around it. Frame generation: DLSS-G, FSR 3 and XeSS-FG. HDR is
  an option (HDR10 or scRGB).
- The mouse turns the camera through Raw Input; the menus read the pointer (`GetCursorPos`, WM_MOUSEMOVE). They show the
  system's cursor, with a picture of the game's own. With a gamepad CommonUI puts the pointer on the focused widget with
  `SetCursorPos`.
- `steam_api64.dll` is loaded by its full path from `Engine/Binaries/ThirdParty/Steamworks/Steamv157/Win64`, on the game
  thread, long before any graphics device; the exe imports 15 of its functions (delay-loaded). The stock file: 295,336 bytes,
  1059 exports, sha256 `4df999c0c8cb12589f0864d52be5d4c775577aeb27fee28b49b188f9ba083eea`.
