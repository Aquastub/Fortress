#include "cooldown53.h"
#include "backend.h"
#include "engine.h"
#include "log.h"
#include "mission.h"
#include "reflected_bool.h"
#include <cmath>
#include <iomanip>
#include <locale>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <vector>

namespace loadout {

using engine::At;

namespace {
// The server would have applied the player's hero from their profile; in this client only the outfit part survives
// (ApplyHero). The hero chosen in the lobby comes from the backend's loadout route instead: its type and gender, the
// ability points in the primary and the four secondary traits, the harvest tier and the gadgets picked in the lobby.
//
// UFortHeroType: PrimaryTrait, SecondaryTraits[4] (UFortTrait*), AbilityKits (FHeroAbilityKit, 0x20 each: the kit,
// then its RequiredGPTags). The harvest kits Kit_HarvestWeapon_T01..T08 require Homebase.HarvestWeapon.Tier0..7 and
// hold the pickaxe. UFortTrait: AbilityKitSlots[5], a TArray<UFortAbilityKit*> each, unlocked one per point.
constexpr int HeroPrimaryTrait = 0x770, HeroSecondaryTraits = 0x774, HeroAbilityKits = 0x788, HeroKitSize = 0x20;
constexpr int HeroKitTags = 0x4;  // FGameplayTagContainer: TArray<FGameplayTag> (an FName each, 8 bytes) first
constexpr int TraitKitSlots = 0x418, TraitSlotSize = 0xC, kTraitSlots = 5;
// The hero's DefaultSpecialization (UFortHeroSpecialization) grants kits by hero level, among them the gadgets (Frag
// Grenade, Shockwave...): SpecializationSlots, FFortSpecializationSlot (0x30 each: GrantedAbilityKit, RemovedAbilityKit,
// AttributeRequirements, RequiredTags, MinimumHeroLevel).
constexpr int HeroSpecialization = 0x784, SpecializationSlots = 0x484, SpecSlotSize = 0x30;
constexpr int SpecSlotRemoved = 0x4, SpecSlotTags = 0x14, SpecSlotMinLevel = 0x2C;
// UFortAbilityKit, a UFortAbilitySet (GameplayAbilities, PassiveGameplayEffects) with Gadgets and Items (FAbilityKitItem,
// 0xC each: definition, quantity, replenishment).
constexpr int KitGadgets = 0x148, KitItems = 0x154, KitItemSize = 0xC;
constexpr int GadgetAbility = 0x5BC;  // UFortGadgetItemDefinition.GameplayAbility
constexpr int PcPlayerState = 0x254, PlayerStateHeroType = 0x30C, PlayerStateGender = 0x38C, PlayerStateAbilitySystem = 0x608;
// AFortPawn's IAbilitySystemInterface (its slot 2 returns the pawn's AbilitySystemComponent at +0x770).
constexpr int PawnAbilityInterface = 0x518, PawnAbilitySystem = 0x770;
// UFortAbilitySet::GiveToAbilitySystem(FFortAbilitySetHandle* out, IAbilitySystemInterface*, UObject* source, 0),
// thiscall, ret 10h: grants the set's abilities and applies its passive effects (the AI pawns' own BeginPlay uses it).
constexpr uint32_t kGiveAbilitySet = 0x00575C40;
// Primary quickbar slots (DefaultInput.ini: HotbarKey5/6 are Z and X, HotbarKey8/9 the keys 5 and 6): harvest tool and
// three weapons, the hero's ability gadgets on Z and X, and the homebase gadgets picked in the lobby (Select Your
// Gadgets, the profile's mode loadout; the same for every hero) under the HUD's Gadgets label, keys 5 and 6.
constexpr int kGadgetSlot = 4, kGadgetSlots = 2;
constexpr int kLobbyGadgetSlot = 7;
constexpr size_t kLobbyGadgetSlots = 2;
constexpr uint64_t kAutoSaveMs = 60000;  // the backpack is saved this often too, so closing the game loses little
constexpr int kMaxPoints = 5;
// The hero's stats. The server applied them with the hero's abilities (UFortGlobals::InitializePlayerGameplayAbilities;
// its zone call is compiled out, the lobby still runs it for the hero card): UFortHero::ApplySharedGE puts the hero's
// Fortitude, Offense, Tech and Resistance at its level (its specialization's curves) into the player's attribute set
// through the hero type's CombinedStatSourceGE (GE_SharedStats, set-by-caller magnitudes); the CombinedStatGEs map
// those onto max health, shield, weapon and trap damage; then the player's homebase record adds its bonuses (found by
// the local player in a static map, so the lobby's record is still there in a zone). The same calls are made here.
constexpr uint32_t kApplySharedGE = 0x00749DA0;         // UFortHero (UAbilitySystemComponent*), thiscall, ret 4
constexpr uint32_t kHomebaseRecord = 0x0079F8B0;        // (ULocalPlayer*) -> the player's homebase record, cdecl
constexpr uint32_t kApplyHomebaseEffects = 0x007B3330;  // record (IAbilitySystemInterface*, 0), thiscall, ret 8
constexpr int PcPlayer = 0x288;                         // APlayerController.Player
constexpr int HeroCombinedStatGEs = 0x794, StatEffectSize = 0x8;  // FGameplayEffectApplicationInfo: class, level
// The base attributes come from the hero's pawn class: its PawnStatHandle row (FFortPlayerPawnStats: health, shield,
// speeds, stamina, regeneration). The server wrote them into the player state's attribute sets as base values; the lobby
// still does it for the hero card's proxy actor. In a zone they stayed at the sets' defaults (health -1, speeds 0), and
// the mapped effects multiplied that base.
constexpr uint32_t kGetPawnStats = 0x0083C250;       // AFortPawn: const FFortPawnStats* (), thiscall
constexpr uint32_t kInitAttributeSets = 0x008ADDB0;  // FFortPlayerAttributeSets (const FFortPawnStats*), thiscall, ret 4
constexpr int PlayerStateAttributeSets = 0x5F0;      // health, damage, movement, construction, player, homebase sets
constexpr int PawnHealthSet = 0x754, HealthSetMaxHealth = 0x24;
constexpr int StatsMaxHealth = 0x0, StatsWalk = 0x4, StatsRun = 0x8, StatsSprint = 0xC, StatsMaxStamina = 0x34;
constexpr int StatsMaxShield = 0x50;
constexpr uint32_t kFallbackPawnStats = 0x03188BE0;  // what GetPawnStats returns without a row
constexpr float kMinRowSpeed = 50.0f;
// The hero type's own pawn class (PlayerPawn_Ninja_C...). The zone's game mode spawns its DefaultPawnClass,
// PlayerPawn_Generic_C, whatever the hero; the hero pawns add the class's gameplay tags (a gadget's RequiredEquipTags).
// FortGameMode keeps AGameMode's GetDefaultPawnClassForController_Implementation (vtable +0x2D4), wrapped here.
constexpr int HeroOverridePawnClass = 0x7D0, SoftPath = 0xC, ObjectClass = 0xC, ClassDefaultObject = 0xA8;
constexpr uint32_t kDefaultPawnClassEntry = 0x02704DD4, kDefaultPawnClass = 0x016B5CF0;  // AGameMode (AController*), ret 4
// The mapped effects read the hero's stats from their source, the effect context's instigator. The ability system's
// own context names the player state, through which no ability system is found here, so every magnitude fell back to 0
// (max health 0, weapon damage 0). The context is made the same way and the pawn named instigator instead.
constexpr uint32_t kMakeEffectContext = 0x01F696E0;  // UAbilitySystemComponent (FGameplayEffectContextHandle* out), ret 4
constexpr int EffectContextHandleSize = 0xC, HandleContext = 0x4, VtAddInstigator = 0x8;  // (instigator, causer)
// Without the lobby's hero item: the specialization's curves at the loadout's level, straight into the attributes.
// bool FCurveTableRowHandle::Eval(float x, float* y, const FString& context), thiscall, ret 0Ch.
constexpr uint32_t kEvalCurveRow = 0x0166EFE0;
constexpr int SpecStatCurves[] = { 0x494, 0x4A0, 0x4AC, 0x4B8 };  // Vitality, Offense, Prowess, Defence
constexpr const char* kStatAttributes[] = { "Vitality", "Offense", "Prowess", "Defense" };

struct Loadout {
    std::string hero, permadeathHero, heroVariant;
    int gender = 0;
    int voicePitch = 100;
    int level = 1;
    int points[5] = {};  // primary, alpha, beta, gamma, delta
    int harvest = -1;
    int defended[5] = {};
    int entryDefended[5] = {};
    int installed[5] = {}, activeDefense[5] = {};
    std::vector<std::string> gadgets = {"",""};
    std::map<std::string, int64_t> reserves; // profile stock not carried into the zone
    std::vector<std::pair<std::string, int>> items;  // world item asset path, count: the profile's materials
    struct Carried {
        std::string path;
        int count, slot;
        float durability = -1;
        int level=1, loadedAmmo=-1;
    };
    struct Build {int region=0;std::string path;float pos[3]{},rot[3]{};int mirror=0;};
    bool buildSchema=false;
    std::vector<Build> builds;
    bool storageSchema=false;
    struct Stored {int region;std::string path;int count;float wear;int level=1,loadedAmmo=0;};
    std::vector<Stored> storage;
    bool backpackSaved = false;  // explicit empty save is different from a new account
    std::vector<Carried> backpack;  // theater0: what the player carried out of the last zone
    struct Structure {
        int outpost;
        std::string asset;
        int level;
    };
    std::vector<Structure> structures;  // the outposts' structures and their levels
};

// The materials given at the start (definition, path, count), for what was used or gathered by the end.
struct Material {
    uintptr_t definition;
    std::string path;
    int count;
    int64_t reserve = 0;
};
// Every player in the zone has their own loadout (co-op: the host and the players who joined it), fetched by account;
// what was given and granted is kept per controller and per ability system.
std::set<uintptr_t> g_failedBackpacks; // preserve unreadable equipment independently of material saves
std::map<uintptr_t,std::string> g_deathReports; // immutable repeatable final snapshot
std::set<uintptr_t> g_storageReady;
// State scoped to the current world, only the host owns an outpost layout.
int g_buildRestoreState=0; // 0 pending, 1 spawning, 2 verified, 3 failed (do not overwrite)
size_t g_buildRestoreIndex=0;
std::vector<Loadout::Build> g_buildRestore;
uint64_t g_buildVerifyAt=0;
std::set<uintptr_t> g_loadedControllers; // inventory initialized from a successful profile response
std::map<uintptr_t, std::vector<Material>> g_materials;  // by controller, game thread only
std::map<uintptr_t,int> g_pendingAmplifier;
std::map<uintptr_t, uint64_t> g_nextAutoSave;            // by controller

// The ability system lives on the player state, so a respawned pawn has the hero's kits and stats already.
// The ability systems the heroes' stats and kits went into, with their player's controller (forgotten when they leave).
std::map<uintptr_t, uintptr_t> g_statsAbilitySystems;
std::map<uintptr_t, uintptr_t> g_kitsAbilitySystems;
// A controller's pawn class, resolved from its lobby hero before it spawns (0: the zone's default); the spawn reads it.
std::map<uintptr_t, uintptr_t> g_pawnClasses;  // game thread

enum State { kIdle, kPending, kDone, kFailed };
struct Entry {
    State state = kIdle;
    Loadout loadout;
    std::map<std::string, std::pair<std::string,int>> schematics;  // the profile's schematic item ids -> their names (kept out of Loadout,
                                                     // which is copied around: about a thousand of them)
};
std::mutex g_lock;                      // the requests' worker threads write these
std::map<std::string, Entry> g_entries;  // by account id
int g_generation = 0;                   // a request from an earlier world is ignored

bool IsLocal(uintptr_t pc);

Loadout Parse(const std::string& text, std::map<std::string, std::pair<std::string,int>>& schematics) {
    Loadout lobby;
    std::istringstream lines(text);
    int stockSchema = 0;
    for (std::string line; std::getline(lines, line);) {
        std::istringstream words(line);
        std::string key;
        words >> key;
        if (key == "stock_schema") words >> stockSchema;
        else if (key == "hero") words >> lobby.hero;
        else if(key=="hero_variant")words>>lobby.heroVariant;
        else if(key=="hero_pitch"){int p=100;if(words>>p&&p>=90&&p<=110)lobby.voicePitch=p;}
        else if (key == "permadeath_hero") words >> lobby.permadeathHero;
        else if (key == "gender") words >> lobby.gender;
        else if (key == "level") words >> lobby.level;
        else if (key == "points") for (int& points : lobby.points) words >> points;
        else if (key == "harvest") words >> lobby.harvest;
        else if (key == "defended") { int region=0, level=0; words >> region >> level; if (region >= 1 && region <= 4) lobby.defended[region] = level; }
        else if (key == "installed" || key == "active_defense") { int region=0,level=0; words>>region>>level; if(region>=1 && region<=4 && level>=0 && level<=6) (key=="installed"?lobby.installed:lobby.activeDefense)[region]=level; }
        else if (key == "gadget_slot") {
            int slot=-1; std::string name;
            words >> slot >> name;
            if(slot>=0 && slot<2 && !name.empty()) lobby.gadgets[slot]=name;
        } else if (key == "gadget") {
            std::string name; words >> name;
            auto slot=std::find(lobby.gadgets.begin(),lobby.gadgets.end(),std::string{});
            if(slot!=lobby.gadgets.end() && !name.empty()) *slot=name;
        } else if (key == "item") {
            std::string path;
            int count = 0;
            words >> path >> count;
            if (!path.empty() && count >= 0) lobby.items.emplace_back(path, count);
        } else if (key == "reserve") {
            std::string path; int64_t count = 0;
            words >> path >> count;
            if (!path.empty() && count > 0) lobby.reserves[path] = count;
        } else if (key == "structure") {
            Loadout::Structure structure{ 0, "", 0 };
            words >> structure.outpost >> structure.asset >> structure.level;
            if (structure.outpost > 0 && !structure.asset.empty() && structure.level > 0) lobby.structures.push_back(structure);
        } else if (key == "schematic") {
            std::string id, name;
            words >> id >> name;
            int level=1;if(!(words>>level)||level<1||level>1000)level=1;
            if (!id.empty() && !name.empty()) schematics[id] = {name,level};
        } else if (key == "build_schema") {
            int schema=0;words>>schema;lobby.buildSchema=schema==1;
        } else if (key == "build") {
            Loadout::Build e;words>>e.region>>e.path;
            for(float& x:e.pos) words>>x;
            for(float& x:e.rot) words>>x;
            words>>e.mirror;
            if(words && e.region>=1 && e.region<=4 && (e.mirror==0 || e.mirror==1) && e.path.rfind("/Game/Building/ActorBlueprints/Player/",0)==0 && lobby.builds.size()<4096)
                lobby.builds.push_back(e);
            else lobby.buildSchema=false;
        } else if (key == "storage_schema") {
            int schema=0;words>>schema;lobby.storageSchema=schema==1;
        } else if (key == "storage") {
            Loadout::Stored entry{};words>>entry.region>>entry.path>>entry.count>>entry.wear>>entry.level>>entry.loadedAmmo;
            if(words && entry.region>=1 && entry.region<=4 && entry.count>0 && entry.count<=1000000 && entry.level>=-1 && entry.level<=1000 && entry.loadedAmmo>=-1 && entry.loadedAmmo<=1000000) lobby.storage.push_back(entry);
            else lobby.storageSchema=false;
        } else if (key == "backpack_saved") {
            lobby.backpackSaved = true;
        } else if (key == "backpack") {
            Loadout::Carried carried{ "", 0, -1 };
            words >> carried.path >> carried.count >> carried.slot;
            words >> carried.durability;
            if(!(words>>carried.level)||carried.level<0||carried.level>1000)carried.level=1;
            if(!(words>>carried.loadedAmmo)||carried.loadedAmmo<0||carried.loadedAmmo>1000000)carried.loadedAmmo=-1;
            if (!carried.path.empty() && carried.count > 0) lobby.backpack.push_back(carried);
        }
    }
    if (stockSchema != 5) LOG("loadout: WARNING: expected Update 5 backend (stock_schema 5), got %d; update both components", stockSchema);
    std::copy(lobby.defended,lobby.defended+5,lobby.entryDefended);
    return lobby;
}

bool Get(uintptr_t pc, Loadout& out) {
    std::string account = pc ? backend::AccountId(pc) : "";
    std::lock_guard<std::mutex> guard(g_lock);
    auto entry = g_entries.find(account);
    if (account.empty() || entry == g_entries.end() || entry->second.state != kDone) return false;
    out = entry->second.loadout;
    return true;
}

std::string TagNames(uintptr_t container) {
    engine::TArray& tags = At<engine::TArray>(container, 0);
    std::string names;
    for (int32_t i = 0; tags.data && i < tags.num && i < 8; i++)
        names += (names.empty() ? "" : ",") + engine::NameOf(At<int32_t>(tags.data, i * 8));
    return names;
}

// The harvest kit for the loadout's tier, or 0. Tier n (tag Homebase.HarvestWeapon.Tier<n>) is Kit_HarvestWeapon_T0<n+1>;
// matched by name, as the tags' FNames don't read back reliably here.
uintptr_t HarvestKit(uintptr_t heroType, int tier) {
    engine::TArray& kits = At<engine::TArray>(heroType, HeroAbilityKits);
    char wanted[32];
    snprintf(wanted, sizeof(wanted), "Kit_HarvestWeapon_T%02d", tier + 1);
    for (int32_t i = 0; kits.data && i < kits.num; i++) {
        uintptr_t kit = At<uint32_t>(kits.data + static_cast<uintptr_t>(i) * HeroKitSize, 0);
        if (kit && engine::Name(kit) == wanted) return kit;
    }
    return 0;
}

bool IsHarvestKit(uintptr_t kit) {
    return kit && engine::Name(kit).rfind("Kit_HarvestWeapon_", 0) == 0;
}

uintptr_t HeroType(uintptr_t pc) {
    uintptr_t ps = pc ? At<uint32_t>(pc, PcPlayerState) : 0;
    uintptr_t heroType = ps ? At<uint32_t>(ps, PlayerStateHeroType) : 0;
    return engine::IsA(heroType, "FortHeroType") ? heroType : 0;
}

// The pawn's ability-system interface, checked: its GetAbilitySystemComponent must return the pawn's component.
uintptr_t AbilityInterface(uintptr_t pawn) {
    uintptr_t iface = pawn + PawnAbilityInterface, vtable = At<uint32_t>(iface, 0);
    if (vtable < engine::Va(0x02600000) || vtable >= engine::Va(0x03400000)) return 0;
    auto get = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(At<uint32_t>(vtable, 8));
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem);
    return abilitySystem && get(iface) == abilitySystem ? iface : 0;
}

struct Granted {
    int kits = 0, abilities = 0, effects = 0, items = 0, gadgets = 0;
    std::string names;
};

// A gadget, into the primary quickbar's `slot` (-1: the inventory only).
void GiveGadget(uintptr_t pc, uintptr_t pawn, uintptr_t gadget, bool items, int slot, Granted& granted) {
    if (!engine::IsA(gadget, "FortGadgetItemDefinition")) return;
    uintptr_t ability = At<uint32_t>(gadget, GadgetAbility);
    // Resolve the ability first, then link before the final HUD refresh. A granted spec alone is not a usable item.
    if (!ability || !engine::IsChildOf(ability,"GameplayAbility")) {
        LOG("loadout: missing gadget ability %s",engine::Name(gadget).c_str()); return;
    }
    cooldown53::Restore(gadget,ability);
    uintptr_t item=items?player::GiveItem(pc,gadget,1,slot>=0?0:-1,slot>=0?slot:0,false):0;
    // Hero and lobby ability kits can already have granted the spec. Do not duplicate it.
    bool linked=player::LinkGadget(pc,pawn,gadget,ability);
    if(!linked) {player::GrantAbility(pawn,ability);linked=player::LinkGadget(pc,pawn,gadget,ability);}
    if(items && (!item || (slot>=0 && !player::AssignGadgetSlot(pc,item,slot))))
        LOG("loadout: gadget %s rejected by quickbar slot %d (item %s)",engine::Name(gadget).c_str(),slot,engine::Describe(item).c_str());
    // The quickbar fires a gadget through its item, which must hold the granted ability's handle (a respawned pawn's
    // new abilities too).
    if (!linked) {
        LOG("loadout: %s has no linked item/spec for %s", engine::Name(gadget).c_str(), engine::Name(ability).c_str());
        return;
    }
    granted.gadgets++;
    granted.names += " +" + engine::Name(gadget);
}

void ApplyAbilitySet(uintptr_t pawn,uintptr_t iface,uintptr_t kit,Granted& granted) {
    if (!engine::IsA(kit, "FortAbilitySet")) return;
    struct {
        uint8_t abilitySystem[8];  // TWeakObjectPtr
        engine::TArray abilities, effects;
    } handle{};
    reinterpret_cast<void*(__thiscall*)(uintptr_t, void*, uintptr_t, uintptr_t, uint32_t)>(engine::Va(kGiveAbilitySet))(
        kit, &handle, iface, pawn, 0);
    granted.kits++;
    granted.abilities += handle.abilities.num;
    granted.effects += handle.effects.num;
    granted.names += " " + engine::Name(kit);
    if (handle.abilities.data) engine::Free(reinterpret_cast<void*>(handle.abilities.data));
    if (handle.effects.data) engine::Free(reinterpret_cast<void*>(handle.effects.data));
}
void GrantKit(uintptr_t pc, uintptr_t pawn, uintptr_t iface, uintptr_t kit, bool items, bool kitItems, Granted& granted) {
    ApplyAbilitySet(pawn,iface,kit,granted);
    if (!engine::IsA(kit, "FortAbilityKit")) return;
    engine::TArray& kitItemList = At<engine::TArray>(kit, KitItems);
    for (int32_t i = 0; items && kitItems && kitItemList.data && i < kitItemList.num; i++) {
        uintptr_t entry = kitItemList.data + static_cast<uintptr_t>(i) * KitItemSize;
        uintptr_t definition = At<uint32_t>(entry, 0);
        int32_t quantity = At<int32_t>(entry, 4);
        if (definition && player::GiveItem(pc, definition, quantity > 0 ? quantity : 1, -1, 0)) granted.items++;
    }
    engine::TArray& gadgets = At<engine::TArray>(kit, KitGadgets);
    for (int32_t i = 0; gadgets.data && i < gadgets.num; i++)
        GiveGadget(pc, pawn, At<uint32_t>(gadgets.data, i * 4), items, granted.gadgets < kGadgetSlots ? kGadgetSlot + granted.gadgets : -1,
                   granted);
}

// A gadget picked in the lobby by name (G_Teleporter): /Game/Abilities/Player/Generic/Gadgets/<folder>/<name>, the
// folder being the name without "G_" but for a few.
std::string GadgetKey(std::string name) {
    auto slash=name.find_last_of("/.: "); if(slash!=std::string::npos) name=name.substr(slash+1);
    std::string key; for(unsigned char c:name) if(std::isalnum(c)) key+=char(std::tolower(c));
    if(key.rfind("kitgeneric",0)==0) key.erase(0,10);
    else if(key.rfind("kit",0)==0) key.erase(0,3);
    if(key.rfind("gadget",0)==0) key.erase(0,6);
    else if(name.rfind("G_",0)==0 || name.rfind("g_",0)==0) key.erase(0,1);
    if(key.rfind("generic",0)==0) key.erase(0,7);
    return key;
}
uintptr_t LobbyGadget(const std::string& name,uintptr_t* selectedKit=nullptr) {
    if(selectedKit) *selectedKit=0;
    if(name.empty()) return 0;
    static const struct {const char* alias; const char* folder; const char* kit;} kits[]={
        {"banner","Banner","Kit_Generic_Banner"}, {"proximitymines","Proximity_Mines","Kit_Generic_ProximityMines"},
        {"slowfield","SlowField","Kit_Generic_SlowField"}, {"teleporter","Teleporter","Kit_Teleporter"},
        {"adrenalinerush","AdrenalineRush","Kit_Generic_AdrenalineRush"}, {"airstrike","AirStrike","Kit_AirStrike"},
        {"supplydrop","SupplyDrop","Kit_SupplyDrop"}, {"botturret","Bot_Turret","Kit_Generic_BotTurret"}
    };
    auto key=GadgetKey(name);
    for(const auto& k:kits) {
        if(key!=k.alias) continue;
        std::string path=std::string("/Game/Abilities/Player/Generic/Gadgets/")+k.folder+"/"+k.kit+"."+k.kit;
        auto kit=engine::Load(std::wstring(path.begin(),path.end()));
        if(!engine::IsA(kit,"FortAbilityKit")) continue;
        auto& list=At<engine::TArray>(kit,KitGadgets);
        uintptr_t only=0; int valid=0;
        for(int i=0;list.data && i<list.num && i<16;++i) {
            auto gadget=At<uint32_t>(list.data,i*4);
            if(!engine::IsA(gadget,"FortGadgetItemDefinition")) continue;
            only=gadget; ++valid;
            if(GadgetKey(engine::Name(gadget))==key) {if(selectedKit)*selectedKit=kit;return gadget;}
        }
        if(valid==1) {if(selectedKit)*selectedKit=kit;return only;}
    }
    if(name.rfind("/Game/",0)==0) {
        auto def=engine::Load(std::wstring(name.begin(),name.end()));
        if(engine::IsA(def,"FortGadgetItemDefinition")) return def;
    }

    static const struct {
        const char* name;
        const char* folder;
    } kFolders[] = { { "G_Seeker", "SeekerBomb" }, { "G_Cart", "Track" }, { "G_Track", "Track" }, { "G_DebugAttributeGain", "Debug" } };
    // Resolve identifiers that the lobby sends as bare names or Gadget_* names too.
    for (const auto& k:kits) if(key==k.alias) {
        std::string folder=k.folder;
        std::string canonical=folder;
        if(key=="proximitymines") canonical="ProximityMines";
        if(key=="botturret") canonical="BotTurret";
        for(const auto& candidate: {std::string("G_")+canonical,std::string("G_")+folder,std::string("Gadget_")+canonical}) {
            std::string full="/Game/Abilities/Player/Generic/Gadgets/"+folder+"/"+candidate+"."+candidate;
            auto def=engine::Load(std::wstring(full.begin(),full.end()));
            if(engine::IsA(def,"FortGadgetItemDefinition")) return def;
        }
    }
    std::string folder = name.rfind("G_", 0) == 0 ? name.substr(2) : name;
    for (const auto& entry : kFolders)
        if (name == entry.name) folder = entry.folder;
    std::string path = "/Game/Abilities/Player/Generic/Gadgets/" + folder + "/" + name + "." + name;
    uintptr_t gadget = engine::Load(std::wstring(path.begin(), path.end()));
    return engine::IsA(gadget, "FortGadgetItemDefinition") ? gadget : 0;
}

// A kit of the hero's, and whether its items are given (the harvest kit's pickaxe comes with the zone's own kit).
struct HeroKit {
    uintptr_t kit;
    bool items;
};

// The specialization's kits up to the hero's level, without those a later slot removes (no slot here needs tags).
void SpecializationKits(uintptr_t specialization, int level, std::vector<HeroKit>& kits) {
    if (!engine::IsA(specialization, "FortHeroSpecialization")) return;
    engine::TArray& slots = At<engine::TArray>(specialization, SpecializationSlots);
    std::vector<uintptr_t> removed;
    for (int32_t i = 0; slots.data && i < slots.num; i++) {
        uintptr_t slot = slots.data + static_cast<uintptr_t>(i) * SpecSlotSize;
        if (At<int32_t>(slot, SpecSlotMinLevel) <= level && At<uint32_t>(slot, SpecSlotRemoved))
            removed.push_back(At<uint32_t>(slot, SpecSlotRemoved));
    }
    for (int32_t i = 0; slots.data && i < slots.num; i++) {
        uintptr_t slot = slots.data + static_cast<uintptr_t>(i) * SpecSlotSize;
        uintptr_t kit = At<uint32_t>(slot, 0);
        if (!kit || At<int32_t>(slot, SpecSlotMinLevel) > level || !TagNames(slot + SpecSlotTags).empty()) continue;
        if (std::find(removed.begin(), removed.end(), kit) != removed.end()) continue;
        kits.push_back({ kit, true });
    }
}

void TraitKits(uintptr_t trait, int points, std::vector<HeroKit>& kits) {
    if (!engine::IsA(trait, "FortTrait")) return;
    for (int slot = 0; slot < kTraitSlots && slot < points; slot++) {
        engine::TArray& slotKits = At<engine::TArray>(trait, TraitKitSlots + slot * TraitSlotSize);
        for (int32_t i = 0; slotKits.data && i < slotKits.num; i++) kits.push_back({ At<uint32_t>(slotKits.data, i * 4), true });
    }
}

// The hero's kits for the loadout: inherent ones (those without requirements, and the harvest kit of the loadout's
// tier), the specialization's up to the hero's level and the traits' by points.
std::vector<HeroKit> Kits(uintptr_t heroType, const Loadout& lobby) {
    std::vector<HeroKit> kits;
    uintptr_t harvest = lobby.harvest >= 0 ? HarvestKit(heroType, lobby.harvest) : 0;
    engine::TArray& inherent = At<engine::TArray>(heroType, HeroAbilityKits);
    for (int32_t i = 0; inherent.data && i < inherent.num; i++) {
        uintptr_t entry = inherent.data + static_cast<uintptr_t>(i) * HeroKitSize;
        uintptr_t kit = At<uint32_t>(entry, 0);
        if (kit == harvest) kits.push_back({ kit, false });
        else if (!IsHarvestKit(kit) && TagNames(entry + HeroKitTags).empty()) kits.push_back({ kit, true });
    }
    SpecializationKits(At<uint32_t>(heroType, HeroSpecialization), lobby.level, kits);
    TraitKits(At<uint32_t>(heroType, HeroPrimaryTrait), (std::min)(lobby.points[0], kMaxPoints), kits);
    for (int i = 0; i < 4; i++)
        TraitKits(At<uint32_t>(heroType, HeroSecondaryTraits + i * 4), (std::min)(lobby.points[i + 1], kMaxPoints), kits);
    return kits;
}

// What the hero's kits give (the gadgets, the grenades they throw, the pickaxe): given anew in every zone, so never
// carried out of one.
std::vector<uintptr_t> HeroItems(uintptr_t pc) {
    std::vector<uintptr_t> items;
    Loadout lobby;
    uintptr_t heroType = HeroType(pc);
    if (!Get(pc, lobby) || !heroType) return items;
    for (const HeroKit& kit : Kits(heroType, lobby)) {
        if (!engine::IsA(kit.kit, "FortAbilityKit")) continue;
        engine::TArray& kitItems = At<engine::TArray>(kit.kit, KitItems);
        for (int32_t i = 0; kitItems.data && i < kitItems.num; i++)
            items.push_back(At<uint32_t>(kitItems.data + static_cast<uintptr_t>(i) * KitItemSize, 0));
        engine::TArray& gadgets = At<engine::TArray>(kit.kit, KitGadgets);
        for (int32_t i = 0; gadgets.data && i < gadgets.num; i++) items.push_back(At<uint32_t>(gadgets.data, i * 4));
    }
    return items;
}

bool FromHero(const std::vector<uintptr_t>& heroItems, uintptr_t definition) {
    return engine::IsA(definition, "FortGadgetItemDefinition") ||
           std::find(heroItems.begin(), heroItems.end(), definition) != heroItems.end();
}

std::wstring ReadWide(uintptr_t at) {
    const wchar_t* data = reinterpret_cast<const wchar_t*>(At<uint32_t>(at, 0));
    int32_t num = At<int32_t>(at, 4);
    return data && num > 1 ? std::wstring(data, num - 1) : std::wstring();
}

// The hero type's own pawn class, loaded (game thread), or 0.
uintptr_t HeroPawnClass(uintptr_t heroType) {
    std::wstring path = heroType ? ReadWide(heroType + HeroOverridePawnClass + SoftPath) : L"";
    uintptr_t cls = path.empty() ? 0 : engine::Load(path);
    return cls && engine::IsChildOf(cls, "FortPlayerPawn") ? cls : 0;
}

uintptr_t __fastcall DefaultPawnClass(uintptr_t gameMode, void*, uintptr_t controller) {
    uintptr_t cls = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uintptr_t)>(engine::Va(kDefaultPawnClass))(gameMode, controller);
    auto resolved = g_pawnClasses.find(controller);
    uintptr_t pawnClass = resolved != g_pawnClasses.end() ? resolved->second : 0;
    if (pawnClass && engine::IsA(controller, "FortPlayerController")) {
        LOG("loadout: %s spawns as %s instead of %s", engine::Name(controller).c_str(), engine::Name(pawnClass).c_str(),
            engine::Name(cls).c_str());
        return pawnClass;
    }
    return cls;
}

