#include "update22_policy.h"
#include "update56_policy.h"
#include "update57_policy.h"
#include "update58_policy.h"
#include "preview26_policy.h"
#include "preview47_policy.h"
#include "hero48_policy.h"
#include "hero49_policy.h"
#include "hero27_policy.h"
#include "hero29_pairs.h"
#include "hero43_raw_policy.h"
#include <fstream>
#include <filesystem>
#include <cwchar>
#include "update21_policy.h"
#include "engine.h"
#include "polish40_policy.h"
#include "hook.h"
#include "ue.h"
#include "backend.h"
#include <sstream>
#include "reflected_bool.h"
#include "director_safety.h"
#include "hero_variants.h"
#include "storage_plan.h"
#include "log.h"
#include "mission.h"
#include "ot65_durability_data.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <map>
#include <mutex>
#include <array>
#include <set>
#include <cstdio>

namespace player {

using engine::At;

namespace {
// What the server would have done for a player entering a zone, all compiled out here: nothing spawns the
// quickbars, K2_GiveItemToPlayer is a stub, ServerExecuteInventoryItem's implementation is 'ret 10h' (nothing ever
// equips), and picked-up items never reach the inventory. The working pieces (item instances, QuickBars
// ServerAddItemInternal, the OnRep and local-update functions, AFortPawn::EquipWeaponDefinition) are used instead.
constexpr int PcQuickBars = 0x9B8, PcWorldInventory = 0xA24, PcBackpackSize = 0xB90;
constexpr int PcBuildFreeBits = 0x8D0;     // bit 1 bBuildFree
constexpr int PcInfiniteAmmoBits = 0xB88;  // bit 0 bInfiniteAmmo
// Stamina: the zone pawn's MaxStamina is held by an effect aggregator at base 0 plus a +5 bonus (the server's hero stat
// setup that would give the real base is compiled out), so writes to the attribute snap back and sprint stays empty.
// FortCheatManager.ToggleInfiniteStamina's flag (bit 7 of the dword at +0x70) is set instead, with the other cheats.
constexpr int PcCheatManager = 0x2F0, CheatManagerFlags = 0x70, CheatInfiniteStamina = 0x80;
// The same aggregators hold the movement speeds: plain writes last only until the next effect touches the attribute
// (a hero perk's sprint bonus recomputed SprintSpeed from base 0: the player stood still while sprinting). Base values
// go in through FActiveGameplayEffectsContainer::ApplyModToAttribute(const FGameplayAttribute&, op, magnitude, ModData),
// thiscall, ret 10h, with Override; FGameplayAttribute is the attribute's UProperty*.
constexpr uint32_t kApplyModToAttribute = 0x01F47EC0;
constexpr int AbilitySystemActiveEffects = 0x4F4;  // UAbilitySystemComponent.ActiveGameplayEffects
constexpr uint32_t kModOverride = 3;               // EGameplayModOp::Override
constexpr int PcClientLoaded = 0x510, PcServerLoaded = 0x511, PcPlayerState = 0x254, PcPlayer = 0x288;
// An outpost's storm shield core answers its owner only: FortPlayerControllerOutpost::IsOutpostOwner (008A3CB0) is the
// player state's bIsWorldDataOwner on a server, which the outpost's own game mode (server code) would set. The host's
// player owns the outpost it opened; FortPlayerStateOutpost.bCanEditOutpost lets it change the outpost too.
constexpr int PlayerStateOwnerBits = 0x2B4;  // bit 0 bIsWorldDataOwner, bit 1 bIsGameSessionOwner
constexpr int PlayerStateCanEditOutpost = 0x760;
// AFortInventory.Inventory, an FFortItemList at 0x244: ReplicatedEntries (+0x80) and ItemInstances (+0xC8).
constexpr int InventoryEntries = 0x244 + 0x80, InventoryInstances = 0x244 + 0xC8;
// The inventory's pending changes (TArray<UFortWorldItem*>): HandleInventoryLocalUpdate passes them to the controller,
// which updates the inventory screen. Items changed here behind its back are queued so the open screen sees them.
constexpr int InventoryPendingChanged = 0x370, InventoryPendingRemoved = 0x37C;
// The replicated entries are a fast array (FFortItemList, a FFastArraySerializer): a client gets an entry only when its
// ReplicationKey changed (a new one also needs a ReplicationID), and nothing until the array's own key changed. The
// host's own player never needed it; a joined player's inventory does. IDCounter and ArrayReplicationKey follow the
// serializer's ItemMap; each FFortItemEntry starts with ReplicationID and ReplicationKey.
constexpr int ListIdCounter = 0x244 + 0x3C, ListArrayKey = 0x244 + 0x40, EntryReplicationId = 0x0, EntryReplicationKey = 0x4;
// AFortQuickBars.PrimaryQuickBar (FQuickBar: two focus ints, then TArray<FQuickBarSlot>, each a TArray<FGuid>).
constexpr int QuickBarsPrimary = 0x240, QuickBarSlots = 0x8, QuickBarSlotSize = 0xC;
constexpr int ItemOwnerInventory = 0x48, ItemEntry = 0x4C;  // UFortWorldItem
// FFortItemEntry (0x7C bytes). The members that own heap memory are emptied in the inventory's copy, so the item's
// entry and the copy never free the same buffer.
constexpr int EntrySize = 0x7C, EntryCount = 0xC, EntryDefinition = 0x10, EntryLevel = 0x18, EntryLoadedAmmo = 0x1C, EntryGuid = 0x38;
constexpr int kEntryHeapMembers[] = { 0x20 /*AlterationDefinitions*/, 0x2C /*ItemSource*/, 0x4C /*GiftingInfo name*/,
                                      0x64 /*StateValues*/ };
constexpr int PawnHealthSet = 0x754, PawnMovementSet = 0x75C, PawnAbilitySystem = 0x770;
// A gadget fires through its item: ClientExecuteInventoryItem has the gadget's definition activate the ability spec
// whose handle the item's entry holds (FFortItemEntry.GameplayAbilitySpecHandle), and the ability reads the definition
// back as the spec's source object (GetCurrentSourceItemDefinition). The server code that grants gadget abilities that
// way is compiled out; LinkGadget ties the ability granted through the effect to the items instead.
constexpr int AbilitySystemSpecs = 0x220;  // ActivatableAbilities.Items: FGameplayAbilitySpec, 0x50 each
constexpr int SpecSize = 0x50, SpecHandle = 0xC, SpecAbility = 0x10, SpecSource = 0x1C;
constexpr int EntryAbilityHandle = 0x78, ObjectClass = 0xC;
constexpr int HealthSetHealth = 0x20, HealthSetMaxHealth = 0x24, HealthSetCurrentShield = 0x28, HealthSetShield = 0x2C;
constexpr int AttrVitality = 0x90, AttrOffense = 0x94, AttrProwess = 0x98, AttrDefense = 0x9C;  // UFortPlayerAttrSet
constexpr int MovementWalk = 0x20, MovementRun = 0x24, MovementSprint = 0x28, MovementBackward = 0x2C;
constexpr int AttrStamina = 0x24, AttrRegenRate = 0x28, AttrRegenDelay = 0x2C, AttrMaxStamina = 0x30;
constexpr int AbilitySystemAbilityCount = 0x1A0 + 0x80 + 4;  // ActivatableAbilities.Items.Num
constexpr int EffectGrantedAbilities = 0x35C;                // UGameplayEffect: FGameplayAbilitySpecDef, class at +0
constexpr int ClassDefaultObject = 0xA8;
constexpr uint32_t kEquipWeaponDefinition = 0x0080A8D0;  // AFortPawn: (UFortWeaponItemDefinition*, FGuid), thiscall, ret 14h
constexpr int WeaponDefaultMetadata = 0x634, BuildingDefinitionMetadata = 0x6B8;
constexpr int DecoToolItemDefinition = 0x5F8;  // AFortDecoTool.ItemDefinition
// ABuildingSMActor, for `editcheck`: bIsPlayerBuildable (bit 3), EditModePatternData, EditModeSupport, CurBuildingAnimType,
// EditingPlayer, AttachmentPlacementBlockingActor, and a flag word whose bit 6 also blocks editing.
constexpr int BuildingFlags = 0x348, BuildingPlayerBuildable = 0x8, BuildingEditPattern = 0x6C0, BuildingEditSupport = 0x6EC;
constexpr int BuildingAnimType = 0x6FA, BuildingEditingPlayer = 0x7A8, BuildingPlacementBlocker = 0x808, BuildingBits = 0x89C;
constexpr int VtCanBeEdited = 0x47C;
constexpr uint32_t kGameData = 0x006F1640;  // UFortGameData* (), cdecl
constexpr int GameDataEditTool = 0x994;     // TSoftObjectPtr<UFortEditToolItemDefinition>, its path at +0xC
constexpr float kEditCheckRange = 1000.0f;
// OnAboutToEnterBackpack fires on the pickup's effect (B_Pickups_C, an AFortPickupEffect), not on the AFortPickup.
constexpr int EffectItemDefinition = 0x248, ActorOwner = 0x5C;
constexpr int PickupEntry = 0x250;
constexpr int GadgetDecoItem = 0x5C0;  // UFortGadgetItemDefinition.DecoItemDefinition  // AFortPickup.PrimaryPickupItemEntry
constexpr int PawnStasisMode = 0x870;  // AFortPlayerPawn: 0 None, 1 NoMovement, 2 NoMovementOrTurning
// Teams: AFortGameMode vtable getters (rebased already when read from the vtable).
constexpr int VtGetTeamInfo = 0x464, VtSetPlayerTeam = 0x474, VtCreateTeam = 0x478;  // (team) / (team, pc) / (team)
constexpr int VtTeamInfoAddToTeam = 0x2CC;     // AFortTeamInfo (pc), ret 4
constexpr int PlayerStatePlayerTeam = 0x3D4;   // AFortTeamInfo*
constexpr int PlayerStatePlayerId = 0x260, PlayerStateWorldPlayerId = 0x2FC;  // APlayerState.PlayerID, AFortPlayerState's
// The hero look lives on the player state; the pawn builds its body from CharacterParts. On the authority nothing picks
// an outfit (only the frontend's hero exhibit does), so the zone pawn stays invisible.
constexpr int PlayerStateHeroType = 0x30C, PlayerStateGender = 0x38C;  // gender byte, then body type
constexpr int PlayerStateParts = 0x390;  // CharacterParts[6]: Head, Body, Hat, Backpack, Charm, Face
constexpr int PlayerStateBodyPart = 0x394, PlayerStateCharmPart = 0x3A0;
constexpr int PlayerStatePartSwatches = 0x3BC;   // one per part
constexpr int PlayerStateCustomization = 0x3B0;  // UCustomPlayerComponent*
constexpr int PawnPlayerState = 0x254;
constexpr uint32_t kShowHero = 0x0088BA70;         // AFortPlayerState (pawn, heroType): references, outfit, body; ret 8
constexpr uint32_t kSetReferences = 0x006C1A20;    // UCustomPlayerComponent (gender*, bodyType*, parts*, swatches*, swatches*), ret 14h
constexpr uint32_t kPickBestOutfit = 0x006C6A70;   // UCustomPlayerComponent (heroType) -> bool, ret 4
constexpr uint32_t kRefreshBody = 0x00881B10;      // AFortPlayerPawn: master mesh, parts, swatches, reinit event
constexpr wchar_t kDefaultHero[] = L"/Game/Heroes/Class_Commando.Class_Commando";  // UFortGameData.DefaultHero
constexpr wchar_t kCommandoBody[] =
    L"/Game/Characters/CharacterParts/Male/Medium/Bodies/MPR_M_Med_Soldier_Skinned.MPR_M_Med_Soldier_Skinned";
constexpr wchar_t kCommandoCharm[] = L"/Game/Characters/CharacterParts/Charms/M_Med_Soldier_04_Holster.M_Med_Soldier_04_Holster";
// PlayerPawn_Generic_C's weapon-effect overlays (adrenaline and shield, per part). Its 'Setup FX Mesh Duplicates' slaves
// them to the body part, itself a slave of Character.Mesh, and slaves have no bones: GetBoneMatrix warns every frame.
constexpr int kEffectMeshes[] = { 0xCE8, 0xCEC, 0xCF0, 0xCFC, 0xD00, 0xD04 };
constexpr int SkinnedMeshSkeletalMesh = 0x4B4, SkinnedMeshMasterPose = 0x4B8;  // USkeletalMesh*, TWeakObjectPtr
constexpr uint32_t kWeakGet = 0x00DA4200;  // FWeakObjectPtr::Get(bool bEvenIfPendingKill), thiscall
constexpr int WorldOwningGameInstance = 0xB0, GameInstanceUiManager = 0x4C, UiManagerCurrentState = 0x320;

struct KitItem {
    const wchar_t* path;
    int count;
    int quickbar;  // 0 primary, 1 secondary (building), -1 inventory only
    int slot;
    bool material;  // left out when the profile's materials came from the backend
    bool starter;   // left out when the player brings a backpack from the last zone
};
const KitItem kKit[] = {
    { L"/Game/Weapons/WeaponItemData/Melee/Melee_Impact_Pickaxe_T01.Melee_Impact_Pickaxe_T01", 1, 0, 0 },
    { L"/Game/Weapons/WeaponItemData/Assault/Assault_Auto_T02.Assault_Auto_T02", 1, 0, 1, false, true },
    { L"/Game/Items/Weapons/BuildingTools/BuildingItemData_Wall.BuildingItemData_Wall", 1, 1, 0 },
    { L"/Game/Items/Weapons/BuildingTools/BuildingItemData_Floor.BuildingItemData_Floor", 1, 1, 1 },
    { L"/Game/Items/Weapons/BuildingTools/BuildingItemData_Stair_W.BuildingItemData_Stair_W", 1, 1, 2 },
    { L"/Game/Items/Weapons/BuildingTools/BuildingItemData_RoofS.BuildingItemData_RoofS", 1, 1, 3 },
    { L"/Game/Items/Weapons/BuildingTools/EditTool.EditTool", 1, -1, 0 },
    { L"/Game/Weapons/AmmoItemData/AmmoDataBulletsLight.AmmoDataBulletsLight", 100, -1, 0, true },
    { L"/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium", 100, -1, 0, true },
    { L"/Game/Weapons/AmmoItemData/AmmoDataBulletsHeavy.AmmoDataBulletsHeavy", 50, -1, 0, true },
    { L"/Game/Weapons/AmmoItemData/AmmoDataShells.AmmoDataShells", 30, -1, 0, true },
    { L"/Game/Weapons/AmmoItemData/AmmoDataEnergyCell.AmmoDataEnergyCell", 100, -1, 0, true },
    { L"/Game/Loot/ResourcePickups/WoodItemData.WoodItemData", 100, -1, 0, true },
    { L"/Game/Loot/ResourcePickups/StoneItemData.StoneItemData", 100, -1, 0, true },
    { L"/Game/Loot/ResourcePickups/MetalItemData.MetalItemData", 100, -1, 0, true },
};
// Cheats: infinite ammo uses none up, but a reload still stops when the inventory holds none of the weapon's ammo: a
// shotgun's shell-by-shell reload loaded the one shell the cheat gave and stopped (crafted or brought, it held 1). Every
// kind the weapons use is topped up to kAmmoTopUp.
const wchar_t* const kAmmo[] = {
    L"/Game/Weapons/AmmoItemData/AmmoDataBulletsLight.AmmoDataBulletsLight",
    L"/Game/Weapons/AmmoItemData/AmmoDataBulletsMedium.AmmoDataBulletsMedium",
    L"/Game/Weapons/AmmoItemData/AmmoDataBulletsHeavy.AmmoDataBulletsHeavy",
    L"/Game/Weapons/AmmoItemData/AmmoDataShells.AmmoDataShells",
    L"/Game/Weapons/AmmoItemData/AmmoDataEnergyCell.AmmoDataEnergyCell",
};
constexpr int kAmmoTopUp = 500;

// Per controller: every player in the zone is set up (co-op: the host's and the joined players').
std::map<uintptr_t,std::array<uint8_t,16>> g_originalHarvest;
std::set<uintptr_t> g_setUp;            // the controllers whose kit went in (not again for a respawned pawn)
constexpr int kPrimarySlots = 4;  // the harvest tool, then three weapons; more go to the backpack

void Call(uintptr_t object, const char* path, void* params = nullptr) {
    uintptr_t function = engine::FindFunction(path);
    if (object && function) engine::ProcessEvent(object, function, params);
    else LOG("player: can't call %s on %s", path, engine::Describe(object).c_str());
}

// This copy's own player (its UPlayer is a ULocalPlayer); a co-op player who joined has their connection there.
bool IsLocal(uintptr_t pc) {
    return pc && engine::IsA(At<uint32_t>(pc, PcPlayer), "LocalPlayer");
}

// While a RefreshOnce exists (a craft: each material taken, then the result added), the HUD isn't refreshed after each
// change but once at the end. Refreshing rebuilds the open inventory screen, and a craft did it once per material and
// again for the result, all in one frame: the game stopped for half a second when a craft finished.
int g_refreshHeld = 0;
uintptr_t g_refreshPending = 0;

void Refresh(uintptr_t pc) {
    if (g_refreshHeld) {
        g_refreshPending = pc;
        return;
    }
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory), quickBars = At<uint32_t>(pc, PcQuickBars);
    if (!inventory || !quickBars) return;
    if (!IsLocal(pc)) return;  // the HUD updates below are the local player's; a joined player's inventory replicates
    Call(inventory, "/Script/FortniteGame.FortInventory.HandleInventoryLocalUpdate");
    Call(pc, "/Script/FortniteGame.FortPlayerController.HandleWorldInventoryLocalUpdate");
    Call(pc, "/Script/FortniteGame.FortPlayerController.OnRep_QuickBar");
    Call(quickBars, "/Script/FortniteGame.FortQuickBars.OnRep_PrimaryQuickBar");
    Call(quickBars, "/Script/FortniteGame.FortQuickBars.OnRep_SecondaryQuickBar");
}

void QueueChange(uintptr_t inventory, uintptr_t item, bool removed) {
    // A freshly split item can be queued by both AddItem and SyncEntry in one frame.
    // Coalesce duplicate notifications and never send a pending change after its removal.
    auto& changed=At<engine::TArray>(inventory,InventoryPendingChanged);
    auto& deleted=At<engine::TArray>(inventory,InventoryPendingRemoved);
    if(removed) for(int i=0;changed.data && i<changed.num;) {
        if(At<uint32_t>(changed.data,i*4)!=item) {++i;continue;}
        memmove(reinterpret_cast<void*>(changed.data+i*4),reinterpret_cast<void*>(changed.data+(i+1)*4),static_cast<size_t>(changed.num-i-1)*4);--changed.num;
    }
    auto& pending=removed?deleted:changed;
    for(int i=0;pending.data&&i<pending.num;++i) if(At<uint32_t>(pending.data,i*4)==item) return;
    if(!removed) for(int i=0;deleted.data&&i<deleted.num;++i) if(At<uint32_t>(deleted.data,i*4)==item) return;
    engine::Append(pending,&item,4);
}

void MarkArrayDirty(uintptr_t inventory) {
    int32_t& key = At<int32_t>(inventory, ListArrayKey);
    if (++key == -1) ++key;
}

void MarkEntryDirty(uintptr_t inventory, uintptr_t entry) {
    int32_t& id = At<int32_t>(entry, EntryReplicationId);
    if (id == -1) {
        int32_t& counter = At<int32_t>(inventory, ListIdCounter);
        if (++counter == -1) ++counter;
        id = counter;
    }
    At<int32_t>(entry, EntryReplicationKey)++;
    MarkArrayDirty(inventory);
}

bool SameGuid(uintptr_t entry, const void* guid) {
    return memcmp(reinterpret_cast<const void*>(entry + EntryGuid), guid, 16) == 0;
}

// Only write the field after the running OT6.5 reflection data confirms its type and location.
int DurabilityOffset() {
    static int checked=[](){
        uintptr_t entry=engine::FindObject("/Script/FortniteGame.FortItemEntry","ScriptStruct");
        uintptr_t property=entry?engine::FindPropertyOn(entry,"Durability"):0;
        if (!property||!engine::IsA(property,"FloatProperty")) {LOG("inventory: durability property not found; wear disabled");return -1;}
        int offset=At<int32_t>(property,0x3C);
        if(offset!=0x14){LOG("inventory: unexpected durability offset %d; wear disabled",offset);return -1;}
        return offset;
    }();
    return checked;
}
float OriginalDurability(uintptr_t definition) {
    if (!engine::IsA(definition,"FortWeaponRangedItemDefinition") && !engine::IsA(definition,"FortWeaponMeleeItemDefinition")) return -1;
    const std::string name=engine::Name(definition);
    for (const auto& row:kOriginalDurability) if(name==row.name) return row.max;
    return -1;
}
reflected::BoolField StorageField() {
    static reflected::BoolField field;
    if(!field) field=reflected::Boolean(engine::FindObject("/Script/FortniteGame.FortItemEntry","ScriptStruct"),"bInStorageVault",EntrySize);
    return field;
}
bool Stored(uintptr_t item) {return item && reflected::Get(StorageField(),item+ItemEntry);}
bool CanStore(uintptr_t definition) {
    if(!engine::IsA(definition,"FortWorldItemDefinition") || engine::IsA(definition,"FortGadgetItemDefinition") ||
       engine::IsA(definition,"FortBuildingItemDefinition") || engine::IsA(definition,"FortEditToolItemDefinition") ||
       engine::IsA(definition,"FortOutpostItemDefinition") || engine::IsA(definition,"FortNeverPersistItemDefinition")) return false;
    auto name=engine::Name(definition);
    if(name.find("Pickaxe")!=std::string::npos || name=="BluGloWorldItemData" || name=="OutpostUpgrade_StormShieldAmplifier") return false;
    return reflected::Get(reflected::Boolean(At<uint32_t>(definition,0xC),"bCanBeDepositedInStorageVault",0x1000),definition);
}
// The replicated copy of an item's entry follows the item's count.
void SyncEntry(uintptr_t inventory, uintptr_t item) {
    engine::TArray& entries = At<engine::TArray>(inventory, InventoryEntries);
    for (int32_t i = 0; entries.data && i < entries.num; i++) {
        uintptr_t entry = entries.data + static_cast<uintptr_t>(i) * EntrySize;
        if (SameGuid(entry, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid))) {
            At<int32_t>(entry, EntryCount) = At<int32_t>(item, ItemEntry + EntryCount);
            if (int durability = DurabilityOffset(); durability >= 0)
                At<float>(entry,durability)=At<float>(item,ItemEntry+durability);
            auto field=StorageField();
            if(field) reflected::Set(field,entry,Stored(item));
            At<int32_t>(entry,EntryLevel)=At<int32_t>(item,ItemEntry+EntryLevel);
            At<int32_t>(entry,EntryLoadedAmmo)=At<int32_t>(item,ItemEntry+EntryLoadedAmmo);
            MarkEntryDirty(inventory, entry);
        }
    }
    QueueChange(inventory, item, false);
}

// UFortWorldItem native count update 7857D0: authority check, marks the instance dirty,
// calls FFortItemEntry::SetCount and the item's old-count notification. Raw writes alone
// bypass these notifications, leaving stale HUD and inventory views.
void SetLiveCount(uintptr_t inv,uintptr_t item,int count) {
    if(!engine::IsA(item,"FortWorldItem")) {At<int32_t>(item,ItemEntry+EntryCount)=count;SyncEntry(inv,item);return;}
    if(!reinterpret_cast<bool(__thiscall*)(uintptr_t,int)>(engine::Va(0x7857D0))(item,count)) {
        reinterpret_cast<void(__thiscall*)(uintptr_t,int)>(engine::Va(0x75EAE0))(item+ItemEntry,count);
        At<uint8_t>(item,0x45)=1;
    }
    SyncEntry(inv,item);
}
void RemoveAt(engine::TArray& array, int32_t index, int size) {
    uint8_t* data = reinterpret_cast<uint8_t*>(array.data);
    memmove(data + index * size, data + (index + 1) * size, static_cast<size_t>(array.num - index - 1) * size);
    array.num--;
}

// An item whose count reached zero leaves the inventory: its quickbar slot, its instance, its replicated entry (the
// copies made here own no heap memory), and the screen is told.
void RemoveInstance(uintptr_t pc, uintptr_t inventory, int32_t index) {
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    uintptr_t item = At<uint32_t>(instances.data, index * 4);
    if (uintptr_t quickBars = At<uint32_t>(pc, PcQuickBars)) {
        struct {
            uint8_t guid[16];
            bool findReplacement, force;
            uint8_t pad[2];
        } p{};
        memcpy(p.guid, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid), 16);
        p.force = true;
        Call(quickBars, "/Script/FortniteGame.FortQuickBars.ServerRemoveItemInternal", &p);
    }
    engine::TArray& entries = At<engine::TArray>(inventory, InventoryEntries);
    for (int32_t i = 0; entries.data && i < entries.num; i++) {
        if (SameGuid(entries.data + static_cast<uintptr_t>(i) * EntrySize, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid))) {
            RemoveAt(entries, i, EntrySize);
            MarkArrayDirty(inventory);
            break;
        }
    }
    RemoveAt(instances, index, 4);
    QueueChange(inventory, item, true);
}

int PropertyOffset(const char* cls, const char* name);  // below

// Adds `count` of `definition`: onto an existing stack when it has no quickbar slot and stacks at all
// (FortItemDefinition.MaxStackSize above 1: ammo, materials, BluGlo; not weapons), else as a new item.
uintptr_t AddItem(uintptr_t pc, uintptr_t definition, int count, int quickbar, int slot, bool separate=false, bool stored=false, int level=-1, int loadedAmmo=-1) {
    static int maxStackSize = PropertyOffset("/Script/FortniteGame.FortItemDefinition", "MaxStackSize");
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory), quickBars = At<uint32_t>(pc, PcQuickBars);
    if (!inventory || !engine::IsA(definition, "FortItemDefinition")) {
        LOG("player: not an item definition: %s", engine::Describe(definition).c_str());
        return 0;
    }
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    bool stacks = !engine::IsA(definition, "FortWeaponItemDefinition") && (maxStackSize < 0 || At<int32_t>(definition, maxStackSize) > 1);
    if (quickbar < 0 && stacks && !separate) {
        for (int32_t i = 0; instances.data && i < instances.num; i++) {
            uintptr_t item = At<uint32_t>(instances.data, i * 4);
            if (item && !Stored(item) && At<uint32_t>(item, ItemEntry + EntryDefinition) == definition && (level<0 || At<int32_t>(item,ItemEntry+EntryLevel)==level)) {
                SetLiveCount(inventory,item,At<int32_t>(item,ItemEntry+EntryCount)+count);
                return item;
            }
        }
    }
    uintptr_t item = 0;
    Call(definition, "/Script/FortniteGame.FortItemDefinition.CreateTemporaryItemInstanceBP", &item);
    if (!item) return 0;
    if(separate) {
        const uint8_t zeroGuid[16]={};
        const auto guid=reinterpret_cast<const void*>(item+ItemEntry+EntryGuid);
        if(!memcmp(guid,zeroGuid,16)) {LOG("storage: temporary item has zero GUID; refused");return 0;}
        for(int i=0;instances.data && i<instances.num;++i) {
            auto existing=At<uint32_t>(instances.data,i*4);
            if(existing && SameGuid(existing+ItemEntry,guid)) {LOG("storage: temporary item GUID collision; refused");return 0;}
        }
    }
    At<int32_t>(item, ItemEntry + EntryCount) = count;
    if(level>=0 && level<=1000) At<int32_t>(item,ItemEntry+EntryLevel)=level;
    if(loadedAmmo>=0 && loadedAmmo<=1000000) At<int32_t>(item,ItemEntry+EntryLoadedAmmo)=loadedAmmo;
    if(stored && !reflected::Set(StorageField(),item+ItemEntry,true)) return 0;
    if (int offset=DurabilityOffset(); offset>=0) {
        float& wear=At<float>(item,ItemEntry+offset);
        const float maximum=OriginalDurability(definition);
        if(maximum>0&&maximum<99999)wear=maximum; // new instance only; persisted wear is restored separately
    }
    At<uint32_t>(item, ItemOwnerInventory) = static_cast<uint32_t>(inventory);
    uint8_t copy[EntrySize];
    memcpy(copy, reinterpret_cast<const void*>(item + ItemEntry), EntrySize);
    for (int member : kEntryHeapMembers) memset(copy + member, 0, 12);
    // The item must be in the inventory before the quickbar is told: ServerAddItemInternal looks it up there.
    if(!engine::Append(instances, &item, 4)) return 0;
    engine::TArray& entries = At<engine::TArray>(inventory, InventoryEntries);
    if(!engine::Append(entries, copy, EntrySize)){RemoveAt(instances,instances.num-1,4);return 0;}
    MarkEntryDirty(inventory, entries.data + static_cast<uintptr_t>(entries.num - 1) * EntrySize);
    QueueChange(inventory, item, false);
    if (quickbar >= 0 && quickBars) {
        struct {
            uint8_t guid[16];
            uint8_t quickbar, pad[3];
            int32_t slot;
        } p{};
        memcpy(p.guid, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid), 16);
        p.quickbar = static_cast<uint8_t>(quickbar);
        p.slot = slot;
        Call(quickBars, "/Script/FortniteGame.FortQuickBars.ServerAddItemInternal", &p);
    }
    return item;
}

uintptr_t Equip(uintptr_t pawn, uintptr_t definition, const void* guid) {
    uint32_t g[4];
    memcpy(g, guid, 16);
    auto equip = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uintptr_t, uint32_t, uint32_t, uint32_t, uint32_t)>(
        engine::Va(kEquipWeaponDefinition));
    uintptr_t weapon = equip(pawn, definition, g[0], g[1], g[2], g[3]);
    if (weapon && engine::IsA(weapon, "FortWeap_BuildingTool")) {
        At<uint32_t>(weapon, WeaponDefaultMetadata) = At<uint32_t>(definition, BuildingDefinitionMetadata);
        Call(weapon, "/Script/FortniteGame.FortWeap_BuildingTool.OnRep_DefaultMetadata");
    }
    // The trap tool places what its ItemDefinition says, which the server set: without it the placement helper has no
    // attachment type ("Cannot find spot to place on!") and ServerSpawnDeco returns at once. The OnRep hands it over.
    if (weapon && engine::IsA(weapon, "FortDecoTool") && engine::IsA(definition, "FortDecoItemDefinition")) {
        At<uint32_t>(weapon, DecoToolItemDefinition) = static_cast<uint32_t>(definition);
        Call(weapon, "/Script/FortniteGame.FortDecoTool.OnRep_ItemDefinition");
    }
    return weapon;
}

uintptr_t Inventory(uintptr_t pc) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!inventory) {
        inventory = engine::SpawnActor(engine::FindClass("/Script/FortniteGame.FortInventory"), pc);
        At<uint32_t>(pc, PcWorldInventory) = static_cast<uint32_t>(inventory);
        LOG("player: spawned the world inventory %s", engine::Describe(inventory).c_str());
    }
    if (inventory) {
        uintptr_t owner = pc;
        Call(inventory, "/Script/Engine.Actor.SetOwner", &owner);
    }
    return inventory;
}

uintptr_t QuickBars(uintptr_t pc) {
    uintptr_t quickBars = At<uint32_t>(pc, PcQuickBars);
    if (!quickBars) {
        // Owned by the controller: ServerAddItemInternal checks that its owner is a FortPlayerController.
        quickBars = engine::SpawnActor(engine::FindClass("/Script/FortniteGame.FortQuickBars"), pc);
        At<uint32_t>(pc, PcQuickBars) = static_cast<uint32_t>(quickBars);
        LOG("player: spawned the quickbars %s", engine::Describe(quickBars).c_str());
    }
    return quickBars;
}

void SetIfUnset(uintptr_t object, int offset, float value) {
    if (At<float>(object, offset) <= 0.0f) At<float>(object, offset) = value;
}

// An attribute's base value, through the pawn's ability system (see kApplyModToAttribute).
bool SetBase(uintptr_t pawn, const char* setClass, const char* attribute, float value) {
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem);
    uintptr_t property = engine::FindPropertyOn(engine::FindClass(setClass), attribute);
    if (!abilitySystem || !property) {
        LOG("player: can't set the base of %s.%s", setClass, attribute);
        return false;
    }
    uintptr_t gameplayAttribute = property;
    reinterpret_cast<void(__thiscall*)(uintptr_t, const uintptr_t*, uint32_t, float, const void*)>(engine::Va(kApplyModToAttribute))(
        abilitySystem + AbilitySystemActiveEffects, &gameplayAttribute, kModOverride, value, nullptr);
    return true;
}

// Health, speeds and stamina come from the server's pawn setup; without it they can be zero (Alpharium's values).
void Stats(uintptr_t pc, uintptr_t pawn) {
    uintptr_t health = At<uint32_t>(pawn, PawnHealthSet), movement = At<uint32_t>(pawn, PawnMovementSet);
    if (health) {
        LOG("player: health %.0f / %.0f", At<float>(health, HealthSetHealth), At<float>(health, HealthSetMaxHealth));
        if (At<float>(health, HealthSetMaxHealth) <= 0.0f || At<float>(health, HealthSetHealth) <= 0.0f) {
            SetIfUnset(health, HealthSetMaxHealth, 100.0f);
            float full = At<float>(health, HealthSetMaxHealth);
            Call(pawn, "/Script/FortniteGame.FortPawn.SetHealth", &full);
        }
    }
    if (movement) {
        LOG("player: speeds walk %.0f, run %.0f, sprint %.0f", At<float>(movement, MovementWalk), At<float>(movement, MovementRun),
            At<float>(movement, MovementSprint));
        if (At<float>(movement, MovementWalk) <= 0.0f || At<float>(movement, MovementRun) <= 0.0f ||
            At<float>(movement, MovementSprint) <= 0.0f) {
            const char* set = "/Script/FortniteGame.FortMovementSet";
            SetBase(pawn, set, "WalkSpeed", 200.0f);
            SetBase(pawn, set, "RunSpeed", 410.0f);
            SetBase(pawn, set, "SprintSpeed", 550.0f);
            SetBase(pawn, set, "BackwardSpeedMultiplier", 0.65f);
            Call(movement, "/Script/FortniteGame.FortMovementSet.OnRep_SpeedMultiplier");
            LOG("player: speed bases set; now walk %.0f, run %.0f, sprint %.0f", At<float>(movement, MovementWalk),
                At<float>(movement, MovementRun), At<float>(movement, MovementSprint));
        }
    }
    uintptr_t stamina = engine::FindSubobject(pawn, "FortPlayerAttrSet");
    if (!stamina) stamina = engine::FindSubobject(At<uint32_t>(pc, PcPlayerState), "FortPlayerAttrSet");
    if (stamina) {
        LOG("player: stamina %.0f / %.0f", At<float>(stamina, AttrStamina), At<float>(stamina, AttrMaxStamina));
        if (At<float>(stamina, AttrMaxStamina) < 50.0f) {  // 0, or a perk's +5 on a base of 0
            const char* set = "/Script/FortniteGame.FortPlayerAttrSet";
            SetBase(pawn, set, "MaxStamina", 100.0f);
            SetBase(pawn, set, "Stamina", 100.0f);
            SetBase(pawn, set, "StaminaRegenRate", 0.65f);
            SetBase(pawn, set, "StaminaRegenDelay", 0.5f);
            LOG("player: stamina bases set; now %.0f / %.0f", At<float>(stamina, AttrStamina), At<float>(stamina, AttrMaxStamina));
            Call(stamina, "/Script/FortniteGame.FortPlayerAttrSet.OnRep_Stamina");
            Call(stamina, "/Script/FortniteGame.FortPlayerAttrSet.OnRep_MaxStamina");
            Call(stamina, "/Script/FortniteGame.FortPlayerAttrSet.OnRep_StaminaRegenDelay");
            Call(stamina, "/Script/FortniteGame.FortPlayerAttrSet.OnRep_StaminaRegenRate");
        }
    }
}

