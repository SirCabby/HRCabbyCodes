#pragma once

#include <cstdint>

// The items the Add list offers, under the names the game shows for them
// (English): everything the merchant sells, a recipe makes or the maps hold,
// except key items. Items are the game's data assets; what an item really is -
// its limits, its size - is read from the asset once it is loaded, and these
// numbers are what the panel shows until then.
namespace hrcc {

// (The names are short: all of them stand in one row of tabs.)
enum class Cat : uint8_t { Ammo, Healing, Tools, Guns, Melee, Upgrades, Recipes, Money };
constexpr const char* const kCatNames[] = {"Ammo", "Healing", "Tools", "Guns", "Melee", "Upgrades", "Recipes", "Money"};
constexpr int kCats = sizeof(kCatNames) / sizeof(kCatNames[0]);

struct ItemRow {
  const char* name;
  const char* asset;  // under /Game/Gameplay/Items/
  Cat cat;
  uint8_t w, h;       // cells it takes in the inventory (0: none - it is kept elsewhere)
  uint8_t stack;      // the most in one place (0: no limit)
  bool single;        // the game allows one only
  uint8_t fill;       // what a new one holds: rounds, durability, fuel (0: a melee weapon - the game is asked)
  const char* note;   // "" for none
  bool deluxe = false;  // the Deluxe Edition's: offered where the game says this is one
};

constexpr ItemRow kItems[] = {
    // Ammo
    {"Pistol Ammo", "Item_Ammo45ACP", Cat::Ammo, 2, 2, 20, false, 1, ".45 ACP, for the Pistol."},
    {"Shotgun Ammo", "Item_Ammo12GaugeBuckshot", Cat::Ammo, 2, 2, 12, false, 1, "12-gauge, for the Shotgun."},
    {"SMG Ammo", "Item_Ammo9mm", Cat::Ammo, 2, 2, 20, false, 1, "9mm, for the SMG."},
    {"Revolver Ammo", "Item_Ammo357", Cat::Ammo, 2, 2, 12, false, 1, ".357, for the Revolver."},
    {"Assault Rifle Ammo", "Item_Ammo762", Cat::Ammo, 2, 2, 20, false, 1, "7.62, for the Assault Rifle."},
    // Healing
    {"Bandage", "Item_BandageClean", Cat::Healing, 1, 1, 1, false, 1, ""},
    {"Medkit", "Item_MedKit", Cat::Healing, 2, 2, 1, false, 1, ""},
    // Tools
    {"Lockpick", "Item_Lockpick", Cat::Tools, 1, 1, 1, false, 100, ""},
    {"Basic Repair Kit", "Item_SmallRepairKit", Cat::Tools, 2, 1, 1, false, 1, "Slightly extends the durability of a melee weapon."},
    {"Advanced Repair Kit", "Item_RepairKit", Cat::Tools, 2, 2, 1, false, 1, "Fully repairs a melee weapon and reinforces it to deal more damage."},
    {"Bear Trap", "Item_BearTrap", Cat::Tools, 2, 2, 1, false, 1, ""},
    {"Fuel Canister", "Item_FuelCan", Cat::Tools, 2, 3, 1, false, 5, ""},
    {"Save Token", "Item_SaveToken", Cat::Tools, 1, 1, 1, false, 1, "Each manual save on Hellraiser takes one. The game removes them all when the difficulty is changed to anything else."},
    // Guns
    {"Pistol", "RangedWeapons/Item_Colt_1911", Cat::Guns, 3, 2, 1, true, 7, ""},
    {"Shotgun", "RangedWeapons/Item_ShotgunWinchester", Cat::Guns, 6, 2, 1, true, 6, ""},
    {"SMG", "RangedWeapons/Item_SMG", Cat::Guns, 5, 2, 1, true, 30, ""},
    {"Revolver", "RangedWeapons/Item_Revolver", Cat::Guns, 4, 2, 1, true, 6, ""},
    {"Assault Rifle", "RangedWeapons/Item_AK-47", Cat::Guns, 6, 2, 1, true, 30, ""},
    // Melee
    {"Cleaver", "MeleeWeapons/OneHandedBlades/Item_Cleaver", Cat::Melee, 4, 1, 1, false, 0, ""},
    {"Sawblade", "MeleeWeapons/OneHandedBlades/Item_Sawblade", Cat::Melee, 4, 1, 1, false, 0, ""},
    {"Machete", "MeleeWeapons/OneHandedBlades/Item_Machete", Cat::Melee, 5, 1, 1, false, 0, ""},
    {"Jagged Messer", "MeleeWeapons/OneHandedBlades/Item_JaggedMesser", Cat::Melee, 5, 1, 1, false, 0, ""},
    {"Plank", "MeleeWeapons/TwoHandedBlunt/Item_Plank", Cat::Melee, 5, 1, 1, false, 0, ""},
    {"Baseball Bat", "MeleeWeapons/TwoHandedBlunt/Item_BaseballBat", Cat::Melee, 5, 1, 1, false, 0, ""},
    {"Cricket Bat", "MeleeWeapons/TwoHandedBlunt/Item_CricketBat", Cat::Melee, 6, 1, 1, false, 0, ""},
    {"Skullcrusher", "MeleeWeapons/TwoHandedBlunt/Item_SkullcrusherBat", Cat::Melee, 5, 1, 1, false, 0, ""},
    {"Tire Iron", "MeleeWeapons/TwoHandedBlunt/Item_TireIron", Cat::Melee, 5, 1, 1, false, 0, ""},
    {"The Nailer", "MeleeWeapons/TwoHandedBlunt/Item_Nailbat", Cat::Melee, 5, 1, 1, false, 0, "", true},
    // Weapon upgrades
    {"Pistol: 45 Super Rounds", "WeaponUpgrades/Item_FMJRounds", Cat::Upgrades, 2, 2, 1, true, 1, "Stronger against armor."},
    {"Pistol: Extended Magazine", "WeaponUpgrades/Item_ColtExtendedMagazine", Cat::Upgrades, 2, 2, 1, true, 1, "More rounds in the magazine."},
    {"Pistol: Hair Trigger", "WeaponUpgrades/Item_HairTrigger", Cat::Upgrades, 2, 2, 1, true, 1, "Faster fire."},
    {"Pistol: Heavy Grain Bullets", "WeaponUpgrades/Item_RifledBarrel", Cat::Upgrades, 2, 2, 1, true, 1, "More damage."},
    {"Pistol: Rifled Barrel", "WeaponUpgrades/Item_MuzzleBrakeCompensator", Cat::Upgrades, 2, 2, 1, true, 1, "Better accuracy."},
    {"Pistol: Oversized Magazine Release", "WeaponUpgrades/Item_ReinforcedMagwell", Cat::Upgrades, 2, 2, 1, true, 1, "Faster reload."},
    {"Shotgun: Dragon Breath Rounds", "WeaponUpgrades/Item_DragonBreathRounds", Cat::Upgrades, 2, 2, 1, true, 1, "Hits can set targets on fire."},
    {"Shotgun: Extended Mag Tube", "WeaponUpgrades/Item_ExtendedMagTube", Cat::Upgrades, 2, 2, 1, true, 1, "More shells in the tube."},
    {"Shotgun: Full Choke", "WeaponUpgrades/Item_FullChoke", Cat::Upgrades, 2, 2, 1, true, 1, "More damage."},
    {"Shotgun: Lightweight Forend", "WeaponUpgrades/Item_LightFiberForend", Cat::Upgrades, 2, 2, 1, true, 1, "Faster fire."},
    {"Shotgun: Slug Rounds", "WeaponUpgrades/Item_SlugRounds", Cat::Upgrades, 2, 2, 1, true, 1, "More penetration."},
    {"SMG: Drum Magazine", "WeaponUpgrades/Item_SMGExtendedMagazine", Cat::Upgrades, 2, 2, 1, true, 1, "More rounds in the magazine."},
    {"SMG: Heavy Foregrip", "WeaponUpgrades/Item_ProlongedFlashHider", Cat::Upgrades, 2, 2, 1, true, 1, "Less bullet spread."},
    {"SMG: Laser Pointer", "WeaponUpgrades/Item_LaserPointer", Cat::Upgrades, 2, 2, 1, true, 1, "Better accuracy from the hip."},
    {"SMG: Linear Compensator", "WeaponUpgrades/Item_RubberizedForegrip", Cat::Upgrades, 2, 2, 1, true, 1, "Less recoil."},
    {"SMG: Skeletonized Bolt Carrier", "WeaponUpgrades/Item_ReinforcedBufferSpring", Cat::Upgrades, 2, 2, 1, true, 1, "Faster fire."},
    {"SMG: Supersonic Bullets", "WeaponUpgrades/Item_LightweightBullets", Cat::Upgrades, 2, 2, 1, true, 1, "More damage."},
    {"Revolver: Fine Tuned Barrel", "WeaponUpgrades/Item_FineTunedBarrel", Cat::Upgrades, 2, 2, 1, true, 1, "Better accuracy."},
    {"Revolver: Hollowpoint Rounds", "WeaponUpgrades/Item_HollowpointRounds", Cat::Upgrades, 2, 2, 1, true, 1, "More dismemberment."},
    {"Revolver: Internal Frame Weights", "WeaponUpgrades/Item_ReinforcedHandguardGrips", Cat::Upgrades, 2, 2, 1, true, 1, "Less recoil."},
    {"Revolver: Overpressure Ammunition", "WeaponUpgrades/Item_ExtendedBarrel", Cat::Upgrades, 2, 2, 1, true, 1, "More damage."},
    {"Revolver: Scope", "WeaponUpgrades/Item_Scope", Cat::Upgrades, 2, 2, 1, true, 1, "Magnifies distant targets."},
    {"Revolver: Snap Hammer", "WeaponUpgrades/Item_SnapHammer", Cat::Upgrades, 2, 2, 1, true, 1, "Faster fire."},
    {"Assault Rifle: AP Rounds", "WeaponUpgrades/Item_APRounds", Cat::Upgrades, 2, 2, 1, true, 1, "More penetration."},
    {"Assault Rifle: Double Drum Magazine", "WeaponUpgrades/Item_DrumMagazine", Cat::Upgrades, 2, 2, 1, true, 1, "More rounds in the magazine."},
    {"Assault Rifle: Heavy Lower Handguard", "WeaponUpgrades/Item_WoodenHandguardGrip", Cat::Upgrades, 2, 2, 1, true, 1, "Less bullet spread."},
    {"Assault Rifle: Lightweight Recoil Spring", "WeaponUpgrades/Item_ExtendedReinforcedSpring", Cat::Upgrades, 2, 2, 1, true, 1, "Faster fire."},
    {"Assault Rifle: Overloaded Cartridges", "WeaponUpgrades/Item_OverloadedCartridges", Cat::Upgrades, 2, 2, 1, true, 1, "More damage."},
    {"Assault Rifle: Steel Slant Brake", "WeaponUpgrades/Item_SteelSlantBrake", Cat::Upgrades, 2, 2, 1, true, 1, "Less recoil."},
    // Recipes
    {"Recipe: Pistol Ammo", "Item_RecipeAmmoPack45acp", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Shotgun Ammo", "Item_RecipeAmmoPack12gauge", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: SMG Ammo", "Item_RecipeAmmoPack9mm", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Revolver Ammo", "Item_RecipeAmmoPack357", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Assault Rifle Ammo", "Item_RecipeAmmoPack762", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Bandage", "Item_RecipeBandage", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Medkit", "Item_RecipeMedkit", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Lockpick", "Item_RecipeLockpick", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Basic Repair Kit", "Item_RecipeSmallRepairKit", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Advanced Repair Kit", "Item_RecipeRepairKit", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Bear Trap", "Item_RecipeBearTrap", Cat::Recipes, 0, 0, 1, true, 1, ""},
    {"Recipe: Fuel Canister", "Item_RecipeFuelCan", Cat::Recipes, 0, 0, 1, true, 1, ""},
    // Money: coins, and what is only there to be sold
    {"Coins", "Item_Currency", Cat::Money, 0, 0, 0, false, 1, ""},
    {"Occult Codex", "Item_CurrencyArtifact_Common1", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Ritual Chalice", "Item_CurrencyArtifact_Common2", Cat::Money, 1, 2, 1, false, 1, "Sells to the merchant."},
    {"Acolyte Mask", "Item_CurrencyArtifact_Uncommon1", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Cult Ornament", "Item_CurrencyArtifact_Uncommon2", Cat::Money, 1, 2, 1, false, 1, "Sells to the merchant."},
    {"Configuration Fragment", "Item_CurrencyArtifact_Uncommon3", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Leviathan Idol", "Item_CurrencyArtifact_Rare1", Cat::Money, 1, 2, 1, false, 1, "Sells to the merchant."},
    {"Labyrinth Remnant", "Item_CurrencyArtifact_Rare2", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Bruno's Scalpel", "Item_BrunosScalpel", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Bruno's Mask", "Item_BrunosMask", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Charlotte's Crown", "Item_CharlottesCrown", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
    {"Sister of Mercy's Whip", "Item_SisterOfMercysWhip", Cat::Money, 2, 2, 1, false, 1, "Sells to the merchant."},
};
constexpr int kItemCount = sizeof(kItems) / sizeof(kItems[0]);

constexpr int item_index(const char* asset) {
  for (int i = 0; i < kItemCount; ++i) {
    const char *a = kItems[i].asset, *b = asset;
    while (*a && *a == *b) ++a, ++b;
    if (*a == *b) return i;
  }
  return -1;
}
constexpr int kSaveToken = item_index("Item_SaveToken");  // means something on Hellraiser only
static_assert(kSaveToken >= 0);

// What recipes are made of. These are kept apart from the inventory's grid, one
// stack of each, and have their own editor (under Infinite crafting supplies).
constexpr const char* const kSupplies[][2] = {
    {"Chemicals", "Item_Chemicals"}, {"Cloth", "Item_Cloth"},   {"Coils", "Item_Coils"},
    {"Gunpowder", "Item_Gunpowder"}, {"Herbs", "Item_Herbs"},   {"Scraps", "Item_Scraps"},
};
constexpr int kSupplyCount = sizeof(kSupplies) / sizeof(kSupplies[0]);
constexpr int kSupplyStack = 10;  // the most of each

// The merchant's inventory capacity upgrade: held as a stack, eight to an upgrade.
constexpr const char* kCapacityItem = "Item_InventoryGridSizeUpgrade";

constexpr const char* kItemRoot = "/Game/Gameplay/Items/";

}  // namespace hrcc