// The controller belongs to this copy of the game (its UPlayer is a ULocalPlayer, not a joined player's connection).
bool IsLocal(uintptr_t pc) {
    return pc && engine::IsA(At<uint32_t>(pc, PcPlayer), "LocalPlayer");
}

// The base attributes from the hero pawn class's stats row, as base values, as the server's spawn set them.
void InitBaseStats(uintptr_t pc, uintptr_t pawn, uintptr_t heroType) {
    uintptr_t pawnClass = HeroPawnClass(heroType);
    if (!pawnClass) pawnClass = At<uint32_t>(pawn, ObjectClass);
    uintptr_t defaults = pawnClass ? At<uint32_t>(pawnClass, ClassDefaultObject) : 0;
    uintptr_t ps = At<uint32_t>(pc, PcPlayerState), sets = ps ? ps + PlayerStateAttributeSets : 0;
    if (!defaults || !sets || !At<uint32_t>(sets, 0)) {
        LOG("loadout: no base stats (%s, the player state's health set %s)", engine::Describe(pawnClass).c_str(),
            sets ? engine::Describe(At<uint32_t>(sets, 0)).c_str() : "null");
        return;
    }
    uintptr_t stats = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(engine::Va(kGetPawnStats))(defaults);
    if (!stats || stats == engine::Va(kFallbackPawnStats) || !(At<float>(stats, StatsWalk) >= kMinRowSpeed)) {
        // No row: its stand-in has walk/run/sprint 10. Only a health base, so the mapped effects multiply a real one.
        LOG("loadout: %s has no pawn stats row; max health base 100 only", engine::Name(pawnClass).c_str());
        player::SetAttribute(pawn, "/Script/FortniteGame.FortHealthSet", "MaxHealth", 100.0f);
        return;
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t)>(engine::Va(kInitAttributeSets))(sets, stats);
    LOG("loadout: base stats from %s: max health %.0f, max shield %.0f, walk %.0f, run %.0f, sprint %.0f, stamina %.0f%s",
        engine::Name(pawnClass).c_str(), At<float>(stats, StatsMaxHealth), At<float>(stats, StatsMaxShield), At<float>(stats, StatsWalk),
        At<float>(stats, StatsRun), At<float>(stats, StatsSprint), At<float>(stats, StatsMaxStamina),
        At<uint32_t>(sets, 0) == At<uint32_t>(pawn, PawnHealthSet) ? "" : " (not the pawn's health set!)");
}