// Abilities are granted by an effect that grants an ability: Alpharium's way, borrowing GE_GrantReflectMeleeDmg's
// GrantedAbilities[0] for each ability in turn. Returns how many were granted.
int GrantAbilityClasses(uintptr_t pawn, const uintptr_t* abilities, size_t count) {
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem);
    if (!abilitySystem) return 0;
    uintptr_t effect = engine::Load(
        L"/Game/Abilities/Player/Constructor/Traits/CreativeEngineering/GE_GrantReflectMeleeDmg.GE_GrantReflectMeleeDmg_C");
    uintptr_t defaults = effect ? At<uint32_t>(effect, ClassDefaultObject) : 0;
    if (!defaults || At<int32_t>(defaults, EffectGrantedAbilities + 4) < 1) {
        LOG("player: no ability-granting effect (%s)", engine::Describe(effect).c_str());
        return 0;
    }
    uintptr_t granted = At<uint32_t>(defaults, EffectGrantedAbilities);
    uint32_t original = At<uint32_t>(granted, 0);
    int done = 0;
    for (size_t i = 0; i < count; i++) {
        if (!abilities[i]) continue;
        At<uint32_t>(granted, 0) = static_cast<uint32_t>(abilities[i]);
        struct {
            uintptr_t effectClass;
            float level;
            uint8_t context[0xC];
            int32_t handle;
        } p{ effect, 1.0f };
        Call(abilitySystem, "/Script/GameplayAbilities.AbilitySystemComponent.BP_ApplyGameplayEffectToSelf", &p);
        done++;
    }
    At<uint32_t>(granted, 0) = original;
    return done;
}

// Jump, sprint, interact and consumables. Only for a pawn that has none yet, unless forced.
void Abilities(uintptr_t pawn, bool force) {
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem);
    if (!abilitySystem) return;
    int32_t have = At<int32_t>(abilitySystem, AbilitySystemAbilityCount);
    if (have > 0 && !force) {
        LOG("player: the pawn has %d abilities already", have);
        return;
    }
    uintptr_t abilities[] = {
        engine::FindClass("/Script/FortniteGame.FortGameplayAbility_Jump"),
        engine::FindClass("/Script/FortniteGame.FortGameplayAbility_Sprint"),
        engine::Load(L"/Game/Abilities/Player/Generic/Traits/DefaultPlayer/GA_DefaultPlayer_InteractSearch.GA_DefaultPlayer_InteractSearch_C"),
        engine::Load(L"/Game/Abilities/Player/Generic/Traits/DefaultPlayer/GA_DefaultPlayer_InteractUse.GA_DefaultPlayer_InteractUse_C"),
        engine::Load(L"/Game/Abilities/Player/Generic/Traits/DefaultPlayer/GA_DefaultPlayer_Consumable.GA_DefaultPlayer_Consumable_C"),
    };
    int count = GrantAbilityClasses(pawn, abilities, sizeof(abilities) / sizeof(abilities[0]));
    LOG("player: granted %d abilities (the pawn had %d)", count, have);
}

void EquipFirstWeapon(uintptr_t pc, uintptr_t pawn) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        uintptr_t definition = item ? At<uint32_t>(item, ItemEntry + EntryDefinition) : 0;
        if (definition && engine::Name(definition).find("Pickaxe") != std::string::npos) {
            LOG("player: equipped %s", engine::Describe(Equip(pawn, definition, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid))).c_str());
            return;
        }
    }
}

// The offset of a UPROPERTY (UProperty::Offset_Internal, +0x3C), looked up once by name.
int PropertyOffset(const char* cls, const char* name) {
    uintptr_t property = engine::FindPropertyOn(engine::FindClass(cls), name);
    return property ? At<int32_t>(property, 0x3C) : -1;
}
}  // namespace

// After a drop: if the pawn still holds the dropped item's weapon (that item, by the GUID the weapon was equipped
// with, now gone; without the GUID, a weapon of that kind with none left), it switches to the pickaxe, as the server's
// drop did (else the dropped weapon stays in the hands while its slot is empty).
static bool RecoverHarvest(uintptr_t pc,const void* removedGuid,bool force);
void AfterDrop(uintptr_t pc, uintptr_t definition, const void* guid) {
    if(RecoverHarvest(pc,guid,false))return;
    static int currentWeapon = PropertyOffset("/Script/FortniteGame.FortPawn", "CurrentWeapon");
    static int weaponData = PropertyOffset("/Script/FortniteGame.FortWeapon", "WeaponData");
    static int weaponGuid = PropertyOffset("/Script/FortniteGame.FortWeapon", "ItemEntryGuid");
    uintptr_t pawn = engine::PawnOf(pc), inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!pawn || !inventory || currentWeapon < 0 || weaponData < 0) return;
    uintptr_t weapon = At<uint32_t>(pawn, currentWeapon);
    if (!weapon || At<uint32_t>(weapon, weaponData) != definition) return;
    bool gone;
    if (weaponGuid >= 0) {
        if (memcmp(reinterpret_cast<const void*>(weapon + weaponGuid), guid, 16) != 0) return;  // another of that kind
        gone = true;
        engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
        for (int32_t i = 0; instances.data && i < instances.num && gone; i++) {
            uintptr_t item = At<uint32_t>(instances.data, i * 4);
            if (item && !Stored(item) && SameGuid(item + ItemEntry, guid)) gone = false;  // only some of it was dropped
        }
    } else {
        gone = CountItems(pc, definition) == 0;
    }
    if (gone) EquipFirstWeapon(pc, pawn);
}

// `items`: this copy's own player's inventory as this copy sees it (a joined player's is the host's, replicated), the
// held weapon's clip and the cheat flags.
void ListItems() {
    static int currentWeapon = PropertyOffset("/Script/FortniteGame.FortPawn", "CurrentWeapon");
    static int ammoCount = PropertyOffset("/Script/FortniteGame.FortWeapon", "AmmoCount");
    uintptr_t pc = engine::LocalPlayerController(), pawn = engine::PawnOf(pc);
    if (!pc || !At<uint32_t>(pc, PcWorldInventory)) {
        LOG("player: no inventory here");
        return;
    }
    std::vector<HeldItem> held = Items(pc);
    for (const HeldItem& item : held) LOG("  %s x%d%s", engine::Name(item.definition).c_str(), item.count,
                                          item.slot >= 0 ? (", slot " + std::to_string(item.slot + 1)).c_str() : "");
    uintptr_t weapon = pawn && currentWeapon >= 0 ? At<uint32_t>(pawn, currentWeapon) : 0;
    LOG("player: %zu item(s); holding %s%s; infinite ammo %d, free building %d", held.size(), engine::Name(weapon).c_str(),
        weapon && ammoCount >= 0 ? (" (clip " + std::to_string(At<int32_t>(weapon, ammoCount)) + ")").c_str() : "",
        At<uint8_t>(pc, PcInfiniteAmmoBits) & 1, (At<uint8_t>(pc, PcBuildFreeBits) >> 1) & 1);
}

// A joined player's own copy: the cheats the host gives every player (infinite ammo, free building, infinite stamina)
// are flags on the host's copy of their controller, but the client predicts its own shots, builds and sprint: its clip
// ran dry and the gun stopped (the ammo shown went to 0). The same flags on this copy's own controller, every tick
// while joined (a respawn or a new zone brings a new one).
void ClientCheats(uintptr_t pc) {
    if (!game::g_on.cheats || !engine::IsLive(pc) || !engine::IsA(pc, "FortPlayerController")) return;
    bool was = At<uint8_t>(pc, PcInfiniteAmmoBits) & 1;
    At<uint8_t>(pc, PcBuildFreeBits) |= 2;
    At<uint8_t>(pc, PcInfiniteAmmoBits) |= 1;
    if (uintptr_t cheats = At<uint32_t>(pc, PcCheatManager)) At<uint32_t>(cheats, CheatManagerFlags) |= CheatInfiniteStamina;
    if (!was) LOG("player: infinite ammo, free building and infinite stamina on this joined player's own controller too");
}

static uint64_t g_noticeWorldGeneration56=0;
void Reset() {
    ++g_noticeWorldGeneration56;
    g_originalHarvest.clear();
    g_setUp.clear();
}

// A joined player left: a controller made later at the same address (its memory reused) gets its own kit.
void Forget(uintptr_t pc) {
    g_originalHarvest.erase(pc);
    g_setUp.erase(pc);
}

bool Setup(uintptr_t pc, uintptr_t pawn) {
    if (!pc || !pawn || !engine::IsA(pc, "FortPlayerController")) {
        LOG("player: no player to set up (%s, %s)", engine::Describe(pc).c_str(), engine::Describe(pawn).c_str());
        return false;
    }
    LOG("player: setting up %s with %s", engine::Describe(pc).c_str(), engine::Describe(pawn).c_str());
    uintptr_t state = At<uint32_t>(pc, PcPlayerState);
    if (state && IsLocal(pc) && engine::IsA(pc, "FortPlayerControllerOutpost") && !(At<uint8_t>(state, PlayerStateOwnerBits) & 1)) {
        At<uint8_t>(state, PlayerStateOwnerBits) |= 1;
        At<uint8_t>(state, PlayerStateCanEditOutpost) = 1;
        LOG("player: %s owns this outpost", engine::Name(pc).c_str());
    }
    uintptr_t inventory = Inventory(pc), quickBars = QuickBars(pc);
    if (!inventory || !quickBars) {
        LOG("player: no inventory or quickbars; stopping");
        return false;
    }
    LOG("player: retaining original backpack override %d (no forced 999)",At<int32_t>(pc,PcBackpackSize));
    // How long each part takes, for the one line logged at the end (the setup is one tick of the game thread).
    LARGE_INTEGER frequency, mark;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&mark);
    std::string parts;
    auto part = [&](const char* name) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        char text[64];
        snprintf(text, sizeof(text), "%s%s %.0f", parts.empty() ? "" : ", ", name,
                 static_cast<double>(now.QuadPart - mark.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart));
        parts += text;
        mark = now;
    };
    bool firstSetup = !g_setUp.count(pc);
    loadout::Prepare(pc);
    if (firstSetup) {  // the kit once per controller, not again for a respawned pawn
        g_setUp.insert(pc);
        bool tutorial = game::Tutorial();  // starts from nothing: the harvest tool, building pieces, the edit tool
        bool materials = !tutorial && loadout::GiveMaterials(pc);
        bool backpack = !tutorial && loadout::GiveBackpack(pc);
        if (game::Outpost()) {loadout::GiveOutpostStructures(pc);loadout::GiveStorage(pc);}
        for (const KitItem& kit : kKit) {
            if ((kit.material && materials) || (kit.starter && backpack)) continue;
            if (tutorial && (kit.material || kit.starter)) continue;
            uintptr_t definition = engine::Load(kit.path);
            // The first primary slot is the pickaxe: the lobby hero's harvest weapon when the backend told us.
            if (kit.quickbar == 0 && kit.slot == 0) {
                if (uintptr_t pickaxe = loadout::Pickaxe(pc)) definition = pickaxe;
            }
            // The starter ammunition is only a fallback, not an additional stack on top of a loaded profile.
            if (definition && (!engine::IsA(definition, "FortAmmoItemDefinition") || !CountItems(pc, definition)))
                AddItem(pc, definition, kit.count, kit.quickbar, kit.slot);
        }
        if (game::g_on.cheats && !tutorial) {
            for (const wchar_t* path : kAmmo) {
                uintptr_t ammo = engine::Load(path);
                int have = ammo ? CountItems(pc, ammo) : kAmmoTopUp;
                if (have < kAmmoTopUp) AddItem(pc, ammo, kAmmoTopUp - have, -1, 0);
            }
            At<uint8_t>(pc, PcBuildFreeBits) |= 2;
            At<uint8_t>(pc, PcInfiniteAmmoBits) |= 1;
            if (uintptr_t cheats = At<uint32_t>(pc, PcCheatManager)) At<uint32_t>(cheats, CheatManagerFlags) |= CheatInfiniteStamina;
        }
        engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
        LOG("player: the inventory has %d items%s", instances.num,
            tutorial ? " (the tutorial: from nothing)"
                     : game::g_on.cheats ? " (with every kind of ammo, free building, infinite ammo and stamina)" : " (normal costs, no starting BluGlo)");
    }
    // bHasInitializedWorldInventory stays false on purpose: the world manager would start saving profiles to MCP.
    part("inventory");
    Refresh(pc);
    part("HUD");
    EnsureTeam(pc);
    ApplyHero(pc, pawn);
    part("hero");
    EquipFirstWeapon(pc, pawn);
    part("weapon");
    Abilities(pawn, true);  // the 2 abilities a zone pawn starts with are none of these
    part("abilities");
    // Base stats before the hero's passive effects: an effect's aggregator keeps the value it finds as the base, so
    // stamina 0 plus a perk's +5 would stay at 5 (no sprint).
    Stats(pc, pawn);
    part("stats");
    loadout::Grant(pc, pawn, firstSetup);
    part("trait kits");
    loadout::ApplyStats(pc, pawn);
    // Normalize only the observed 10% baseline discount at initial setup. Preserve
    // other magnitudes, and do not repeatedly overwrite temporary construction buffs.
    if(auto construction=engine::FindSubobject(pawn,"FortConstructionSet")) {
        auto cls=At<uint32_t>(construction,ue::obj::Class);
        for(const char* name:{"BuildCost","UpgradeCost"}) {
            const auto field=otsafety::FieldOf(cls,name,"FloatProperty",4);
            if(field&&ot40::IsBaseDiscount(mem::ReadOr<float>(construction+field.off)))
                if(SetBase(pawn,"/Script/FortniteGame.FortConstructionSet",name,1.f))LOG("player40: normalized construction %s multiplier to 1.0",name);
        }
    }
    part("hero stats");
    LOG("player: set up (ms: %s)", parts.c_str());
    // The Zone controller's OnRep marks the player state loaded (the loading screen waits for it) and switches to
    // game-only input.
    if (At<uint8_t>(pc, PcClientLoaded) && At<uint8_t>(pc, PcServerLoaded))
        Call(pc, "/Script/FortniteGame.FortPlayerController.OnRep_bHasServerFinishedLoading");
    else
        LOG("player: loading flags client %d, server %d", At<uint8_t>(pc, PcClientLoaded), At<uint8_t>(pc, PcServerLoaded));
    return true;
}

void OnPickup(uintptr_t effect) {
    uintptr_t pc = engine::LocalPlayerController();
    if (!game::g_on.player || !pc || !At<uint32_t>(pc, PcWorldInventory) || !engine::IsA(effect, "FortPickupEffect")) return;
    uintptr_t definition = At<uint32_t>(effect, EffectItemDefinition);
    uintptr_t pickup = At<uint32_t>(effect, ActorOwner);
    if (!engine::IsA(definition, "FortItemDefinition")) {
        LOG("player: pickup effect %s without an item definition", engine::Describe(effect).c_str());
        return;
    }
    int count = engine::IsA(pickup, "FortPickup") ? At<int32_t>(pickup, PickupEntry + EntryCount) : 0;
    if (count <= 0) count = engine::IsA(definition, "FortResourceItemDefinition") ? 10 : 1;
    Receive(pc, definition, count);
    LOG("player: picked up %d x %s", count, engine::Name(definition).c_str());
}

// A received weapon goes to the first empty weapon slot of the primary quickbar (slot 0 is the harvest tool; one freed
// by a drop is used again), else to the backpack.
uintptr_t Receive(uintptr_t pc, uintptr_t definition, int count, int level) {
    bool weapon = engine::IsA(definition, "FortWeaponItemDefinition");
    int slot = -1;
    if (weapon) {
        bool used[kPrimarySlots] = {};
        for (const HeldItem& held : Items(pc))
            if (held.slot >= 0 && held.slot < kPrimarySlots) used[held.slot] = true;
        for (int s = 1; s < kPrimarySlots && slot < 0; s++)
            if (!used[s]) slot = s;
    }
    uintptr_t item = AddItem(pc, definition, count, slot >= 0 ? 0 : -1, slot, false, false, level);
    Refresh(pc);
    return item;
}

RefreshOnce::RefreshOnce() {
    g_refreshHeld++;
}

RefreshOnce::~RefreshOnce() {
    if (--g_refreshHeld || !g_refreshPending) return;
    uintptr_t pc = g_refreshPending;
    g_refreshPending = 0;
    Refresh(pc);
}

// `equip <name part>`: the local player's first item whose definition's name has the part, through
// ServerExecuteInventoryItem as the quickbar keys send it (a building piece puts the player in build mode).
// `drop <name part>`: all of it, through ServerSpawnInventoryDrop as the inventory screen sends it.
bool ExecuteByName(uintptr_t pc, const std::string& part, bool drop) {
    uintptr_t inventory = pc ? At<uint32_t>(pc, PcWorldInventory) : 0;
    if (!inventory) return false;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        uintptr_t definition = item ? At<uint32_t>(item, ItemEntry + EntryDefinition) : 0;
        if (!definition || Stored(item) || engine::Name(definition).find(part) == std::string::npos) continue;
        struct { uint8_t guid[16]; int32_t count; } params = {};
        memcpy(params.guid, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid), 16);
        params.count = At<int32_t>(item, ItemEntry + EntryCount);
        Call(pc, drop ? "/Script/FortniteGame.FortPlayerController.ServerSpawnInventoryDrop"
                      : "/Script/FortniteGame.FortPlayerController.ServerExecuteInventoryItem", &params);
        // From here the event hook doesn't see the call (it ignores the DLL's own), so the host equips it itself; a
        // joined client's call goes to the host, which does.
        if (!drop && !net::IsClient()) OnExecuteItem(pc, params.guid);
        LOG("player: %s %s", drop ? "dropped" : "executed", engine::Name(definition).c_str());
        return true;
    }
    LOG("player: no item named like %s (%d items)", part.c_str(), instances.num);
    return false;
}

bool IsStoredItem(uintptr_t item) {return Stored(item);}
bool StorageSupported(){return static_cast<bool>(StorageField());}
uintptr_t GiveStored(uintptr_t pc,uintptr_t definition,int count,float wear,int level,int loadedAmmo) {
    if(!StorageSupported() || !CanStore(definition) || count<=0) return 0;
    auto item=AddItem(pc,definition,count,-1,0,true,true);
    if(item) {
        RestoreDurability(pc,item,wear);
        At<int32_t>(item,ItemEntry+EntryLevel)=level;
        At<int32_t>(item,ItemEntry+EntryLoadedAmmo)=loadedAmmo;
        SyncEntry(At<uint32_t>(pc,PcWorldInventory),item);
    }
    return item;
}
bool TransferStorage(uintptr_t pc,uintptr_t item,int count,bool deposit,int capacity) {
    if(!StorageSupported() || !loadout::StorageReady(pc) || !item || count<=0 || capacity<=0) return false;
    auto inv=At<uint32_t>(pc,PcWorldInventory); if(!inv) return false;
    auto& instances=At<engine::TArray>(inv,InventoryInstances);
    int index=-1, stored=0;
    for(int i=0;instances.data&&i<instances.num;i++) {
        auto current=At<uint32_t>(instances.data,i*4);
        if(current==item) index=i;
        if(Stored(current)) ++stored;
    }
    if(index<0 || Stored(item)==deposit) return false;
    const auto sourceGuid=reinterpret_cast<const void*>(item+ItemEntry+EntryGuid);
    for(int i=0;instances.data&&i<instances.num;++i) {
        auto current=At<uint32_t>(instances.data,i*4);
        if(current&&current!=item&&SameGuid(current+ItemEntry,sourceGuid)) {LOG("storage: ambiguous source GUID; transfer refused");return false;}
    }
    auto definition=At<uint32_t>(item,ItemEntry+EntryDefinition);
    if(!CanStore(definition) || (deposit && loadout::IsHeroItem(pc,definition))) return false;
    int have=At<int32_t>(item,ItemEntry+EntryCount);if(count>have||have<=0) return false;
    auto total=[&](bool vault) {int64_t sum=0;for(int i=0;instances.data&&i<instances.num;++i) {
        auto current=At<uint32_t>(instances.data,i*4);
        if(current&&Stored(current)==vault&&At<uint32_t>(current,ItemEntry+EntryDefinition)==definition) sum+=At<int32_t>(current,ItemEntry+EntryCount);
    }return sum;};
    auto beforePack=total(false),beforeVault=total(true);
    static int stackOffset=PropertyOffset("/Script/FortniteGame.FortItemDefinition","MaxStackSize");
    int maxStack=stackOffset>=0?At<int32_t>(definition,stackOffset):1;
    // Merge fungible stock only; equipment with independent wear/ammo/alterations keeps its identity.
    bool stackable=maxStack>1 && (engine::IsA(definition,"FortResourceItemDefinition") || engine::IsA(definition,"FortIngredientItemDefinition") || engine::IsA(definition,"FortAmmoItemDefinition"));
    std::vector<std::pair<uintptr_t,int>> merges;
    int left=count;
    if(stackable) for(int i=0;instances.data&&i<instances.num&&left>0;++i) {
        auto dest=At<uint32_t>(instances.data,i*4);
        if(!dest||dest==item||Stored(dest)!=deposit||At<uint32_t>(dest,ItemEntry+EntryDefinition)!=definition ||
            At<int32_t>(dest,ItemEntry+EntryLevel)!=At<int32_t>(item,ItemEntry+EntryLevel)) continue;
        int destCount=At<int32_t>(dest,ItemEntry+EntryCount);
        int take=storageplan::Fill(destCount,maxStack,left);
        if(take>0) {merges.emplace_back(dest,take);left-=take;}
    }
    if(deposit && left>0 && stored>=capacity) return false;
    if(!stackable && count!=have && engine::IsA(definition,"FortWeaponItemDefinition")) return false;
    uint8_t guid[16];memcpy(guid,reinterpret_cast<void*>(item+ItemEntry+EntryGuid),16);
    RefreshOnce refresh;
    if(!stackable && count==have) {
        // Full equipment moves retain original GUID, durability and other instance metadata.
        if(!reflected::Set(StorageField(),item+ItemEntry,deposit)) return false;
        At<uint8_t>(item,0x45)=1;
        if(deposit) {
            if(auto quickBars=At<uint32_t>(pc,PcQuickBars)) {
                struct {uint8_t guid[16];bool findReplacement,force;uint8_t pad[2];} p{};
                memcpy(p.guid,guid,16);p.force=true;
                Call(quickBars,"/Script/FortniteGame.FortQuickBars.ServerRemoveItemInternal",&p);
            }
            AfterDrop(pc,definition,guid);
        }
        SyncEntry(inv,item);
    } else {
        // Allocate any remainder first: a failed allocation must not debit the source or credit existing stacks.
        // Normal stock starts at <= native max stack; reject oversized legacy transfers rather than silently lose stock.
        if(stackable && left>maxStack) return false;
        if(left>0) {
            auto fresh=AddItem(pc,definition,left,-1,0,true,deposit);
            if(!fresh) return false;
            auto wear=DurabilityOffset();if(wear>=0) At<float>(fresh,ItemEntry+wear)=At<float>(item,ItemEntry+wear);
            At<int32_t>(fresh,ItemEntry+EntryLevel)=At<int32_t>(item,ItemEntry+EntryLevel);
            At<int32_t>(fresh,ItemEntry+EntryLoadedAmmo)=At<int32_t>(item,ItemEntry+EntryLoadedAmmo);
            SyncEntry(inv,fresh);
        }
        // Source and destination are changed on the game thread, then refresh both views together.
        if(have==count) RemoveInstance(pc,inv,index);
        else SetLiveCount(inv,item,have-count);
        for(const auto& merge:merges) SetLiveCount(inv,merge.first,At<int32_t>(merge.first,ItemEntry+EntryCount)+merge.second);
        if(deposit) AfterDrop(pc,definition,guid);
    }
    Refresh(pc);
    auto afterPack=total(false),afterVault=total(true);
    bool balanced=storageplan::Balanced(beforePack,beforeVault,afterPack,afterVault,count,deposit);
    LOG("storage: %s %d x %s; backpack %lld -> %lld, vault %lld -> %lld; %s",deposit?"deposit":"retrieve",count,engine::Name(definition).c_str(),(long long)beforePack,(long long)afterPack,(long long)beforeVault,(long long)afterVault,balanced?"balanced":"COUNT MISMATCH");
    return balanced;
}
std::vector<HeldItem> Items(uintptr_t pc,bool stored) {
    std::vector<HeldItem> held;
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory), quickBars = At<uint32_t>(pc, PcQuickBars);
    if (!inventory) return held;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (!item || Stored(item)!=stored) continue;
        HeldItem h{ At<uint32_t>(item, ItemEntry + EntryDefinition), At<int32_t>(item, ItemEntry + EntryCount), -1 };
        h.level=At<int32_t>(item,ItemEntry+EntryLevel);h.loadedAmmo=At<int32_t>(item,ItemEntry+EntryLoadedAmmo);
        if (OriginalDurability(h.definition)>0) {
            int offset=DurabilityOffset();
            if (offset>=0) {
                float wear=At<float>(item,ItemEntry+offset);
                if (std::isfinite(wear)&&wear>=0) h.durability=wear;
            }
        }
        // The primary quickbar's slots hold item GUIDs (FQuickBarSlot: TArray<FGuid>).
        engine::TArray empty{};
        engine::TArray& slots = quickBars ? At<engine::TArray>(quickBars, QuickBarsPrimary + QuickBarSlots) : empty;
        for (int32_t s = 0; quickBars && slots.data && s < slots.num && s < 16 && h.slot < 0; s++) {
            engine::TArray& guids = At<engine::TArray>(slots.data + static_cast<uintptr_t>(s) * QuickBarSlotSize, 0);
            for (int32_t g = 0; guids.data && g < guids.num; g++)
                if (memcmp(reinterpret_cast<const void*>(guids.data + static_cast<uintptr_t>(g) * 16),
                           reinterpret_cast<const void*>(item + ItemEntry + EntryGuid), 16) == 0)
                    h.slot = s;
        }
        held.push_back(h);
    }
    return held;
}

// Called only by the original wear event paths, never by a generic timer or fabricated hit counter.
void ModDurability(uintptr_t pc, const void* guid, float delta) {
    if (!pc || !guid || game::g_on.cheats || !std::isfinite(delta) || delta>=0 || delta < -100000.0f) return;
    if (!engine::IsA(pc,"FortPlayerController") || At<uint8_t>(pc,0xC8)!=3 || (At<uint8_t>(pc,PcInfiniteAmmoBits)&4)) return;
    uintptr_t inventory=At<uint32_t>(pc,PcWorldInventory);
    int offset=DurabilityOffset();
    if (!inventory || offset<0) return;
    engine::TArray& instances=At<engine::TArray>(inventory,InventoryInstances);
    for (int i=0;instances.data&&i<instances.num;i++) {
        uintptr_t item=At<uint32_t>(instances.data,i*4);
        if (!item || Stored(item) || !SameGuid(item+ItemEntry,guid)) continue;
        uintptr_t definition=At<uint32_t>(item,ItemEntry+EntryDefinition);
        float maximum=OriginalDurability(definition);
        // Harvest tools and the original effectively unlimited rows should not break.
        if (maximum<=0 || maximum>=99999 || engine::Name(definition).find("Pickaxe")!=std::string::npos) return;
        float& current=At<float>(item,ItemEntry+offset);
        if (!std::isfinite(current)||current<=0) return;
        const float before=current;current=(std::max)(0.0f,current+delta);
        static ULONGLONG nextWear=0;const auto now=GetTickCount64();if(now>=nextWear){nextWear=now+2000;LOG("durability52: %s %.3f -> %.3f (native delta %.3f, max %.3f)",engine::Name(definition).c_str(),before,current,delta,maximum);}
        if (current>0) { SyncEntry(inventory,item); Refresh(pc); }
        else {
            uint32_t copy[4]; memcpy(copy,guid,16);
            if (RemoveItem(pc,copy,1,nullptr)) AfterDrop(pc,definition,copy);
            LOG("inventory: %s broke at zero durability",engine::Name(definition).c_str());
        }
        return;
    }
}

void RestoreDurability(uintptr_t pc, uintptr_t item, float wear) {
    if (!pc||!item||!std::isfinite(wear)||wear<=0) return;
    uintptr_t inventory=At<uint32_t>(pc,PcWorldInventory);
    uintptr_t definition=At<uint32_t>(item,ItemEntry+EntryDefinition);
    int offset=DurabilityOffset(); float maximum=OriginalDurability(definition);
    if (!inventory||offset<0||maximum<=0) return;
    At<float>(item,ItemEntry+offset)=(std::min)(maximum,wear);
    SyncEntry(inventory,item);
}

int RemoveItems(uintptr_t pc, uintptr_t definition, int count);

int CountItems(uintptr_t pc, uintptr_t definition) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!inventory) return 0;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    int count = 0;
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (item && !Stored(item) && At<uint32_t>(item, ItemEntry + EntryDefinition) == definition) count += At<int32_t>(item, ItemEntry + EntryCount);
    }
    return count;
}

// The building RPC supplies the actual player-build class (for example PBWA_W1_Solid_C).
// Charge the same ten-unit standard used by Fortress-Backend's buildCosts table, against the
// live authoritative inventory. The zone-leave snapshot then persists the exact remaining stock.
std::string BuildingMaterialName(uintptr_t buildingClass) {
    if (!engine::IsLive(buildingClass)) return "";
    std::string path = engine::Describe(buildingClass);
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (path.find("/game/building/actorblueprints/player/") == std::string::npos) return "";
    if (path.find("/wood/") != std::string::npos) return "wood";
    if (path.find("/stone/") != std::string::npos || path.find("/brick/") != std::string::npos) return "stone";
    if (path.find("/metal/") != std::string::npos) return "metal";
    return "";
}

static uintptr_t BuildingMaterialDefinition(uintptr_t buildingClass) {
    const std::string material = BuildingMaterialName(buildingClass);
    if (material == "wood") return engine::Load(L"/Game/Loot/ResourcePickups/WoodItemData.WoodItemData");
    if (material == "stone") return engine::Load(L"/Game/Loot/ResourcePickups/StoneItemData.StoneItemData");
    if (material == "metal") return engine::Load(L"/Game/Loot/ResourcePickups/MetalItemData.MetalItemData");
    return 0;
}

bool BuildingMaterialsFree(uintptr_t pc) {
    return engine::IsLive(pc) && (At<uint8_t>(pc, PcBuildFreeBits) & 2);
}

bool CanBuildWithMaterials(uintptr_t pc, uintptr_t buildingClass) {
    if (!engine::IsLive(pc) || BuildingMaterialName(buildingClass).empty()) return false;
    if (At<uint8_t>(pc, PcBuildFreeBits) & 2) return true;
    uintptr_t material = BuildingMaterialDefinition(buildingClass);
    return material && CountItems(pc, material) >= 10;
}

bool ChargeBuildingMaterials(uintptr_t pc, uintptr_t buildingClass) {
    if (!engine::IsLive(pc)) return false;
    if (At<uint8_t>(pc, PcBuildFreeBits) & 2) return true;
    uintptr_t material = BuildingMaterialDefinition(buildingClass);
    return material && RemoveItems(pc, material, 10) == 10;
}

// The pawn spawns in stasis (no movement, "WAITING TO START..."), and the server code that lets players go when the
// zone starts is compiled out. HandleInStasis is the OnRep: it gives the controller its move (and look) input back.
bool ReleaseStasis(uintptr_t pawn) {
    if (!At<uint8_t>(pawn, PawnStasisMode)) return false;
    At<uint8_t>(pawn, PawnStasisMode) = 0;
    Call(pawn, "/Script/FortniteGame.FortPlayerPawn.HandleInStasis");
    LOG("player: released %s from stasis", engine::Describe(pawn).c_str());
    return true;
}

void OnExecuteItem(uintptr_t pc, const void* guid) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory), pawn = engine::PawnOf(pc);
    if (!game::g_on.player || !inventory || !pawn) return;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (item && !Stored(item) && memcmp(reinterpret_cast<const void*>(item + ItemEntry + EntryGuid), guid, 16) == 0) {
            uintptr_t definition = At<uint32_t>(item, ItemEntry + EntryDefinition);
            if (engine::IsA(definition, "FortWeaponItemDefinition")) {
                Equip(pawn, definition, guid);
            } else if (engine::IsA(definition, "FortGadgetItemDefinition")) {
                // A gadget that is placed (the teleporter): the server took out its placement tool, its deco item's
                // weapon, for the gadget's item; placing then runs the gadget's ability, which spawns the deco with the
                // tool's spawn parameters (GA_Teleporter ended at once without the tool in hand).
                uintptr_t deco = At<uint32_t>(definition, GadgetDecoItem);
                if (engine::IsA(deco, "FortDecoItemDefinition"))
                    LOG("player: %s takes out %s", engine::Name(definition).c_str(), engine::Describe(Equip(pawn, deco, guid)).c_str());
            }
            return;
        }
    }
}

void OnHudEnterState() {
    uintptr_t pc = engine::LocalPlayerController();
    if (game::g_on.player && pc && g_setUp.count(pc)) Refresh(pc);
}

void Give(const std::wstring& path, int count, bool everyone) {
    std::vector<uintptr_t> players = { engine::LocalPlayerController() };
    if (everyone) for (uintptr_t joined : net::JoinedControllers()) players.push_back(joined);
    uintptr_t definition = engine::Load(path);
    for (uintptr_t pc : players) {
        if (!pc || !definition || !At<uint32_t>(pc, PcWorldInventory)) {
            LOG("player: can't give %ls to %s (set the player up first)", path.c_str(), engine::Name(pc).c_str());
            continue;
        }
        Receive(pc, definition, count);
        LOG("player: gave %d x %s to %s", count, engine::Name(definition).c_str(), engine::Name(pc).c_str());
    }
}

void GrantAbilities() {
    uintptr_t pawn = engine::PawnOf(engine::LocalPlayerController());
    if (pawn) Abilities(pawn, true);
}

bool ForceInGameUI() {
    uintptr_t pc = engine::LocalPlayerController();
    uintptr_t action = engine::FindObject("/Script/FortniteUI.Default__FortAsyncAction_SetUIState", "FortAsyncAction_SetUIState");
    if (!pc || UiState() < 0 || !action) {
        LOG("player: can't force the in-game UI (no player, UI manager or SetUIState)");
        return false;
    }
    struct {
        uintptr_t context;
        uint8_t state, pad[3];
        uintptr_t result;
    } p{ pc, 6 /*EFortUIState::InGame*/ };
    Call(action, "/Script/FortniteUI.FortAsyncAction_SetUIState.SetUIState", &p);
    if (p.result) Call(p.result, "/Script/Engine.BlueprintAsyncActionBase.Activate");
    // A plain FortPlayerController never switches to game-only input by itself.
    uintptr_t widgets = engine::FindObject("/Script/UMG.Default__WidgetBlueprintLibrary", "WidgetBlueprintLibrary");
    uintptr_t target = pc;
    Call(widgets, "/Script/UMG.WidgetBlueprintLibrary.SetInputMode_GameOnly", &target);
    LOG("player: forced the in-game UI (state now %d)", UiState());
    return true;
}