// An effect context naming the pawn as instigator, so effects that read their source's attributes find its ability system.
void PawnContext(uintptr_t abilitySystem, uintptr_t pawn, uint8_t* handle) {
    reinterpret_cast<void*(__thiscall*)(uintptr_t, void*)>(engine::Va(kMakeEffectContext))(abilitySystem, handle);
    uintptr_t context = *reinterpret_cast<uint32_t*>(handle + HandleContext);
    if (context)
        reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t, uintptr_t)>(At<uint32_t>(At<uint32_t>(context, 0), VtAddInstigator))(
            context, pawn, pawn);
}

// The lobby's item for the zone's hero type (the profile's items outlive the trip to the zone), or 0.
uintptr_t HeroItem(uintptr_t heroType) {
    uintptr_t function = engine::FindFunction("/Script/FortniteGame.FortHero.GetHeroTypeBP");
    std::vector<uintptr_t> heroes = engine::FindAllA("FortHero");
    uintptr_t found = 0;
    for (uintptr_t hero : heroes) {
        uintptr_t type = 0;
        if (function) engine::ProcessEvent(hero, function, &type);
        if (type == heroType && !found) found = hero;
    }
    LOG("loadout: %zu hero item(s) here; %s", heroes.size(),
        found ? ("the zone's is " + engine::Describe(found)).c_str() : "none of the zone's hero type");
    return found;
}