// Login put the player on Spectator if no team existed yet (the zone hook creates HumanCampaign first); mission props
// refuse interaction from another team. Success is the player state's team pointer.
void EnsureTeam(uintptr_t pc) {
    uintptr_t ps = pc ? At<uint32_t>(pc, PcPlayerState) : 0;
    uintptr_t gm = engine::GameMode();
    // What the player places (walls, traps) takes the team of the player state whose WorldPlayerId it is given
    // (ABuildingActor vtable +0x360, 00637510). The server's world id is never assigned here, and with -1 a trap keeps
    // Team Spectator and its damage takes the player for an enemy. The session's PlayerID stands in for it.
    if (engine::IsA(ps, "FortPlayerState") && At<int32_t>(ps, PlayerStateWorldPlayerId) == -1) {
        At<int32_t>(ps, PlayerStateWorldPlayerId) = At<int32_t>(ps, PlayerStatePlayerId);
        LOG("player: world player id %d", At<int32_t>(ps, PlayerStateWorldPlayerId));
    }
    if (!engine::IsA(ps, "FortPlayerState") || !engine::IsA(gm, "FortGameMode") || At<uint32_t>(ps, PlayerStatePlayerTeam)) return;
    uintptr_t vtable = At<uint32_t>(gm, 0);
    auto getTeamInfo = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uint32_t)>(At<uint32_t>(vtable, VtGetTeamInfo));
    auto createTeam = reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t)>(At<uint32_t>(vtable, VtCreateTeam));
    auto setPlayerTeam = reinterpret_cast<bool(__thiscall*)(uintptr_t, uint32_t, uintptr_t)>(At<uint32_t>(vtable, VtSetPlayerTeam));
    if (!getTeamInfo(gm, 0)) createTeam(gm, 0);
    setPlayerTeam(gm, 0, pc);
    uintptr_t info = getTeamInfo(gm, 0);
    if (!At<uint32_t>(ps, PlayerStatePlayerTeam) && info)
        reinterpret_cast<bool(__thiscall*)(uintptr_t, uintptr_t)>(At<uint32_t>(At<uint32_t>(info, 0), VtTeamInfoAddToTeam))(info, pc);
    if (!engine::IsA(ps, "FortPlayerStateZone")) LOG("player: the player state is not a Zone one; the pawn's team stays Spectator");
    LOG("player: put the player on the team %s", engine::Describe(At<uint32_t>(ps, PlayerStatePlayerTeam)).c_str());
}

static void CleanBrokenCosmetics(uintptr_t pawn,bool standardSoldier=true){
    if(!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn"))return;
    // Preview actors/components are reused when switching heroes. Remember only
    // visibility we actually changed, and restore it only for the same live component.
    struct Hidden51 {uintptr_t mesh=0;int index=-1;};
    static uintptr_t visibilityWorld=0;static std::map<uintptr_t,Hidden51> hidden;
    if(visibilityWorld!=engine::World()){visibilityWorld=engine::World();hidden.clear();}
    for(auto it=hidden.begin();it!=hidden.end();)if(!engine::IsLive(it->first))it=hidden.erase(it);else ++it;
    auto cls=At<uint32_t>(pawn,ObjectClass);
    auto fn=engine::FindFunctionOn(cls,"GetComponentsByClass");auto componentClass=engine::FindClass("/Script/Engine.MeshComponent");
    auto in=otsafety::FieldOf(fn,"ComponentClass","ClassProperty",4),out=otsafety::FieldOf(fn,"ReturnValue","ArrayProperty",12);
    if(!in)in=otsafety::FieldOf(fn,"ComponentClass","ObjectProperty",4);
    if(!componentClass||!otsafety::Params(fn)||!in||!out)return;
    alignas(8) unsigned char args[512]{};otsafety::Put(args,in,static_cast<uint32_t>(componentClass));engine::ProcessEvent(pawn,fn,args);
    engine::TArray result{};std::memcpy(&result,args+out.off,12);
    if(result.num>=0&&result.num<=128&&result.max>=result.num&&(!result.num||mem::Readable(result.data,result.num*4)))for(int i=0;i<result.num;++i){
        auto component=At<uint32_t>(result.data,i*4);if(!engine::IsLive(component)||!engine::IsA(component,"MeshComponent"))continue;
        auto cc=At<uint32_t>(component,ObjectClass);
        auto meshField=otsafety::FieldOf(cc,"SkeletalMesh","ObjectProperty",4);if(!meshField)meshField=otsafety::FieldOf(cc,"StaticMesh","ObjectProperty",4);
        auto mesh=meshField?At<uint32_t>(component,meshField.off):0;if(!engine::IsLive(mesh))continue;
        std::string name=engine::Name(component)+" "+engine::Name(mesh);std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        const bool gun=name.find("minigun")!=std::string::npos||name.find("gatling")!=std::string::npos;
        const bool protoHolster=name.find("soldier_04")!=std::string::npos&&name.find("holster")!=std::string::npos;
        if(name.find("holster")==std::string::npos&&!gun&&name.find("charm")==std::string::npos)continue;
        // Never alter a separate weapon actor. The component must be owned by this preview pawn.
        auto ownerFn=engine::FindFunctionOn(cc,"GetOwner");auto ownerRet=otsafety::FieldOf(ownerFn,"ReturnValue","ObjectProperty",4);
        if(otsafety::Params(ownerFn)!=4||!ownerRet)continue;
        uint32_t owner=0;engine::ProcessEvent(component,ownerFn,&owner);if(owner!=pawn)continue;
        const bool front=engine::IsA(engine::GameState(),"FortGameStateFrontEnd");
        const int index=At<int32_t>(component,ue::obj::Index);
        auto old=hidden.find(component);
        if(old!=hidden.end()&&(old->second.mesh!=mesh||old->second.index!=index)){hidden.erase(old);old=hidden.end();}
        auto visibility=engine::FindFunctionOn(cc,"SetVisibility");const int v=otsafety::Params(visibility);
        auto setVisible=[&](bool show){alignas(8) unsigned char p[512]{};
            if(!v||!otsafety::Flag(p,visibility,"bNewVisibility",v,show)||!otsafety::Flag(p,visibility,"bPropagateToChildren",v,false))return false;
            engine::ProcessEvent(component,visibility,p);return true;};
        if((gun||protoHolster)&&!standardSoldier&&front){
            const auto visible=reflected::Boolean(cc,"bVisible",0x2000);
            if(old==hidden.end()&&visible&&reflected::Get(visible,component)&&hidden.size()<512){if(setVisible(false))hidden[component]={mesh,index};}
            else setVisible(false);
            continue;
        }
        auto parentFn=engine::FindFunctionOn(cc,"GetAttachParent");auto parentRet=otsafety::FieldOf(parentFn,"ReturnValue","ObjectProperty",4);
        auto socketFn=engine::FindFunctionOn(cc,"GetAttachSocketName");auto socketRet=otsafety::FieldOf(socketFn,"ReturnValue","NameProperty",8);
        if(otsafety::Params(parentFn)!=4||!parentRet||otsafety::Params(socketFn)!=8||!socketRet)continue;
        uint32_t parent=0,socket[2]{};engine::ProcessEvent(component,parentFn,&parent);engine::ProcessEvent(component,socketFn,socket);
        if(!engine::IsLive(parent)||!engine::IsA(parent,"SkeletalMeshComponent"))continue;
        std::string socketName=ue::NameOf(static_cast<int32_t>(socket[0]));std::transform(socketName.begin(),socketName.end(),socketName.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        auto existsFn=engine::FindFunctionOn(At<uint32_t>(parent,ObjectClass),"DoesSocketExist");int n=otsafety::Params(existsFn);
        auto socketArg=otsafety::FieldOf(existsFn,"InSocketName","NameProperty",8);auto exists=reflected::Boolean(existsFn,"ReturnValue",n);
        if(!n||!socketArg||!exists)continue;
        alignas(8) unsigned char check[512]{};std::memcpy(check+socketArg.off,socket,8);engine::ProcessEvent(parent,existsFn,check);
        const bool validSocket=reflected::Get(exists,reinterpret_cast<uintptr_t>(check))&&socketName.find("foot")==std::string::npos&&socketName.find("ankle")==std::string::npos&&socketName.find("toe")==std::string::npos;
        if(validSocket){
            if(front&&standardSoldier&&old!=hidden.end()&&setVisible(true)){hidden.erase(component);LOG("hero51: restored previously hidden standard Soldier cosmetic %s",name.c_str());}
            continue;
        }
        if(old==hidden.end()&&setVisible(false)){if(hidden.size()<512)hidden[component]={mesh,index};LOG("player: hid malformed owned cosmetic %s (socket %s)",name.c_str(),socketName.c_str());}
    }
    if(result.data)engine::Free(reinterpret_cast<void*>(result.data));
}
// Native OT6.5 character-part layout, verified from SetHeroOutfit, RefreshBody,
// and the per-part renderer. +0x9dc is NOT the actual rendered part array.
constexpr int kPartGender=0x5b8,kPartKind=0x5b9,kPartShape=0x5ba,kPartMesh=0x5bc;
constexpr int kPartMasters=0x5c0,kBodyOwnsHead=0x5e0,kPartAdditionalData=0x5e8;
constexpr int kPartComponents=0xa40;
static bool Hero27Layout(){
    static const bool ok=[](){
        const auto eq=[](uint32_t va,const unsigned char* bytes,size_t n){auto p=engine::Va(va);return mem::Readable(p,n)&&!memcmp(reinterpret_cast<const void*>(p),bytes,n);};
        const unsigned char bodyGender[]={0x8a,0x87,0xb8,0x05,0,0};
        const unsigned char bodyShape[]={0x8a,0x87,0xba,0x05,0,0};
        const unsigned char bodyHead[]={0x80,0xbf,0xe0,0x05,0,0,0};
        const unsigned char mesh[]={0x8b,0xa9,0xbc,0x05,0,0};
        const unsigned char components[]={0x8b,0x8c,0xbe,0x40,0x0a,0,0};
        const unsigned char master[]={0x8b,0x80,0xc0,0x05,0,0};
        const unsigned char kind[]={0x0f,0xb6,0x86,0xb9,0x05,0,0};
        const unsigned char slave[]={0x56,0x8b,0x74,0x24,0x08,0x85,0xf6};
        const unsigned char unreg[]={0x83,0xec,0x14,0x56,0x8b,0xf1,0xf6,0x46,0x70,0x01};
        const unsigned char refresh[]={0x83,0xec,0x08,0x53,0x56,0x8b,0xf1,0x57};
        const unsigned char skin[]={0x8b,0x47,0x24,0x89,0x01};
        const unsigned char hair[]={0x8b,0x47,0x28,0x89,0x41,0x04};
        const unsigned char refreshBody[]={0x56,0x8b,0xf1,0xe8,0x58,0xcf,0xfe,0xff};
        const unsigned char references[]={0x8b,0x44,0x24,0x04,0x53,0x8b,0xd9,0x55};
        const unsigned char colors[]={0x83,0xec,0x08,0x53,0x8b,0x5c,0x24,0x10};
        return eq(0x6cc1dc,bodyGender,sizeof(bodyGender))&&eq(0x6cc32a,bodyShape,sizeof(bodyShape))&&
            eq(0x6ccc30,bodyHead,sizeof(bodyHead))&&eq(0x86e815,mesh,sizeof(mesh))&&eq(0x86e81f,components,sizeof(components))&&
            eq(0x86eadb,master,sizeof(master))&&eq(0x6c1616,kind,sizeof(kind))&&eq(0x6ce4b0,slave,sizeof(slave))&&
            eq(0x15e3ea0,unreg,sizeof(unreg))&&eq(0x86e7b0,refresh,sizeof(refresh))&&
            eq(0x6b06a4,skin,sizeof(skin))&&eq(0x6b06c5,hair,sizeof(hair))&&
            eq(0x881b10,refreshBody,sizeof(refreshBody))&&eq(0x6c1a20,references,sizeof(references))&&eq(0x6c9830,colors,sizeof(colors));
    }();
    if(!ok){static bool logged=false;if(!logged){logged=true;LOG("hero27: native appearance signature mismatch; preserving original assembly");}}
    return ok;
}
static bool Hero28Layout(){
    static const bool ok=[](){
        const auto eq=[](uint32_t va,const unsigned char* bytes,size_t n){auto p=engine::Va(va);return mem::Readable(p,n)&&!memcmp(reinterpret_cast<const void*>(p),bytes,n);};
        const unsigned char defaults[]={0x56,0x8b,0xf1,0x83,0x7e,0x28,0x00};
        const unsigned char reset[]={0x56,0x8b,0x74,0x24,0x08,0x85,0xf6,0x74,0x36};
        const unsigned char masterCall[]={0xe8,0x0a,0xef,0xde,0x00};
        const unsigned char refreshCall[]={0xe8,0x22,0x35,0xe5,0xff};
        return eq(0x6b0660,defaults,sizeof(defaults))&&eq(0x6c1da0,reset,sizeof(reset))&&
            eq(0x86e851,masterCall,sizeof(masterCall))&&eq(0x86e879,refreshCall,sizeof(refreshCall));
    }();
    return ok;
}
// Only the exact body/head pair is rejected. Never blacklist a head or body globally.
static ot29::Pairs& RuntimeBadHeroPairs29(){static ot29::Pairs p;return p;}
static const ot29::Pairs& LocalBadHeroPairs29(){
    static ot29::Pairs pairs;static ULONGLONG next=0;
    wchar_t opt[8]{};if(GetEnvironmentVariableW(L"OT65_USE_LEGACY_HERO_EXCLUSIONS",opt,8)!=1||opt[0]!=L'1'){pairs.clear();return pairs;}
    const auto now=GetTickCount64();if(now<next)return pairs;next=now+2000;
    static const auto file=[]()->std::filesystem::path{
        HMODULE self=nullptr;wchar_t path[MAX_PATH]{};
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&LocalBadHeroPairs29),&self))return {};
        const auto n=GetModuleFileNameW(self,path,MAX_PATH);if(!n||n>=MAX_PATH)return {};
        return std::filesystem::path(path).parent_path()/L"hero-pair-exclusions.txt";
    }();
    if(file.empty())return pairs;
    std::ifstream input(file);auto updated=ot29::ReadPairs(input);
    if(updated!=pairs){pairs=std::move(updated);LOG("hero50: refreshed %zu exact body/head exclusions",pairs.size());}
    return pairs;
}
static ot29::Pair HeroPair29(uintptr_t body,uintptr_t head){return {engine::Name(body),engine::Name(head)};}
static bool HeroPairAllowed29(uintptr_t body,uintptr_t head){
    return !head||!ot29::Excluded(LocalBadHeroPairs29(),RuntimeBadHeroPairs29(),HeroPair29(body,head));
}
static bool Hero29Layout(){
    static const bool ok=[](){
        const auto eq=[](uint32_t va,const unsigned char* bytes,size_t n){auto p=engine::Va(va);return mem::Readable(p,n)&&!memcmp(reinterpret_cast<const void*>(p),bytes,n);};
        const unsigned char socket[]={0x56,0x8b,0xb1,0xe8,0x05,0,0};
        const unsigned char slot[]={0x56,0x8b,0xb1,0xe8,0x05,0,0};
        const unsigned char attach[]={0x83,0xec,0x24,0x53,0x55,0x56,0x57,0x8b,0xf9};
        return eq(0x6b8a30,socket,sizeof(socket))&&eq(0x6bfee0,slot,sizeof(slot))&&eq(0x86e550,attach,sizeof(attach));
    }();return ok;
}
static bool IsPart(uintptr_t part,int index){
    return engine::IsLive(part)&&engine::IsA(part,"CustomCharacterPart")&&
        mem::Readable(part+kPartGender,0x34)&&mem::ReadOr<uint8_t>(part+kPartKind,255)==index;
}
static uintptr_t PartMesh(uintptr_t part){
    if(!engine::IsLive(part)||!engine::IsA(part,"CustomCharacterPart"))return 0;
    auto mesh=mem::ReadOr<uint32_t>(part+kPartMesh);
    return engine::IsLive(mesh)&&engine::IsA(mesh,"SkeletalMesh")?mesh:0;
}
static uintptr_t MeshRig(uintptr_t mesh){
    if(!engine::IsLive(mesh)||!engine::IsA(mesh,"SkeletalMesh"))return 0;
    auto f=otsafety::FieldOf(At<uint32_t>(mesh,ObjectClass),"Skeleton","ObjectProperty",4);
    auto sk=f?mem::ReadOr<uint32_t>(mesh+f.off):0;
    return engine::IsLive(sk)&&engine::IsA(sk,"Skeleton")?sk:0;
}
static uintptr_t PartMaster(uintptr_t body){
    // Native 0x86ea70 uses the first entry of this array, not the visible body mesh.
    auto a=mem::ReadOr<engine::TArray>(body+kPartMasters);
    if(a.num<=0||a.num>64||a.max<a.num||!mem::Readable(a.data,a.num*4))return 0;
    auto m=mem::ReadOr<uint32_t>(a.data);return engine::IsLive(m)&&engine::IsA(m,"SkeletalMesh")?m:0;
}
// Some cooked head parts declare their actual compatible master meshes. A
// skeleton match alone is insufficient: two outfits can have different
// proportions while sharing a skeleton. Reject malformed or contradictory lists.
struct MasterEvidence28{bool declared=false,matching=false;};
static MasterEvidence28 PartMasterEvidence(uintptr_t part,uintptr_t master){
    const auto a=mem::ReadOr<engine::TArray>(part+kPartMasters);
    if(!a.num)return {};
    if(a.num<0||a.num>64||a.max<a.num||!mem::Readable(a.data,a.num*4))return {true,false};
    for(int i=0;i<a.num;++i)if(mem::ReadOr<uint32_t>(a.data+i*4)==master)return {true,true};
    return {true,false};
}
static uintptr_t PartComponent(uintptr_t pawn,int index){
    if(index<0||index>=6||!engine::IsLive(pawn))return 0;
    auto c=mem::ReadOr<uint32_t>(pawn+kPartComponents+index*4);
    return engine::IsLive(c)&&engine::IsA(c,"SkeletalMeshComponent")?c:0;
}
static bool PartMeshMismatch(uintptr_t pawn,uintptr_t part,int index){
    auto component=PartComponent(pawn,index);if(!component)return PartMesh(part)!=0;
    uintptr_t wanted=PartMesh(part),actual=mem::ReadOr<uint32_t>(component+SkinnedMeshSkeletalMesh);
    return ot27::RenderMismatch(wanted,actual,(mem::ReadOr<uint8_t>(component+0x70)&1)!=0);
}
static std::array<uint32_t,2> OutfitName(uintptr_t part){
    auto f=otsafety::FieldOf(At<uint32_t>(part,ObjectClass),"OutfitName","NameProperty",8);
    return f?mem::ReadOr<std::array<uint32_t,2>>(part+f.off):std::array<uint32_t,2>{};
}
static bool HasNamedOutfit(uintptr_t part){
    const auto name=OutfitName(part);return name[0]&&ue::NameOf(static_cast<int32_t>(name[0]))!="None";
}
static bool SameOutfit(uintptr_t body,uintptr_t part){
    auto a=OutfitName(body),b=OutfitName(part);
    return a[0]&&ue::NameOf(static_cast<int32_t>(a[0]))!="None"&&a==b;
}
static bool PartUsesMaster(uintptr_t part,int index){
    return reinterpret_cast<bool(__cdecl*)(uintptr_t,int)>(engine::Va(0x6ce4b0))(part,index);
}
static bool PartPermits(uintptr_t part,uint8_t gender,uint8_t shape){
    return ot27::Permits(mem::ReadOr<uint8_t>(part+kPartGender),gender)&&
           ot27::Permits(mem::ReadOr<uint8_t>(part+kPartShape),shape);
}
// For socket-mounted heads, replay the original attachment operation after the
// final body/mesh is installed. Shared Skeleton pointers alone do not prove that
// the particular body contains the socket required by an independently posed head.
static ot29::Socket HasHeroSocket29(uintptr_t component,const std::array<uint32_t,2>& socket){
    if(!engine::IsLive(component)||!engine::IsA(component,"SkeletalMeshComponent")||
       !mem::ReadOr<uint32_t>(component+SkinnedMeshSkeletalMesh))return ot29::Socket::Unknown;
    const auto fn=engine::FindFunctionOn(At<uint32_t>(component,ObjectClass),"DoesSocketExist");
    const auto n=otsafety::Params(fn);const auto arg=otsafety::FieldOf(fn,"InSocketName","NameProperty",8);
    const auto result=reflected::Boolean(fn,"ReturnValue",n);
    if(!n||!arg||!result)return ot29::Socket::Unknown;
    alignas(8) unsigned char args[512]{};otsafety::Put(args,arg,socket);engine::ProcessEvent(component,fn,args);
    return reflected::Get(result,reinterpret_cast<uintptr_t>(args))?ot29::Socket::Present:ot29::Socket::Absent;
}
static bool FixHeroHeadAttachment29(uintptr_t pawn,uintptr_t body,uintptr_t head){
    if(!Hero29Layout()||!engine::IsLive(pawn)||!IsPart(head,0)||PartUsesMaster(head,0))return true;
    auto c=PartComponent(pawn,0);if(!c||!(mem::ReadOr<uint8_t>(c+0x70)&1))return true;
    std::array<uint32_t,2> socket{};
    reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,std::array<uint32_t,2>*)>(engine::Va(0x6b8a30))(head,&socket);
    if(!socket[0]||ue::NameOf(static_cast<int32_t>(socket[0]))=="None")return true;
    const int slot=reinterpret_cast<int(__thiscall*)(uintptr_t)>(engine::Va(0x6bfee0))(head);
    if(slot<0||slot>6||slot==0)return true;
    const auto world=engine::World();const auto master=mem::ReadOr<uint32_t>(pawn+0x284);
    const auto parent=slot==6?master:PartComponent(pawn,slot);
    if(!engine::IsLive(master)||!engine::IsLive(parent))return true;
    const auto intended=HasHeroSocket29(parent,socket);
    if(world!=engine::World()||!engine::IsLive(pawn)||!engine::IsLive(master))return true;
    const auto onMaster=parent==master?intended:HasHeroSocket29(master,socket);
    if(world!=engine::World()||!engine::IsLive(pawn)||!engine::IsLive(c)||!engine::IsLive(parent)||!engine::IsLive(master)||!IsPart(body,1)||!IsPart(head,0))return true;
    // A missing accessory socket is not proof of a bad head/body pairing.
    // Require the actual final body and master meshes, not a stale preview.
    const bool finalMaster=PartMaster(body)==mem::ReadOr<uint32_t>(master+SkinnedMeshSkeletalMesh);
    const bool finalBody=slot==6||(slot==1&&PartMesh(body)==mem::ReadOr<uint32_t>(parent+SkinnedMeshSkeletalMesh));
    if(finalMaster&&finalBody&&ot29::MissingAuthoredSocket(intended,onMaster)){
        const auto pair=HeroPair29(body,head);
        if(RuntimeBadHeroPairs29().insert(pair).second)LOG("hero29: incompatible attachment body=%s head=%s socket=%s (missing on both authored parent and master)",pair.first.c_str(),pair.second.c_str(),ue::NameOf(static_cast<int32_t>(socket[0])).c_str());
        return false;
    }
    if(intended==ot29::Socket::Present||onMaster==ot29::Socket::Present)
        reinterpret_cast<void(__thiscall*)(uintptr_t,int)>(engine::Va(0x86e550))(pawn,0);
    return true;
}
struct HeroPartPlan27{std::array<uint32_t,6> parts{};std::array<uint32_t,2> colors{};uint8_t gender=0,shape=0;uintptr_t rawMesh=0;};
static uintptr_t LoadOptionalPart(const wchar_t* path,int slot){
    auto part=engine::Load(path);return IsPart(part,slot)?part:0;
}
static bool MakeHeroPartPlan(const otvariants::Variant& v,uintptr_t type,HeroPartPlan27& plan){
    if(!Hero27Layout()||!Hero28Layout()||!engine::IsLive(type))return false;
    auto body=engine::Load(v.body);
    if(!IsPart(body,1)||!PartMesh(body))return false;
    plan.gender=mem::ReadOr<uint8_t>(body+kPartGender);plan.shape=mem::ReadOr<uint8_t>(body+kPartShape);
    if(plan.gender!=v.gender||!ot27::ValidShape(plan.shape))return false;
    const bool separateHead=mem::ReadOr<uint8_t>(body+kBodyOwnsHead)==0;
    const auto master=PartMaster(body),masterRig=MeshRig(master);
    const auto montage=mem::ReadOr<uint32_t>(type+(plan.gender==2?0x76c:0x768));
    auto classRig=engine::IsLive(montage)&&engine::IsA(montage,"AnimMontage")?mem::ReadOr<uint32_t>(montage+0x1c):0;
    if(classRig&&(!engine::IsLive(classRig)||!engine::IsA(classRig,"Skeleton")))return false;
    const std::wstring bodyPath=v.body;
    const bool strictHead=v.prototype||bodyPath.find(L"F_SML_Scavenger")!=std::wstring::npos||
        bodyPath.find(L"M_S_Clubkid")!=std::wstring::npos;
    const auto bodyRig=MeshRig(PartMesh(body));
    const auto compatibleHead=[&](uintptr_t head){
        if(separateHead&&(!IsPart(head,0)||!PartMesh(head)||!PartPermits(head,plan.gender,plan.shape)))return false;
        const bool authored=separateHead&&SameOutfit(body,head);
        if(separateHead){
            if(!HeroPairAllowed29(body,head))return false;
            const auto evidence=PartMasterEvidence(head,master);
            if(!ot27::OutfitCompatible(HasNamedOutfit(head),authored,false)||
               !ot27::MasterCompatible(evidence.declared,evidence.matching,authored,strictHead))return false;
        }
        return ot27::RigCompatible(masterRig,bodyRig,separateHead?MeshRig(PartMesh(head)):0,
            separateHead,separateHead&&PartUsesMaster(head,0),authored,classRig,v.prototype);
    };
    uintptr_t head=separateHead?engine::Load(v.head):0;
    // Do not silently substitute a different head while retaining the requested ID.
    // The outer fallback loop reports the exact compatible candidate that was applied.
    if(!compatibleHead(head))return false;
    plan.parts[0]=static_cast<uint32_t>(head);plan.parts[1]=static_cast<uint32_t>(body);
    if(v.rawMesh){
        // Never edit a shared CustomCharacterPart asset or the gameplay master rig.
        // The known compatible authored body remains the animation/attachment anchor.
        if(!PartUsesMaster(body,1))return false;
        plan.rawMesh=engine::Load(v.rawMesh);
        if(!MeshRig(plan.rawMesh))return false;
    }
    // Null optional slots let the native renderer keep or choose a stale part.
    // Use the original explicit empty parts, then reconcile any remaining old mesh.
    const wchar_t* empty[]={L"/Game/Characters/CharacterParts/Hats/Hat_None.Hat_None",
        L"/Game/Characters/CharacterParts/Backpacks/NoBackpack.NoBackpack",
        L"/Game/Characters/CharacterParts/Charms/NoCharm.NoCharm",
        L"/Game/Characters/CharacterParts/FaceAccessories/NoFaceAccessory.NoFaceAccessory"};
    for(int i=2;i<6;++i){auto p=LoadOptionalPart(empty[i-2],i);if(p&&!PartMesh(p))plan.parts[i]=static_cast<uint32_t>(p);}
    auto accessory=[&](const wchar_t* path,int slot){
        auto p=LoadOptionalPart(path,slot);if(!p||!PartPermits(p,plan.gender,plan.shape)||!PartMesh(p))return;
        if(PartUsesMaster(p,slot)&&MeshRig(PartMesh(p))!=masterRig)return;
        plan.parts[slot]=static_cast<uint32_t>(p);
    };
    // These are body-specific assets, not the previous hero's generic attachments.
    if(!v.rawMesh&&bodyPath.find(L"/F_SML_Outlander.")!=std::wstring::npos){
        accessory(L"/Game/Characters/CharacterParts/Charms/F_SML_Outlander_02_Gauntlet_01.F_SML_Outlander_02_Gauntlet_01",4);
        accessory(L"/Game/Characters/CharacterParts/Backpacks/F_SML_Outlander_02_Backpack_01.F_SML_Outlander_02_Backpack_01",3);
    }else if(!v.rawMesh&&bodyPath.find(L"/M_Sml_Ninja_04.")!=std::wstring::npos){
        accessory(L"/Game/Characters/CharacterParts/Backpacks/M_SML_Ninja_04_Backpack_01.M_SML_Ninja_04_Backpack_01",3);
    }
    // Update 42: one persistent, authored optional part per candidate. Do not
    // bypass the part masks or skeleton/declared-master compatibility checks.
    if(v.accessory&&v.accessorySlot<6){
        const int slot=v.accessorySlot;
        if(slot<2||slot>=6)return false;
        const auto part=LoadOptionalPart(v.accessory,slot);
        if(!part||!PartMesh(part)||!PartPermits(part,plan.gender,plan.shape))return false;
        const auto evidence=PartMasterEvidence(part,master);
        if(evidence.declared&&!evidence.matching)return false;
        if(HasNamedOutfit(part)&&!SameOutfit(body,part))return false;
        if(PartUsesMaster(part,slot)&&MeshRig(PartMesh(part))!=masterRig)return false;
        plan.parts[slot]=static_cast<uint32_t>(part);
    }
    // Native SetHeroOutfit finalizes skin/hair from the head data (0x6b0660).
    // Use its authored defaults rather than retain the previous head's skin/hair
    // swatches or call its random fallback separately in the preview and mission.
    if(head){auto data=mem::ReadOr<uint32_t>(head+kPartAdditionalData);
        if(engine::IsLive(data)&&engine::IsA(data,"CustomCharacterHeadData")){
            auto skin=mem::ReadOr<uint32_t>(data+0x24),hair=mem::ReadOr<uint32_t>(data+0x28);
            if(engine::IsLive(skin)&&engine::IsA(skin,"CustomSkinColorSwatch"))plan.colors[0]=skin;
            if(engine::IsLive(hair)&&engine::IsA(hair,"CustomHairColorSwatch"))plan.colors[1]=hair;
        }
    }
    if(v.accessory&&v.accessorySlot>=6){
        if(v.accessorySlot>7)return false;
        auto swatch=engine::Load(v.accessory);
        const char* kind=v.accessorySlot==6?"CustomSkinColorSwatch":"CustomHairColorSwatch";
        if(!engine::IsLive(swatch)||!engine::IsA(swatch,kind))return false;
        plan.colors[v.accessorySlot-6]=static_cast<uint32_t>(swatch);
    }
    return true;
}
// Keep only live asset references and retry a rejected plan after a bounded
// interval. Preview and mission share the same deterministic plan builder.
static bool CachedHeroPartPlan(const otvariants::Variant& v,uintptr_t type,HeroPartPlan27& plan){
    struct Entry{HeroPartPlan27 plan;bool valid=false,busy=false;ULONGLONG retry=0;};
    static uintptr_t world=0;static std::map<std::pair<uintptr_t,std::string>,Entry> cache;
    const auto current=engine::World();if(current!=world){cache.clear();world=current;}
    auto& e=cache[{type,v.id}];
    if(e.valid){
        bool live=true;for(auto p:e.plan.parts)if(p&&!engine::IsLive(p))live=false;
        for(auto c:e.plan.colors)if(c&&!engine::IsLive(c))live=false;
        if(e.plan.rawMesh&&!engine::IsLive(e.plan.rawMesh))live=false;
        if(live&&HeroPairAllowed29(e.plan.parts[1],e.plan.parts[0])){plan=e.plan;return true;}e.valid=false;e.retry=0;
    }
    const auto now=GetTickCount64();if(e.busy||now<e.retry)return false;e.busy=true;
    HeroPartPlan27 candidate{};bool ok=MakeHeroPartPlan(v,type,candidate);
    if(!ok&&v.rawMesh&&engine::World()==current&&engine::IsLive(type)){
        // If a legacy anchor is itself incompatible, try a bounded number of
        // authored anchors of the same class, gender and native body shape.
        // Never invent a different shape or use a raw mesh as an animation master.
        const auto requested=engine::Load(v.body);
        const auto shape=IsPart(requested,1)?mem::ReadOr<uint8_t>(requested+kPartShape):0;
        std::set<std::wstring> tried{v.body};int attempts=0;
        if(ot27::ValidShape(shape))for(const auto* entry:otvariants::BaseCatalog()){
            if(engine::World()!=current||!engine::IsLive(type)||attempts>=5)break;
            if(!entry->recruitable||entry->gender!=v.gender||std::strcmp(entry->hero,v.hero))continue;
            if(!v.rawCombined&&std::wcscmp(entry->head,v.head)!=0)continue;
            if(!tried.insert(entry->body).second)continue;
            auto body=engine::Load(entry->body);if(!IsPart(body,1)||mem::ReadOr<uint8_t>(body+kPartShape)!=shape)continue;
            ++attempts;otvariants::Variant anchor=*entry;anchor.rawMesh=v.rawMesh;anchor.rawCombined=v.rawCombined;anchor.rawFallback=v.rawFallback;
            HeroPartPlan27 trial{};if(MakeHeroPartPlan(anchor,type,trial)){candidate=trial;ok=true;break;}
        }
    }
    if(engine::World()!=current||world!=current||!engine::IsLive(type))return false;
    auto& result=cache[{type,v.id}];result.busy=false;if(!ok){result.retry=now+30000;return false;}
    result.plan=candidate;result.valid=true;plan=candidate;return true;
}
static bool PrepareHeroColorMaterials28(uintptr_t component){
    if(!engine::IsLive(component)||!engine::IsA(component,"SkeletalMeshComponent"))return false;
    auto cls=At<uint32_t>(component,ObjectClass);
    auto num=engine::FindFunctionOn(cls,"GetNumMaterials");
    auto count=otsafety::FieldOf(num,"ReturnValue","IntProperty",4);
    auto get=engine::FindFunctionOn(cls,"GetMaterial");
    auto index=otsafety::FieldOf(get,"ElementIndex","IntProperty",4);
    auto ret=otsafety::FieldOf(get,"ReturnValue","ObjectProperty",4);
    auto create=engine::FindFunctionOn(cls,"CreateAndSetMaterialInstanceDynamic");
    auto alternate=engine::FindFunctionOn(cls,"CreateDynamicMaterialInstance");
    auto ci=otsafety::FieldOf(create,"ElementIndex","IntProperty",4);
    auto cr=otsafety::FieldOf(create,"ReturnValue","ObjectProperty",4);
    auto ai=otsafety::FieldOf(alternate,"ElementIndex","IntProperty",4);
    auto ar=otsafety::FieldOf(alternate,"ReturnValue","ObjectProperty",4);
    auto source=otsafety::FieldOf(alternate,"SourceMaterial","ObjectProperty",4);
    const bool primary=otsafety::Params(create)&&ci&&cr;
    const bool secondary=otsafety::Params(alternate)&&ai&&ar&&source;
    if(!otsafety::Params(num)||!count||!otsafety::Params(get)||!index||!ret||(!primary&&!secondary))return false;
    alignas(8) unsigned char args[512]{};engine::ProcessEvent(component,num,args);
    int n=0;std::memcpy(&n,args+count.off,4);if(n<1||n>64)return false;
    bool ok=true;
    for(int i=0;i<n;++i){
        if(!engine::IsLive(component))return false;
        std::memset(args,0,sizeof(args));otsafety::Put(args,index,int32_t(i));engine::ProcessEvent(component,get,args);
        uint32_t material=0;std::memcpy(&material,args+ret.off,4);
        if(!engine::IsLive(material)||!engine::IsA(material,"MaterialInterface"))continue;
        if(engine::IsA(material,"MaterialInstanceDynamic"))continue;
        const auto installed=[&](){
            if(!engine::IsLive(component))return uint32_t(0);
            std::memset(args,0,sizeof(args));otsafety::Put(args,index,int32_t(i));engine::ProcessEvent(component,get,args);
            uint32_t m=0;std::memcpy(&m,args+ret.off,4);return engine::IsLive(m)&&engine::IsA(m,"MaterialInstanceDynamic")?m:0;
        };
        if(primary){std::memset(args,0,sizeof(args));otsafety::Put(args,ci,int32_t(i));engine::ProcessEvent(component,create,args);}
        auto dynamic=installed();
        if(!dynamic&&secondary&&engine::IsLive(component)&&engine::IsLive(material)){
            std::memset(args,0,sizeof(args));otsafety::Put(args,ai,int32_t(i));otsafety::Put(args,source,material);
            engine::ProcessEvent(component,alternate,args);dynamic=installed();
        }
        if(!dynamic)ok=false;
    }
    return ok;
}
// Reject an accessory if native assembly did not actually bind its mesh to
// the intended pawn. No raw mesh overrides or unchecked attachment offsets.
static bool HeroAccessoryAttached42(uintptr_t pawn,uintptr_t part,int slot){
    const auto c=PartComponent(pawn,slot);
    if(!c||!PartMesh(part)||PartMeshMismatch(pawn,part,slot))return false;
    if(PartUsesMaster(part,slot))return true;
    const auto cls=At<uint32_t>(c,ObjectClass);
    const auto parentFn=engine::FindFunctionOn(cls,"GetAttachParent");
    const auto socketFn=engine::FindFunctionOn(cls,"GetAttachSocketName");
    if(otsafety::Params(parentFn)!=4||otsafety::Params(socketFn)!=8||
       !otsafety::FieldOf(parentFn,"ReturnValue","ObjectProperty",4)||
       !otsafety::FieldOf(socketFn,"ReturnValue","NameProperty",8))return false;
    uint32_t parent=0;std::array<uint32_t,2> socket{};
    const auto world=engine::World();
    engine::ProcessEvent(c,parentFn,&parent);
    if(engine::World()!=world||!engine::IsLive(pawn)||!engine::IsLive(c))return false;
    engine::ProcessEvent(c,socketFn,&socket);
    if(engine::World()!=world||!engine::IsLive(pawn)||!engine::IsLive(c)||!engine::IsLive(parent))return false;
    bool owned=parent==mem::ReadOr<uint32_t>(pawn+0x284);
    for(int i=0;i<6&&!owned;++i)if(i!=slot)owned=parent==PartComponent(pawn,i);
    if(!owned||!socket[0])return false;
    auto name=ue::NameOf(static_cast<int32_t>(socket[0]));
    std::transform(name.begin(),name.end(),name.begin(),[](unsigned char ch){return static_cast<char>(std::tolower(ch));});
    if(name=="none"||name.find("foot")!=std::string::npos||name.find("ankle")!=std::string::npos||name.find("toe")!=std::string::npos)return false;
    return HasHeroSocket29(parent,socket)==ot29::Socket::Present;
}
// World-local raw failures are not saved to the user's profile. Repeated maintenance
// ticks use the authored fallback without rebuilding or re-testing the bad mesh.
static std::set<std::string>& RejectedRaw43(){
    static uintptr_t world=0;static std::set<std::string> rejected;
    const auto current=engine::World();if(current!=world){rejected.clear();world=current;}return rejected;
}
static bool RawHeroesEnabled43(){
    wchar_t value[8]{};return GetEnvironmentVariableW(L"OT65_RAW_HEROES",value,8)!=1||value[0]!=L'0';
}
static bool RejectRaw43(const std::string& id,const char* why){
    if(RejectedRaw43().insert(id).second)LOG("hero43: raw rejected %s (%s); using authored fallback",id.c_str(),why);
    return false;
}
static bool RawSlotMismatch43(uintptr_t pawn,const HeroPartPlan27& plan,const otvariants::Variant& v,int slot){
    const auto c=PartComponent(pawn,slot);
    const auto wanted=slot==1?plan.rawMesh:(slot==0&&!v.rawCombined?PartMesh(plan.parts[0]):0);
    if(!c)return wanted!=0;
    return !ot43::SlotMatches((mem::ReadOr<uint8_t>(c+0x70)&1)!=0,mem::ReadOr<uint32_t>(c+SkinnedMeshSkeletalMesh),wanted);
}
struct RawBoneReader43 {
    uintptr_t countFn=0,nameFn=0,parentFn=0;
    otsafety::Field count,nameIndex,nameReturn,parentName,parentReturn;
    explicit RawBoneReader43(uintptr_t c){
        const auto cls=At<uint32_t>(c,ObjectClass);
        countFn=engine::FindFunctionOn(cls,"GetNumBones");nameFn=engine::FindFunctionOn(cls,"GetBoneName");parentFn=engine::FindFunctionOn(cls,"GetParentBone");
        count=otsafety::FieldOf(countFn,"ReturnValue","IntProperty",4);
        nameIndex=otsafety::FieldOf(nameFn,"BoneIndex","IntProperty",4);nameReturn=otsafety::FieldOf(nameFn,"ReturnValue","NameProperty",8);
        parentName=otsafety::FieldOf(parentFn,"BoneName","NameProperty",8);parentReturn=otsafety::FieldOf(parentFn,"ReturnValue","NameProperty",8);
    }
    bool Ready()const{return otsafety::Params(countFn)&&count&&otsafety::Params(nameFn)&&nameIndex&&nameReturn;}
    bool Parents()const{return otsafety::Params(parentFn)&&parentName&&parentReturn;}
    bool Read(uintptr_t c,uintptr_t world,bool parents,ot43::BoneMap& result)const{
        if(!Ready()||(parents&&!Parents()))return false;
        alignas(8) unsigned char args[512]{};engine::ProcessEvent(c,countFn,args);
        int32_t n=0;std::memcpy(&n,args+count.off,4);if(n<20||n>512)return false;
        for(int32_t i=0;i<n;++i){
            if(engine::World()!=world||!engine::IsLive(c))return false;
            std::memset(args,0,sizeof(args));otsafety::Put(args,nameIndex,i);engine::ProcessEvent(c,nameFn,args);
            ot43::BoneName name{},parent{};std::memcpy(name.data(),args+nameReturn.off,8);
            if(!name[0])return false;
            if(parents){
                if(engine::World()!=world||!engine::IsLive(c))return false;
                std::memset(args,0,sizeof(args));otsafety::Put(args,parentName,name);engine::ProcessEvent(c,parentFn,args);
                std::memcpy(parent.data(),args+parentReturn.off,8);
            }
            if(!result.emplace(name,parent).second)return false;
        }
        return engine::World()==world&&engine::IsLive(c)&&ot43::ValidBoneMap(result,parents);
    }
};
// Only the visible body component is replaced. SetSkeletalMesh updates its
// native master-bone map. The original hero type, master mesh, anim instance,
// collision capsule, abilities and saved CustomCharacterParts stay unchanged.
static bool ApplyRawMesh43(uintptr_t pawn,const HeroPartPlan27& plan,const otvariants::Variant& v){
    const auto world=engine::World();const std::string id=v.id;
    const uintptr_t body=PartComponent(pawn,1),master=mem::ReadOr<uint32_t>(pawn+0x284);
    if(!body||!engine::IsLive(master)||!engine::IsA(master,"SkeletalMeshComponent")||body==master||!(mem::ReadOr<uint8_t>(body+0x70)&1))return RejectRaw43(id,"missing live body/master");
    const uintptr_t masterMesh=mem::ReadOr<uint32_t>(master+SkinnedMeshSkeletalMesh),original=PartMesh(plan.parts[1]);
    const auto rig=MeshRig(plan.rawMesh),masterRig=MeshRig(masterMesh);
    if(!original||!rig||!masterRig||mem::ReadOr<uint32_t>(body+SkinnedMeshSkeletalMesh)!=original)return RejectRaw43(id,"unassembled native anchor");
    auto weakGet=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,bool)>(engine::Va(kWeakGet));
    if(weakGet(body+SkinnedMeshMasterPose,false)!=master)return RejectRaw43(id,"body is not slaved to gameplay master");
    auto cls=At<uint32_t>(body,ObjectClass);auto set=engine::FindFunctionOn(cls,"SetSkeletalMesh");
    auto input=otsafety::FieldOf(set,"NewMesh","ObjectProperty",4);if(!input)input=otsafety::FieldOf(set,"NewSkeletalMesh","ObjectProperty",4);
    const int bytes=otsafety::Params(set);const auto reinit=reflected::Boolean(set,"bReinitPose",bytes);
    if(!bytes||!input||(!reinit&&bytes!=4))return RejectRaw43(id,"mesh setter signature unavailable");
    auto live=[&](){return engine::World()==world&&engine::IsLive(pawn)&&engine::IsLive(body)&&engine::IsLive(master);};
    // Validate the candidate on an unregistered component first. It has no
    // animation blueprint, attachment, or gameplay physics registration.
    const auto probeClass=engine::FindClass("/Script/Engine.SkeletalMeshComponent");
    auto spawn=engine::FindFunction("/Script/Engine.GameplayStatics.SpawnObject");
    const auto spawnClass=otsafety::FieldOf(spawn,"ObjectClass","ClassProperty",4),spawnOuter=otsafety::FieldOf(spawn,"Outer","ObjectProperty",4),spawnReturn=otsafety::FieldOf(spawn,"ReturnValue","ObjectProperty",4);
    if(!probeClass||otsafety::Params(spawn)!=12||!spawnClass||spawnClass.off!=0||!spawnOuter||spawnOuter.off!=4||!spawnReturn||spawnReturn.off!=8||!live())return RejectRaw43(id,"probe creation unavailable");
    const auto probe=engine::SpawnObject(probeClass,pawn);
    if(!live()||!engine::IsLive(probe)||probe==body||probe==master||!engine::IsA(probe,"SkeletalMeshComponent")||(mem::ReadOr<uint8_t>(probe+0x70)&1))return RejectRaw43(id,"unregistered probe unavailable");
    auto probeSet=engine::FindFunctionOn(At<uint32_t>(probe,ObjectClass),"SetSkeletalMesh");
    auto probeInput=otsafety::FieldOf(probeSet,"NewMesh","ObjectProperty",4);if(!probeInput)probeInput=otsafety::FieldOf(probeSet,"NewSkeletalMesh","ObjectProperty",4);
    const auto probeBytes=otsafety::Params(probeSet);const auto probeReinit=reflected::Boolean(probeSet,"bReinitPose",probeBytes);
    if(!probeBytes||!probeInput||(!probeReinit&&probeBytes!=4))return RejectRaw43(id,"probe setter signature unavailable");
    const RawBoneReader43 a(probe),b(master);const bool parents=a.Parents()&&b.Parents();
    if(!a.Ready()||!b.Ready()||(!parents&&rig!=masterRig))return RejectRaw43(id,"reference-bone reflection unavailable");
    auto setProbe=[&](uintptr_t mesh){
        if(!live()||!engine::IsLive(probe))return false;
        alignas(8) unsigned char args[512]{};otsafety::Put(args,probeInput,static_cast<uint32_t>(mesh));
        if(probeReinit)reflected::Set(probeReinit,reinterpret_cast<uintptr_t>(args),false);
        engine::ProcessEvent(probe,probeSet,args);
        return live()&&engine::IsLive(probe)&&mem::ReadOr<uint32_t>(probe+SkinnedMeshSkeletalMesh)==mesh;
    };
    if(!setProbe(plan.rawMesh))return RejectRaw43(id,"probe mesh load refused");
    ot43::BoneMap masterBones,rawBones;
    const bool compatible=b.Read(master,world,parents,masterBones)&&a.Read(probe,world,parents,rawBones)&&ot43::Compatible(rawBones,masterBones,rig==masterRig,parents);
    // Release the probe's asset reference. Its unregistered UObject is GC-owned.
    setProbe(0);
    if(!compatible||!live())return RejectRaw43(id,"missing or incompatible reference bones");
    auto swapMesh=[&](uintptr_t mesh){
        if(!live()||!engine::IsLive(mesh))return false;
        // Same native material reset as authored part assembly: keep raw cooked
        // materials, not dynamic instances from the previous outfit.
        reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t)>(engine::Va(0x6c1da0))(pawn,body);
        if(!live())return false;
        alignas(8) unsigned char args[512]{};otsafety::Put(args,input,static_cast<uint32_t>(mesh));
        if(reinit)reflected::Set(reinit,reinterpret_cast<uintptr_t>(args),false);
        engine::ProcessEvent(body,set,args);
        return live()&&mem::ReadOr<uint32_t>(body+SkinnedMeshSkeletalMesh)==mesh;
    };
    auto rollback=[&](const char* reason){
        if(live()){
            swapMesh(original);
            if(live())reinterpret_cast<void(__thiscall*)(uintptr_t,int)>(engine::Va(0x86e7b0))(pawn,1);
        }
        return RejectRaw43(id,reason);
    };
    if(!swapMesh(plan.rawMesh))return rollback("native mesh setter refused candidate");
    if(!live()||weakGet(body+SkinnedMeshMasterPose,false)!=master||mem::ReadOr<uint32_t>(master+SkinnedMeshSkeletalMesh)!=masterMesh)return rollback("master changed during swap");
    if(!v.rawCombined&&(!plan.parts[0]||!HeroAccessoryAttached42(pawn,plan.parts[0],0)))return rollback("separate head attachment incompatible");
    // Full-body models already contain head geometry. Do not retain a duplicate
    // head or the base outfit's gear. Unregister only native character-part slots.
    for(int slot=v.rawCombined?0:2;slot<6;++slot){
        if(slot==1)continue;
        if(!live())return false;
        auto c=PartComponent(pawn,slot);if(c&&(mem::ReadOr<uint8_t>(c+0x70)&1))reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(0x15e3ea0))(c);
    }
    if(!live())return false;
    for(int slot=0;slot<6;++slot)if(RawSlotMismatch43(pawn,plan,v,slot))return rollback("raw render slots did not settle");
    LOG("hero43: raw applied %s (%zu mapped bones, combined=%d, sharedRig=%d)",id.c_str(),rawBones.size(),int(v.rawCombined),int(rig==masterRig));
    return true;
}
static std::set<std::string>& RejectedAccessories42(){
    static uintptr_t world=0;static std::set<std::string> rejected;
    const auto current=engine::World();if(current!=world){rejected.clear();world=current;}return rejected;
}
// These hooks and the renderer run on the game thread. Native outfit calls can
// synchronously dispatch selection callbacks; never continue using a previous
// preview after one of those callbacks replaced the selected item or pawn.
static std::set<std::string>& RejectedExact48(){
    static uintptr_t world=0;static std::set<std::string> rejected;
    const auto current=engine::World();if(current!=world){rejected.clear();world=current;}return rejected;
}
static ot47::PreviewEpoch g_previewEpoch47;
static void PreviewChanged47(){g_previewEpoch47.Changed(GetTickCount64());}
struct NativePreviewEdit47 {
    NativePreviewEdit47(){g_previewEpoch47.BeginNative(GetTickCount64());}
    ~NativePreviewEdit47(){g_previewEpoch47.EndNative(GetTickCount64());}
};
static bool EligibleVariant(const otvariants::Variant& v){return v.recruitable&&ot49::Allowed(v.body,v.head,v.accessory?v.accessory:L"",v.rawMesh?v.rawMesh:L"");}
static bool ApplyRecruitVariantExact(uintptr_t ps,uintptr_t pawn,uintptr_t heroType,const std::string& id,bool force=false,bool remote=false,bool* rebuilt=nullptr){
    if(!Hero27Layout()||!Hero28Layout()||!engine::IsLive(ps)||!engine::IsLive(pawn)||!engine::IsLive(heroType)||!engine::IsA(pawn,"FortPlayerPawn")||!engine::IsA(heroType,"FortHeroType"))return false;
    if(remote){
        if(ps!=pawn||engine::IsA(mem::ReadOr<uint32_t>(pawn+PawnPlayerState),"FortPlayerState")||
           !engine::IsLive(mem::ReadOr<uint32_t>(pawn+0xA00))||!mem::Readable(pawn+0xA04,0x3c))return false;
    }else if(!engine::IsA(ps,"FortPlayerState")||mem::ReadOr<uint32_t>(pawn+PawnPlayerState)!=ps)return false;
    const auto variant=otvariants::Find(id);if(!variant||!EligibleVariant(*variant))return false;
    if(RejectedExact48().count(id)||(variant->accessory&&RejectedAccessories42().count(id)))return false;
    if(variant->rawMesh&&(!RawHeroesEnabled43()||RejectedRaw43().count(id)))return false;
    std::string hero=engine::Name(heroType);std::transform(hero.begin(),hero.end(),hero.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    if(hero!=std::string("class_")+variant->hero&&hero!=variant->hero)return false;
    const auto world=engine::World();const auto epoch=g_previewEpoch47.Value();
    const bool frontend=engine::IsA(engine::GameState(),"FortGameStateFrontEnd");
    const auto pawnIndex=mem::ReadOr<int32_t>(pawn+ue::obj::Index,-1),pawnName=mem::ReadOr<int32_t>(pawn+ue::obj::Name,-1),pawnNumber=mem::ReadOr<int32_t>(pawn+ue::obj::NameNumber,-1);
    const auto current=[&](){return engine::World()==world&&(!frontend||g_previewEpoch47.Value()==epoch)&&engine::IsLive(pawn)&&engine::IsLive(ps)&&engine::IsLive(heroType)&&
        pawnIndex==mem::ReadOr<int32_t>(pawn+ue::obj::Index,-1)&&pawnName==mem::ReadOr<int32_t>(pawn+ue::obj::Name,-1)&&pawnNumber==mem::ReadOr<int32_t>(pawn+ue::obj::NameNumber,-1)&&
        (remote?ps==pawn:mem::ReadOr<uint32_t>(pawn+PawnPlayerState)==ps);};
    HeroPartPlan27 plan;
    if(!CachedHeroPartPlan(*variant,heroType,plan)){
        // Do not repeatedly log the same rejection on every mission maintenance tick.
        if(variant->rawMesh)return RejectRaw43(id,"authored anchor or raw asset incompatible/unavailable");
        static std::set<std::string> rejected;if(rejected.insert(id).second)LOG("hero27: rejected incompatible or unavailable outfit %s",id.c_str());return false;
    }
    if(!current())return false;
    const int genderOffset=remote?0xA04:PlayerStateGender,partsOffset=remote?0xA08:PlayerStateParts;
    const int colorOffset=remote?0xA20:0x3A8,swatchesOffset=remote?0xA28:PlayerStatePartSwatches;
    auto custom=mem::ReadOr<uint32_t>(ps+(remote?0xA00:PlayerStateCustomization));
    if(frontend&&(!engine::IsLive(custom)||!engine::IsA(custom,"CustomPlayerComponent")))return false;
    bool matches=At<uint8_t>(ps,genderOffset)==plan.gender&&At<uint8_t>(ps,genderOffset+1)==plan.shape;
    for(int i=0;i<6;++i)if(At<uint32_t>(ps,partsOffset+i*4)!=plan.parts[i]||(plan.rawMesh?RawSlotMismatch43(pawn,plan,*variant,i):PartMeshMismatch(pawn,plan.parts[i],i)))matches=false;
    for(int i=0;i<2;++i)if(plan.colors[i]&&At<uint32_t>(ps,colorOffset+i*4)!=plan.colors[i])matches=false;
    if(matches&&!force)return true;
    if(!current())return false;
    if(frontend)LOG("hero47: rebuilding %s pawn=%p",id.c_str(),reinterpret_cast<void*>(pawn));
    // Apply the entire appearance atomically, after compatibility preflight. No
    // old head, accessory, or color selection survives a change of hero.
    At<uint8_t>(ps,genderOffset)=plan.gender;At<uint8_t>(ps,genderOffset+1)=plan.shape;
    for(int i=0;i<6;++i){At<uint32_t>(ps,partsOffset+i*4)=plan.parts[i];At<uint32_t>(ps,swatchesOffset+i*4)=0;}
    for(int i=0;i<2;++i)At<uint32_t>(ps,colorOffset+i*4)=plan.colors[i];
    if(engine::IsLive(custom)&&engine::IsA(custom,"CustomPlayerComponent")){
        reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t,uintptr_t,uintptr_t)>(engine::Va(kSetReferences))(
            custom,ps+genderOffset,ps+genderOffset+1,ps+partsOffset,ps+colorOffset,ps+swatchesOffset);
        // Update 52: the user's crash at 006B0691 (null + 0x58) is inside
        // the selector at 006B0660. The plan already contains validated authored
        // swatches; do not invoke that unsafe native fallback for custom parts.
        if(!current()||!engine::IsLive(custom))return false;
    }
    if(!current())return false;
    // The native color selector may apply authored defaults. Reassert the
    // explicitly recruited swatch after that selection, before material refresh.
    if(variant->accessory&&variant->accessorySlot>=6){
        const auto channel=variant->accessorySlot-6;
        At<uint32_t>(ps,colorOffset+channel*4)=plan.colors[channel];
    }
    // Reset any old material overrides before the native part refresh, including
    // when an alternate head reuses the same body mesh. The native per-part
    // renderer calls this same reset helper when it changes meshes.
    for(int i=0;!frontend&&i<2;++i){if(!current())return false;auto c=PartComponent(pawn,i);if(c&&PartMesh(plan.parts[i]))
        reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t)>(engine::Va(0x6c1da0))(pawn,c);}
    if(!current())return false;
    if(frontend)LOG("hero47: native refresh %s",id.c_str());
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kRefreshBody))(pawn);
    // Native main refresh can retain a registered component for a null optional
    // part. Reconcile only the actual six native part components, not FX/weapon meshes.
    for(int i=0;i<6;++i){
        if(!current())return false;
        auto component=PartComponent(pawn,i);if(!component)continue;
        auto wanted=PartMesh(plan.parts[i]);
        if(wanted&&PartMeshMismatch(pawn,plan.parts[i],i)){
            reinterpret_cast<void(__thiscall*)(uintptr_t,int)>(engine::Va(0x86e7b0))(pawn,i);
        }else if(!wanted&&(mem::ReadOr<uint8_t>(component+0x70)&1)){
            // Same UnregisterComponent used by the original per-part renderer.
            reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(0x15e3ea0))(component);
        }
    }
    // Reapply authored colors after reconciliation in both paths; the remote
    // preview refresh can otherwise skip the native color application.
    if(engine::IsLive(custom)&&engine::IsA(custom,"CustomPlayerComponent"))for(int i=0;i<2;++i){
        if(!current()||!engine::IsLive(custom))return false;
        if(plan.rawMesh&&(i==1||variant->rawCombined))continue;
        auto c=PartComponent(pawn,i);if(!c||!PartMesh(plan.parts[i])||!(mem::ReadOr<uint8_t>(c+0x70)&1))continue;
        if(At<uint32_t>(ps,colorOffset)||At<uint32_t>(ps,colorOffset+4)){
            if(!PrepareHeroColorMaterials28(c))LOG("hero28: dynamic material setup unavailable/partial on slot %d for %s",i,id.c_str());
            if(!current()||!engine::IsLive(custom)||!engine::IsLive(c))return false;
            reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t)>(engine::Va(0x6c9830))(custom,c);
        }
    }
    // Native part refresh initially binds the master before setting the new
    // skeletal mesh. Rebuild the bone map only after the final meshes exist.
    auto master=mem::ReadOr<uint32_t>(pawn+0x284);
    if(engine::IsLive(master)&&engine::IsA(master,"SkeletalMeshComponent"))for(int i=0;i<2;++i){
        if(!current()||!engine::IsLive(master))return false;
        auto c=PartComponent(pawn,i);if(!c||!PartMesh(plan.parts[i])||!PartUsesMaster(plan.parts[i],i))continue;
        auto cls=At<uint32_t>(c,ObjectClass);auto fn=engine::FindFunctionOn(cls,"SetMasterPoseComponent");
        auto input=otsafety::FieldOf(fn,"NewMasterBoneComponent","ObjectProperty",4);
        const auto n=otsafety::Params(fn);if(!n||!input)continue;
        alignas(8) unsigned char args[512]{};otsafety::Put(args,input,static_cast<uint32_t>(master));
        // Detach/rebind if the original build does not expose a force flag.
        if(!otsafety::Flag(args,fn,"bForceUpdate",n,true)){
            otsafety::Put(args,input,uint32_t(0));engine::ProcessEvent(c,fn,args);
            if(!current()||!engine::IsLive(c)||!engine::IsLive(master))return false;
            otsafety::Put(args,input,static_cast<uint32_t>(master));
        }
        engine::ProcessEvent(c,fn,args);
        if(!current())return false;
    }
    if(!current())return false;
    if(!FixHeroHeadAttachment29(pawn,plan.parts[1],plan.parts[0]))return plan.rawMesh?RejectRaw43(id,"authored head attachment incompatible"):false;
    if(!current())return false;
    if(plan.rawMesh&&!ApplyRawMesh43(pawn,plan,*variant))return false;
    if(!current())return false;
    if(variant->accessory&&variant->accessorySlot<6&&!HeroAccessoryAttached42(pawn,plan.parts[variant->accessorySlot],variant->accessorySlot)){
        if(RejectedAccessories42().insert(id).second)LOG("hero42: rejected optional attachment %s",id.c_str());
        return false; // caller restores a compatible base outfit, not the failed accessory
    }
    if(!current())return false;
    LOG("hero29: %s variant=%s body=%s head=%s",remote?"preview":"assembled",id.c_str(),engine::Name(plan.parts[1]).c_str(),engine::Name(plan.parts[0]).c_str());
    CleanBrokenCosmetics(pawn,ot49::StandardSoldier(variant->body,variant->rawMesh!=nullptr));if(!current())return false;
    for(int i=0;i<6;++i)if((plan.rawMesh||i<2||(variant->accessory&&variant->accessorySlot==i))&&(plan.rawMesh?RawSlotMismatch43(pawn,plan,*variant,i):PartMeshMismatch(pawn,plan.parts[i],i))){
        static std::set<std::pair<std::string,int>> reported;
        if(reported.emplace(id,i).second)LOG("hero48: rendered slot %d differs for %s; rejecting exact appearance",i,id.c_str());
        if(variant->rawMesh)return RejectRaw43(id,"final visible slot mismatch");
        if(variant->accessory)RejectedAccessories42().insert(id);
        RejectedExact48().insert(id);
        return false;
    }
    if(rebuilt)*rebuilt=true;
    LOG("hero28: %s %s head=%s body=%s skin=%s hair=%s shape=%d separateHead=%d",remote?"preview":"assembled",id.c_str(),engine::Name(plan.parts[0]).c_str(),engine::Name(plan.parts[1]).c_str(),engine::Name(At<uint32_t>(ps,colorOffset)).c_str(),engine::Name(At<uint32_t>(ps,colorOffset+4)).c_str(),int(plan.shape),int(plan.parts[0]!=0&&!(plan.rawMesh&&variant->rawCombined)));
    if(frontend)LOG("hero47: rebuilt %s",id.c_str());
    return true;
}
// Resolve legacy and rejected appearances consistently in both rendering paths.
// Report the actual registered visible body mesh, not the requested part ID.
// This diagnostic is outside player data, shared with the local backend, and
// appended only for a newly observed requested/resolved/mesh combination.
static void ReportHeroRender45(uintptr_t pawn,const std::string& requested,const std::string& resolved){
    const auto c=PartComponent(pawn,1);
    if(!c||!(mem::ReadOr<uint8_t>(c+0x70)&1))return;
    const auto mesh=mem::ReadOr<uint32_t>(c+SkinnedMeshSkeletalMesh);
    if(!engine::IsLive(mesh)||!engine::IsA(mesh,"SkeletalMesh"))return;
    const auto name=engine::Name(mesh);
    const auto safe=[](const std::string& value){
        return !value.empty()&&value.size()<=256&&std::all_of(value.begin(),value.end(),[](unsigned char ch){return (ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='_';});
    };
    if(!safe(requested)||!safe(resolved)||!safe(name))return;
    const std::string line=requested+"|"+resolved+"|"+name;
    static std::set<std::string> written;
    if(written.count(line))return;
    static const auto file=[]()->std::filesystem::path{
        HMODULE self=nullptr;wchar_t path[MAX_PATH]{};
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ReportHeroRender45),&self))return {};
        const auto n=GetModuleFileNameW(self,path,MAX_PATH);if(!n||n>=MAX_PATH)return {};
        return std::filesystem::path(path).parent_path()/L"hero-render55.txt";
    }();
    if(file.empty())return;
    std::ofstream out(file,std::ios::app);if(!out)return;
    out<<line<<'\n';out.flush();if(!out)return;
    written.insert(line);
    LOG("hero45: requested=%s resolved=%s visibleBody=%s",requested.c_str(),resolved.c_str(),name.c_str());
}
static bool ApplyRecruitVariant(uintptr_t ps,uintptr_t pawn,uintptr_t heroType,const std::string& id,bool force=false,bool remote=false,bool* rebuilt=nullptr){
    if(id.empty()||!engine::IsLive(ps)||!engine::IsLive(pawn)||!engine::IsLive(heroType))return false;
    const auto selected=otvariants::Find(id);if(!selected)return false;
    const auto world=engine::World();const auto epoch=g_previewEpoch47.Value();
    const bool frontend=engine::IsA(engine::GameState(),"FortGameStateFrontEnd");
    const auto current=[&](){return engine::World()==world&&(!frontend||g_previewEpoch47.Value()==epoch)&&engine::IsLive(ps)&&engine::IsLive(pawn)&&engine::IsLive(heroType)&&(remote?ps==pawn:mem::ReadOr<uint32_t>(pawn+PawnPlayerState)==ps);};
    const auto apply=[&](const std::string& effective,bool rebuild){
        if(!current())return false;
        if(!ApplyRecruitVariantExact(ps,pawn,heroType,effective,rebuild,remote,rebuilt))return false;
        if(!current())return false;
        ReportHeroRender45(pawn,id,effective);
        return true;
    };
    const bool attemptedRaw=EligibleVariant(*selected)&&selected->rawMesh&&RawHeroesEnabled43()&&!RejectedRaw43().count(id);
    if(EligibleVariant(*selected)&&apply(id,force))return true;
    if(!current())return false;
    if(frontend){
        // Rejected preflight followed by a forced fallback rebuild caused the observed crash.
        // Leave the native exhibit intact for this selection rather than mutating it twice.
        LOG("hero54: rejected preview %s; no immediate fallback rebuild",id.c_str());
        ReportHeroRender45(pawn,id,"native");return false;
    }
    if(selected->rawMesh&&selected->rawFallback){
        // Restore the authored appearance in full once after a failed swap.
        // Already rejected raw IDs then take the normal no-rebuild fast path.
        force=force||attemptedRaw;
        if(apply(selected->rawFallback,force))return true;
    }
    if(selected->accessory){
        const auto suffix=id.rfind("__a");
        if(suffix!=std::string::npos){const auto base=id.substr(0,suffix);
            if(apply(base,force))return true;
        }
    }
    // First keep the requested body (and choose a compatible head). Then choose
    // a non-experimental outfit of the same class and gender. Never cross class.
    for(int pass=0;pass<2;++pass)for(const auto* entry:otvariants::BaseCatalog()){
        const auto& v=*entry;
        if(!current())return false;
        if(&v==selected||v.accessory||v.gender!=selected->gender||std::strcmp(v.hero,selected->hero)||!EligibleVariant(v))continue;
        const bool sameBody=std::wcscmp(v.body,selected->body)==0;
        if((pass==0&&!sameBody)||(pass==1&&(sameBody||v.prototype)))continue;
        if(apply(v.id,force))return true;
    }
    // All compatible substitutions failed. Record the visible native body if
    // available, so future recruitment cannot mistake this for a new model.
    if(current())ReportHeroRender45(pawn,id,"native");
    return false;
}
void ApplyHero(uintptr_t pc, uintptr_t pawn) {
    uintptr_t ps = pc ? At<uint32_t>(pc, PcPlayerState) : 0;
    if (!engine::IsA(ps, "FortPlayerState") || !engine::IsA(pawn, "FortPlayerPawn") || At<uint32_t>(pawn, PawnPlayerState) != ps)
        return;
    // RestartPlayer already resolved the hero (PS HeroId, the MCP defaultHeroId, else GameData.DefaultHero); the outfit
    // code reads the hero type without a null check, so anything that is not a FortHeroType falls back to the Commando.
    uintptr_t heroType = At<uint32_t>(ps, PlayerStateHeroType);
    if (!engine::IsA(heroType, "FortHeroType")) {
        heroType = engine::Load(kDefaultHero);
        if (!engine::IsA(heroType, "FortHeroType")) {
            LOG("player: no hero type to dress the pawn with");
            return;
        }
        At<uint32_t>(ps, PlayerStateHeroType) = static_cast<uint32_t>(heroType);
    }
    uint8_t& gender = At<uint8_t>(ps, PlayerStateGender);
    if (gender != 1 && gender != 2) gender = 1;
    // The frontend's own hero exhibit: SetReferences, PickBestOutfitForHero, then the pawn's body refresh. It uses the
    // customization component unchecked, so only with one.
    uintptr_t customization = At<uint32_t>(ps, PlayerStateCustomization);
    if (customization && engine::IsLive(customization)) {
        reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t, uintptr_t)>(engine::Va(kShowHero))(ps, pawn, heroType);
        if (!At<uint32_t>(ps, PlayerStateBodyPart)) {  // the exhibit is gated on a local controller: the same by hand
            reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t)>(engine::Va(kSetReferences))(
                customization, ps + PlayerStateGender, ps + PlayerStateGender + 1, ps + PlayerStateParts, ps + 0x3A8,
                ps + PlayerStatePartSwatches);
            reinterpret_cast<bool(__thiscall*)(uintptr_t, uintptr_t)>(engine::Va(kPickBestOutfit))(customization, heroType);
            reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kRefreshBody))(pawn);  // whatever PickBest returned
        }
    }
    // Some original classes (notably female Ninja) have no default outfit. A valid
    // saved part combination must get its chance before any stock Soldier fallback.
    if (!At<uint32_t>(ps, PlayerStateBodyPart) && ApplyRecruitVariant(ps,pawn,heroType,loadout::RecruitVariant(pc),true)) {
        FixEffectMeshes(pawn); return;
    }
    if (!At<uint32_t>(ps, PlayerStateBodyPart)) {
        std::string clsName=engine::Name(heroType);std::transform(clsName.begin(),clsName.end(),clsName.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        for(const auto* entry:otvariants::BaseCatalog()){
            const auto& v=*entry;
            if(v.gender!=gender||!EligibleVariant(v)||(clsName!=v.hero&&clsName!=std::string("class_")+v.hero))continue;
            if(ApplyRecruitVariantExact(ps,pawn,heroType,v.id,true)){
                const auto requested=loadout::RecruitVariant(pc);
                if(otvariants::Find(requested))ReportHeroRender45(pawn,requested,v.id);
                FixEffectMeshes(pawn);return;
            }
        }
        if(clsName!="class_commando"&&clsName!="commando"){LOG("player: no compatible original outfit for %s gender %d; preserving native pawn",clsName.c_str(),gender);return;}
        // No outfit came out: the Commando's own parts, written directly (the refresh tolerates no component).
        for (int i = 0; i < 6; i++) {
            At<uint32_t>(ps, PlayerStateParts + i * 4) = 0;
            At<uint32_t>(ps, PlayerStatePartSwatches + i * 4) = 0;
        }
        At<uint32_t>(ps, PlayerStateBodyPart) = static_cast<uint32_t>(engine::Load(kCommandoBody));
        At<uint32_t>(ps, PlayerStateCharmPart) = static_cast<uint32_t>(engine::Load(kCommandoCharm));
        gender = 1;
        At<uint8_t>(ps, PlayerStateGender + 1) = 2;  // body type Medium
        reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kRefreshBody))(pawn);
    }
    if(!ApplyRecruitVariant(ps,pawn,heroType,loadout::RecruitVariant(pc)))CleanBrokenCosmetics(pawn);
    LOG("player: hero %s, gender %d, body %s", engine::Describe(heroType).c_str(), gender,
        engine::Describe(At<uint32_t>(ps, PlayerStateBodyPart)).c_str());
    FixEffectMeshes(pawn);
}