// The hero's four stats from its specialization's curves at the loadout's level, as the attributes' base values.
bool StatsFromCurves(uintptr_t pawn, uintptr_t heroType, int level) {
    uintptr_t specialization = At<uint32_t>(heroType, HeroSpecialization);
    if (!engine::IsA(specialization, "FortHeroSpecialization")) return false;
    struct {
        const wchar_t* data;
        int32_t num, max;
    } context{};
    std::string values;
    for (int i = 0; i < 4; i++) {
        float value = 0.0f;
        if (!reinterpret_cast<bool(__thiscall*)(uintptr_t, float, float*, const void*)>(engine::Va(kEvalCurveRow))(
                specialization + SpecStatCurves[i], static_cast<float>(level), &value, &context))
            continue;  // no such curve
        player::SetAttribute(pawn, "/Script/FortniteGame.FortPlayerAttrSet", kStatAttributes[i], value);
        values += std::string(values.empty() ? "" : ", ") + kStatAttributes[i] + " " + std::to_string(static_cast<int>(value));
    }
    LOG("loadout: %s at level %d from its curves: %s", engine::Name(specialization).c_str(), level, values.c_str());
    return !values.empty();
}
}  // namespace

bool Install() {
    bool ok = engine::PatchPointer(kDefaultPawnClassEntry, kDefaultPawnClass, reinterpret_cast<void*>(&DefaultPawnClass));
    LOG("loadout: %s", ok ? "zone players spawn as their lobby hero's pawn class" : "FortGameMode's pawn class slot not as expected");
    return ok;
}

void Resolve(uintptr_t pc) {
    Loadout lobby;
    if (!pc || g_pawnClasses.count(pc) || !Settled(pc)) return;
    g_pawnClasses[pc] = 0;
    if (!Get(pc, lobby) || lobby.hero.empty()) return;
    std::wstring name(lobby.hero.begin(), lobby.hero.end());
    uintptr_t heroType = engine::Load(L"/Game/Heroes/" + name + L"." + name);
    uintptr_t pawnClass = engine::IsA(heroType, "FortHeroType") ? HeroPawnClass(heroType) : 0;
    g_pawnClasses[pc] = pawnClass;
    LOG("loadout: %s (%s)'s pawn class is %s", lobby.hero.c_str(), engine::Name(pc).c_str(),
        pawnClass ? engine::Name(pawnClass).c_str() : "the zone's default");
}

std::string SchematicName(uintptr_t pc, const std::string& itemId) {
    std::string account = pc ? backend::AccountId(pc) : "";
    std::lock_guard<std::mutex> guard(g_lock);
    auto entry = g_entries.find(account);
    if (entry == g_entries.end()) return "";
    auto found = entry->second.schematics.find(itemId);
    return found != entry->second.schematics.end() ? found->second.first : "";
}
int SchematicLevel(uintptr_t pc, const std::string& itemId) {
    const auto account=pc?backend::AccountId(pc):"";
    std::lock_guard<std::mutex> guard(g_lock);
    const auto entry=g_entries.find(account);if(entry==g_entries.end())return 1;
    const auto found=entry->second.schematics.find(itemId);
    return found==entry->second.schematics.end()?1:found->second.second;
}

// A joined player left: what was kept by their controller goes, or a player joining later at the same address (the
// controller's memory is reused) would get their pawn class, materials or "stats already applied".
void Forget(uintptr_t pc) {
    g_pawnClasses.erase(pc);
    g_deathReports.erase(pc);
    g_materials.erase(pc);
    g_pendingAmplifier.erase(pc);
    g_storageReady.erase(pc);
    g_loadedControllers.erase(pc);
    g_failedBackpacks.erase(pc);
    g_nextAutoSave.erase(pc);
    for (auto* systems : { &g_statsAbilitySystems, &g_kitsAbilitySystems })
        for (auto it = systems->begin(); it != systems->end();) it = it->second == pc ? systems->erase(it) : std::next(it);
}

void Reset() {
    g_statsAbilitySystems.clear();
    g_kitsAbilitySystems.clear();
    g_pawnClasses.clear();
    g_materials.clear();
    g_pendingAmplifier.clear();
    g_deathReports.clear();
    g_storageReady.clear();
    g_buildRestoreState=0;g_buildRestoreIndex=0;g_buildRestore.clear();g_buildVerifyAt=0;
    g_loadedControllers.clear();
    g_failedBackpacks.clear();
    g_nextAutoSave.clear();
    std::lock_guard<std::mutex> guard(g_lock);
    g_entries.clear();
    g_generation++;
}

void Fetch(uintptr_t pc) {
    std::string account = pc ? backend::AccountId(pc) : "";
    if (account.empty()) return;  // the player state's net id is not there yet; asked again next tick
    int generation;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        Entry& entry = g_entries[account];
        if (entry.state != kIdle) return;
        entry.state = kPending;
        generation = g_generation;
    }
    std::wstring path = L"/fortnite/api/game/v2/ot65/loadout/" + std::wstring(account.begin(), account.end());
    backend::Get(path, [generation, account](int status, const std::string& body) {
        std::map<std::string, std::pair<std::string,int>> schematics;
        Loadout lobby = status == 200 ? Parse(body, schematics) : Loadout{};
        {
            std::lock_guard<std::mutex> guard(g_lock);
            if (generation != g_generation) return;
            Entry& entry = g_entries[account];
            entry.loadout = lobby;
            entry.schematics.swap(schematics);
            entry.state = status == 200 ? kDone : kFailed;
        }
        if (status == 200)
            LOG("loadout: %s's lobby hero is %s (gender %d), points %d %d %d %d %d, harvest tier %d, %zu gadget(s), %zu "
                "material(s)", account.c_str(), lobby.hero.c_str(), lobby.gender, lobby.points[0], lobby.points[1],
                lobby.points[2], lobby.points[3], lobby.points[4], lobby.harvest, static_cast<size_t>(std::count_if(lobby.gadgets.begin(),lobby.gadgets.end(),[](const std::string& s){return !s.empty();})), lobby.items.size());
        else
            LOG("loadout: the backend's loadout route answered %d for %s; the zone's own hero is kept", status, account.c_str());
    });
}