void MaintainRecruitVariant(uintptr_t pc,uintptr_t pawn,ULONGLONG now){
    static ULONGLONG next=0;if(now<next||!engine::IsLive(pc)||!engine::IsLive(pawn))return;next=now+3000;
    auto ps=At<uint32_t>(pc,PcPlayerState);if(!engine::IsA(ps,"FortPlayerState"))return;
    auto cls=At<uint32_t>(pawn,ObjectClass);if(reflected::Get(reflected::Boolean(cls,"bIsDying",mem::ReadOr<int32_t>(cls+0x28)),pawn))return;
    auto id=loadout::RecruitVariant(pc);if(!id.empty())ApplyRecruitVariant(ps,pawn,At<uint32_t>(ps,PlayerStateHeroType),id);
}
// The exact native exhibit refresh calls ShowHero and reapplies the class's default parts.
// Track the refreshed preview and let the next safe frontend tick apply the saved variant.
static uintptr_t g_previewPawn=0,g_previewWorld=0,g_previewType=0,g_previewSelectionWorld=0,g_previewState=0;
static std::string g_previewSelected;
static bool g_previewDirty=false;
struct PreviewString{uint32_t data;int32_t num,max;};
static std::string PreviewStringValue(const PreviewString& str){
    if(!str.data||str.num<2||str.num>257||str.max<str.num||!mem::Readable(str.data,str.num*2))return {};
    char utf8[1024]{};int n=WideCharToMultiByte(CP_UTF8,0,reinterpret_cast<const wchar_t*>(str.data),str.num-1,utf8,sizeof(utf8),nullptr,nullptr);
    return n>0?ot22::HeroKey(std::string(utf8,n)):std::string{};
}
static bool PreviewWorldAllowed();
static std::string NativePreviewId(uintptr_t ctx){
    if(!PreviewWorldAllowed())return {};
    if(!engine::IsLive(ctx)||!engine::IsA(ctx,"FortHeroManagementContext"))return {};
    static const unsigned char expected[]={0x55,0x8b,0xec,0x83,0xec,0x18,0x89,0x4d,0xfc};
    auto fn=engine::Va(0x201e670);
    if(!mem::Readable(fn,sizeof(expected))||memcmp(reinterpret_cast<const void*>(fn),expected,sizeof(expected)))return {};
    // GetCurrentHeroID uses the actual selected item at +0x94, not +0xA8.
    auto item=mem::ReadOr<uint32_t>(ctx+0x94);if(!engine::IsLive(item)||!engine::IsA(item,"FortHero"))return {};
    PreviewString out{};bool ok=reinterpret_cast<bool(__thiscall*)(uintptr_t,PreviewString*)>(fn)(ctx,&out);
    std::string id=ok?PreviewStringValue(out):std::string{};if(out.data)engine::Free(reinterpret_cast<void*>(out.data));return id;
}
static void RememberPreviewId(const std::string& id){
    if(id.empty()||!PreviewWorldAllowed())return;
    if(g_previewSelectionWorld!=engine::World()||g_previewSelected!=id){g_previewSelected=id;g_previewSelectionWorld=engine::World();g_previewDirty=true;PreviewChanged47();LOG("player: actual native selected hero changed");}
}
using SelectHeroItemFn=bool(__thiscall*)(uintptr_t,uintptr_t);
static SelectHeroItemFn g_selectHeroItem=nullptr;
static bool __fastcall CapturePreviewItem(uintptr_t ctx,void*,uintptr_t item){
    NativePreviewEdit47 nativeEdit;
    bool result=g_selectHeroItem(ctx,item);
    if(engine::IsLive(ctx)&&engine::IsA(ctx,"FortHeroManagementContext")&&mem::ReadOr<uint32_t>(ctx+0x94)==item)
        RememberPreviewId(NativePreviewId(ctx));
    return result;
}
static bool __fastcall CapturePreviewGetter(uintptr_t ctx,void*,PreviewString* out){
    bool result=reinterpret_cast<bool(__thiscall*)(uintptr_t,PreviewString*)>(engine::Va(0x201e670))(ctx,out);
    if(result&&out&&mem::Readable(reinterpret_cast<uintptr_t>(out),sizeof(*out))&&engine::IsA(ctx,"FortHeroManagementContext"))RememberPreviewId(PreviewStringValue(*out));
    return result;
}
static uint64_t g_previewRefresh=0;
static int32_t g_previewIndex=-1,g_previewName=-1,g_previewNumber=-1;
static void __fastcall PreviewOutfitHook(uintptr_t ps,void*,uintptr_t pawn,uintptr_t type){
    NativePreviewEdit47 nativeEdit;
    reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t,uintptr_t)>(engine::Va(kShowHero))(ps,pawn,type);
    if(endzone::ReturnLoading()||!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn"))return;
    g_previewWorld=engine::World();g_previewPawn=pawn;g_previewType=type;g_previewState=ps;g_previewIndex=At<int32_t>(pawn,ue::obj::Index);
    g_previewName=At<int32_t>(pawn,ue::obj::Name);g_previewNumber=At<int32_t>(pawn,ue::obj::NameNumber);++g_previewRefresh;g_previewDirty=true;PreviewChanged47();
}

// APartyDisplayManager::SetHeroChoice creates the actual display pawn. Slot zero is
// PlayerState-backed (0x737010); other slots use AFortPlayerPawn's remote outfit
// data (0x858600). Capture the real UFortHero passed to those calls, not its name,
// class, or the unrelated active mission selection.
struct PartyPreviewBinding {
    uintptr_t pawn=0,world=0,type=0,item=0;
    int32_t index=-1,name=-1,number=-1,itemIndex=-1,itemName=-1,itemNumber=-1;
    uint64_t generation=0;
    std::string id,applied;
    bool fresh=true,reportedMissing=false;
};
static std::map<uintptr_t,PartyPreviewBinding> g_partyPreviews;
static uintptr_t g_partyPreviewWorld=0;
static bool PreviewWorldAllowed(){
    static uintptr_t observedWorld=0;
    static ULONGLONG readyAt=0;
    const auto world=engine::World();
    const auto now=GetTickCount64();
    if(endzone::ReturnLoading()||!world||!engine::IsA(engine::GameState(),"FortGameStateFrontEnd")||!engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")||lobby::LaunchPending()){
        observedWorld=0;readyAt=0;return false;
    }
    if(observedWorld!=world){observedWorld=world;readyAt=now+ot40::FrontendSettleMs;}
    return now>=readyAt;
}
// The stock frontend calls its class/gender idle montage *after* outfit setup
// (party display 0x73c9e1, exhibit 0x739132). Our asynchronous alternate
// outfit refresh can replace the master mesh and its animation instance later.
// Keep the successful U25 projection; replay the authored idle only for a
// genuine custom preview rebuild, never on a mission pawn or every scan.
struct PreviewAnimationBinding {
    uintptr_t store=0,type=0,animationInstance=0;
    int32_t index=-1,name=-1,number=-1;
    bool remote=false,valid=false;
    std::string variant;
    ot26::RenderStamp stamp{};
    ot26::IdleRetry idle;
    ULONGLONG retryAt=0,cosmeticAt=0;
};
static std::map<uintptr_t,PreviewAnimationBinding> g_previewAnimations;
static uintptr_t g_previewAnimationWorld=0;
static ot26::RenderStamp PreviewRenderStamp(uintptr_t store,uintptr_t pawn,bool remote){
    ot26::RenderStamp stamp{};
    const int parts=remote?0xA08:PlayerStateParts, swatches=remote?0xA28:PlayerStatePartSwatches;
    const int gender=remote?0xA04:PlayerStateGender;
    for(int i=0;i<6;++i){stamp[i]=mem::ReadOr<uint32_t>(store+parts+i*4);stamp[i+6]=mem::ReadOr<uint32_t>(store+swatches+i*4);}
    stamp[12]=mem::ReadOr<uint16_t>(store+gender);
    for(int i=0;i<6;++i){auto comp=PartComponent(pawn,i);stamp[13+i*3]=comp;
        if(comp){stamp[14+i*3]=mem::ReadOr<uint32_t>(comp+SkinnedMeshSkeletalMesh);stamp[15+i*3]=mem::ReadOr<uint8_t>(comp+0x70)&1;}}
    auto master=mem::ReadOr<uint32_t>(pawn+0x284);stamp[31]=master;
    if(engine::IsLive(master)&&engine::IsA(master,"SkeletalMeshComponent"))stamp[32]=mem::ReadOr<uint32_t>(master+SkinnedMeshSkeletalMesh);
    const int colors=remote?0xA20:0x3A8;stamp[33]=mem::ReadOr<uint32_t>(store+colors);stamp[34]=mem::ReadOr<uint32_t>(store+colors+4);
    return stamp;
}
static bool PreviewIdleSignatures(){
    const auto eq=[](uintptr_t va,const unsigned char* expected,size_t n){auto p=engine::Va(static_cast<uint32_t>(va));return mem::Readable(p,n)&&!memcmp(reinterpret_cast<const void*>(p),expected,n);};
    const unsigned char playback[]={0x8b,0x89,0x84,0x02,0,0,0x56,0x57};
    const unsigned char getter[]={0x8b,0x81,0xa8,0x05,0,0,0xc3};
    const unsigned char female[]={0x8b,0x8f,0x6c,0x07,0,0};
    const unsigned char male[]={0x8b,0x8f,0x68,0x07,0,0};
    return eq(0x825af0,playback,sizeof(playback))&&eq(0x164e920,getter,sizeof(getter))&&eq(0x73c9b2,female,sizeof(female))&&eq(0x73c9ba,male,sizeof(male));
}
static ot26::IdleResult PlayPreviewIdle(uintptr_t store,uintptr_t pawn,uintptr_t type,bool remote){
    if(!PreviewWorldAllowed()||!engine::IsLive(store)||!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn")||!engine::IsLive(type)||!engine::IsA(type,"FortHeroType"))return ot26::IdleResult::Rejected;
    static const bool signatures=PreviewIdleSignatures();if(!signatures){LOG("preview26: idle ABI signature mismatch");return ot26::IdleResult::Rejected;}
    const auto gender=mem::ReadOr<uint8_t>(store+(remote?0xA04:PlayerStateGender));
    if(gender!=1&&gender!=2)return ot26::IdleResult::Rejected;
    const auto montage=mem::ReadOr<uint32_t>(type+(gender==2?0x76c:0x768));
    if(!engine::IsLive(montage)||!engine::IsA(montage,"AnimMontage")){LOG("preview26: no authored idle montage for %s gender %d",engine::Name(type).c_str(),gender);return ot26::IdleResult::Rejected;}
    const auto mesh=mem::ReadOr<uint32_t>(pawn+0x284);
    if(!engine::IsLive(mesh)||!engine::IsA(mesh,"SkeletalMeshComponent"))return ot26::IdleResult::Retry;
    const auto anim=mem::ReadOr<uint32_t>(mesh+0x5a8);
    if(!engine::IsLive(anim)||!engine::IsA(anim,"AnimInstance"))return ot26::IdleResult::Retry;
    // Native Montage_Play compares AnimMontage.Skeleton (+0x1c) with the
    // AnimInstance's current skeleton (+0x20) before doing any playback.
    const auto wanted=mem::ReadOr<uint32_t>(montage+0x1c),actual=mem::ReadOr<uint32_t>(anim+0x20);
    if(!engine::IsLive(actual)||!engine::IsA(actual,"Skeleton"))return ot26::IdleResult::Retry;
    if(!engine::IsLive(wanted)||!engine::IsA(wanted,"Skeleton")||wanted!=actual){LOG("preview26: authored idle skeleton incompatible (%s)",engine::Name(montage).c_str());return ot26::IdleResult::Rejected;}
    // Use the very same native call and argument order as both frontend paths.
    // Montage_Play already blends out the previous montage in the same group.
    const auto duration=reinterpret_cast<float(__thiscall*)(uintptr_t,uintptr_t,float,uint32_t,uint32_t)>(engine::Va(0x825af0))(pawn,montage,1.f,0,0);
    if(!std::isfinite(duration)||duration<=0)return ot26::IdleResult::Retry;
    LOG("preview26: restored native %s idle %s (%.2fs)",gender==2?"female":"male",engine::Name(montage).c_str(),duration);
    return ot26::IdleResult::Played;
}
// Only drive the selected exhibit. Use the same verified montage ABI and rig
// checks as the authored hero pose, and never touch mission pawns.
static std::string g_localEmote50;static uintptr_t g_localEmoteWorld50=0;static ULONGLONG g_localEmoteAt50=0;
bool QueueHeroEmote50(const std::string& text){
    if(!PreviewWorldAllowed()||!backend::LocalAddress())return false;
    const auto first=text.find_first_not_of(" \t\r\n"), last=text.find_last_not_of(" \t\r\n");
    if(first==std::string::npos)return false;
    std::string command=text.substr(first,last-first+1);std::transform(command.begin(),command.end(),command.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    if(command!="/dance"&&command!="/ridethepony")return false;
    const auto now=GetTickCount64();const auto kind=command.substr(1);
    if(g_localEmoteWorld50==engine::World()&&now-g_localEmoteAt50<1200&&g_localEmote50.find(":"+kind)!=std::string::npos)return true;
    g_localEmoteWorld50=engine::World();g_localEmoteAt50=now;g_localEmote50="local50-"+std::to_string(now)+":"+kind;
    LOG("hero50: queued local preview command %s",command.c_str());return true;
}
static void PreviewEmote49(uintptr_t store,uintptr_t pawn,uintptr_t type,const std::string& request,bool remote=false){
    struct Active {uintptr_t world=0,pawn=0,store=0,type=0;uint64_t epoch=0;ULONGLONG until=0,lastPlayed=0;std::string consumed,kind;};
    static Active state;
    if(!PreviewWorldAllowed()||!g_previewEpoch47.Ready(GetTickCount64())||!engine::IsLive(pawn)||!engine::IsLive(store)||!engine::IsLive(type))return;
    const auto world=engine::World();const auto epoch=g_previewEpoch47.Value();const auto now=GetTickCount64();
    if(state.world!=world){state=Active{};state.world=world;}
    if(state.until&&(state.pawn!=pawn||state.store!=store||state.type!=type||state.epoch!=epoch))state.until=0;
    if(state.until&&now>=state.until){state.until=0;const auto restored=PlayPreviewIdle(store,pawn,type,remote);if(restored==ot26::IdleResult::Retry){auto it=g_previewAnimations.find(pawn);if(it!=g_previewAnimations.end())it->second.idle.Schedule(now);}if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;}
    if(request.empty()||request==state.consumed||state.until)return;
    const auto sep=request.rfind(':');if(sep==std::string::npos)return;
    const auto kind=request.substr(sep+1);const wchar_t* path=nullptr;
    if(kind=="dance")path=L"/Game/Animation/Game/MainPlayer/Montages/Emotes/Emote_DanceMoves.Emote_DanceMoves";
    else if(kind=="ridethepony")path=L"/Game/Animation/Game/MainPlayer/Montages/Emotes/Emote_RideThePony.Emote_RideThePony";
    else return;
    // A native chat submit and its XMPP echo may deliver the same command.
    if(state.kind==kind&&state.lastPlayed&&now-state.lastPlayed<3000){state.consumed=request;return;}
    static const bool verified=PreviewIdleSignatures();if(!verified){state.consumed=request;return;}
    const auto montage=engine::Load(path);
    if(engine::World()!=world||g_previewEpoch47.Value()!=epoch||!engine::IsLive(pawn)||!engine::IsLive(store)||!engine::IsLive(type))return;
    const auto mesh=mem::ReadOr<uint32_t>(pawn+0x284);
    const auto anim=engine::IsLive(mesh)&&engine::IsA(mesh,"SkeletalMeshComponent")?mem::ReadOr<uint32_t>(mesh+0x5a8):0;
    if(!engine::IsLive(anim)||!engine::IsA(anim,"AnimInstance")||!engine::IsLive(montage)||!engine::IsA(montage,"AnimMontage")){static ULONGLONG next=0;if(now>=next){next=now+3000;LOG("hero50: preview emote waiting for asset/animation instance");}return;}
    const auto skeleton=mem::ReadOr<uint32_t>(montage+0x1c);
    if(!engine::IsLive(skeleton)||!engine::IsA(skeleton,"Skeleton")||skeleton!=mem::ReadOr<uint32_t>(anim+0x20)){state.consumed=request;LOG("hero50: %s montage rig incompatible; retaining authored pose",kind.c_str());return;}
    const auto duration=reinterpret_cast<float(__thiscall*)(uintptr_t,uintptr_t,float,uint32_t,uint32_t)>(engine::Va(0x825af0))(pawn,montage,1.f,0,0);
    if(engine::World()!=world||g_previewEpoch47.Value()!=epoch||!engine::IsLive(pawn)||!std::isfinite(duration)||duration<=0)return;
    const auto binding=g_previewAnimations.find(pawn);if(binding!=g_previewAnimations.end())binding->second.idle.Cancel();
    state.consumed=request;state.kind=kind;state.lastPlayed=now;state.pawn=pawn;state.store=store;state.type=type;state.epoch=epoch;state.until=now+static_cast<ULONGLONG>(std::min(duration,60.f)*1000.f);
    LOG("hero50: preview %s playing %.2fs; authored pose will be restored",kind.c_str(),duration);
}
static bool ApplyPreviewRecruitVariant(uintptr_t store,uintptr_t pawn,uintptr_t type,const std::string& variant,bool force=false,bool remote=false){
    if(!PreviewWorldAllowed()||!g_previewEpoch47.Ready(GetTickCount64())||!engine::IsLive(pawn)||!engine::IsLive(store)||!engine::IsLive(type))return false;
    const auto world=engine::World();const auto epoch=g_previewEpoch47.Value();
    if(g_previewAnimationWorld!=world){g_previewAnimations.clear();g_previewAnimationWorld=world;}
    // Bound the preview-only cache; pointer reuse must not retain an old animation state.
    for(auto it=g_previewAnimations.begin();it!=g_previewAnimations.end();){if(!engine::IsLive(it->first))it=g_previewAnimations.erase(it);else ++it;}
    auto& b=g_previewAnimations[pawn];const auto index=At<int32_t>(pawn,ue::obj::Index),name=At<int32_t>(pawn,ue::obj::Name),number=At<int32_t>(pawn,ue::obj::NameNumber);
    if(b.store!=store||b.type!=type||b.index!=index||b.name!=name||b.number!=number||b.remote!=remote||b.variant!=variant){
        b=PreviewAnimationBinding{};b.store=store;b.type=type;b.index=index;b.name=name;b.number=number;b.remote=remote;b.variant=variant;
    }
    auto before=PreviewRenderStamp(store,pawn,remote);
    const int partOffset=remote?0xA08:PlayerStateParts;
    if(!HeroPairAllowed29(mem::ReadOr<uint32_t>(store+partOffset+4),mem::ReadOr<uint32_t>(store+partOffset)))b.valid=false;
    // Some original parts have no one-to-one visible mesh (merged/variant meshes).
    // Remember the actual post-refresh render, so a stable mismatch doesn't
    // reinitialize the skeleton, idle montage and FX once a second forever.
    if(ot26::NeedsRebuild(b.valid,b.stamp,before)){
        auto retryNow=GetTickCount64();if(retryNow<b.retryAt)return false;
        bool rebuilt=false;
        if(!ApplyRecruitVariant(store,pawn,type,variant,force||!b.valid,remote,&rebuilt)){b.valid=false;b.idle.Cancel();b.retryAt=UINT64_MAX;return false;}
        b.retryAt=0;
        if(!PreviewWorldAllowed()||engine::World()!=world||g_previewEpoch47.Value()!=epoch||!engine::IsLive(pawn)||!engine::IsLive(store))return false;
        b.stamp=PreviewRenderStamp(store,pawn,remote);b.valid=true;
        if(rebuilt){b.idle.Schedule(GetTickCount64());b.idle.next+=250;}
    }
    const auto now=GetTickCount64();
    if(now>=b.cosmeticAt){
        b.cosmeticAt=now+2500;
        const auto actualBody=engine::Name(mem::ReadOr<uint32_t>(store+partOffset+4));
        const auto selected=otvariants::Find(variant);
        CleanBrokenCosmetics(pawn,actualBody=="M_Med_Soldier_01"&&(!selected||!selected->rawMesh));
        if(engine::World()!=world||g_previewEpoch47.Value()!=epoch||!engine::IsLive(pawn)||!engine::IsLive(store))return false;
    }
    const auto master=mem::ReadOr<uint32_t>(pawn+0x284);
    const auto instance=engine::IsLive(master)&&engine::IsA(master,"SkeletalMeshComponent")?mem::ReadOr<uint32_t>(master+0x5a8):0;
    if(engine::IsLive(instance)&&engine::IsA(instance,"AnimInstance")){
        if(b.animationInstance&&b.animationInstance!=instance&&!b.idle.Pending())b.idle.Schedule(now);
        b.animationInstance=instance;
    }
    if(b.idle.Due(now)){
        const auto result=PlayPreviewIdle(store,pawn,type,remote);
        if(engine::World()!=world||g_previewEpoch47.Value()!=epoch||!engine::IsLive(pawn)||!engine::IsLive(store))return false;
        b.idle.Finish(now,result);
        if(result==ot26::IdleResult::Retry&&!b.idle.Pending())LOG("preview26: native idle not ready after bounded retries; retaining native animation graph");
    }
    return true;
}
static bool PreviewIdentity(const PartyPreviewBinding& b){
    return b.world==engine::World()&&engine::IsLive(b.pawn)&&engine::IsA(b.pawn,"FortPlayerPawn")&&
        b.index==At<int32_t>(b.pawn,ue::obj::Index)&&b.name==At<int32_t>(b.pawn,ue::obj::Name)&&
        b.number==At<int32_t>(b.pawn,ue::obj::NameNumber)&&engine::IsLive(b.type)&&engine::IsA(b.type,"FortHeroType")&&
        engine::IsLive(b.item)&&engine::IsA(b.item,"FortHero")&&b.itemIndex==mem::ReadOr<int32_t>(b.item+ue::obj::Index,-1)&&
        b.itemName==mem::ReadOr<int32_t>(b.item+ue::obj::Name,-1)&&b.itemNumber==mem::ReadOr<int32_t>(b.item+ue::obj::NameNumber,-1);
}
static bool ReadPreviewHero(uintptr_t item,std::string& id,uintptr_t& type){
    // The original GetCurrentHeroID calls the item's vtable +0x1C0 with an
    // FString output, and native remote setup calls +0x174 for the hero type.
    // Validate the live hero object and both function pointers before invoking.
    if(!engine::IsLive(item)||!engine::IsA(item,"FortHero"))return false;
    const auto vt=mem::ReadOr<uint32_t>(item);
    const auto getType=mem::ReadOr<uint32_t>(vt+0x174),getId=mem::ReadOr<uint32_t>(vt+0x1c0);
    const auto inText=[](uintptr_t f){return f>=engine::Va(0x401000)&&f<engine::Va(0x2638990)&&mem::Readable(f,1);};
    if(!vt||!inText(getType)||!inText(getId))return false;
    type=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(getType)(item);
    if(!engine::IsLive(type)||!engine::IsA(type,"FortHeroType")||!engine::IsLive(item)||mem::ReadOr<uint32_t>(item)!=vt)return false;
    PreviewString out{};
    reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,PreviewString*)>(getId)(item,&out);
    id=PreviewStringValue(out);if(out.data)engine::Free(reinterpret_cast<void*>(out.data));
    return !id.empty();
}
static void BindPartyPreview(uintptr_t pawn,uintptr_t item){
    if(!PreviewWorldAllowed()||!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn"))return;
    const auto world=engine::World();
    if(g_partyPreviewWorld!=world){g_partyPreviews.clear();g_partyPreviewWorld=world;}
    std::string id;uintptr_t type=0;
    if(!ReadPreviewHero(item,id,type)){
        g_partyPreviews.erase(pawn);PreviewChanged47();
        LOG("preview25: display item unresolved (%s)",engine::IsLive(item)?engine::Describe(item).c_str():"not live");return;
    }
    if(world!=engine::World()||!engine::IsLive(pawn)||!engine::IsLive(item))return;
    PreviewChanged47();
    PartyPreviewBinding b; b.pawn=pawn;b.world=world;b.type=type;b.item=item;b.index=At<int32_t>(pawn,ue::obj::Index);
    b.name=At<int32_t>(pawn,ue::obj::Name);b.number=At<int32_t>(pawn,ue::obj::NameNumber);b.id=id;
    b.itemIndex=mem::ReadOr<int32_t>(item+ue::obj::Index,-1);b.itemName=mem::ReadOr<int32_t>(item+ue::obj::Name,-1);b.itemNumber=mem::ReadOr<int32_t>(item+ue::obj::NameNumber,-1);
    b.generation=g_previewEpoch47.Value();g_partyPreviews[pawn]=std::move(b);g_previewDirty=true;
    LOG("preview25: captured native display pawn, hero ID length=%zu, class=%s",id.size(),engine::Name(type).c_str());
}
static void __fastcall PartyLocalOutfit(uintptr_t manager,void*,uintptr_t pawn,uintptr_t item){
    NativePreviewEdit47 nativeEdit;
    reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t,uintptr_t)>(engine::Va(0x737010))(manager,pawn,item);
    BindPartyPreview(pawn,item);
}
static void __fastcall PartyRemoteOutfit(uintptr_t pawn,void*,uintptr_t item){
    NativePreviewEdit47 nativeEdit;
    reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t)>(engine::Va(0x858600))(pawn,item);
    BindPartyPreview(pawn,item);
}
// Recover previews that were created before our game-thread callsite hooks were installed.
// Native GetHeroPlayerPawnByIndex uses map at +0x25C, 0x3C-byte records, pawn +4.
// The corresponding SetHeroChoice path stores its weak UFortHero at record value +0x24.
// Recovery discovery is incremental. Native selection hooks still bind immediately.
namespace {
struct PreviewScan32 {
    uintptr_t world=0; int32_t cursor=0,limit=0; ULONGLONG next=0;
    std::map<uintptr_t,int> classes;
    std::array<std::vector<uintptr_t>,5> found,building;
};
PreviewScan32 g_previewScan32;
const char* const kPreviewClasses32[]={"PartyDisplayManager","FortHeroExhibitActor","FortHeroManagementContext","Hero_Management_C","HeroInfoWidget_C"};
void StepPreviewScan32(uintptr_t world,ULONGLONG now){
    auto& s=g_previewScan32;
    if(s.world!=world){s=PreviewScan32{};s.world=world;}
    if(!world||now<s.next)return;
    std::lock_guard<std::recursive_mutex> lock(engine::Lock());
    ue::Refresh();
    if(s.cursor==0){s.limit=ue::g.numObjects;s.classes.clear();for(auto& v:s.building)v.clear();}
    LARGE_INTEGER start{},freq{},end{};QueryPerformanceCounter(&start);QueryPerformanceFrequency(&freq);
    for(int count=0;count<4096&&s.cursor<s.limit&&s.cursor<ue::g.numObjects;++count){
        auto o=ue::ObjectAt(s.cursor++);
        if(o){auto cls=mem::ReadOr<uint32_t>(o+ue::obj::Class);auto it=s.classes.find(cls);
            if(it==s.classes.end()){int kind=-1;for(int k=0;k<5;++k)if(ue::IsA(o,kPreviewClasses32[k])){kind=k;break;}it=s.classes.emplace(cls,kind).first;}
            if(it->second>=0&&engine::IsLive(o)&&ue::ObjectName(o).rfind("Default__",0)!=0){
                auto& v=s.building[it->second];if(v.size()<128)v.push_back(o);
                auto& live=s.found[it->second];if(live.size()<128&&std::find(live.begin(),live.end(),o)==live.end()){live.push_back(o);g_previewDirty=true;}
            }
        }
        if((count&63)==63){QueryPerformanceCounter(&end);if(freq.QuadPart>0&&(end.QuadPart-start.QuadPart)*1000.0/freq.QuadPart>=1.0)break;}
    }
    if(s.cursor>=s.limit||s.cursor>=ue::g.numObjects){s.found.swap(s.building);s.cursor=0;s.next=now+5000;}
}
const std::vector<uintptr_t>& PreviewObjects32(int kind){return g_previewScan32.found[kind];}
}
static void DiscoverPartyPreviews(uintptr_t world){
    if(g_partyPreviewWorld!=world){g_partyPreviews.clear();g_partyPreviewWorld=world;}
    if(!PreviewWorldAllowed())return;
    auto getPawn=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,int32_t)>(engine::Va(0x72aba0));
    auto lookup=reinterpret_cast<void*(__thiscall*)(uintptr_t,int32_t*,int32_t)>(engine::Va(0x7278a0));
    auto weakGet=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,bool)>(engine::Va(kWeakGet));
    for(auto manager:PreviewObjects32(0)){
        if(!engine::IsLive(manager)||!engine::IsA(manager,"PartyDisplayManager"))continue;
        int count=mem::ReadOr<int32_t>(manager+0x244);
        if(count<1||count>32)continue;
        for(int slot=0;slot<count;++slot){
            auto pawn=getPawn(manager,slot);
            if(!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn"))continue;
            auto previous=g_partyPreviews.find(pawn);
            if(previous!=g_partyPreviews.end()&&PreviewIdentity(previous->second))continue;
            int32_t index=-1;lookup(manager+0x25c,&index,slot);
            auto records=mem::ReadOr<uint32_t>(manager+0x25c);
            if(!records||index<0||index>=1024)continue;
            auto record=records+static_cast<uintptr_t>(index)*0x3c;
            if(!mem::Readable(record,0x3c)||mem::ReadOr<uint32_t>(record+4)!=pawn)continue;
            auto item=weakGet(record+0x28,false);
            if(!engine::IsLive(item)||!engine::IsA(item,"FortHero"))continue;
            // In the remote branch, the pawn's own weak item must agree with the
            // manager. This avoids applying an asynchronously requested outfit to an old pawn.
            if(slot!=0&&weakGet(pawn+0x9f8,false)!=item)continue;
            BindPartyPreview(pawn,item);
        }
    }
}
static void RenderPartyPreviews(const std::map<std::string,std::string>& ids,uintptr_t world){
    if(!PreviewWorldAllowed()||!g_previewEpoch47.Ready(GetTickCount64()))return;
    if(g_partyPreviewWorld!=world){g_partyPreviews.clear();g_partyPreviewWorld=world;return;}
    // Native calls can erase/rebind the map synchronously. Take a copy of each
    // binding, and commit only if its generation is still the same.
    std::vector<uintptr_t> pawns;for(const auto& entry:g_partyPreviews)pawns.push_back(entry.first);
    for(auto pawn:pawns){
        if(engine::World()!=world||!g_previewEpoch47.Ready(GetTickCount64()))return;
        const auto initial=g_partyPreviews.find(pawn);if(initial==g_partyPreviews.end())continue;
        auto b=initial->second;const auto epoch=g_previewEpoch47.Value();
        if(!PreviewIdentity(b)){g_partyPreviews.erase(pawn);g_previewAnimations.erase(pawn);continue;}
        auto found=ids.find(b.id);
        if(found==ids.end()){if(!b.reportedMissing){LOG("preview25: exact display item ID not in local appearance map (length=%zu, map entries=%zu)",b.id.size(),ids.size());initial->second.reportedMissing=true;}continue;}
        initial->second.reportedMissing=false;
        if(found->second=="default"){g_previewAnimations.erase(pawn);initial->second.applied="default";initial->second.fresh=false;continue;}
        auto ps=mem::ReadOr<uint32_t>(pawn+PawnPlayerState);if(ps&&!engine::IsLive(ps))continue;
        bool remote=!engine::IsA(ps,"FortPlayerState");
        if(remote){
            auto item=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,bool)>(engine::Va(kWeakGet))(pawn+0x9f8,false);
            if(item!=b.item){g_partyPreviews.erase(pawn);continue;}
        }
        if(!PreviewIdentity(b)||g_previewEpoch47.Value()!=epoch)return;
        const bool changed=b.fresh||b.applied!=found->second;
        const auto store=remote?pawn:ps;
        if(ApplyPreviewRecruitVariant(store,pawn,b.type,found->second,changed,remote)){
            auto current=g_partyPreviews.find(pawn);
            if(engine::World()!=world||g_previewEpoch47.Value()!=epoch||current==g_partyPreviews.end()||current->second.generation!=b.generation||!PreviewIdentity(b)||!engine::IsLive(store))return;
            if(changed){const int parts=remote?0xA08:PlayerStateParts;
                LOG("preview25: rendered %s display with saved appearance %s; head=%s body=%s",remote?"remote":"local",found->second.c_str(),engine::Name(At<uint32_t>(store,parts)).c_str(),engine::Name(At<uint32_t>(store,parts+4)).c_str());}
            current->second.applied=found->second;current->second.fresh=false;
        }
    }
}
// OT6.5 cooked Hero_Management export #198 proves GetEmptyHeroSlots
// returns TArray<EmptyHeroSlot>, not int32. HeroListRecruitWidget imports
// EmptyHeroSlot.Type, NumAvailable, bHasMale and bHasFemale. Verify the
// runtime struct layout before touching the returned engine-owned TArray.
using HeroSlotsExec48=void(__thiscall*)(uintptr_t,void*,void*);
static HeroSlotsExec48 g_heroSlotsExec48=nullptr;
static uintptr_t g_heroSlotsFunction49=0;
static bool g_heroSlotsObserved49=false;
static std::array<uintptr_t,4> g_slotTypes50{};
static int g_slotClassMask50=0;
static uintptr_t g_slotWorld50=0;
// Cache the original class/gender rows while the native widget still has space.
struct SlotSeed51 { bool male=false, female=false; };
static std::map<uintptr_t,SlotSeed51> g_slotSeeds51;
static uintptr_t g_seedWorld51=0;
struct HeroSlotLayout50 {
    otsafety::Field ret,type,available;
    reflected::BoolField male,female;
    int stride=0;
    explicit operator bool()const{return ret&&type&&available&&male&&female&&stride>0;}
};
static HeroSlotLayout50 ReadHeroSlotLayout50(uintptr_t fn){
    HeroSlotLayout50 layout;
    layout.ret=otsafety::FieldOf(fn,"ReturnValue","ArrayProperty",12);
    if(!layout.ret)return {};
    // Resolve the actual reflected links by identity, not a single guessed
    // property-tail offset. Fail closed if there is more than one candidate.
    uintptr_t inner=0,st=0;
    for(int off=0x40;off<=0x58;off+=4){
        auto p=mem::ReadOr<uint32_t>(layout.ret.prop+off);
        if(!engine::IsLive(p)||!engine::IsA(p,"StructProperty"))continue;
        for(int so=0x40;so<=0x58;so+=4){
            auto s=mem::ReadOr<uint32_t>(p+so);
            if(!engine::IsLive(s)||!engine::IsA(s,"ScriptStruct")||engine::Name(s)!="EmptyHeroSlot")continue;
            if((inner&&inner!=p)||(st&&st!=s))return {};
            inner=p;st=s;
        }
    }
    if(!inner||!st){static bool logged=false;if(!logged){logged=true;LOG("hero52: no verified StructProperty -> EmptyHeroSlot link");for(int off=0x40;off<=0x58;off+=4){auto candidate=mem::ReadOr<uint32_t>(layout.ret.prop+off);if(engine::IsLive(candidate))LOG("hero52: array metadata +%02x %s",off,engine::Describe(candidate).c_str());}}return {};}
    layout.stride=mem::ReadOr<int32_t>(inner+0x24);
    const int size=mem::ReadOr<int32_t>(st+0x28);
    // Element size may include tail alignment padding.
    if(layout.stride<10||layout.stride>64||size<10||size>layout.stride||layout.stride-size>3){static bool logged=false;if(!logged){logged=true;LOG("hero52: rejected slot stride=%d size=%d",layout.stride,size);}return {};}
    layout.type=otsafety::FieldOf(st,"Type","ObjectProperty",4);
    layout.available=otsafety::FieldOf(st,"NumAvailable","IntProperty",4);
    layout.male=reflected::Boolean(st,"bHasMale",layout.stride);
    layout.female=reflected::Boolean(st,"bHasFemale",layout.stride);
    if(!layout){static bool logged=false;if(!logged){logged=true;LOG("hero52: slot stride=%d structSize=%d Type=%d NumAvailable=%d Male=%d Female=%d",layout.stride,size,!!layout.type,!!layout.available,!!layout.male,!!layout.female);}return {};}
    // Reject a version with any nontrivial extra field; zero-initializing an
    // unknown FString, array, weak pointer, etc. would not be safe.
    unsigned n=0;std::set<std::string> names;
    for(auto f=mem::ReadOr<uint32_t>(st+0x24);f;f=mem::ReadOr<uint32_t>(f+0x1c)){
        if(++n>4||!engine::IsLive(f))return {};
        names.insert(engine::Name(f));
    }
    if(names!=std::set<std::string>{"Type","NumAvailable","bHasMale","bHasFemale"})return {};
    return layout;
}
static void NormalizeHeroSlots50(uintptr_t context,void* result){
    if(!result||endzone::ReturnLoading()||!engine::IsA(engine::GameState(),"FortGameStateFrontEnd")||!backend::LocalAddress()||!engine::IsLive(context)||!engine::IsA(context,"FortHeroManagementContext"))return;
    const auto layout=ReadHeroSlotLayout50(g_heroSlotsFunction49);if(!layout)return;
    auto& array=*static_cast<engine::TArray*>(result);
    if(array.max>0&&array.max<=128&&array.data&&!mem::Readable(array.data,static_cast<size_t>(array.max)*layout.stride))mem::Snapshot();
    if(array.num<0||array.num>32||array.max<array.num||array.max>128||(array.max&&(!array.data||!mem::Readable(array.data,static_cast<size_t>(array.max)*layout.stride))))return;
    const auto world=engine::World();
    if(g_seedWorld51!=world){g_seedWorld51=world;g_slotSeeds51.clear();}
    const int before=array.num;bool changed=false;
    std::set<uintptr_t> present;
    for(int i=0;i<array.num;++i){
        auto slot=array.data+static_cast<uintptr_t>(i)*layout.stride;
        const auto type=mem::ReadOr<uint32_t>(slot+layout.type.off);
        if(!engine::IsLive(type)||!engine::IsA(type,"FortHeroType"))return;
        present.insert(type);
        const SlotSeed51 seed{reflected::Get(layout.male,slot),reflected::Get(layout.female,slot)};
        if(seed.male||seed.female)g_slotSeeds51[type]=seed;
        auto& available=At<int32_t>(slot,layout.available.off);
        const int n=ot49::AvailableSlots(available);changed|=n!=available;available=n;
    }
    // When the client returns an empty list (five heroes), reconstruct the
    // missing rows from the backend's built/unlocked classes, using their
    // original FortHeroType assets and the real native gender fields.
    if(g_slotWorld50==engine::World())for(size_t i=0;i<g_slotTypes50.size();++i){
        const auto type=g_slotTypes50[i];
        if(!(g_slotClassMask50&(1<<i))||present.count(type)||!engine::IsLive(type)||!engine::IsA(type,"FortHeroType"))continue;
        auto cls=At<uint32_t>(type,ObjectClass);
        auto male=otsafety::FieldOf(cls,"Outfits_Male","ArrayProperty",12),female=otsafety::FieldOf(cls,"Outfits_Female","ArrayProperty",12);
        int maleCount=male?mem::ReadOr<int32_t>(type+male.off+4):0;
        int femaleCount=female?mem::ReadOr<int32_t>(type+female.off+4):0;
        const auto seed=g_slotSeeds51.find(type);
        if(seed!=g_slotSeeds51.end()){maleCount=seed->second.male;femaleCount=seed->second.female;}
        else if(!male||!female){maleCount=1;femaleCount=1;} // backend mask already authorizes this original class
        if(maleCount<0||maleCount>128||femaleCount<0||femaleCount>128||(!maleCount&&!femaleCount))continue;
        alignas(8) unsigned char slot[64]{};
        std::memcpy(slot+layout.type.off,&type,4);const int32_t count=1;std::memcpy(slot+layout.available.off,&count,4);
        reflected::Set(layout.male,reinterpret_cast<uintptr_t>(slot),maleCount>0);
        reflected::Set(layout.female,reinterpret_cast<uintptr_t>(slot),femaleCount>0);
        if(!engine::Append(array,slot,layout.stride))break;
        present.insert(type);changed=true;
    }
    g_heroSlotsObserved49=true;
    static int lastBefore=-1,lastAfter=-1;static bool lastChanged=false;
    if(before!=lastBefore||array.num!=lastAfter||changed!=lastChanged){lastBefore=before;lastAfter=array.num;lastChanged=changed;
        LOG("hero50: GetEmptyHeroSlots TArray<EmptyHeroSlot> %d -> %d; classMask=%d stride=%d",before,array.num,g_slotClassMask50,layout.stride);}
}
static void __fastcall ExecEmptyHeroSlots48(uintptr_t context,void*,void* stack,void* result){
    g_heroSlotsExec48(context,stack,result);
    NormalizeHeroSlots50(context,result);
}
void AfterHeroSlots49(uintptr_t context,uintptr_t function,void* params){
    if(!params||!engine::IsLive(function)||!engine::IsLive(context)||!engine::IsA(context,"FortHeroManagementContext"))return;
    const auto layout=ReadHeroSlotLayout50(function);if(!layout)return;
    g_heroSlotsFunction49=function;
    NormalizeHeroSlots50(context,static_cast<unsigned char*>(params)+layout.ret.off);
}
static void InstallHeroSlots48(uintptr_t context=0){
    static ULONGLONG retry=0;const auto now=GetTickCount64();
    if(g_heroSlotsExec48&&engine::IsLive(g_heroSlotsFunction49)&&mem::ReadOr<uint32_t>(g_heroSlotsFunction49+0x74)==reinterpret_cast<uintptr_t>(&ExecEmptyHeroSlots48))return;
    if(now<retry&&!context)return;retry=now+2000;
    auto fn=engine::IsLive(context)&&engine::IsA(context,"FortHeroManagementContext")?engine::FindFunctionOn(At<uint32_t>(context,ObjectClass),"GetEmptyHeroSlots"):0;
    if(!fn)for(const char* path:{"/Script/FortniteUI.FortHeroManagementContext","/Script/FortniteGame.FortHeroManagementContext"}){
        auto cls=engine::FindClass(path);if(cls)fn=engine::FindFunctionOn(cls,"GetEmptyHeroSlots");if(fn)break;
    }
    if(!fn)fn=engine::FindFunction("/Script/FortniteUI.FortHeroManagementContext.GetEmptyHeroSlots");
    if(!engine::IsLive(fn)||!engine::IsA(fn,"Function"))return;
    const auto layout=ReadHeroSlotLayout50(fn);
    if(!layout){static bool logged=false;if(!logged){logged=true;auto p=engine::FindPropertyOn(fn,"ReturnValue");LOG("hero50: EmptyHeroSlot layout could not be verified; reflected return=%s",engine::Describe(p).c_str());}return;}
    g_heroSlotsFunction49=fn;
    const auto original=mem::ReadOr<uint32_t>(fn+0x74);
    if(original==reinterpret_cast<uintptr_t>(&ExecEmptyHeroSlots48))return;
    bool executable=false;for(const auto& section:mem::ModuleSections(GetModuleHandleW(nullptr)))
        if((section.characteristics&IMAGE_SCN_MEM_EXECUTE)&&original>=section.base&&original-section.base<section.size){executable=true;break;}
    if(!(mem::ReadOr<uint32_t>(fn+0x58)&0x400)||!executable){static bool logged=false;if(!logged){logged=true;LOG("hero50: native exec unverified; ProcessEvent array fallback armed");}return;}
    g_heroSlotsExec48=reinterpret_cast<HeroSlotsExec48>(original);
    At<uint32_t>(fn,0x74)=static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&ExecEmptyHeroSlots48));
    LOG("hero50: installed real GetEmptyHeroSlots ARRAY hook, stride=%d (%s)",layout.stride,ue::PathName(fn).c_str());
}
static void PrepareSlotTypes50(uintptr_t world,int mask,ULONGLONG now){
    static ULONGLONG next=0;
    if(g_slotWorld50!=world){g_slotWorld50=world;g_slotTypes50={};g_slotClassMask50=0;next=0;g_heroSlotsObserved49=false;}
    if(mask<0||mask>15)return;
    if(mask!=g_slotClassMask50){g_slotClassMask50=mask;next=0;}
    if(now<next)return;next=now+10000;
    static const wchar_t* paths[]={L"/Game/Heroes/Class_Commando.Class_Commando",L"/Game/Heroes/Class_Constructor.Class_Constructor",L"/Game/Heroes/Class_Ninja.Class_Ninja",L"/Game/Heroes/Class_Outlander.Class_Outlander"};
    for(size_t i=0;i<g_slotTypes50.size();++i)if((mask&(1<<i))&&!engine::IsLive(g_slotTypes50[i])){
        auto type=engine::Load(paths[i]);if(engine::World()!=world)return;
        if(engine::IsLive(type)&&engine::IsA(type,"FortHeroType"))g_slotTypes50[i]=type;
    }
}
static bool NoInput50(uintptr_t fn){
    if(!engine::IsLive(fn))return false;unsigned fields=0;
    for(auto f=mem::ReadOr<uint32_t>(fn+0x24);f;f=mem::ReadOr<uint32_t>(f+0x1c)){
        if(++fields>128||!engine::IsLive(f)||(mem::ReadOr<uint64_t>(f+0x28)&0x80))return false;
    }return true;
}
static int ChildCount50(uintptr_t panel){
    if(!engine::IsLive(panel))return -1;
    auto fn=engine::FindFunctionOn(At<uint32_t>(panel,ObjectClass),"GetChildrenCount");
    auto ret=otsafety::FieldOf(fn,"ReturnValue","IntProperty",4);
    if(!ret||otsafety::Params(fn)!=4||ret.off!=0)return -1;
    int32_t count=-1;engine::ProcessEvent(panel,fn,&count);return count>=0&&count<=128?count:-1;
}
static void RefreshHeroManagement50(uintptr_t world,int roster,ULONGLONG now){
    if(!g_heroSlotsFunction49||!PreviewWorldAllowed()||!backend::LocalAddress())return;
    struct State{int roster=-2,mask=-1;ULONGLONG retry=0;};
    static uintptr_t priorWorld=0;static std::map<std::pair<uintptr_t,int32_t>,State> states;
    if(priorWorld!=world){priorWorld=world;states.clear();}
    for(auto widget:PreviewObjects32(3)){
        if(!engine::IsLive(widget)||!engine::IsA(widget,"Hero_Management_C"))continue;
        const auto cls=At<uint32_t>(widget,ObjectClass);
        const auto box=otsafety::FieldOf(cls,"VerticalBoxHeroSlots","ObjectProperty",4);
        const auto panel=box?mem::ReadOr<uint32_t>(widget+box.off):0;if(!engine::IsLive(panel))continue;
        const auto count=ChildCount50(panel);auto key=std::make_pair(widget,At<int32_t>(widget,ue::obj::Index));
        if(states.size()>=128&&!states.count(key))continue;
        auto& state=states[key];const bool changed=roster>=0&&(state.roster!=roster||state.mask!=g_slotClassMask50);
        const int expected=((g_slotClassMask50&1)!=0)+((g_slotClassMask50&2)!=0)+((g_slotClassMask50&4)!=0)+((g_slotClassMask50&8)!=0);
        if(g_heroSlotsObserved49&&count>=expected&&expected>0){state.roster=roster;state.mask=g_slotClassMask50;continue;}
        if(now<state.retry||(!changed&&(count<0||count>=expected)))continue;
        auto fn=engine::FindFunctionOn(cls,"Rebuild Hero Slots");if(!NoInput50(fn))continue;
        state.roster=roster;state.mask=g_slotClassMask50;state.retry=now+5000;
        engine::ProcessEvent(widget,fn,nullptr);if(engine::World()!=world||!engine::IsLive(panel))return;
        LOG("hero50: recruitment roster=%d rows %d -> %d; array getter observed=%d",roster,count,ChildCount50(panel),int(g_heroSlotsObserved49));
    }
}
void InstallFrontendVariantHook(){
    LOG("hero50: frontend polish hooks initializing; native EmptyHeroSlot array restoration enabled");
    InstallHeroSlots48();
    LOG("preview25: native local display outfit %s",engine::PatchCall(0x73d50b,0x737010,reinterpret_cast<void*>(&PartyLocalOutfit))?"hooked":"NOT hooked");
    LOG("preview25: native remote display outfit %s",engine::PatchCall(0x73d525,0x858600,reinterpret_cast<void*>(&PartyRemoteOutfit))?"hooked":"NOT hooked");
    static const unsigned char selectBytes[]={0x55,0x8b,0xec,0x83,0xec,0x24,0x89,0x4d,0xfc};
    LOG("player: native selected hero item observer %s",hook::Install(engine::Va(0x20485f0),selectBytes,sizeof(selectBytes),reinterpret_cast<void*>(&CapturePreviewItem),reinterpret_cast<void**>(&g_selectHeroItem))?"hooked":"NOT hooked");
    LOG("player: native selected hero getter observer %s",engine::PatchCall(0x22075a4,0x201e670,reinterpret_cast<void*>(&CapturePreviewGetter))?"hooked":"NOT hooked");
    LOG("player: native exhibit refresh observer %s",engine::PatchCall(0x7390db,kShowHero,reinterpret_cast<void*>(&PreviewOutfitHook))?"hooked":"NOT hooked");
}
// The original Ninja class has an empty Outfits_Female. Supply a real outfit name from
// the existing female Phantom body, only if the runtime property is an array of FNames.
static void EnableFemaleNinja(ULONGLONG now){
    static ULONGLONG next=0;static uintptr_t applied=0,unsupported=0;
    if(engine::IsLive(applied)||engine::IsLive(unsupported)||now<next)return;next=now+10000;
    const auto world=engine::World();
    auto type=engine::Load(L"/Game/Heroes/Class_Ninja.Class_Ninja");
    auto part=engine::Load(L"/Game/Characters/CharacterParts/Female/Small/Bodies/F_S_Phantom.F_S_Phantom");
    if(world!=engine::World()||!engine::IsLive(type)||!engine::IsA(type,"FortHeroType")||!engine::IsLive(part)||!engine::IsA(part,"CustomCharacterPart"))return;
    auto a=otsafety::FieldOf(At<uint32_t>(type,ObjectClass),"Outfits_Female","ArrayProperty",12);
    auto name=otsafety::FieldOf(At<uint32_t>(part,ObjectClass),"OutfitName","NameProperty",8);
    auto inner=a?mem::ReadOr<uint32_t>(a.prop+0x44):0;
    if(!a||!name||!engine::IsLive(inner)||!engine::IsA(inner,"NameProperty")||mem::ReadOr<int32_t>(inner+0x24)!=8){unsupported=type;LOG("player: female Ninja outfit array layout unavailable; no repeated retry while class remains loaded");return;}
    auto& array=At<engine::TArray>(type,a.off);
    if(array.num>0&&array.num<=128){applied=type;return;}
    if(array.num!=0||array.max<0||array.max>128)return;
    uint32_t outfit[2]{};memcpy(outfit,reinterpret_cast<void*>(part+name.off),8);
    if(ue::NameOf(static_cast<int32_t>(outfit[0]))=="None"||!outfit[0])return;
    if(engine::Append(array,outfit,8)){applied=type;LOG("player: enabled female Ninja with original Phantom outfit name");}
}
// Update 57: use the original error widget first, then the original confirmation
// window. Mount before resolving child widgets: Construct can initialize or reset
// the authored label. Never use an operating-system popup.
static std::string g_deathAccount57;
// Prefetch only the exact persisted death. Worker callbacks never access UObjects.
struct DeathPrefetch58 {std::mutex lock;std::string account,id,body;uint64_t generation=0;};
static DeathPrefetch58& NoticePrefetch58(){static auto* p=new DeathPrefetch58;return *p;}
void RememberDeathAccount57(const std::string& account,const std::string& id){
    if(account.size()!=32||account.find_first_not_of("0123456789abcdef")!=std::string::npos||id.empty())return;
    g_deathAccount57=account;
    auto& p=NoticePrefetch58();std::lock_guard<std::mutex> l(p.lock);p.account=account;p.id=id;p.body.clear();++p.generation;
}
void PrefetchDeathNotice58(const std::string& account,const std::string& id){
    auto& p=NoticePrefetch58();uint64_t gen=0;
    {std::lock_guard<std::mutex> l(p.lock);if(p.account!=account||p.id!=id)return;gen=p.generation;}
    backend::Get(L"/fortnite/api/game/v2/ot65/fallen-notice/"+std::wstring(account.begin(),account.end()),[account,id,gen](int status,const std::string& body){
        auto& p=NoticePrefetch58();std::lock_guard<std::mutex> l(p.lock);
        if(p.generation!=gen||p.account!=account||p.id!=id||status!=200||!ot58::ExactDeathBody(body,id))return;
        p.body=body;LOG("notice58: exact saved death prefetched before Homebase");
    });
}
static std::string TakeDeathPrefetch58(const std::string& account){
    auto& p=NoticePrefetch58();std::lock_guard<std::mutex> l(p.lock);
    if(p.account!=account||p.body.empty())return {};
    auto body=std::move(p.body);p.body.clear();p.id.clear();++p.generation;return body;
}
static bool HomebaseNoticeReady57(uintptr_t pc){
    if(!engine::IsLive(pc)||!(engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")||engine::IsA(engine::GameState(),"FortGameStateFrontEnd"))||lobby::LaunchPending()||endzone::ReturnLoading())return false;
    const int state=UiState();
    // The verified return barrier has already released. On a genuine return
    // with an account from the death transaction, an unavailable UI manager
    // must not permanently suppress the notice in a valid frontend controller.
    return state==3||(state<0&&!g_deathAccount57.empty()&&engine::IsA(pc,"FortPlayerControllerFrontEnd"));
}
static int WidgetBool57(uintptr_t widget,const char* name){
    if(!engine::IsLive(widget))return -1;
    const auto cls=mem::ReadOr<uint32_t>(widget+ObjectClass),fn=engine::FindFunctionOn(cls,name);
    const int n=otsafety::Params(fn);auto result=reflected::Boolean(fn,"ReturnValue",n);
    if(n<=0||n>4||!result)return -1;
    alignas(8) unsigned char p[512]{};engine::ProcessEvent(widget,fn,p);return reflected::Get(result,reinterpret_cast<uintptr_t>(p))?1:0;
}
static int WidgetShown57(uintptr_t w){
    if(!engine::IsLive(w))return -1;
    auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(w+ObjectClass),"GetVisibility");
    auto result=otsafety::FieldOf(fn,"ReturnValue","ByteProperty",1);
    if(otsafety::Params(fn)==1&&result&&result.off==0){uint8_t v=255;engine::ProcessEvent(w,fn,&v);if(v<=4)return v==0||v==3||v==4;}
    auto visible=WidgetBool57(w,"IsVisible");return visible<0?WidgetBool57(w,"GetIsVisible"):visible;
}
static void RemoveErrorWidget57(uintptr_t widget){
    if(!engine::IsLive(widget)||!engine::IsA(widget,"UserWidget"))return;
    const auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(widget+ObjectClass),"RemoveFromParent");
    if(engine::IsLive(fn)&&mem::ReadOr<int32_t>(fn+0x28,-1)==0)engine::ProcessEvent(widget,fn,nullptr);
}
static void ShowWidget57(uintptr_t w){
    if(!engine::IsLive(w)||!engine::IsA(w,"Widget"))return;
    auto f=engine::FindFunctionOn(mem::ReadOr<uint32_t>(w+ObjectClass),"SetVisibility");
    auto v=otsafety::FieldOf(f,"InVisibility","ByteProperty",1);if(!v)v=otsafety::FieldOf(f,"Visibility","ByteProperty",1);
    if(otsafety::Params(f)==1&&v&&v.off==0){uint8_t visible=0;engine::ProcessEvent(w,f,&visible);}
}
static uintptr_t MakeUserWidget57(uintptr_t pc,const wchar_t* path){
    auto cls=engine::Load(path);
    if(!HomebaseNoticeReady57(pc)||!engine::IsLive(cls)||!engine::IsChildOf(cls,"UserWidget")){LOG("notice57: original widget class unavailable: %ls",path);return 0;}
    auto lib=engine::FindObject("/Script/UMG.Default__WidgetBlueprintLibrary","WidgetBlueprintLibrary");
    auto fn=engine::FindFunction("/Script/UMG.WidgetBlueprintLibrary.Create");
    const auto type=otsafety::FieldOf(fn,"WidgetType","ClassProperty",4),owner=otsafety::FieldOf(fn,"OwningPlayer","ObjectProperty",4),ctx=otsafety::FieldOf(fn,"WorldContextObject","ObjectProperty",4),ret=otsafety::FieldOf(fn,"ReturnValue","ObjectProperty",4);
    if(!engine::IsLive(lib)||!otsafety::Params(fn)||!type||!ret||(!owner&&!ctx)){LOG("notice57: Create signature unavailable (params=%d class=%d owner=%d context=%d result=%d)",otsafety::Params(fn),!!type,!!owner,!!ctx,!!ret);return 0;}
    // Reject extra parameter fields, but do not mistake local Blueprint variables for inputs.
    unsigned count=0;for(auto p=mem::ReadOr<uint32_t>(fn+0x24);p;p=mem::ReadOr<uint32_t>(p+0x1c)){
        if(++count>32||!engine::IsLive(p))return 0;
        if((mem::ReadOr<uint64_t>(p+0x28)&0x80)&&p!=type.prop&&p!=owner.prop&&p!=ctx.prop&&p!=ret.prop){LOG("notice57: unsupported Create parameter %s",engine::Name(p).c_str());return 0;}
    }
    alignas(8) unsigned char args[512]{};otsafety::Put(args,type,static_cast<uint32_t>(cls));if(owner)otsafety::Put(args,owner,static_cast<uint32_t>(pc));if(ctx)otsafety::Put(args,ctx,static_cast<uint32_t>(pc));
    engine::ProcessEvent(lib,fn,args);
    uint32_t widget=0;memcpy(&widget,args+ret.off,4);
    if(!HomebaseNoticeReady57(pc)||!engine::IsLive(widget)||!engine::IsA(widget,"UserWidget")){LOG("notice57: Create did not return a live UserWidget");return 0;}
    LOG("notice57: created %s",engine::Describe(widget).c_str());return widget;
}
static bool MountWidget57(uintptr_t widget){
    if(!engine::IsLive(widget))return false;
    auto wclass=mem::ReadOr<uint32_t>(widget+ObjectClass);
    for(auto name:{"AddToViewport","AddToPlayerScreen"}){
        auto fn=engine::FindFunctionOn(wclass,name);auto z=otsafety::FieldOf(fn,"ZOrder","IntProperty",4);
        int bytes=otsafety::Params(fn);auto ret=reflected::Boolean(fn,"ReturnValue",bytes);
        if(!engine::IsLive(fn)||!z||z.off!=0||!(bytes==4||(ret&&bytes<=8&&ret.offset>=4)))continue;
        alignas(8) unsigned char args[512]{};otsafety::Put(args,z,int32_t(10000));engine::ProcessEvent(widget,fn,args);
        if(ret&&!reflected::Get(ret,reinterpret_cast<uintptr_t>(args)))continue;
        ShowWidget57(widget);LOG("notice57: mounted original widget via %s",name);return true;
    }
    LOG("notice57: original widget mount signature unavailable");return false;
}
// Find the *instance*'s child controls, including inherited/generated Blueprint
// fields. Do not rely solely on a reflected WidgetTree/RootWidget property.
static std::vector<uintptr_t> NoticeChildren57(uintptr_t widget,uintptr_t& tree){
    std::vector<uintptr_t> nodes;tree=0;
    if(!engine::IsLive(widget))return nodes;
    const auto cls=mem::ReadOr<uint32_t>(widget+ObjectClass);
    const auto tf=otsafety::FieldOf(cls,"WidgetTree","ObjectProperty",4);
    tree=tf?mem::ReadOr<uint32_t>(widget+tf.off):0;
    if(!engine::IsLive(tree)||!engine::IsA(tree,"WidgetTree"))tree=engine::FindSubobject(widget,"WidgetTree");
    if(!engine::IsLive(tree)||!engine::IsA(tree,"WidgetTree"))tree=0;
    auto add=[&](uintptr_t w){if(w!=widget&&nodes.size()<192&&engine::IsLive(w)&&engine::IsA(w,"Widget")&&std::find(nodes.begin(),nodes.end(),w)==nodes.end())nodes.push_back(w);};
    if(tree){auto root=otsafety::FieldOf(mem::ReadOr<uint32_t>(tree+ObjectClass),"RootWidget","ObjectProperty",4);if(root)add(mem::ReadOr<uint32_t>(tree+root.off));}
    auto rootFn=engine::FindFunctionOn(cls,"GetRootWidget");auto result=otsafety::FieldOf(rootFn,"ReturnValue","ObjectProperty",4);
    if(otsafety::Params(rootFn)==4&&result&&result.off==0){uint32_t root=0;engine::ProcessEvent(widget,rootFn,&root);add(root);}
    // Authored widget variables are UObject properties on the generated class.
    // Require ownership by this widget/tree before accepting a child reference.
    for(auto c=cls;c&&engine::IsLive(c);c=mem::ReadOr<uint32_t>(c+ue::strct::Super)){
        if(engine::Name(c)=="UserWidget")break;
        unsigned fields=0;for(auto f=mem::ReadOr<uint32_t>(c+0x24);f&&fields++<512;f=mem::ReadOr<uint32_t>(f+0x1c)){
            if(!engine::IsLive(f))break;if(!engine::IsA(f,"ObjectProperty")||mem::ReadOr<int32_t>(f+0x24)!=4||mem::ReadOr<int32_t>(f+0x20)!=1)continue;
            const int off=mem::ReadOr<int32_t>(f+0x3c,-1),size=mem::ReadOr<int32_t>(cls+0x28);if(off<0||off>size-4)continue;
            auto w=mem::ReadOr<uint32_t>(widget+off);if(!engine::IsLive(w)||!engine::IsA(w,"Widget"))continue;
            auto outer=mem::ReadOr<uint32_t>(w+ue::obj::Outer);for(int depth=0;outer&&depth<12&&engine::IsLive(outer);++depth){if(outer==widget||(tree&&outer==tree)){add(w);break;}outer=mem::ReadOr<uint32_t>(outer+ue::obj::Outer);}
        }
    }
    // Traverse the authored root and any discovered panel's actual child list.
    for(size_t i=0;i<nodes.size()&&i<192;++i){
        auto w=nodes[i];if(!engine::IsLive(w)||!engine::IsA(w,"PanelWidget"))continue;
        auto c=mem::ReadOr<uint32_t>(w+ObjectClass),getCount=engine::FindFunctionOn(c,"GetChildrenCount"),getChild=engine::FindFunctionOn(c,"GetChildAt");
        auto nret=otsafety::FieldOf(getCount,"ReturnValue","IntProperty",4),idx=otsafety::FieldOf(getChild,"Index","IntProperty",4),cret=otsafety::FieldOf(getChild,"ReturnValue","ObjectProperty",4);
        if(otsafety::Params(getCount)!=4||!nret||nret.off||otsafety::Params(getChild)!=8||!idx||!cret||idx.off==cret.off)continue;
        int n=0;engine::ProcessEvent(w,getCount,&n);if(n<0||n>96)continue;
        for(int j=0;j<n&&nodes.size()<192;++j){unsigned char p[8]{};otsafety::Put(p,idx,j);engine::ProcessEvent(w,getChild,p);uint32_t child=0;memcpy(&child,p+cret.off,4);add(child);}
    }
    return nodes;
}
static bool SetNoticeText57(uintptr_t label,const std::wstring& message){
    if(!engine::IsLive(label)||!engine::IsA(label,"TextBlock"))return false;
    auto f=engine::FindFunctionOn(mem::ReadOr<uint32_t>(label+ObjectClass),"SetText");
    auto value=otsafety::FieldOf(f,"InText","TextProperty",12);if(!value)value=otsafety::FieldOf(f,"Text","TextProperty",12);
    if(otsafety::Params(f)!=12||!value||value.off!=0)return false;
    // Keep an owning FText per distinct notice, rather than allocate a new text
    // reference every retry. The engine's SetText handles its own copied value.
    static auto* texts=new std::map<std::wstring,std::array<unsigned char,12>>;
    auto it=texts->find(message);
    if(it==texts->end()){
        auto conv=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_StringToText"),lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
        auto in=otsafety::FieldOf(conv,"InString","StrProperty",12),out=otsafety::FieldOf(conv,"ReturnValue","TextProperty",12);
        if(!engine::IsLive(lib)||!otsafety::Params(conv)||!in||!out||(in.off<out.off+out.size&&out.off<in.off+in.size))return false;
        struct String32{uint32_t data;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(message.c_str())),static_cast<int32_t>(message.size()+1),static_cast<int32_t>(message.size()+1)};
        alignas(8) unsigned char args[512]{};otsafety::Put(args,in,str);engine::ProcessEvent(lib,conv,args);
        if(!mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(args)+out.off))return false;
        std::array<unsigned char,12> text{};memcpy(text.data(),args+out.off,12);it=texts->emplace(message,text).first;
    }
    if(!engine::IsLive(label))return false;
    alignas(8) unsigned char text[12];memcpy(text,it->second.data(),12);engine::ProcessEvent(label,f,text);ShowWidget57(label);return true;
}
// Read the actual authored heading, not a guessed TextBlock index. Borrow the
// reflected FText field; only free the returned engine FString allocation.
static std::wstring NoticeText58(uintptr_t label){
    if(!engine::IsLive(label)||!engine::IsA(label,"TextBlock"))return {};
    auto field=otsafety::FieldOf(mem::ReadOr<uint32_t>(label+ObjectClass),"Text","TextProperty",12);
    auto fn=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_TextToString");
    auto lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
    auto in=otsafety::FieldOf(fn,"InText","TextProperty",12),out=otsafety::FieldOf(fn,"ReturnValue","StrProperty",12);
    if(!field||!engine::IsLive(lib)||!otsafety::Params(fn)||!in||!out||(in.off<out.off+out.size&&out.off<in.off+in.size))return {};
    const auto at=label+field.off;const auto shared=mem::ReadOr<uint32_t>(at);
    if(!shared||!mem::Readable(shared,4))return {};
    alignas(8) unsigned char args[512]{};if(!mem::Copy(args+in.off,at,12))return {};
    engine::ProcessEvent(lib,fn,args);
    PreviewString text{};memcpy(&text,args+out.off,12);std::wstring value;
    if(text.data){
        if(!mem::Readable(text.data,2))mem::Snapshot();
        if(text.num>0&&text.num<=512&&text.max>=text.num&&mem::Readable(text.data,text.num*2))value.assign(reinterpret_cast<const wchar_t*>(text.data),text.num-1);
        engine::Free(reinterpret_cast<void*>(text.data));
    }
    return value;
}
static uintptr_t NoticeParent57(uintptr_t widget){
    if(!engine::IsLive(widget))return 0;
    auto f=engine::FindFunctionOn(mem::ReadOr<uint32_t>(widget+ObjectClass),"GetParent");
    auto ret=otsafety::FieldOf(f,"ReturnValue","ObjectProperty",4);
    if(otsafety::Params(f)!=4||!ret||ret.off!=0)return 0;
    uint32_t parent=0;engine::ProcessEvent(widget,f,&parent);
    return engine::IsLive(parent)&&engine::IsA(parent,"PanelWidget")?parent:0;
}
static void ShowNoticePath57(uintptr_t label){
    for(int depth=0;label&&depth<16;++depth){ShowWidget57(label);auto parent=NoticeParent57(label);if(parent==label)break;label=parent;}
}
static int NoticePathShown57(uintptr_t label){
    if(!engine::IsLive(label))return -1;
    int seen=WidgetShown57(label);if(seen!=1)return seen;
    for(int depth=0;depth<16;++depth){auto parent=NoticeParent57(label);if(!parent||parent==label)break;if(WidgetShown57(parent)==0)return 0;label=parent;}
    return 1;
}
static bool AttachNoticeChild57(uintptr_t panel,uintptr_t child){
    if(!engine::IsLive(panel)||!engine::IsLive(child)||!engine::IsA(panel,"PanelWidget")||!engine::IsA(child,"Widget"))return false;
    auto add=engine::FindFunctionOn(mem::ReadOr<uint32_t>(panel+ObjectClass),"AddChild");
    auto content=otsafety::FieldOf(add,"Content","ObjectProperty",4),slot=otsafety::FieldOf(add,"ReturnValue","ObjectProperty",4);
    if(otsafety::Params(add)!=8||!content||!slot||content.off==slot.off)return false;
    unsigned char args[8]{};otsafety::Put(args,content,static_cast<uint32_t>(child));engine::ProcessEvent(panel,add,args);uint32_t added=0;memcpy(&added,args+slot.off,4);return engine::IsLive(added);
}
static uintptr_t CreateErrorWidget57(uintptr_t pc,const std::wstring& hero,uintptr_t& labelOut,int& nextClass){
    labelOut=0;const auto world=engine::World();
    auto ready=[&](){return world==engine::World()&&HomebaseNoticeReady57(pc);};
    const std::wstring message=ot58::DeathMessage(hero);
    static const wchar_t* classes[]={L"/Game/UI/ErrorDialog/ErrorDialogBP.ErrorDialogBP_C",L"/Game/UI/ConfirmationWindow/ConfirmationWindow.ConfirmationWindow_C"};
    while(nextClass<2){
        const auto path=classes[nextClass++];
        if(!ready())return 0;
        auto widget=MakeUserWidget57(pc,path);if(!widget)continue;
        if(!MountWidget57(widget)||!ready()){RemoveErrorWidget57(widget);continue;}
        uintptr_t tree=0;auto nodes=NoticeChildren57(widget,tree);uintptr_t label=0,panel=0,title=0;
        int score=0,panelScore=0,titleScore=0;
        for(auto w:nodes){
            if(!engine::IsLive(w))continue;
            auto name=engine::Name(w);std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
            LOG("notice57: original dialog child %s (%s)",name.c_str(),ue::ClassName(w).c_str());
            if(engine::IsA(w,"TextBlock")){
                const int rank=ot58::HeadingRank(name,NoticeText58(w));
                if(rank>titleScore){title=w;titleScore=rank;}
            }
            const bool control=w==title||name.find("button")!=std::string::npos||name.find("title")!=std::string::npos||name.find("header")!=std::string::npos||name.find("heading")!=std::string::npos||name.find("cancel")!=std::string::npos;
            if(!control&&engine::IsA(w,"TextBlock")){
                int rank=0;for(auto word:{"message","description","errortext","error_text","body","content","details"})if(name.find(word)!=std::string::npos)rank=3;
                if(rank>score){label=w;score=rank;}
            }
            if(engine::IsA(w,"VerticalBox")||engine::IsA(w,"ScrollBox")){
                int rank=1;if(name.find("error")!=std::string::npos||name.find("list")!=std::string::npos||name.find("content")!=std::string::npos)rank=2;
                if(rank>panelScore){panel=w;panelScore=rank;}
            }
        }
        bool filled=label&&label!=title&&ready()&&SetNoticeText57(label,message);
        if(!filled&&ready()&&engine::IsLive(panel)){
            // Use the surviving original ErrorEntry widget in the error list,
            // before falling back to a plain TextBlock in that same panel.
            auto entry=MakeUserWidget57(pc,L"/Game/UI/ErrorDialog/ErrorEntry.ErrorEntry_C");
            if(entry&&ready()&&AttachNoticeChild57(panel,entry)){
                uintptr_t entryTree=0;auto children=NoticeChildren57(entry,entryTree);uintptr_t onlyText=0;unsigned texts=0;
                for(auto child:children)if(engine::IsLive(child)&&engine::IsA(child,"TextBlock")){onlyText=child;++texts;}
                if(texts==1&&SetNoticeText57(onlyText,message)){filled=true;label=onlyText;ShowWidget57(entry);}
                else RemoveErrorWidget57(entry);
            }
            if(!filled&&ready()&&tree){
                auto textClass=engine::FindClass("/Script/UMG.TextBlock");
                auto newLabel=engine::IsLive(textClass)?engine::SpawnObject(textClass,tree):0;
                if(engine::IsLive(newLabel)&&SetNoticeText57(newLabel,message)&&AttachNoticeChild57(panel,newLabel)){filled=true;label=newLabel;}
            }
            if(filled)ShowWidget57(panel);
        }
        if(!filled||!ready()||!engine::IsLive(label)){LOG("notice57: original widget has no usable message control (children=%zu tree=%d)",nodes.size(),tree!=0);RemoveErrorWidget57(widget);continue;}
        if(title&&title!=label&&ready()&&SetNoticeText57(title,ot58::Heading())){
            ShowNoticePath57(title);LOG("notice58: replaced original error heading (rank=%d)",titleScore);
        }else LOG("notice58: original heading control unavailable; preserving working death dialog");
        ShowWidget57(widget);ShowNoticePath57(label);labelOut=label;
        LOG("notice57: original in-game dialog populated, waiting for dismissal");return widget;
    }
    return 0;
}
// The engine's viewport screen-message channel does not require the mission HUD.
// This is an in-game fallback only, not a restored modal. Never acknowledge it
// automatically: the player can press F8 while the notice is active.
static bool ScreenNotice57(uintptr_t pc,const std::wstring& hero){
    auto fn=engine::FindFunction("/Script/Engine.KismetSystemLibrary.PrintString"),lib=engine::FindObject("/Script/Engine.Default__KismetSystemLibrary","KismetSystemLibrary");
    auto ctx=otsafety::FieldOf(fn,"WorldContextObject","ObjectProperty",4),input=otsafety::FieldOf(fn,"InString","StrProperty",12),time=otsafety::FieldOf(fn,"Duration","FloatProperty",4);
    const int n=otsafety::Params(fn);auto screen=reflected::Boolean(fn,"bPrintToScreen",n),log=reflected::Boolean(fn,"bPrintToLog",n);
    auto color=otsafety::FieldOf(fn,"TextColor","StructProperty",16);
    if(!HomebaseNoticeReady57(pc)||!engine::IsLive(lib)||!n||!ctx||!input||!time||!screen||!log||!color){LOG("notice57: in-game screen notification signature unavailable");return false;}
    std::wstring message=L"HERO LOST: "+hero+L" has fallen and is permanently lost. Press F8 to acknowledge.";
    struct String32{uint32_t data;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(message.c_str())),static_cast<int32_t>(message.size()+1),static_cast<int32_t>(message.size()+1)};
    struct Color{float r,g,b,a;};alignas(8) unsigned char p[512]{};otsafety::Put(p,ctx,static_cast<uint32_t>(pc));otsafety::Put(p,input,str);otsafety::Put(p,time,20.f);otsafety::Put(p,color,Color{1.f,.85f,.55f,1.f});reflected::Set(screen,reinterpret_cast<uintptr_t>(p),true);reflected::Set(log,reinterpret_cast<uintptr_t>(p),false);engine::ProcessEvent(lib,fn,p);
    LOG("notice57: original dialogs unavailable; submitted in-game viewport message (not acknowledged)");return true;
}
void FrontendDeathNotice56(uintptr_t pc,uint64_t now){
    if(!HomebaseNoticeReady57(pc)||!backend::LocalAddress()){
        if(!g_deathAccount57.empty()){static ULONGLONG next=0;if(now>=next){next=now+5000;LOG("notice57: waiting for Homebase readiness (ui=%d loading=%d launch=%d)",UiState(),endzone::ReturnLoading(),lobby::LaunchPending());}}
        return;
    }
    auto account=backend::AccountId(pc);if(account.empty())account=g_deathAccount57.empty()?"active":g_deathAccount57;
    struct Cache{std::mutex lock;std::string account,body,ackId;uintptr_t world=0;uint64_t generation=0,worldEpoch=0;bool pending=false,fetched=false,ackPending=false,ackDone=false;ULONGLONG next=0;};static auto* cache=new Cache;
    static uintptr_t dialog=0,label=0;static std::string shownId,dismissedId;static ULONGLONG retry=0,submittedAt=0,nextAck=0;static uint64_t dialogGen=0,dialogEpoch=0;static uintptr_t dialogWorld=0;static bool seen=false,screenFallback=false,keyWasDown=false,f8WasDown=false;static int nextClass=0;static std::string triedId;
    const auto world=engine::World();bool fetch=false;uint64_t gen=0;std::string body;
    {std::lock_guard<std::mutex> l(cache->lock);if(cache->world!=world||cache->account!=account||cache->worldEpoch!=g_noticeWorldGeneration56){cache->world=world;cache->account=account;cache->worldEpoch=g_noticeWorldGeneration56;++cache->generation;cache->body=TakeDeathPrefetch58(account);cache->ackId.clear();cache->pending=cache->fetched=cache->ackPending=cache->ackDone=false;cache->next=now;LOG("notice58: Homebase ready, querying %s account (prefetched=%d)",account=="active"?"active session":"validated",!cache->body.empty());}
        gen=cache->generation;auto early=TakeDeathPrefetch58(account);if(!cache->fetched&&cache->body.empty()&&!early.empty())cache->body=std::move(early);body=cache->body;if(cache->ackDone&&body.empty()&&account==g_deathAccount57)g_deathAccount57.clear();if(now>=cache->next&&!cache->pending){fetch=true;cache->pending=true;cache->next=now+2000;}}
    if(fetch)backend::Get(L"/fortnite/api/game/v2/ot65/fallen-notice/"+std::wstring(account.begin(),account.end()),[gen](int status,const std::string& value){std::lock_guard<std::mutex> l(cache->lock);if(cache->generation!=gen)return;cache->pending=false;if(status==200){if(!cache->fetched||cache->body!=value)LOG("notice57: pending death response received (%zu bytes)",value.size());cache->fetched=true;cache->body=value;}else LOG("notice57: pending death fetch HTTP %d",status);});
    if(dialogGen!=gen){if(dialog&&dialogWorld==world&&dialogEpoch==g_noticeWorldGeneration56&&engine::IsLive(dialog))RemoveErrorWidget57(dialog);dialogGen=gen;dialogWorld=world;dialogEpoch=g_noticeWorldGeneration56;dialog=label=0;shownId.clear();dismissedId.clear();retry=submittedAt=nextAck=0;seen=screenFallback=keyWasDown=f8WasDown=false;nextClass=0;triedId.clear();}
    const auto sep=body.find(':');if(sep==std::string::npos)return;
    const auto id=body.substr(0,sep);if(id.empty()||id.size()>64||id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=std::string::npos)return;
    if(triedId!=id){if(dialog)RemoveErrorWidget57(dialog);dialog=label=0;shownId.clear();dismissedId.clear();seen=screenFallback=false;retry=submittedAt=nextAck=0;nextClass=0;triedId=id;}
    DWORD foregroundPid=0;GetWindowThreadProcessId(GetForegroundWindow(),&foregroundPid);
    const bool foreground=foregroundPid==GetCurrentProcessId();
    const bool key=foreground&&((GetAsyncKeyState(VK_RETURN)&0x8000)||(GetAsyncKeyState(VK_ESCAPE)&0x8000));
    const bool f8=foreground&&(GetAsyncKeyState(VK_F8)&0x8000);
    const bool pressed=key&&!keyWasDown,f8Pressed=f8&&!f8WasDown;keyWasDown=key;f8WasDown=f8;
    if(shownId==id&&dialog){
        const auto mounted=WidgetBool57(dialog,"IsInViewport"),visible=WidgetShown57(dialog),textVisible=NoticePathShown57(label);
        if(now>=submittedAt+400&&ot57::DialogReportedVisible(mounted,visible,textVisible)&&!seen){seen=true;LOG("notice57: dialog and message report visible (viewport=%d); awaiting dismissal",mounted);}
        // A native close after verified visibility is equivalent to dismissing it.
        if(ot57::DialogDismissed(seen,pressed,mounted,visible,engine::IsLive(dialog))){if(pressed)RemoveErrorWidget57(dialog);dialog=label=0;dismissedId=id;LOG("notice57: in-game dialog dismissed");}
        else if(!seen&&now>=submittedAt+3000){LOG("notice57: dialog visibility failed (viewport=%d widget=%d label=%d)",mounted,visible,textVisible);RemoveErrorWidget57(dialog);dialog=label=0;shownId.clear();retry=now;}
    }
    if(shownId==id&&ot57::ScreenAcknowledged(screenFallback,f8Pressed,now,submittedAt)){dismissedId=id;LOG("notice57: player acknowledged in-game screen notice");}
    if(dismissedId==id){
        bool send=false;{std::lock_guard<std::mutex> l(cache->lock);if(cache->ackId!=id){cache->ackId=id;cache->ackDone=cache->ackPending=false;}
            if(now>=nextAck&&!cache->ackPending&&!cache->ackDone){cache->ackPending=true;send=true;nextAck=now+3000;}}
        if(send)backend::Post(L"/fortnite/api/game/v2/ot65/fallen-ack/"+std::wstring(account.begin(),account.end()),"{\"id\":\""+id+"\"}",[gen,id](int status,const std::string&){std::lock_guard<std::mutex> l(cache->lock);if(cache->generation!=gen||cache->ackId!=id)return;cache->ackPending=false;cache->ackDone=status==200;LOG("notice57: dismissal acknowledgment HTTP %d",status);});
        return;
    }
    if(dialog||screenFallback||now<retry)return;
    auto hex=body.substr(sep+1);if(hex.empty()||hex.size()>1024||hex.size()%2)return;std::string decoded;
    auto nib=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
    for(size_t i=0;i<hex.size();i+=2){auto a=nib(hex[i]),b=nib(hex[i+1]);if(a<0||b<0)return;decoded+=static_cast<char>(a*16+b);}
    wchar_t name[129]{};const auto n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,decoded.data(),static_cast<int>(decoded.size()),name,128);if(n<=0)return;
    const auto hero=std::wstring(name,n);retry=now+10000;
    // If the original ErrorDialog cannot show, try the other original widget
    // before submitting the independent viewport message; never loop on a bad modal.
    if(nextClass<2){dialog=CreateErrorWidget57(pc,hero,label,nextClass);if(dialog){shownId=id;submittedAt=now;seen=false;return;}}
    if(ScreenNotice57(pc,hero)){screenFallback=true;shownId=id;submittedAt=now;}
}
// Frontend previews are separate from the zone loadout. Apply only when an exhibit exposes the exact saved hero ID.
void FrontendVariants(uintptr_t pc,ULONGLONG now){
    InstallHeroSlots48();
    if(!PreviewWorldAllowed())return;
    // ProcessEvent may call back into the frontend tick while a mesh is being
    // refreshed. Prevent a second scan from invalidating the first one's state.
    static thread_local bool running=false;
    if(running)return;
    struct Guard{bool& flag;explicit Guard(bool& f):flag(f){flag=true;}~Guard(){flag=false;}} guard(running);
    if(engine::IsA(engine::GameState(),"FortGameStateZone")||engine::IsA(engine::GameMode(),"FortGameModeZone"))return;
    if(!engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")&&!engine::IsA(engine::GameState(),"FortGameStateFrontEnd")&&g_previewWorld!=engine::World()&&g_previewSelectionWorld!=engine::World()&&g_partyPreviewWorld!=engine::World())return;
    if(lobby::LaunchPending()||!backend::LocalAddress())return;
    inventory::PrepareStarterRecipe();
    EnableFemaleNinja(now);
    std::string account=engine::IsLive(pc)?backend::AccountId(pc):std::string{};
    if(account.empty())account="active";
    struct Cache{std::mutex lock;std::string account;uintptr_t world=0;uint64_t generation=0;std::map<std::string,std::string> ids;std::string emote,fallen;int roster=-1,mask=-1;bool pending=false;ULONGLONG next=0;};
    static auto* cache=new Cache;
    bool fetch=false;uint64_t generation=0;std::map<std::string,std::string> ids;std::string emote,fallen;int roster=-1,mask=-1;
    const auto world=engine::World();
    {std::lock_guard<std::mutex> l(cache->lock);if(cache->account!=account||cache->world!=world){cache->account=account;cache->world=world;++cache->generation;cache->ids.clear();cache->emote.clear();cache->fallen.clear();cache->roster=-1;cache->mask=-1;cache->pending=false;cache->next=0;}
        if(now>=cache->next&&!cache->pending){cache->pending=true;cache->next=now+2000;fetch=true;}generation=cache->generation;}
    if(fetch){std::wstring path=L"/fortnite/api/game/v2/ot65/hero-variants/"+std::wstring(account.begin(),account.end());
        backend::Get(path,[account,generation](int status,const std::string& body){std::map<std::string,std::string> values;std::istringstream input(body);std::string key,id,emote,fallen;int roster=-1,mask=-1;while(input>>key>>id){if(key=="@fallen52"&&id.size()<=1100)fallen=id;else if(key=="@emote49"&&id.size()<=80)emote=id;else if(key=="@roster50"&&!id.empty()&&id.size()<=8&&std::all_of(id.begin(),id.end(),[](unsigned char c){return c>='0'&&c<='9';}))roster=std::stoi(id);else if(key=="@classes50"&&!id.empty()&&id.size()<=2&&std::all_of(id.begin(),id.end(),[](unsigned char c){return c>='0'&&c<='9';}))mask=std::stoi(id);else if(id=="default"||otvariants::Find(id))values[ot22::HeroKey(key)]=id;}
            std::lock_guard<std::mutex> l(cache->lock);if(cache->account!=account||cache->generation!=generation)return;
            const bool changed=status==200&&cache->ids!=values;
            if(status==200){cache->ids=std::move(values);cache->emote=std::move(emote);cache->fallen=std::move(fallen);cache->roster=roster;cache->mask=mask;}else{cache->ids.clear();cache->emote.clear();}cache->pending=false;
            if(changed||status!=200)LOG("player: frontend variant map HTTP %d (%zu entries)",status,cache->ids.size());});}
    if(!g_previewEpoch47.Ready(GetTickCount64()))return;
    StepPreviewScan32(world,now);
    for(auto ctx:PreviewObjects32(2))if(engine::IsLive(ctx)&&engine::IsA(ctx,"FortHeroManagementContext")){InstallHeroSlots48(ctx);break;}
    static ULONGLONG scan=0;if(!g_previewDirty&&now<scan)return;
    {std::lock_guard<std::mutex> l(cache->lock);if(cache->account!=account||cache->world!=world||cache->generation!=generation)return;ids=cache->ids;emote=cache->emote;fallen=cache->fallen;roster=cache->roster;mask=cache->mask;}
    if(g_localEmoteWorld50==world&&now-g_localEmoteAt50<=20000)emote=g_localEmote50;
    scan=now+1000;PrepareSlotTypes50(world,mask,now);if(engine::World()!=world)return;RefreshHeroManagement50(world,roster,now);if(engine::World()!=world||ids.empty())return;const bool dirty=g_previewDirty;g_previewDirty=false;
    const auto epoch=g_previewEpoch47.Value();
    DiscoverPartyPreviews(world);
    if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
    RenderPartyPreviews(ids,world);
    if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
    auto heroId=[&ids](uintptr_t obj){if(!engine::IsLive(obj))return std::string{};
        std::string nativeId;uintptr_t nativeType=0;if(ReadPreviewHero(obj,nativeId,nativeType)&&ids.count(nativeId))return nativeId;
        if(!engine::IsLive(obj))return std::string{};
        auto cls=At<uint32_t>(obj,ObjectClass);
        // Profile items are UUID-keyed. Read only a reflected FGuid of the exact size/type.
        for(const char* key:{"ItemGuid","ItemGUID","ItemId","HeroGuid","HeroID"}){
            auto f=otsafety::FieldOf(cls,key,"StructProperty",16);
            auto st=f?mem::ReadOr<uint32_t>(f.prop+0x44):0;
            if(!engine::IsLive(st)||engine::Name(st)!="Guid")continue;
            uint32_t words[4]{};if(!mem::Readable(obj+f.off,sizeof(words)))continue;
            std::memcpy(words,reinterpret_cast<const void*>(obj+f.off),sizeof(words));
            char hex[33]{};std::snprintf(hex,sizeof(hex),"%08x%08x%08x%08x",words[0],words[1],words[2],words[3]);
            if(ids.count(hex))return std::string(hex);
        }
        for(const char* key:{"HeroId","HeroID","CurrentHeroID","HeroPersistentName","PersistentName","ItemId","HeroName","hero_name","DisplayName"}){
            std::string value;
            auto f=otsafety::FieldOf(cls,key,"StrProperty",12);
            if(f){auto data=mem::ReadOr<uint32_t>(obj+f.off);int n=mem::ReadOr<int32_t>(obj+f.off+4);
                if(data&&n>=2&&n<=257&&mem::Readable(data,n*2)){
                    char out[1024]{};int count=WideCharToMultiByte(CP_UTF8,0,reinterpret_cast<const wchar_t*>(data),n-1,out,sizeof(out),nullptr,nullptr);
                    if(count>0)value.assign(out,count);}}
            else {auto name=otsafety::FieldOf(cls,key,"NameProperty",8);if(name)value=ue::NameOf(mem::ReadOr<int32_t>(obj+name.off));}
            value=ot22::HeroKey(value);if(ids.count(value))return value;
            std::string hex="name:";static const char digits[]="0123456789abcdef";for(unsigned char c:value){hex+=digits[c>>4];hex+=digits[c&15];}if(ids.count(hex))return hex;
        }return std::string{};};
    // The original exhibit has only HeroType and HeroExhibitPawn; for a single live exhibit, use the
    // hero-management context's real current hero ID rather than guessing from a class or a portrait.
    std::vector<uintptr_t> exhibits;
    for(auto exhibit:PreviewObjects32(1)){
        if(!engine::IsLive(exhibit)||!engine::IsA(exhibit,"FortHeroExhibitActor"))continue;
        auto pawn=mem::ReadOr<uint32_t>(exhibit+0x278);
        if(engine::IsLive(pawn)&&engine::IsA(pawn,"FortPlayerPawn"))exhibits.push_back(exhibit);
    }
    std::string contextId;
    if(g_previewSelectionWorld==engine::World()&&ids.count(g_previewSelected))contextId=g_previewSelected;
    auto readSelected=[&](uintptr_t ctx)->std::string {
        if(!engine::IsLive(ctx)||!engine::IsA(ctx,"FortHeroManagementContext"))return {};
        auto key=NativePreviewId(ctx);if(ids.count(key))return key;
        auto hero=mem::ReadOr<uint32_t>(ctx+0x94);auto exact=heroId(hero);if(ids.count(exact))return exact;
        return {};
    };
    if(!exhibits.empty()||!g_partyPreviews.empty()){
        // Exact selection observer is authoritative. Avoid three whole-object lookups when it already resolved.
        if(contextId.empty()){
            static ULONGLONG nextLookup=0;static uintptr_t lookupWorld=0,library=0,contextClass=0,contextFn=0;
            if(lookupWorld!=world){lookupWorld=world;nextLookup=0;}
            if(now>=nextLookup&&(!engine::IsLive(library)||!engine::IsLive(contextClass)||!engine::IsLive(contextFn))){
                nextLookup=now+30000;
                library=engine::FindObject("/Script/FortniteGame.Default__BlueprintContextLibrary","BlueprintContextLibrary");
                contextClass=engine::FindClass("/Script/FortniteUI.FortHeroManagementContext");
                if(!contextClass)contextClass=engine::FindClass("/Script/FortniteGame.FortHeroManagementContext");
                contextFn=engine::FindFunction("/Script/FortniteGame.BlueprintContextLibrary.GetContext");
            }
            struct {uintptr_t object,cls,result;} context{pc,contextClass,0};
            if(engine::IsLive(pc)&&engine::IsLive(library)&&engine::IsLive(context.cls)&&engine::IsLive(contextFn)&&otsafety::Params(contextFn)==12){engine::ProcessEvent(library,contextFn,&context);contextId=readSelected(context.result);}
        }
        // The hero context is a local UI object, not necessarily obtainable from the player controller.
        // Only accept a unique live selection if the normal context lookup failed.
        if(contextId.empty()){
            std::set<std::string> selections;
            for(auto ctx:PreviewObjects32(2)){
                auto id=readSelected(ctx);if(!id.empty())selections.insert(id);
            }
            if(selections.size()==1)contextId=*selections.begin();
        }
        static std::string last; if(last!=contextId){last=contextId;LOG("player: frontend selection %s (mapped=%d, %zu exhibits)",contextId.empty()?"unresolved": "resolved",int(ids.count(contextId)),exhibits.size());}
        if(!ids.count(contextId))contextId.clear();
        static std::string unmatched; if(contextId.empty()&&!g_previewSelected.empty()&&unmatched!=g_previewSelected){unmatched=g_previewSelected;LOG("player: selected native hero ID not found in local variant map (length=%zu)",g_previewSelected.size());}
    }
    if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
    if(!contextId.empty()&&ids.count(contextId)&&(!engine::IsLive(g_previewPawn)||g_partyPreviews.count(g_previewPawn)||g_previewWorld!=world)){
        std::vector<PartyPreviewBinding> matching;
        for(const auto& entry:g_partyPreviews){const auto& b=entry.second;if(b.id==contextId&&b.applied==ids.at(contextId)&&PreviewIdentity(b))matching.push_back(b);}
        if(matching.size()==1){const auto b=matching.front();auto ps=mem::ReadOr<uint32_t>(b.pawn+PawnPlayerState);const bool remote=!engine::IsA(ps,"FortPlayerState");
            if(!remote||reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,bool)>(engine::Va(kWeakGet))(b.pawn+0x9f8,false)==b.item){
                PreviewEmote49(remote?b.pawn:ps,b.pawn,b.type,emote,remote);
                if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
            }
        }
    }
    if(!g_partyPreviews.count(g_previewPawn)&&!contextId.empty()&&g_previewWorld==engine::World()&&engine::IsLive(g_previewPawn)&&engine::IsLive(g_previewState)&&
       g_previewIndex==At<int32_t>(g_previewPawn,ue::obj::Index)&&g_previewName==At<int32_t>(g_previewPawn,ue::obj::Name)&&g_previewNumber==At<int32_t>(g_previewPawn,ue::obj::NameNumber)&&
       At<uint32_t>(g_previewPawn,PawnPlayerState)==g_previewState){
        static uintptr_t appliedPawn=0,appliedWorld=0;static std::string appliedId;static uint64_t appliedRefresh=0;
        const bool changed=appliedWorld!=world||appliedPawn!=g_previewPawn||appliedRefresh!=g_previewRefresh;
        auto it=ids.find(contextId);if(it!=ids.end()){
            if(it->second=="default"){
                g_previewAnimations.erase(g_previewPawn);
                if(appliedPawn==g_previewPawn&&!appliedId.empty()&&appliedId!="default"&&engine::IsA(g_previewType,"FortHeroType")){
                    auto custom=At<uint32_t>(g_previewState,PlayerStateCustomization);
                    if(engine::IsLive(custom)){
                        const auto store=g_previewState,pawn=g_previewPawn,type=g_previewType;
                        reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t,uintptr_t)>(engine::Va(kShowHero))(store,pawn,type);
                        if(engine::World()!=world||g_previewEpoch47.Value()!=epoch||!engine::IsLive(store)||!engine::IsLive(pawn))return;
                        PlayPreviewIdle(store,pawn,type,false);
                    }
                }if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;appliedPawn=g_previewPawn;appliedId="default";appliedWorld=world;appliedRefresh=g_previewRefresh;
                PreviewEmote49(g_previewState,g_previewPawn,g_previewType,emote);
            }else if(ApplyPreviewRecruitVariant(g_previewState,g_previewPawn,g_previewType,it->second,changed||appliedId!=it->second)){
                if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
                if(changed||appliedId!=it->second)LOG("player: selected exhibit rendered variant %s",it->second.c_str());
                appliedPawn=g_previewPawn;appliedId=it->second;appliedWorld=world;appliedRefresh=g_previewRefresh;PreviewEmote49(g_previewState,g_previewPawn,g_previewType,emote);return;
            }
        }
    }
    // Only use context identity for the exact native refresh; never dress a
    // different pawn by guessing from the selected hero's class.
    auto selected=ids.find(contextId);
    auto matchingType=[&](uintptr_t exhibit){
        if(selected==ids.end())return false;
        auto v=otvariants::Find(selected->second);if(!v)return false;
        auto type=mem::ReadOr<uint32_t>(exhibit+0x274);if(!engine::IsA(type,"FortHeroType"))return false;
        auto name=engine::Name(type);std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        return name==v->hero||name==std::string("class_")+v->hero;
    };
    for(auto exhibit:exhibits){
        if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
        if(!engine::IsLive(exhibit))continue;
        auto pawn=mem::ReadOr<uint32_t>(exhibit+0x278);if(!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn"))continue;
        if(g_partyPreviews.count(pawn))continue;
        auto ps=At<uint32_t>(pawn,PawnPlayerState);if(!engine::IsA(ps,"FortPlayerState"))continue;
        auto id=heroId(exhibit);if(!ids.count(id))id=heroId(ps);if(!ids.count(id))id=heroId(pawn);
        if(!ids.count(id))for(uintptr_t owner:std::array<uintptr_t,3>{exhibit,ps,pawn}){for(const char* key:{"Hero","HeroItem","SelectedHero","DisplayedHero"}){auto field=otsafety::FieldOf(At<uint32_t>(owner,ObjectClass),key,"ObjectProperty",4);if(field)id=heroId(At<uint32_t>(owner,field.off));if(ids.count(id))break;}if(ids.count(id))break;}
        const bool refreshed=g_previewWorld==engine::World()&&pawn==g_previewPawn&&g_previewIndex==At<int32_t>(pawn,ue::obj::Index)&&g_previewName==At<int32_t>(pawn,ue::obj::Name)&&g_previewNumber==At<int32_t>(pawn,ue::obj::NameNumber);
        if(engine::World()!=world||g_previewEpoch47.Value()!=epoch)return;
        if(matchingType(exhibit)&&refreshed)id=contextId;
        auto it=ids.find(id);if(it==ids.end())continue;
        auto variant=otvariants::Find(it->second);if(!variant)continue;
        auto type=At<uint32_t>(ps,PlayerStateHeroType);
        if(!engine::IsA(type,"FortHeroType"))type=mem::ReadOr<uint32_t>(exhibit+0x274);
        if(ApplyPreviewRecruitVariant(ps,pawn,type,it->second,dirty)&&id==contextId&&refreshed)PreviewEmote49(ps,pawn,type,emote);
    }
}
// Unbind must run while the overlay's master is still the body part: it indexes the master's clothing actors with the
// overlay's own index, unchecked.
void FixEffectMeshes(uintptr_t pawn) {
    if (!engine::IsLive(pawn) || !engine::IsA(pawn, "PlayerPawn_Generic_C")) return;  // the hero pawns are its children
    auto weakGet = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, bool)>(engine::Va(kWeakGet));
    for (int offset : kEffectMeshes) {
        uintptr_t mesh = At<uint32_t>(pawn, offset);
        if (!mesh || !At<uint32_t>(mesh, SkinnedMeshSkeletalMesh)) continue;
        uintptr_t master = weakGet(mesh + SkinnedMeshMasterPose, false);
        uintptr_t root = master ? weakGet(master + SkinnedMeshMasterPose, false) : 0;
        if (!root) continue;  // already mastered by a component with bones
        uint8_t restore[4] = { 1 };
        Call(mesh, "/Script/Engine.SkeletalMeshComponent.UnbindClothFromMasterPoseComponent", restore);
        uintptr_t newMaster = root;
        Call(mesh, "/Script/Engine.SkinnedMeshComponent.SetMasterPoseComponent", &newMaster);
    }
}