bool Settled(uintptr_t pc) {
    std::string account = pc ? backend::AccountId(pc) : "";
    std::lock_guard<std::mutex> guard(g_lock);
    auto entry = g_entries.find(account);
    return entry != g_entries.end() && (entry->second.state == kDone || entry->second.state == kFailed);
}

void Prepare(uintptr_t pc) {
    Loadout lobby;
    uintptr_t ps = pc ? At<uint32_t>(pc, PcPlayerState) : 0;
    if (!Get(pc, lobby) || lobby.hero.empty() || !engine::IsA(ps, "FortPlayerState")) return;
    std::wstring name(lobby.hero.begin(), lobby.hero.end());
    uintptr_t heroType = engine::Load(L"/Game/Heroes/" + name + L"." + name);
    if (!engine::IsA(heroType, "FortHeroType")) {
        LOG("loadout: no hero type %s in this build; keeping %s", lobby.hero.c_str(), engine::Name(HeroType(pc)).c_str());
        return;
    }
    uintptr_t before = At<uint32_t>(ps, PlayerStateHeroType);
    At<uint32_t>(ps, PlayerStateHeroType) = static_cast<uint32_t>(heroType);
    if (lobby.gender == 1 || lobby.gender == 2) At<uint8_t>(ps, PlayerStateGender) = static_cast<uint8_t>(lobby.gender);
    if (before != heroType) LOG("loadout: the player state's hero %s -> %s", engine::Name(before).c_str(), engine::Name(heroType).c_str());
}

uintptr_t Pickaxe(uintptr_t pc) {
    Loadout lobby;
    uintptr_t heroType = HeroType(pc);
    if (!Get(pc, lobby) || lobby.harvest < 0 || !heroType) return 0;
    uintptr_t kit = HarvestKit(heroType, lobby.harvest), pickaxe = 0;
    if (kit) {
        engine::TArray& items = At<engine::TArray>(kit, KitItems);
        if (items.data && items.num > 0) pickaxe = At<uint32_t>(items.data, 0);  // FAbilityKitItem.Item
    }
    if (!engine::IsA(pickaxe, "FortWeaponItemDefinition")) {
        LOG("loadout: %s has no harvest kit for tier %d", engine::Name(heroType).c_str(), lobby.harvest);
        return 0;
    }
    LOG("loadout: pickaxe %s (%s)", engine::Name(pickaxe).c_str(), engine::Name(kit).c_str());
    return pickaxe;
}

bool GiveMaterials(uintptr_t pc) {
    Loadout lobby;
    std::vector<Material>& materials = g_materials[pc];
    materials.clear();
    if (!Get(pc, lobby) || lobby.items.empty()) return false;
    // Resolve each distinct definition once; track a zero stack without creating a zero-count item.
    std::map<uintptr_t, Material> unique;
    for (const auto& item : lobby.items) {
        if (item.first.find("/Game/Missions/Secondary/BluGlo/") == 0) continue;
        uintptr_t definition = engine::Load(std::wstring(item.first.begin(), item.first.end()));
        if (!engine::IsA(definition, "FortItemDefinition")) {
            LOG("loadout: no world item %s", item.first.c_str());
            continue;
        }
        auto inserted = unique.emplace(definition, Material{definition, item.first, 0});
        auto& m = inserted.first->second;
        if (inserted.second) { auto reserve = lobby.reserves.find(item.first); if (reserve != lobby.reserves.end()) m.reserve = reserve->second; }
        m.count = (std::min)(999, m.count + (std::min)(999, item.second));
    }
    for (auto& pair : unique) {
        auto& m = pair.second;
        if (m.count == 0 || player::GiveItem(pc, m.definition, m.count, -1, 0, false))
            materials.push_back(m);
        else LOG("loadout: could not give %s", m.path.c_str());
    }
    LOG("loadout: %zu of %zu materials from %s's profile", materials.size(), lobby.items.size(), engine::Name(pc).c_str());
    if (!materials.empty()) g_loadedControllers.insert(pc);
    return !materials.empty();
}

bool GiveBackpack(uintptr_t pc) {
    Loadout lobby;
    if (!Get(pc, lobby)) return false;
    if (lobby.backpack.empty()) return lobby.backpackSaved;
    std::vector<uintptr_t> heroItems = HeroItems(pc);
    std::string names;
    int given = 0;
    for (const auto& carried : lobby.backpack) {
        if (carried.path.find("/Game/Missions/Secondary/BluGlo/") == 0) continue;
        uintptr_t definition = engine::Load(std::wstring(carried.path.begin(), carried.path.end()));
        if (!definition) {
            LOG("loadout: the backpack's %s is not in this build; preserving saved equipment; stock can still save", carried.path.c_str());
            g_failedBackpacks.insert(pc);
            continue;
        }
        if (FromHero(heroItems, definition)) continue;  // saved before hero items were left out; the hero gives them
        bool slotted = carried.slot >= 1;  // slot 0 is the hero's harvest tool
        // Weapons are one per item: a save from before stacks were refused can hold "2 rifles" in one entry; the
        // others go to the backpack as items of their own.
        uintptr_t primary=0;
        if (engine::IsA(definition, "FortWeaponItemDefinition") && carried.count > 1) {
            for (int extra = 1; extra < carried.count; extra++) {
                uintptr_t item=player::GiveItem(pc,definition,1,-1,0,false,carried.level,carried.loadedAmmo,true);
                if (!item) g_failedBackpacks.insert(pc); else player::RestoreDurability(pc,item,carried.durability);
            }
            primary=player::GiveItem(pc,definition,1,slotted?0:-1,slotted?carried.slot:0,false,carried.level,carried.loadedAmmo,true);
        } else primary=player::GiveItem(pc,definition,carried.count,slotted?0:-1,slotted?carried.slot:0,false,carried.level,carried.loadedAmmo,true);
        if (!primary) {g_failedBackpacks.insert(pc);continue;}
        player::RestoreDurability(pc,primary,carried.durability);
        given++;
        names += " " + engine::Name(definition) + (carried.count > 1 ? " x" + std::to_string(carried.count) : "");
    }
    LOG("loadout: the backpack brought %d item(s):%s", given, names.c_str());
    return lobby.backpackSaved || !lobby.backpack.empty();
}

bool IsHeroItem(uintptr_t pc,uintptr_t definition) {return FromHero(HeroItems(pc),definition);}
bool StorageReady(uintptr_t pc) {return g_storageReady.count(pc) && !g_failedBackpacks.count(pc);}
void GiveStorage(uintptr_t pc) {
    Loadout loaded;int region=game::OutpostNumber();
    if(!game::Outpost() || net::IsClient() || pc!=engine::LocalPlayerController() || !g_loadedControllers.count(pc) ||
       g_failedBackpacks.count(pc) || !Get(pc,loaded) || !loaded.storageSchema || !player::StorageSupported() || region<1 || region>4) {LOG("storage: vault disabled; no compatible loaded profile or reflected entry field");return;}
    auto zone=backend::ZoneInstanceId();
    if(backend::JsonField(zone,"theaterId").empty() || backend::JsonField(zone,"theaterMissionId").empty()) {LOG("storage: no selected Outpost mission identity");return;}
    for(const auto& e:loaded.storage) if(e.region==region) {
        auto def=engine::Load(std::wstring(e.path.begin(),e.path.end()));
        if(!def || !player::GiveStored(pc,def,e.count,e.wear,e.level,e.loadedAmmo)) {LOG("storage: restore failed for %s; vault transfers and saves disabled",e.path.c_str());return;}
    }
    g_storageReady.insert(pc);LOG("storage: region %d restored",region);
}
bool MissionBluGlo(const std::string& path) {
    return path.find("/Game/Missions/Secondary/BluGlo/") == 0;
}

// The object path of a definition ("FortWeaponRangedItemDefinition /Game/...X.X" -> "/Game/...X.X").
std::string PathOf(uintptr_t object) {
    std::string full = engine::Describe(object);
    size_t space = full.find(' ');
    return space == std::string::npos ? full : full.substr(space + 1);
}