int UiState() {
    uintptr_t world = engine::World();
    uintptr_t gameInstance = world ? At<uint32_t>(world, WorldOwningGameInstance) : 0;
    uintptr_t manager = gameInstance ? At<uint32_t>(gameInstance, GameInstanceUiManager) : 0;
    return manager ? At<uint8_t>(manager, UiManagerCurrentState) : -1;
}

uintptr_t GiveItem(uintptr_t pc, uintptr_t definition, int count, int quickbar, int slot, bool refresh, int level, int loadedAmmo, bool separate) {
    uintptr_t item = AddItem(pc, definition, count, quickbar, slot, separate, false, level, loadedAmmo);
    if (item && refresh) Refresh(pc);
    return item;
}

// An outpost structure (UFortOutpostItemDefinition: the storm shield, harvesting optimizer...) is an item in the world
// inventory whose entry Level is the structure's level; AFortPlayerControllerOutpost::GetStructureLevel reads it there.
int StructureLevel(uintptr_t pc, uintptr_t definition) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!inventory) return 0;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (item && At<uint32_t>(item, ItemEntry + EntryDefinition) == definition) return At<int32_t>(item, ItemEntry + EntryLevel);
    }
    return 0;
}

void SetStructureLevel(uintptr_t pc, uintptr_t definition, int level) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!inventory) return;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    uintptr_t item = 0;
    for (int32_t i = 0; instances.data && i < instances.num && !item; i++) {
        uintptr_t candidate = At<uint32_t>(instances.data, i * 4);
        if (candidate && At<uint32_t>(candidate, ItemEntry + EntryDefinition) == definition) item = candidate;
    }
    if (!item) item = GiveItem(pc, definition, 1, -1, 0, false);
    if (!item) return;
    At<int32_t>(item, ItemEntry + EntryLevel) = level;
    engine::TArray& entries = At<engine::TArray>(inventory, InventoryEntries);
    for (int32_t e = 0; entries.data && e < entries.num; e++) {
        uintptr_t entry = entries.data + static_cast<uintptr_t>(e) * EntrySize;
        if (SameGuid(entry, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid))) {
            At<int32_t>(entry, EntryLevel) = level;
            MarkEntryDirty(inventory, entry);
        }
    }
}

bool GrantAbility(uintptr_t pawn, uintptr_t abilityClass) {
    return GrantAbilityClasses(pawn, &abilityClass, 1) == 1;
}

bool SetAttribute(uintptr_t pawn, const char* setClass, const char* attribute, float value) {
    return SetBase(pawn, setClass, attribute, value);
}

std::string StatLine(uintptr_t pc, uintptr_t pawn) {
    uintptr_t health = At<uint32_t>(pawn, PawnHealthSet);
    uintptr_t attributes = engine::FindSubobject(pawn, "FortPlayerAttrSet");
    if (!attributes) attributes = engine::FindSubobject(At<uint32_t>(pc, PcPlayerState), "FortPlayerAttrSet");
    char line[200];
    snprintf(line, sizeof(line), "health %.0f/%.0f, shield %.0f/%.0f, fortitude %.0f, offense %.0f, tech %.0f, resistance %.0f",
             health ? At<float>(health, HealthSetHealth) : -1.0f, health ? At<float>(health, HealthSetMaxHealth) : -1.0f,
             health ? At<float>(health, HealthSetCurrentShield) : -1.0f, health ? At<float>(health, HealthSetShield) : -1.0f,
             attributes ? At<float>(attributes, AttrVitality) : -1.0f, attributes ? At<float>(attributes, AttrOffense) : -1.0f,
             attributes ? At<float>(attributes, AttrProwess) : -1.0f, attributes ? At<float>(attributes, AttrDefense) : -1.0f);
    return line;
}

// `editcheck`: why the building pieces around the player can't be edited. The client asks the server to begin editing
// only when ABuildingSMActor::CanBeEdited (vtable +0x47C) agrees: an EditModeSupport made from the blueprint's
// EditModePatternData, bIsPlayerBuildable, no build animation playing, nobody editing it and nothing blocking it. The
// server then equips the edit tool found in the inventory by the game data's definition (UFortGameData +0x994).
// `feedback <event>`: plays a UI feedback event (PlayerUIFeedback) on this copy's player the way the game does
// (008804F0) and logs what it depends on: the controller being local, the bank, the event's sound, a sound component.
void TestFeedback(const std::string& event) {
    uintptr_t pc = engine::LocalPlayerController();
    if (!pc) return;
    int32_t name[2] = {};
    reinterpret_cast<void(__thiscall*)(int32_t*, const char*, int, int)>(engine::Va(0x00D0AB40))(name, event.c_str(), 1, 1);
    bool local = reinterpret_cast<bool(__thiscall*)(uintptr_t)>(At<uint32_t>(At<uint32_t>(pc, 0), 0x300))(pc);
    uintptr_t gameData = reinterpret_cast<uintptr_t(__cdecl*)()>(engine::Va(0x006F1640))();
    uintptr_t bank = gameData ? reinterpret_cast<uintptr_t(__cdecl*)(uintptr_t, int)>(engine::Va(0x0083C0F0))(gameData + 0x91C, 1) : 0;
    uintptr_t entry = bank ? reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, int32_t, int32_t)>(engine::Va(0x00894D20))(bank, name[0], name[1]) : 0;
    uintptr_t root = At<uint32_t>(pc, 0x114);
    int32_t before = root ? At<int32_t>(root, 0x90 + 4) : -1;
    reinterpret_cast<void(__thiscall*)(uintptr_t, int32_t, int32_t)>(engine::Va(0x008804F0))(pc, name[0], name[1]);
    int32_t after = root ? At<int32_t>(root, 0x90 + 4) : -1;
    LOG("player: feedback %s (name %d): local %d, game data %s, bank %s, entry %08X sound %s, components on the controller %d -> %d",
        event.c_str(), name[0], local, engine::Describe(gameData).c_str(), engine::Describe(bank).c_str(), static_cast<unsigned>(entry),
        entry ? engine::Describe(At<uint32_t>(entry, 8)).c_str() : "-", before, after);
}

void EditCheck() {
    uintptr_t pc = engine::LocalPlayerController(), pawn = engine::PawnOf(pc);
    float at[3];
    if (!pawn || !engine::Location(pawn, at)) {
        LOG("editcheck: no pawn");
        return;
    }
    uintptr_t gameData = reinterpret_cast<uintptr_t(__cdecl*)()>(engine::Va(kGameData))();
    const wchar_t* wanted = gameData ? reinterpret_cast<const wchar_t*>(At<uint32_t>(gameData, GameDataEditTool + 0xC)) : nullptr;
    std::string held;
    for (const HeldItem& item : Items(pc))
        if (engine::IsA(item.definition, "FortEditToolItemDefinition")) held += " " + engine::Describe(item.definition);
    LOG("editcheck: the game's edit tool %ls; in the inventory:%s", wanted ? wanted : L"(none)", held.empty() ? " none" : held.c_str());
    int shown = 0;
    for (uintptr_t building : engine::FindAllA("BuildingSMActor")) {
        float where[3];
        if (!engine::Location(building, where)) continue;
        float dx = where[0] - at[0], dy = where[1] - at[1], dz = where[2] - at[2];
        float distance = sqrtf(dx * dx + dy * dy + dz * dz);
        if (distance > kEditCheckRange || !(At<uint8_t>(building, BuildingFlags) & BuildingPlayerBuildable)) continue;
        auto canEdit = reinterpret_cast<bool(__thiscall*)(uintptr_t)>(At<uint32_t>(At<uint32_t>(building, 0), VtCanBeEdited));
        LOG("editcheck: %s %.0f away: can edit %d; pattern %s, support %s, build anim %d, editing %s, blocked by %s, flag %d",
            engine::Name(building).c_str(), distance, canEdit(building), engine::Name(At<uint32_t>(building, BuildingEditPattern)).c_str(),
            engine::Name(At<uint32_t>(building, BuildingEditSupport)).c_str(), At<uint8_t>(building, BuildingAnimType),
            engine::Name(At<uint32_t>(building, BuildingEditingPlayer)).c_str(),
            engine::Name(At<uint32_t>(building, BuildingPlacementBlocker)).c_str(), (At<uint32_t>(building, BuildingBits) >> 6) & 1);
        if (++shown >= 10) break;
    }
    if (!shown) LOG("editcheck: no player-buildable pieces within %.0f", kEditCheckRange);
}

void FillHealth(uintptr_t pawn) {
    uintptr_t health = At<uint32_t>(pawn, PawnHealthSet);
    if (!health) return;
    const char* set = "/Script/FortniteGame.FortHealthSet";
    SetBase(pawn, set, "Health", At<float>(health, HealthSetMaxHealth));
    SetBase(pawn, set, "CurrentShield", At<float>(health, HealthSetShield));
    Call(health, "/Script/FortniteGame.FortHealthSet.OnRep_MaxHealth");
    Call(health, "/Script/FortniteGame.FortHealthSet.OnRep_Health");
    Call(health, "/Script/FortniteGame.FortHealthSet.OnRep_Shield");
    Call(health, "/Script/FortniteGame.FortHealthSet.OnRep_CurrentShield");
}

static bool MoveHarvestGuid(uintptr_t pc,const uint8_t* guid,bool restoring=false){
    if(!engine::IsLive(pc)||net::IsClient()||endzone::Transitioning())return false;
    auto bars=At<uint32_t>(pc,PcQuickBars),inv=At<uint32_t>(pc,PcWorldInventory);
    if(!engine::IsA(bars,"FortQuickBars")||!engine::IsLive(inv))return false;
    auto& slots=At<engine::TArray>(bars,QuickBarsPrimary+QuickBarSlots);
    if(!slots.data||slots.num<=0||slots.num>16)return false;
    auto& zero=At<engine::TArray>(slots.data,0);if(zero.num<0||zero.num>1||(zero.num&&!zero.data))return false;
    if(zero.num&&!memcmp(guid,reinterpret_cast<void*>(zero.data),16))return true;
    uintptr_t incoming=0,old=0;
    auto& instances=At<engine::TArray>(inv,InventoryInstances);
    for(int i=0;instances.data&&i<instances.num;++i){auto item=At<uint32_t>(instances.data,i*4);if(!engine::IsLive(item)||Stored(item))continue;
        auto id=reinterpret_cast<void*>(item+ItemEntry+EntryGuid);
        if(!memcmp(id,guid,16))incoming=item;
        if(zero.num&&!memcmp(id,reinterpret_cast<void*>(zero.data),16))old=item;
    }
    if(!incoming||(zero.num&&!old))return false;
    auto def=At<uint32_t>(incoming,ItemEntry+EntryDefinition),oldDef=old?At<uint32_t>(old,ItemEntry+EntryDefinition):0;
    auto melee=[](uintptr_t d){return engine::IsA(d,"FortWeaponMeleeItemDefinition")||(engine::IsA(d,"FortWeaponItemDefinition")&&engine::Name(d).find("Pickaxe")!=std::string::npos);};
    if(!melee(def)||(old&&!melee(oldDef)&&!(restoring&&engine::Name(def).find("Pickaxe")!=std::string::npos))){LOG("player: harvest rejected incoming=%s old=%s",engine::Describe(def).c_str(),engine::Describe(oldDef).c_str());return false;}
    if(old&&engine::Name(oldDef).find("Pickaxe")!=std::string::npos){
        std::array<uint8_t,16> original{};memcpy(original.data(),reinterpret_cast<const void*>(old+ItemEntry+EntryGuid),16);g_originalHarvest[pc]=original;
    }
    // The existing zero slot has allocated space. Remove all prior references to incoming before replacing it.
    // Old item remains a real, unslotted inventory instance with the same GUID and durability.
    if(!zero.num){if(!engine::Append(zero,guid,16))return false;}else memcpy(reinterpret_cast<void*>(zero.data),guid,16);
    for(int i=1;i<slots.num;++i){auto& arr=At<engine::TArray>(slots.data+i*QuickBarSlotSize,0);
        for(int j=arr.num-1;arr.data&&j>=0;--j)if(!memcmp(reinterpret_cast<void*>(arr.data+j*16),guid,16))RemoveAt(arr,j,16);}
    QueueChange(inv,incoming,false);if(old)QueueChange(inv,old,false);
    OnExecuteItem(pc,guid);
    Refresh(pc);
    LOG("player: harvesting slot %s -> %s (old item retained)",engine::Name(oldDef).c_str(),engine::Name(def).c_str());
    return true;
}

bool HarvestSlotMove(uintptr_t bars,uintptr_t function,void* params,bool swap){
    if(!params||!engine::IsLive(bars)||!engine::IsA(bars,"FortQuickBars"))return false;
    auto pc=At<uint32_t>(bars,ActorOwner);
    if(!engine::IsA(pc,"FortPlayerController")||At<uint32_t>(pc,PcQuickBars)!=bars)return false;
    auto inv=At<uint32_t>(pc,PcWorldInventory);if(!inv)return false;
    auto& slots=At<engine::TArray>(bars,QuickBarsPrimary+QuickBarSlots);
    if(!slots.data||slots.num<=0||slots.num>16)return false;
    auto& zero=At<engine::TArray>(slots.data,0);if(!zero.data||zero.num!=1)return false;
    uint8_t guid[16]{};
    const auto p=reinterpret_cast<uintptr_t>(params);
    if(swap){
        auto qa=otsafety::FieldOf(function,"QuickBarA","ByteProperty",1),qb=otsafety::FieldOf(function,"QuickBarB","ByteProperty",1);
        auto sa=otsafety::FieldOf(function,"SlotA","IntProperty",4),sb=otsafety::FieldOf(function,"SlotB","IntProperty",4);
        if(!sa)sa=otsafety::FieldOf(function,"SlotIndexA","IntProperty",4);if(!sb)sb=otsafety::FieldOf(function,"SlotIndexB","IntProperty",4);
        const bool reflected=qa&&qb&&sa&&sb;
        if(!reflected&&otsafety::Params(function)!=16)return false;
        if(At<uint8_t>(p,reflected?qa.off:0)!=0||At<uint8_t>(p,reflected?qb.off:8)!=0)return false;
        int a=At<int32_t>(p,reflected?sa.off:4),b=At<int32_t>(p,reflected?sb.off:12);if((a==0)==(b==0))return false;
        int other=a==0?b:a;if(other<1||other>=slots.num)return false;
        auto& arr=At<engine::TArray>(slots.data+other*QuickBarSlotSize,0);if(!arr.data||arr.num!=1)return false;
        memcpy(guid,reinterpret_cast<void*>(arr.data),16);
    }else{
        auto id=otsafety::FieldOf(function,"ItemGuid","StructProperty",16);
        auto bar=otsafety::FieldOf(function,"QuickBar","ByteProperty",1);if(!bar)bar=otsafety::FieldOf(function,"QuickBarType","ByteProperty",1);
        auto slot=otsafety::FieldOf(function,"Slot","IntProperty",4);if(!slot)slot=otsafety::FieldOf(function,"SlotIndex","IntProperty",4);
        const bool reflected=id&&bar&&slot;
        if(!reflected&&otsafety::Params(function)!=24)return false;
        if(At<uint8_t>(p,reflected?bar.off:16)!=0||At<int32_t>(p,reflected?slot.off:20)!=0)return false;
        memcpy(guid,reinterpret_cast<void*>(p+(reflected?id.off:0)),16);
    }
    return MoveHarvestGuid(pc,guid);
}
namespace {
using HarvestNative=bool(__thiscall*)(uintptr_t,uintptr_t,uint8_t,int32_t);
HarvestNative originalAccept=nullptr,originalDrop=nullptr;
struct HarvestPending {uintptr_t world=0,pc=0;uint8_t guid[16]{};ULONGLONG ready=0;};
HarvestPending pendingHarvest;
bool IsMeleeDefinition(uintptr_t d){return engine::IsA(d,"FortWeaponMeleeItemDefinition")||(engine::IsA(d,"FortWeaponItemDefinition")&&engine::Name(d).find("Pickaxe")!=std::string::npos);}
bool NativeHarvestItem(uintptr_t item,uint8_t* guid){
    if(net::IsClient()||endzone::Transitioning())return false;
    auto pc=engine::LocalPlayerController();if(!engine::IsLive(pc))return false;
    auto inv=At<uint32_t>(pc,PcWorldInventory);if(!engine::IsLive(inv))return false;
    if(!guid&&IsMeleeDefinition(item))return true;
    auto& instances=At<engine::TArray>(inv,InventoryInstances);
    if(instances.num<0||instances.num>10000)return false;
    uint8_t itemGuid[16]{};bool gotGuid=false;
    if(engine::IsLive(item)&&engine::IsA(item,"FortItem")){
        auto vt=mem::ReadOr<uint32_t>(item),get=mem::ReadOr<uint32_t>(vt+0x1BC);
        if(get&&mem::Readable(get,1)){
            uint8_t tmp[16]{};auto result=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,void*)>(get)(item,tmp);
            if(result&&mem::Copy(itemGuid,result,16)){for(auto c:itemGuid)if(c)gotGuid=true;}
        }
    }
    for(int i=0;instances.data&&i<instances.num;++i){auto v=At<uint32_t>(instances.data,i*4);
        if(!engine::IsLive(v)||Stored(v))continue;
        if(v!=item&&(!gotGuid||memcmp(itemGuid,reinterpret_cast<const void*>(v+ItemEntry+EntryGuid),16)))continue;
        if(!IsMeleeDefinition(At<uint32_t>(v,ItemEntry+EntryDefinition)))return false;
        if(guid)memcpy(guid,reinterpret_cast<const void*>(v+ItemEntry+EntryGuid),16);return true;}
    return false;
}
bool __fastcall AcceptHarvest(uintptr_t self,void*,uintptr_t item,uint8_t bar,int32_t slot){
    if(bar==0&&slot==0&&NativeHarvestItem(item,nullptr))return true;
    return originalAccept&&originalAccept(self,item,bar,slot);
}
bool __fastcall DropHarvest(uintptr_t self,void*,uintptr_t item,uint8_t bar,int32_t slot){
    uint8_t guid[16]{};
    if(bar==0&&slot==0&&NativeHarvestItem(item,guid)){
        pendingHarvest.world=engine::World();pendingHarvest.pc=engine::LocalPlayerController();
        memcpy(pendingHarvest.guid,guid,16);pendingHarvest.ready=GetTickCount64()+150;
        LOG("player: native inventory drop on harvesting slot queued");return true;}
    return originalDrop&&originalDrop(self,item,bar,slot);
}
}
void InstallHarvestUi(){
    static const uint8_t accept[]={0x55,0x8B,0xEC,0x83,0xEC,0x08};
    static const uint8_t drop[]={0x55,0x8B,0xEC,0x83,0xEC,0x10};
    bool a=hook::Install(engine::Va(0x0204F370),accept,sizeof(accept),reinterpret_cast<void*>(&AcceptHarvest),reinterpret_cast<void**>(&originalAccept));
    bool d=hook::Install(engine::Va(0x02016980),drop,sizeof(drop),reinterpret_cast<void*>(&DropHarvest),reinterpret_cast<void**>(&originalDrop));
    LOG("player: native harvest accept=%d drop=%d",a,d);
}
static bool RecoverHarvest(uintptr_t pc,const void* removedGuid,bool force){
    if(net::IsClient()||endzone::Transitioning()||!engine::IsLive(pc)||!engine::IsLive(engine::PawnOf(pc)))return false;
    auto health=At<uint32_t>(engine::PawnOf(pc),PawnHealthSet);
    if(engine::IsLive(health)&&At<float>(health,HealthSetHealth)<=0.0f)return false;
    auto inv=At<uint32_t>(pc,PcWorldInventory),bars=At<uint32_t>(pc,PcQuickBars);
    if(!engine::IsLive(inv)||!engine::IsA(bars,"FortQuickBars"))return false;
    auto& slots=At<engine::TArray>(bars,QuickBarsPrimary+QuickBarSlots);
    if(!slots.data||slots.num<=0||slots.num>16)return false;
    auto& zero=At<engine::TArray>(slots.data,0);if(zero.num<0||zero.num>1||(zero.num&&!zero.data))return false;
    auto& instances=At<engine::TArray>(inv,InventoryInstances);
    if(instances.num<0||instances.num>10000)return false;
    uintptr_t pickaxe=0,exact=0;bool occupied=false,removedStillExists=false;
    auto saved=g_originalHarvest.find(pc);
    for(int i=0;instances.data&&i<instances.num;++i){auto item=At<uint32_t>(instances.data,i*4);if(!engine::IsLive(item)||Stored(item))continue;
        auto id=reinterpret_cast<const void*>(item+ItemEntry+EntryGuid);
        if(zero.num&&!memcmp(id,reinterpret_cast<const void*>(zero.data),16))occupied=true;
        if(removedGuid&&!memcmp(id,removedGuid,16))removedStillExists=true;
        auto d=At<uint32_t>(item,ItemEntry+EntryDefinition);if(engine::Name(d).find("Pickaxe")==std::string::npos)continue;
        if(!pickaxe)pickaxe=item;
        if(saved!=g_originalHarvest.end()&&!memcmp(saved->second.data(),id,16))exact=item;
    }
    if(!ot21::RestoreHarvest(exact||pickaxe,removedStillExists,occupied,force))return false;
    if(zero.num&&!occupied){
        // Repair only the slot's stale reference, never delete an inventory item.
        zero.num=0;
    }
    auto item=exact?exact:pickaxe;if(!item)return false;
    uint8_t guid[16];memcpy(guid,reinterpret_cast<const void*>(item+ItemEntry+EntryGuid),16);
    if(!MoveHarvestGuid(pc,guid,force))return false;
    LOG("player: restored existing harvesting tool %s",engine::Name(At<uint32_t>(item,ItemEntry+EntryDefinition)).c_str());return true;
}
void TickHarvest(){
    if(pendingHarvest.ready&&GetTickCount64()>=pendingHarvest.ready){
        auto p=pendingHarvest;pendingHarvest={};
        if(p.world==engine::World()&&p.pc==engine::LocalPlayerController()&&!endzone::Transitioning())
            LOG("player: queued harvest swap %s",MoveHarvestGuid(p.pc,p.guid)?"completed":"rejected");
    }
    // Also recover from weapon breakage and native slot removal that does not take our drop hook.
    static ULONGLONG next=0;auto now=GetTickCount64();if(now<next)return;next=now+750;
    auto pc=engine::LocalPlayerController();if(g_originalHarvest.count(pc))RecoverHarvest(pc,nullptr,false);
}
void RestoreHarvestTool(){
    if(!RecoverHarvest(engine::LocalPlayerController(),nullptr,true))LOG("player: no existing pickaxe recovered (nothing granted)");
}
// InventoryContext/widget drop path: some client builds reject the item before a server RPC is emitted.
// Resolve the real parameters; no guessed layout is used for this UI entry point.
static bool HarvestTarget(uintptr_t fn,uintptr_t p){
    auto slot=otsafety::FieldOf(fn,"SlotIndex","IntProperty",4);if(!slot)slot=otsafety::FieldOf(fn,"Slot","IntProperty",4);if(!slot)slot=otsafety::FieldOf(fn,"TargetSlot","IntProperty",4);
    auto bar=otsafety::FieldOf(fn,"QuickBar","ByteProperty",1);if(!bar)bar=otsafety::FieldOf(fn,"QuickBarType","ByteProperty",1);if(!bar)bar=otsafety::FieldOf(fn,"TargetQuickbar","ByteProperty",1);if(!bar)bar=otsafety::FieldOf(fn,"InQuickBar","ByteProperty",1);
    if(slot&&bar)return At<int32_t>(p,slot.off)==0&&At<uint8_t>(p,bar.off)==0;
    for(const char* key:{"QuickBarAndSlot","TargetQuickBarAndSlot","Target"}){
        auto pair=otsafety::FieldOf(fn,key,"StructProperty");if(!pair)continue;
        auto st=mem::ReadOr<uint32_t>(pair.prop+0x44);if(engine::Name(st)!="QuickBarAndSlot")continue;
        auto q=otsafety::FieldOf(st,"QuickBar","ByteProperty",1);if(!q)q=otsafety::FieldOf(st,"QuickBarType","ByteProperty",1);
        auto s=otsafety::FieldOf(st,"Slot","IntProperty",4);if(!s)s=otsafety::FieldOf(st,"SlotIndex","IntProperty",4);
        if(q&&s&&q.off<pair.size&&s.off<=pair.size-4)return At<uint8_t>(p+pair.off,q.off)==0&&At<int32_t>(p+pair.off,s.off)==0;
    }
    return false;
}
static uintptr_t HarvestDefinition(uintptr_t fn,uintptr_t p,uintptr_t pc,uint8_t* guid){
    auto inv=At<uint32_t>(pc,PcWorldInventory);if(!engine::IsLive(inv))return 0;
    auto& instances=At<engine::TArray>(inv,InventoryInstances);
    uintptr_t item=0;
    for(const char* key:{"Item","WorldItem","ItemToAdd","DraggedItem","ItemDefinition"}){
        auto f=otsafety::FieldOf(fn,key,"ObjectProperty",4);if(!f)continue;auto obj=At<uint32_t>(p,f.off);
        if(engine::IsA(obj,"FortWeaponMeleeItemDefinition")&&!guid)return obj;
        if(engine::IsA(obj,"FortWorldItem")){item=obj;break;}
    }
    auto id=otsafety::FieldOf(fn,"ItemGuid","StructProperty",16);if(!id)id=otsafety::FieldOf(fn,"ItemGUID","StructProperty",16);
    for(int i=0;instances.data&&i<instances.num;++i){auto v=At<uint32_t>(instances.data,i*4);if(!engine::IsLive(v)||Stored(v))continue;
        if(v!=item&&(!id||memcmp(reinterpret_cast<void*>(v+ItemEntry+EntryGuid),reinterpret_cast<void*>(p+id.off),16)))continue;
        if(guid)memcpy(guid,reinterpret_cast<void*>(v+ItemEntry+EntryGuid),16);return At<uint32_t>(v,ItemEntry+EntryDefinition);
    }
    return 0;
}
bool HarvestUi(uintptr_t fn,void* params,bool drop){
    if((drop&&originalDrop)||(!drop&&originalAccept))return false;
    if(!params)return false;auto pc=engine::LocalPlayerController();if(!engine::IsA(pc,"FortPlayerController"))return false;
    auto p=reinterpret_cast<uintptr_t>(params);if(!HarvestTarget(fn,p))return false;
    uint8_t guid[16]{};auto d=HarvestDefinition(fn,p,pc,drop?guid:nullptr);
    if(!engine::IsA(d,"FortWeaponMeleeItemDefinition")&&!(engine::IsA(d,"FortWeaponItemDefinition")&&engine::Name(d).find("Pickaxe")!=std::string::npos))return false;
    const auto ret=reflected::Boolean(fn,"ReturnValue",otsafety::Params(fn));
    if(!drop){return reflected::Set(ret,p,true);}
    if(net::IsClient())return false; // only the authoritative local inventory can be edited directly
    auto bars=At<uint32_t>(pc,PcQuickBars);auto add=engine::FindFunction("/Script/FortniteGame.FortQuickBars.ServerAddItemInternal");
    auto item=otsafety::FieldOf(add,"ItemGuid","StructProperty",16),bar=otsafety::FieldOf(add,"QuickBar","ByteProperty",1),slot=otsafety::FieldOf(add,"Slot","IntProperty",4);
    if(!bar)bar=otsafety::FieldOf(add,"QuickBarType","ByteProperty",1);if(!slot)slot=otsafety::FieldOf(add,"SlotIndex","IntProperty",4);
    alignas(8) unsigned char rpc[512]{};
    if(item&&bar&&slot){memcpy(rpc+item.off,guid,16);}
    else if(otsafety::Params(add)==24){memcpy(rpc,guid,16);}else return false;
    if(!HarvestSlotMove(bars,add,rpc,false))return false;
    if(ret)reflected::Set(ret,p,true);return true;
}
bool GadgetInSlot(uintptr_t pc, uintptr_t item, int slot) {
    if(!item || slot<0) return false;
    auto bars=At<uint32_t>(pc,PcQuickBars);
    if(!bars) return false;
    auto& slots=At<engine::TArray>(bars,QuickBarsPrimary+QuickBarSlots);
    if(!slots.data || slot>=slots.num) return false;
    auto& guids=At<engine::TArray>(slots.data+slot*QuickBarSlotSize,0);
    for(int i=0;guids.data && i<guids.num;++i)
        if(!memcmp(reinterpret_cast<const void*>(guids.data+i*16),reinterpret_cast<const void*>(item+ItemEntry+EntryGuid),16)) return true;
    return false;
}

bool AssignGadgetSlot(uintptr_t pc, uintptr_t item, int slot) {
    if(GadgetInSlot(pc,item,slot)) return true;
    if(!item || slot<0) return false;
    auto bars=At<uint32_t>(pc,PcQuickBars);
    if(!bars) return false;
    auto& slots=At<engine::TArray>(bars,QuickBarsPrimary+QuickBarSlots);
    if(!slots.data || slot>=slots.num) return false;
    auto& guids=At<engine::TArray>(slots.data+slot*QuickBarSlotSize,0);
    if(guids.num!=0) return false; // never overwrite a different item
    struct { uint8_t guid[16]; uint8_t quickbar,pad[3]; int32_t slot; } p{};
    memcpy(p.guid,reinterpret_cast<const void*>(item+ItemEntry+EntryGuid),16);
    p.slot=slot;
    Call(bars,"/Script/FortniteGame.FortQuickBars.ServerAddItemInternal",&p);
    const bool success=GadgetInSlot(pc,item,slot);
    if(success) Refresh(pc);
    return success;
}

bool LinkGadget(uintptr_t pc, uintptr_t pawn, uintptr_t gadget, uintptr_t abilityClass) {
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem), inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!abilitySystem || !inventory || !abilityClass) return false;
    engine::TArray& specs = At<engine::TArray>(abilitySystem, AbilitySystemSpecs);
    uintptr_t spec = 0;
    for (int32_t i = 0; specs.data && i < specs.num; i++) {
        uintptr_t candidate = specs.data + static_cast<uintptr_t>(i) * SpecSize;
        uintptr_t ability = At<uint32_t>(candidate, SpecAbility);  // the class default object
        if (ability && At<uint32_t>(ability, ObjectClass) == abilityClass) spec = candidate;  // the latest grant
    }
    if (!spec) return false;
    bool linked=false;
    At<uint32_t>(spec, SpecSource) = static_cast<uint32_t>(gadget);
    int32_t handle = At<int32_t>(spec, SpecHandle);
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    engine::TArray& entries = At<engine::TArray>(inventory, InventoryEntries);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (!item || At<uint32_t>(item, ItemEntry + EntryDefinition) != gadget) continue;
        At<int32_t>(item, ItemEntry + EntryAbilityHandle) = handle;
        QueueChange(inventory,item,false);
        linked=true;
        for (int32_t e = 0; entries.data && e < entries.num; e++) {
            uintptr_t entry = entries.data + static_cast<uintptr_t>(e) * EntrySize;
            if (SameGuid(entry, reinterpret_cast<const void*>(item + ItemEntry + EntryGuid))) {
                At<int32_t>(entry, EntryAbilityHandle) = handle;
                MarkEntryDirty(inventory, entry);
            }
        }
    }
    if(linked) Refresh(pc);
    return linked;
}

int RemoveItems(uintptr_t pc, uintptr_t definition, int count) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!inventory) return 0;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    int removed = 0;
    for (int32_t i = 0; instances.data && i < instances.num && removed < count; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (!item || Stored(item) || At<uint32_t>(item, ItemEntry + EntryDefinition) != definition) continue;
        int32_t& have = At<int32_t>(item, ItemEntry + EntryCount);
        if (have <= 0) continue;
        int take = (std::min)(have, count - removed);
        removed += take;
        if (have > take) {
            SetLiveCount(inventory,item,have-take);
        } else {
            RemoveInstance(pc, inventory, i);
            i--;
        }
    }
    if (removed) Refresh(pc);
    return removed;
}

int RemoveItem(uintptr_t pc, const void* guid, int count, uintptr_t* definition) {
    uintptr_t inventory = At<uint32_t>(pc, PcWorldInventory);
    if (!inventory) return 0;
    engine::TArray& instances = At<engine::TArray>(inventory, InventoryInstances);
    for (int32_t i = 0; instances.data && i < instances.num; i++) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (!item || Stored(item) || !SameGuid(item + ItemEntry, guid)) continue;
        if (definition) *definition = At<uint32_t>(item, ItemEntry + EntryDefinition);
        int32_t& have = At<int32_t>(item, ItemEntry + EntryCount);
        int take = count > 0 ? (std::min)(have, count) : have;
        if (have > take) SetLiveCount(inventory,item,have-take);
        else {
            uint8_t removed[16];memcpy(removed,guid,16);
            bool replacedHarvest=false;
            auto bars=At<uint32_t>(pc,PcQuickBars);
            if(engine::IsLive(bars)&&engine::IsA(bars,"FortQuickBars")){
                auto& slots=At<engine::TArray>(bars,QuickBarsPrimary+QuickBarSlots);
                if(slots.data&&slots.num>0&&slots.num<=16){auto& zero=At<engine::TArray>(slots.data,0);
                    replacedHarvest=zero.num==1&&zero.data&&!memcmp(removed,reinterpret_cast<void*>(zero.data),16)&&
                        engine::Name(At<uint32_t>(item,ItemEntry+EntryDefinition)).find("Pickaxe")==std::string::npos;}
            }
            RemoveInstance(pc, inventory, i);
            if(replacedHarvest)RecoverHarvest(pc,removed,true);
        }
        Refresh(pc);
        return take;
    }
    return 0;
}

uintptr_t SpawnPickupAt(uintptr_t definition, int count, const float* from, const float* to, uintptr_t pawn, uintptr_t owner) {
    if (!engine::IsA(definition, "FortWorldItemDefinition") || count <= 0) return 0;
    uintptr_t item = 0;
    Call(definition, "/Script/FortniteGame.FortItemDefinition.CreateTemporaryItemInstanceBP", &item);
    if (!engine::IsLive(item)) return 0;
    uintptr_t pickup = engine::SpawnActor(engine::FindClass("/Script/FortniteGame.FortPickup"), owner);
    if (!pickup) return 0;
    engine::Teleport(pickup, from);
    uint8_t* entry = reinterpret_cast<uint8_t*>(pickup + PickupEntry);
    memcpy(entry, reinterpret_cast<const void*>(item + ItemEntry), EntrySize);
    for (int member : kEntryHeapMembers) memset(entry + member, 0, 12);
    At<int32_t>(pickup + PickupEntry, EntryCount) = count;
    Call(pickup, "/Script/FortniteGame.FortPickup.OnRep_PrimaryPickupItemEntry");
    struct {
        float location[3];
        uintptr_t owner;
        int32_t overrideMaxStack;
    } toss{ { to[0], to[1], to[2] }, pawn, 0 };
    Call(pickup, "/Script/FortniteGame.FortPickup.TossPickup", &toss);
    return pickup;
}

// Death inventory is a snapshot of exact GUIDs, not aggregated by item definition. Keep only
// nonphysical class tools/ability proxies. A failed world pickup leaves its source stack intact.
int DropDeathInventory(uintptr_t pc,const float* at) {
    if(!engine::IsLive(pc)||!at||!std::isfinite(at[0])||!std::isfinite(at[1])||!std::isfinite(at[2]))return 0;
    auto inv=At<uint32_t>(pc,PcWorldInventory);if(!engine::IsLive(inv))return 0;
    auto& items=At<engine::TArray>(inv,InventoryInstances);
    if(items.num<0||items.num>4096||(items.num&&!mem::Readable(items.data,items.num*4)))return 0;
    struct Stack{std::array<uint8_t,16> guid;uintptr_t def;int count;};std::vector<Stack> stacks;
    const auto harvestKit=loadout::Pickaxe(pc);
    for(int i=0;i<items.num;++i){auto item=At<uint32_t>(items.data,i*4);if(!engine::IsLive(item)||Stored(item))continue;
        auto def=At<uint32_t>(item,ItemEntry+EntryDefinition);int n=At<int32_t>(item,ItemEntry+EntryCount);
        // The account harvest kit is not loot. A melee weapon temporarily in slot zero still drops.
        if(def==harvestKit || engine::Name(def).find("Pickaxe")!=std::string::npos)continue;
        if(n<=0||!engine::IsA(def,"FortWorldItemDefinition")||engine::IsA(def,"FortBuildingItemDefinition")||engine::IsA(def,"FortEditToolItemDefinition")||engine::IsA(def,"FortOutpostItemDefinition")||engine::IsA(def,"FortGadgetItemDefinition"))continue;
        Stack x{};memcpy(x.guid.data(),reinterpret_cast<const void*>(item+ItemEntry+EntryGuid),16);x.def=def;x.count=n;stacks.push_back(x);
    }
    RefreshOnce refresh;int dropped=0;g_originalHarvest.erase(pc);
    for(const auto& x:stacks){
        if(!engine::IsLive(pc)||!engine::IsLive(inv)||At<uint32_t>(pc,PcWorldInventory)!=inv||items.num<0||items.num>4096||(items.num&&!mem::Readable(items.data,items.num*4)))break;
        int index=-1;uintptr_t item=0;
        for(int i=0;i<items.num;++i){auto candidate=At<uint32_t>(items.data,i*4);if(engine::IsLive(candidate)&&!Stored(candidate)&&SameGuid(candidate+ItemEntry,x.guid.data())){index=i;item=candidate;break;}}
        if(index<0||At<int32_t>(item,ItemEntry+EntryCount)!=x.count)continue;
        float feet[3]={at[0]+float((dropped%7)-3)*30.f,at[1]+float((dropped/7)%7-3)*30.f,at[2]-70.f};
        const auto level=At<int32_t>(item,ItemEntry+EntryLevel),loadedAmmo=At<int32_t>(item,ItemEntry+EntryLoadedAmmo);
        const int wear=DurabilityOffset();const float durability=wear>=0?At<float>(item,ItemEntry+wear):0.f;
        auto pickup=SpawnPickupAt(x.def,x.count,at,feet,0,pc);
        if(!engine::IsLive(pickup)){LOG("player: death drop failed, retaining %s x%d",engine::Name(x.def).c_str(),x.count);continue;}
        // Pickup has a fresh GUID; copy scalar item metadata without sharing owned memory.
        At<int32_t>(pickup+PickupEntry,EntryLevel)=level;
        At<int32_t>(pickup+PickupEntry,EntryLoadedAmmo)=loadedAmmo;
        if(wear>=0)At<float>(pickup+PickupEntry,wear)=durability;
        Call(pickup,"/Script/FortniteGame.FortPickup.OnRep_PrimaryPickupItemEntry");
        index=-1;
        if(engine::IsLive(inv)&&At<uint32_t>(pc,PcWorldInventory)==inv&&items.num>=0&&items.num<=4096&&(!items.num||mem::Readable(items.data,items.num*4)))
            for(int i=0;i<items.num;++i){auto candidate=At<uint32_t>(items.data,i*4);if(engine::IsLive(candidate)&&!Stored(candidate)&&SameGuid(candidate+ItemEntry,x.guid.data())&&At<int32_t>(candidate,ItemEntry+EntryCount)==x.count){index=i;break;}}
        if(index<0){Call(pickup,"/Script/Engine.Actor.K2_DestroyActor");continue;}
        RemoveInstance(pc,inv,index);++dropped;
        LOG("player: death dropped %s x%d",engine::Name(x.def).c_str(),x.count);
    }
    if(dropped)Refresh(pc);return dropped;
}

// A dropped item lands as a normal pickup (AFortPickup, tossed from the pawn the way the game's own drops are).
bool SpawnPickup(uintptr_t pc, uintptr_t definition, int count) {
    uintptr_t pawn = engine::PawnOf(pc);
    float at[3];
    if (!pawn || !engine::Location(pawn, at)) return false;
    float feet[3] = { at[0], at[1], at[2] - 80.0f };
    return SpawnPickupAt(definition, count, at, feet, pawn, pc) != 0;
}

}  // namespace player