// The native SaveBuildings implementation is a stub in this client. Persist the original
// player-build class and transform, not a reconstruction from consumed materials.
static bool CollectOutpostBuilds(std::vector<Loadout::Build>& builds) {
    auto gm=engine::GameMode();
    auto cls=engine::FindClass("/Script/FortniteGame.BuildingSMActor");
    auto rot=engine::FindFunction("/Script/Engine.Actor.K2_GetActorRotation");
    if(!engine::IsLive(gm) || !cls || !rot) return false;
    engine::TArray actors{};
    reinterpret_cast<void(__cdecl*)(uintptr_t,uintptr_t,engine::TArray*)>(engine::Va(0x016B4FB0))(gm,cls,&actors);
    bool ok=actors.num>=0 && actors.num<100000 && (actors.data || actors.num==0);
    for(int i=0;ok && i<actors.num;i++) {
        auto actor=At<uint32_t>(actors.data,i*4);
        if(!engine::IsLive(actor)) continue;
        auto klass=At<uint32_t>(actor,0xC);
        auto path=PathOf(klass);
        if(path.rfind("/Game/Building/ActorBlueprints/Player/",0)!=0) continue;
        if(path.size()>420 || path.size()<2 || path.compare(path.size()-2,2,"_C") || path.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_./-")!=std::string::npos) {ok=false;break;}
        auto placed=reflected::Boolean(klass,"bPlayerPlaced",0x2000);
        auto mirrored=reflected::Boolean(klass,"bMirrored",0x2000);
        auto destroyed=reflected::Boolean(klass,"bDestroyed",0x2000);
        if(!placed || !mirrored) {ok=false;break;}
        if(!reflected::Get(placed,actor) || (destroyed && reflected::Get(destroyed,actor))) continue;
        Loadout::Build e;e.region=game::OutpostNumber();e.path=path;e.mirror=reflected::Get(mirrored,actor)?1:0;
        if(!engine::Location(actor,e.pos)) {ok=false;break;}
        engine::ProcessEvent(actor,rot,e.rot);
        for(float x:e.pos) if(!std::isfinite(x) || std::fabs(x)>2000000) ok=false;
        for(float x:e.rot) if(!std::isfinite(x) || std::fabs(x)>3600) ok=false;
        if(builds.size()>=1024) {ok=false;break;}
        builds.push_back(e);
    }
    engine::Free(reinterpret_cast<void*>(actors.data));
    return ok;
}
static bool SameBuild(const Loadout::Build& a,const Loadout::Build& b) {
    if(a.path!=b.path || a.mirror!=b.mirror) return false;
    for(int i=0;i<3;i++) if(std::fabs(a.pos[i]-b.pos[i])>5 || std::fabs(std::remainder(a.rot[i]-b.rot[i],360.0f))>2) return false;
    return true;
}
void RestoreOutpostBuilds(uintptr_t pc) {
    if(!game::Outpost() || net::IsClient() || pc!=engine::LocalPlayerController() || !engine::IsLive(pc) || At<uint8_t>(pc,0xC8)!=3 || !g_loadedControllers.count(pc) || g_buildRestoreState>=2) return;
    if(!g_buildRestoreState) {
        Loadout lobby;
        if(!Get(pc,lobby)) return;
        if(!lobby.buildSchema) {g_buildRestoreState=3;LOG("outpost builds: missing or invalid backend schema; layout save disabled");return;}
        for(auto& e:lobby.builds) if(e.region==game::OutpostNumber()) g_buildRestore.push_back(e);
        std::stable_sort(g_buildRestore.begin(),g_buildRestore.end(),[](const auto& a,const auto& b){return a.pos[2]<b.pos[2];});
        g_buildRestoreState=1;
        LOG("outpost builds: restoring %zu player structures",g_buildRestore.size());
    }
    if(g_buildRestoreIndex<g_buildRestore.size()) {
        auto create=engine::FindFunction("/Script/FortniteGame.FortPlayerController.ServerCreateBuildingActor");
        std::vector<Loadout::Build> existing;
        if(!create || !CollectOutpostBuilds(existing)) {g_buildRestoreState=3;LOG("outpost builds: actor query failed; retaining saved layout");return;}
        // Bounded batches avoid blocking the game thread while classes are loaded.
        for(int batch=0;batch<12 && g_buildRestoreIndex<g_buildRestore.size();batch++,g_buildRestoreIndex++) {
            const auto& e=g_buildRestore[g_buildRestoreIndex];
            if(std::any_of(existing.begin(),existing.end(),[&](const auto& x){return SameBuild(e,x);})) continue;
            auto cls=engine::Load(std::wstring(e.path.begin(),e.path.end()));
            if(!engine::IsChildOf(cls,"BuildingSMActor")) {g_buildRestoreState=3;LOG("outpost builds: class not found %s; retaining prior layout",e.path.c_str());return;}
            struct {uintptr_t buildingClass;int32_t previousLevel,upgradeLevel;float location[3],rotation[3];bool mirrored;uint8_t pad[3];} p{};
            p.buildingClass=cls;std::copy(e.pos,e.pos+3,p.location);std::copy(e.rot,e.rot+3,p.rotation);p.mirrored=e.mirror!=0;
            auto& freeBits=At<uint8_t>(pc,0x8D0);bool wasFree=(freeBits&2)!=0;freeBits|=2;
            engine::ProcessEvent(pc,create,&p);
            if(!wasFree) freeBits&=static_cast<uint8_t>(~2);
        }
        g_buildVerifyAt=GetTickCount64()+2000;
        return;
    }
    if(GetTickCount64()<g_buildVerifyAt) return;
    std::vector<Loadout::Build> actual;
    if(!CollectOutpostBuilds(actual)) {g_buildRestoreState=3;LOG("outpost builds: could not verify restored layout; retaining prior save");return;}
    for(auto& e:g_buildRestore) if(std::none_of(actual.begin(),actual.end(),[&](const auto& x){return SameBuild(e,x);})) {
        g_buildRestoreState=3;LOG("outpost builds: native placement rejected %s at %.0f %.0f %.0f; preserving prior save",e.path.c_str(),e.pos[0],e.pos[1],e.pos[2]);return;
    }
    g_buildRestoreState=2;
    LOG("outpost builds: layout ready (%zu matched)",g_buildRestore.size());
}
static void AppendOutpostBuilds(uintptr_t pc,std::string& json) {
    if(!game::Outpost() || pc!=engine::LocalPlayerController() || net::IsClient() || g_buildRestoreState!=2) return;
    auto zone=backend::ZoneInstanceId();auto theater=backend::JsonField(zone,"theaterId"),mission=backend::JsonField(zone,"theaterMissionId");
    if(theater.empty() || mission.empty()) return;
    std::vector<Loadout::Build> builds;
    if(!CollectOutpostBuilds(builds)) {LOG("outpost builds: snapshot failed; previous layout preserved");return;}
    std::ostringstream s;s.imbue(std::locale::classic());s<<std::setprecision(9);
    s<<",\"outpostBuilds\":{\"outpost\":"<<game::OutpostNumber()<<",\"theaterId\":\""<<theater<<"\",\"missionGuid\":\""<<mission<<"\",\"pieces\":[";
    for(size_t i=0;i<builds.size();i++) {
        auto& e=builds[i];if(i)s<<',';
        s<<"{\"path\":\""<<e.path<<"\",\"position\":["<<e.pos[0]<<','<<e.pos[1]<<','<<e.pos[2]<<"],\"rotation\":["<<e.rot[0]<<','<<e.rot[1]<<','<<e.rot[2]<<"],\"mirrored\":"<<(e.mirror?"true":"false")<<'}';
    }
    s<<"]}}";json.pop_back();json+=s.str();
    LOG("outpost builds: saving %zu player structures",builds.size());
}
static void TrackCarriedStock(uintptr_t pc,const std::vector<player::HeldItem>& heldItems) {
    auto& tracked = g_materials[pc];
    for (const auto& held : heldItems) {
        if (!engine::IsA(held.definition, "FortAmmoItemDefinition") &&
            !engine::IsA(held.definition, "FortIngredientItemDefinition") &&
            !engine::IsA(held.definition, "FortResourceItemDefinition")) continue;
        const std::string path = PathOf(held.definition);
        if (MissionBluGlo(path)) continue;
        if (path.find("/Game/Weapons/AmmoItemData/") != 0 && path.find("/Game/Loot/Ingredients/") != 0 &&
            path.find("/Game/Loot/ResourcePickups/") != 0) continue;
        if (path.find("/Game/Weapons/AmmoItemData/") == 0) {
            const std::string name = engine::Name(held.definition);
            if (name != "AmmoDataBulletsLight" && name != "AmmoDataBulletsMedium" && name != "AmmoDataBulletsHeavy" &&
                name != "AmmoDataShells" && name != "AmmoDataEnergyCell") continue;
        }
        if (path.find("/Game/Loot/ResourcePickups/") == 0) {
            const std::string name = engine::Name(held.definition);
            if (name != "WoodItemData" && name != "StoneItemData" && name != "MetalItemData") continue;
        }
        if (path.find("/Game/Loot/Ingredients/Ingredient_") != 0 && path.find("/Game/Loot/Ingredients/") == 0 && engine::Name(held.definition) != "OutpostUpgrade_StormShieldAmplifier") continue;
        if (std::none_of(tracked.begin(), tracked.end(), [&](const Material& m) { return m.definition == held.definition; }))
            tracked.push_back({held.definition, path, 0});
    }
}

void Save(uintptr_t pc, bool autosave, const std::string& deathHeroId, bool voidDeath) {
    auto existing = g_deathReports.find(pc);
    if (existing != g_deathReports.end()) {
        if (!autosave) backend::Post(L"/fortnite/api/game/v2/ot65/zone/leave", existing->second, [](int status,const std::string&) { LOG("loadout: death report retry %d",status); });
        return;
    }
    if (game::Tutorial()) {  // the tutorial's inventory isn't the player's: the real backpack and materials stay as they are
        if (!autosave) LOG("loadout: the tutorial's inventory is not saved");
        return;
    }
    std::string account = backend::AccountId(pc);
    if (account.empty()) {
        if (!autosave) LOG("loadout: no account id; the backpack is not saved");
        return;
    }
    Loadout loaded;
    if (!g_loadedControllers.count(pc) || !Get(pc, loaded)) {
        LOG("loadout: no successful loadout; refusing to overwrite the saved inventory with fallback items");
        return;
    }
    // The backpack: what the player holds, minus what every zone gives anew (building pieces, the edit tool, the hero's
    // harvest tool in slot 0, gadgets and the rest of the hero's kit items), the materials (counted below) and mission
    // items.
    const auto heldItems = player::Items(pc);
    if (heldItems.empty() && deathHeroId.empty()) {
        LOG("loadout: inventory is unavailable; refusing to erase the saved inventory");
        return;
    }
    std::vector<uintptr_t> heroItems = HeroItems(pc);
    std::string backpack, materials, names;
    int carried = 0;
    for (const player::HeldItem& item : heldItems) {
        if (item.count <= 0 || engine::Name(item.definition).find("Pickaxe")!=std::string::npos || FromHero(heroItems, item.definition) || MissionBluGlo(PathOf(item.definition)) ||
            engine::IsA(item.definition, "FortBuildingItemDefinition") ||
            engine::IsA(item.definition, "FortEditToolItemDefinition") || engine::IsA(item.definition, "FortResourceItemDefinition") ||
            engine::IsA(item.definition, "FortIngredientItemDefinition") || engine::IsA(item.definition, "FortAmmoItemDefinition") ||
            engine::IsA(item.definition, "FortNeverPersistItemDefinition") ||
            engine::IsA(item.definition, "FortOutpostItemDefinition"))  // the outpost's structures are kept apart
            continue;
        backpack += std::string(carried ? "," : "") + "{\"path\":\"" + PathOf(item.definition) + "\",\"count\":" +
                    std::to_string(item.count) + ",\"slot\":" + std::to_string(item.slot==0?-1:item.slot) + ",\"durability\":" + std::to_string(item.durability) + ",\"level\":" + std::to_string((std::max)(0,item.level)) + ",\"loadedAmmo\":" + std::to_string(item.loadedAmmo) + "}";
        names += " " + engine::Name(item.definition);
        carried++;
    }
    // Send repeatable stock snapshots (including zero) instead of advancing the delta baseline before HTTP succeeds.
    // Discover newly acquired ammo/ingredients too; the previous code only saved definitions held on arrival.
    TrackCarriedStock(pc,heldItems);
    auto& tracked = g_materials[pc];
    int changed = 0;
    for (const Material& material : tracked) {
        // BluGlo is granted fresh per mission and is not part of persistent material stock.
        if (material.path.find("/Game/Missions/Secondary/BluGlo/") == 0) continue;
        int now = player::CountItems(pc, material.definition);
        if (now < 0) continue;
        materials += std::string(changed ? "," : "") + "{\"path\":\"" + material.path + "\",\"count\":" + std::to_string(static_cast<int64_t>(now) + material.reserve) + "}";
        changed++;
    }
    const bool preserve = g_failedBackpacks.count(pc) != 0;
    if (!deathHeroId.empty() && preserve) return;
    if (preserve) { backpack.clear(); carried = 0; }
    std::string json = "{\"accountId\":\"" + account + "\",\"preserveBackpack\":" + (preserve ? "true" : "false") + ",\"backpack\":[" + backpack + "],\"materialCounts\":[" + materials + "]}";
    if(!preserve && game::Outpost() && StorageReady(pc)) {
        auto zone=backend::ZoneInstanceId();auto theater=backend::JsonField(zone,"theaterId"),mission=backend::JsonField(zone,"theaterMissionId");
        if(!theater.empty()&&!mission.empty()) {
            std::string stored;for(const auto& item:player::Items(pc,true)) {
                if(item.count<=0) continue;
                if(!stored.empty()) stored+=",";
                stored+="{\"path\":\""+PathOf(item.definition)+"\",\"count\":"+std::to_string(item.count)+",\"durability\":"+std::to_string(item.durability)+",\"level\":"+std::to_string(item.level)+",\"loadedAmmo\":"+std::to_string(item.loadedAmmo)+"}";
            }
            json.pop_back();json+=",\"storageVault\":{\"outpost\":"+std::to_string(game::OutpostNumber())+",\"theaterId\":\""+theater+"\",\"missionGuid\":\""+mission+"\",\"items\":["+stored+"]}}";
        }
    }
    if(!preserve && (deathHeroId.empty()||voidDeath)) AppendOutpostBuilds(pc,json);
    auto amp=g_pendingAmplifier.find(pc);
    if (amp!=g_pendingAmplifier.end() && game::Outpost()) {
        const auto zone=backend::ZoneInstanceId();
        const auto theater=backend::JsonField(zone,"theaterId"), mission=backend::JsonField(zone,"theaterMissionId");
        if(!theater.empty() && !mission.empty()) {
            json.pop_back();
            json += ",\"amplifierInstall\":{\"outpost\":"+std::to_string(game::OutpostNumber())+",\"level\":"+std::to_string(amp->second)+",\"theaterId\":\""+theater+"\",\"missionGuid\":\""+mission+"\"}}";
        }
    }
    if (!deathHeroId.empty()) {
        json.pop_back();
        json += ",\"deathHeroId\":\"" + deathHeroId + "\"" + (voidDeath ? ",\"voidDeath\":true}" : "}");
        g_deathReports[pc] = json;
    }
    LOG("loadout: %s the backpack (%d item(s):%s) and %d material count(s)", autosave ? "autosaving" : "saving", carried,
        names.c_str(), changed);
    bool reportingAmplifier=amp!=g_pendingAmplifier.end();
    backend::Post(L"/fortnite/api/game/v2/ot65/zone/leave", json, [autosave,reportingAmplifier,account,deathHeroId](int status, const std::string& body) {
        if(status==200&&!deathHeroId.empty())player::PrefetchDeathNotice58(account,deathHeroId);
        if (status != 200 || !autosave || reportingAmplifier) LOG("loadout: the backend saved the zone's inventory: %d %s", status, body.substr(0, 300).c_str());
        if(reportingAmplifier) LOG("loadout: amplifier installation save %s (HTTP %d)",status==200?"accepted":"NOT accepted",status);
    });
}

bool PermadeathReady55(uintptr_t pc,bool voidDeath) {
    Loadout loaded;
    return engine::IsLive(pc)&&!game::Tutorial()&&(!game::Outpost()||voidDeath)&&!net::IsClient()&&g_loadedControllers.count(pc)&&!g_failedBackpacks.count(pc)&&!g_deathReports.count(pc)&&Get(pc,loaded)&&!loaded.permadeathHero.empty()&&!backend::AccountId(pc).empty();
}
void OnHeroDeath(uintptr_t pc,const float* deathAt,bool voidDeath) {
    Loadout loaded;
    if(!PermadeathReady55(pc,voidDeath)||!Get(pc,loaded))return;
    // The frontend player-state ID can be temporarily unavailable after travel.
    player::RememberDeathAccount57(backend::AccountId(pc),loaded.permadeathHero);
    // Register all stock while it still exists, including resources acquired since the last autosave.
    TrackCarriedStock(pc,player::Items(pc));
    const int dropped=player::DropDeathInventory(pc,deathAt);
    LOG("loadout: permadeath dropped %d carried stack(s); saving resulting stock and backpack",dropped);
    Save(pc,false,loaded.permadeathHero,voidDeath);
}

void AutoSave(uintptr_t pc, uint64_t now) {
    uint64_t& next = g_nextAutoSave[pc];
    if (!next || now < next) {
        if (!next) next = now + kAutoSaveMs;
        return;
    }
    next = now + kAutoSaveMs;
    Save(pc, true);
}

void Grant(uintptr_t pc, uintptr_t pawn, bool items) {
    Loadout lobby;
    uintptr_t heroType = HeroType(pc);
    if (!Get(pc, lobby) || !heroType || !engine::IsA(pawn, "FortPawn")) return;
    uintptr_t iface = AbilityInterface(pawn);
    if (!iface) {
        LOG("loadout: %s's ability-system interface is not where expected; no hero abilities", engine::Name(pawn).c_str());
        return;
    }
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem);
    if (g_kitsAbilitySystems.count(abilitySystem)) {
        LOG("loadout: the hero's kits are on this ability system already (a respawn)");
        return;
    }
    g_kitsAbilitySystems[abilitySystem] = pc;
    Granted granted;
    for (const HeroKit& kit : Kits(heroType, lobby)) GrantKit(pc, pawn, iface, kit.kit, items, kit.items, granted);
    std::vector<uintptr_t> picked;
    for (size_t slot=0;slot<lobby.gadgets.size() && slot<kLobbyGadgetSlots;++slot) {
        const auto& name=lobby.gadgets[slot];
        if(name.empty()) continue;
        uintptr_t selectedKit=0;
        uintptr_t gadget = LobbyGadget(name,&selectedKit);
        if (!gadget) {
            LOG("loadout: no gadget %s in this build", name.c_str());
        } else if (picked.size() < kLobbyGadgetSlots && std::find(picked.begin(), picked.end(), gadget) == picked.end()) {
            if(selectedKit) ApplyAbilitySet(pawn,iface,selectedKit,granted);
            GiveGadget(pc, pawn, gadget, items, kLobbyGadgetSlot + static_cast<int>(slot), granted);
            picked.push_back(gadget);
        }
    }
    LOG("loadout: %s: %d kit(s), %d abilities, %d passive effect(s), %d item(s), %d gadget(s):%s", engine::Name(heroType).c_str(),
        granted.kits, granted.abilities, granted.effects, granted.items, granted.gadgets, granted.names.c_str());
}

// The outpost zone's number (Zone_Outpost_PvE_0N), 0 elsewhere.
int OutpostNumber() {
    return game::OutpostNumber();
}

int DefendedOutpostLevel(uintptr_t pc) {
    Loadout lobby;
    int n = OutpostNumber();
    return n && Get(pc,lobby) ? lobby.defended[n] : 0;
}
int ExpectedDefenseLevel(uintptr_t pc) {
    Loadout lobby;int n=OutpostNumber();
    return n && Get(pc,lobby) && lobby.entryDefended[n]<6 ? lobby.entryDefended[n]+1 : 0;
}
uintptr_t ShieldDefinition() {
    return reinterpret_cast<uintptr_t(__cdecl*)()>(engine::Va(0x72e2f0))();
}
int InstalledOutpostLevel(uintptr_t pc) {
    Loadout lobby; int n=OutpostNumber();
    return n && Get(pc,lobby) ? lobby.installed[n] : 0;
}
int ActiveDefenseLevel(uintptr_t pc) {
    Loadout lobby;int n=OutpostNumber();
    const auto zone=backend::ZoneInstanceId();
    return n && g_loadedControllers.count(pc) && !backend::JsonField(zone,"theaterId").empty() && !backend::JsonField(zone,"theaterMissionId").empty() && Get(pc,lobby) ? lobby.activeDefense[n] : 0;
}
uintptr_t AmplifierDefinition() {
    return engine::Load(L"/Game/Loot/Ingredients/OutpostUpgrade_StormShieldAmplifier.OutpostUpgrade_StormShieldAmplifier");
}
void RecordAmplifierInstall(uintptr_t pc,uintptr_t ingredient,int level) {
    const int n=OutpostNumber();const auto account=backend::AccountId(pc);
    if(!n || account.empty() || !g_loadedControllers.count(pc)) return;
    { std::lock_guard<std::mutex> guard(g_lock);
      auto e=g_entries.find(account);if(e==g_entries.end()) return;
      e->second.loadout.installed[n]=level; }
    g_pendingAmplifier[pc]=level;
    auto& tracked=g_materials[pc];
    if(std::none_of(tracked.begin(),tracked.end(),[&](const Material& m){return m.definition==ingredient;}))
        tracked.push_back({ingredient,PathOf(ingredient),0});
    SyncOutpostShield(pc);
    Save(pc);
}
void SyncOutpostShield(uintptr_t pc) {
    if(!engine::IsLive(pc) || !game::Outpost()) return;
    int won=(std::max)(DefendedOutpostLevel(pc),InstalledOutpostLevel(pc));
    uintptr_t definition=ShieldDefinition();
    if(won>0 && engine::IsA(definition,"FortOutpostItemDefinition") && player::StructureLevel(pc,definition)<won) {
        player::RefreshOnce refresh;
        int before=player::StructureLevel(pc,definition);
        player::SetStructureLevel(pc,definition,won);
        struct {uintptr_t definition;int32_t before;} params{definition,before};
        auto notify=engine::FindFunction("/Script/FortniteGame.FortPlayerControllerOutpost.ClientOnStructureLevelChanged");
        if(notify) engine::ProcessEvent(pc,notify,&params);
        LOG("loadout: restored canonical storm shield to %d",won);
    }
}
bool __cdecl ShieldDefended(uintptr_t pc) {
    Loadout lobby;int n=OutpostNumber();
    if(n && Get(pc,lobby)) {
        auto definition=ShieldDefinition();
        int raw=definition?player::StructureLevel(pc,definition):0;
        return raw>0 && lobby.defended[n]>=raw;
    }
    return reinterpret_cast<bool(__cdecl*)(uintptr_t)>(engine::Va(0x762f40))(pc);
}
int __fastcall DefendedLevelGetter(uintptr_t pc,void*) {
    Loadout lobby;int n=OutpostNumber();
    if(n && !net::IsClient() && Get(pc,lobby)) return lobby.defended[n];
    return reinterpret_cast<int(__thiscall*)(uintptr_t)>(engine::Va(0x89e880))(pc);
}
bool PatchOutpostShield() {
    bool predicate=engine::PatchCall(0x89e89d,0x762f40,reinterpret_cast<void*>(&ShieldDefended));
    bool getter=engine::PatchCall(0xa37ea4,0x89e880,reinterpret_cast<void*>(&DefendedLevelGetter));
    bool internal=engine::PatchCall(0x88cbf0,0x89e880,reinterpret_cast<void*>(&DefendedLevelGetter));
    return predicate && getter && internal;
}
void ReportDefense(uintptr_t pc,int level) {
    if(!engine::IsLive(pc) || net::IsClient()) return;
    Loadout lobby;int n=OutpostNumber();
    if(!n || !Get(pc,lobby) || level<=lobby.defended[n]) return;
    // One leg per request; the backend verifies the active quest and ignores repeats.
    level=lobby.defended[n]+1;
    const auto account=backend::AccountId(pc),zone=backend::ZoneInstanceId();
    const auto theater=backend::JsonField(zone,"theaterId"),mission=backend::JsonField(zone,"theaterMissionId");
    if(account.empty()||theater.empty()||mission.empty()) return;
    static std::string lastAccount;static int lastGeneration=-1;static uint64_t next=0;
    int generation;{std::lock_guard<std::mutex> lock(g_lock);generation=g_generation;}
    auto now=GetTickCount64();if(lastAccount==account && lastGeneration==generation && now<next) return;
    lastAccount=account;lastGeneration=generation;next=now+2500;
    std::string json="{\"accountId\":\""+account+"\",\"theaterId\":\""+theater+"\",\"missionGuid\":\""+mission+"\",\"outpost\":"+std::to_string(n)+",\"level\":"+std::to_string(level)+"}";
    backend::Post(L"/fortnite/api/game/v2/ot65/outpost/defense",json,[account,n,generation](int status,const std::string& body){
        LOG("loadout: observed outpost defense report %d %s",status,body.c_str());
        auto value=backend::JsonField(body,"defendedText");
        if(status!=200 || value.size()!=1 || value[0]<'1' || value[0]>'6') return;
        std::lock_guard<std::mutex> lock(g_lock);
        auto it=g_entries.find(account);
        if(generation==g_generation && it!=g_entries.end()) it->second.loadout.defended[n]=std::max(it->second.loadout.defended[n],int(value[0]-'0'));
    });
}
void GiveOutpostStructures(uintptr_t pc) {
    Loadout lobby;
    int outpost = OutpostNumber();
    if (!outpost || !Get(pc, lobby)) return;
    std::string given;
    for (const Loadout::Structure& structure : lobby.structures) {
        if (structure.outpost != outpost) continue;
        std::string path = "/Game/TheOutpost/Items/" + structure.asset + "." + structure.asset;
        uintptr_t definition = structure.asset=="Outpost_StormShield" ? ShieldDefinition() : 0;
        if(!definition) definition=engine::Load(std::wstring(path.begin(),path.end()));
        if (!engine::IsA(definition, "FortOutpostItemDefinition")) continue;
        int previous = player::StructureLevel(pc, definition);
        player::SetStructureLevel(pc, definition, structure.level);
        if (previous != structure.level) {
            struct { uintptr_t definition; int32_t previous; } params{definition,previous};
            uintptr_t notify=engine::FindFunction("/Script/FortniteGame.FortPlayerControllerOutpost.ClientOnStructureLevelChanged");
            if (notify) engine::ProcessEvent(pc,notify,&params);
        }
        given += " " + structure.asset + " " + std::to_string(structure.level);
    }
    SyncOutpostShield(pc);
    LOG("loadout: outpost %d's structures:%s", outpost, given.empty() ? " none built" : given.c_str());
}

void SaveStructure(uintptr_t pc, uintptr_t structure, int level, const std::vector<std::pair<std::string, int>>& accountItems) {
    std::string account = backend::AccountId(pc), asset = engine::Name(structure);
    int outpost = OutpostNumber();
    if (account.empty() || !outpost) return;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        auto entry = g_entries.find(account);
        if (entry != g_entries.end()) {
            auto& structures = entry->second.loadout.structures;
            auto found = std::find_if(structures.begin(), structures.end(),
                                      [&](const Loadout::Structure& s) { return s.outpost == outpost && s.asset == asset; });
            if (found != structures.end()) found->level = level;
            else structures.push_back({ outpost, asset, level });
        }
    }
    std::string items;
    for (const auto& [name, quantity] : accountItems)
        items += std::string(items.empty() ? "" : ",") + "{\"name\":\"" + name + "\",\"quantity\":" + std::to_string(quantity) + "}";
    std::string json = "{\"accountId\":\"" + account + "\",\"outpost\":" + std::to_string(outpost) + ",\"structure\":\"" + asset +
                       "\",\"level\":" + std::to_string(level) + ",\"accountItems\":[" + items + "]}";
    backend::Post(L"/fortnite/api/game/v2/ot65/outpost/upgrade", json, [asset, level](int status, const std::string&) {
        LOG("loadout: %s level %d %s (%d)", asset.c_str(), level, status == 200 ? "kept" : "NOT kept", status);
    });
}

void GiveLobbyGadget(const std::string& name) {
    uintptr_t pc = engine::LocalPlayerController(), pawn = engine::PawnOf(pc);
    uintptr_t gadget = LobbyGadget(name);
    if (!pc || !pawn || !gadget) {
        LOG("loadout: can't give the gadget %s (no player, or no such gadget)", name.c_str());
        return;
    }
    Granted granted;
    GiveGadget(pc, pawn, gadget, true, kLobbyGadgetSlot, granted);
    LOG("loadout: gave the gadget %s (key 5)", engine::Name(gadget).c_str());
}

void ApplyStats(uintptr_t pc, uintptr_t pawn) {
    Loadout lobby;
    uintptr_t heroType = HeroType(pc);
    uintptr_t abilitySystem = engine::IsA(pawn, "FortPawn") ? At<uint32_t>(pawn, PawnAbilitySystem) : 0;
    uintptr_t iface = abilitySystem ? AbilityInterface(pawn) : 0;
    if (!Get(pc, lobby) || !heroType || !iface) return;
    if (g_statsAbilitySystems.count(abilitySystem)) {
        LOG("loadout: the hero's stats are on this ability system already: %s", player::StatLine(pc, pawn).c_str());
        return;
    }
    g_statsAbilitySystems[abilitySystem] = pc;
    uintptr_t ps = At<uint32_t>(pc, PcPlayerState);
    LOG("loadout: stats before the hero: %s (the pawn's ability system is %sthe player state's)", player::StatLine(pc, pawn).c_str(),
        ps && At<uint32_t>(ps, PlayerStateAbilitySystem) == abilitySystem ? "" : "not ");
    InitBaseStats(pc, pawn, heroType);
    LOG("loadout: stats with the base: %s", player::StatLine(pc, pawn).c_str());
    // The hero's four stats, then what they map onto. The hero item is this copy's own profile's: a joined player's
    // come from the hero's curves at their level.
    if (uintptr_t hero = IsLocal(pc) ? HeroItem(heroType) : 0)
        reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t)>(engine::Va(kApplySharedGE))(hero, abilitySystem);
    else
        StatsFromCurves(pawn, heroType, lobby.level);
    uintptr_t apply = engine::FindFunction("/Script/GameplayAbilities.AbilitySystemComponent.BP_ApplyGameplayEffectToSelf");
    engine::TArray& effects = At<engine::TArray>(heroType, HeroCombinedStatGEs);
    std::string names;
    std::vector<int32_t> handles;
    for (int32_t i = 0; apply && effects.data && i < effects.num; i++) {
        uintptr_t entry = effects.data + static_cast<uintptr_t>(i) * StatEffectSize;
        struct {
            uintptr_t effectClass;
            float level;
            uint8_t context[EffectContextHandleSize];
            int32_t handle;
        } p{ At<uint32_t>(entry, 0), At<float>(entry, 4) };
        if (!p.effectClass) continue;
        PawnContext(abilitySystem, pawn, p.context);  // its reference is kept (one small context per effect)
        engine::ProcessEvent(abilitySystem, apply, &p);
        handles.push_back(p.handle);
        names += " " + engine::Name(p.effectClass);
    }
    LOG("loadout: stats with the hero:%s: %s", names.c_str(), player::StatLine(pc, pawn).c_str());
    // Should a mapped effect still fail to read its source, its multiplier is 0: max health 0 leaves the player dead on
    // their feet. Then the mapped effects go again, and the base stats stay.
    uintptr_t health = At<uint32_t>(pawn, PawnHealthSet);
    if (health && !(At<float>(health, HealthSetMaxHealth) >= 1.0f)) {
        uintptr_t remove = engine::FindFunction("/Script/GameplayAbilities.AbilitySystemComponent.RemoveActiveGameplayEffect");
        for (int32_t handle : handles) {
            struct {
                int32_t handle, stacks;
                bool removed;
                uint8_t pad[3];
            } p{ handle, -1 };
            if (remove) engine::ProcessEvent(abilitySystem, remove, &p);
        }
        LOG("loadout: the mapped effects left max health at %.0f; removed them again: %s", At<float>(health, HealthSetMaxHealth),
            player::StatLine(pc, pawn).c_str());
    }
    // The homebase's bonuses, as the server added them after the hero's (this copy's own player only: the record is
    // looked up through a ULocalPlayer, and a joined player's UPlayer is their connection).
    uintptr_t localPlayer = IsLocal(pc) ? At<uint32_t>(pc, PcPlayer) : 0;
    uintptr_t record = localPlayer ? reinterpret_cast<uintptr_t(__cdecl*)(uintptr_t)>(engine::Va(kHomebaseRecord))(localPlayer) : 0;
    if (record) {
        reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t, uint32_t)>(engine::Va(kApplyHomebaseEffects))(record, iface, 0);
        LOG("loadout: stats with the homebase (%s): %s", engine::Describe(record).c_str(), player::StatLine(pc, pawn).c_str());
    } else {
        LOG("loadout: no homebase record for %s", engine::Describe(localPlayer).c_str());
    }
    player::FillHealth(pawn);
    LOG("loadout: stats now: %s", player::StatLine(pc, pawn).c_str());
}

int HeroVoicePitch(uintptr_t pc){std::string account=pc?backend::AccountId(pc):"";std::lock_guard<std::mutex> guard(g_lock);auto it=g_entries.find(account);return it!=g_entries.end()&&it->second.state==kDone?it->second.loadout.voicePitch:100;}
std::string HeroVoiceBank53(uintptr_t pc){std::string account=pc?backend::AccountId(pc):"";std::lock_guard<std::mutex> guard(g_lock);auto it=g_entries.find(account);if(it==g_entries.end()||it->second.state!=kDone)return {};const auto& lobby=it->second.loadout;if(lobby.hero.find("Commando")!=std::string::npos)return "Soldier";if(lobby.hero.find("Constructor")!=std::string::npos)return "Constructor";if(lobby.hero.find("Ninja")!=std::string::npos)return "Ninja";if(lobby.hero.find("Outlander")!=std::string::npos)return "Outlander";return {};}
int HeroGender53(uintptr_t pc){std::string account=pc?backend::AccountId(pc):"";std::lock_guard<std::mutex> guard(g_lock);auto it=g_entries.find(account);return it!=g_entries.end()&&it->second.state==kDone?it->second.loadout.gender:0;}
std::string RecruitVariant(uintptr_t pc){Loadout lobby;return Get(pc,lobby)?lobby.heroVariant:std::string();}
}  // namespace loadout
