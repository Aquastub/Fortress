#include "engine.h"
#include "memory.h"
#include "log.h"
#include "mission.h"
#include <windows.h>
#include <algorithm>
#include <string>
#include <map>
#include <limits>
#include <cstring>

namespace inventory {

using engine::At;

namespace {
// In-game crafting. The inventory screen calls FortPlayerController.ServerCraftSchematic with the schematic's profile
// item id; its implementation (00871AF0) finds the schematic item in the player's profile, asks it to craft (the
// UFortSchematicItem vtable 02734FFC, slot 130, given the controller) and reports an ItemCrafted mission event with the
// amount it returns. That slot is the shared 'xor eax,eax; ret 4' here, so nothing is ever made. It is replaced with
// the recipe itself: the requirements are checked against the world inventory, the consumed ones taken out, and the
// result added like a pickup.
constexpr uint32_t kCraftEntry = 0x02735204, kCraftStub = 0x015AE2C0;
// Dropping from the inventory screen: FortPlayerController.ServerSpawnInventoryDrop(ItemGuid, Count) ends in the Zone
// controller's vtable (027CEF2C; the outposts' controller 027D1A94 the same) slot 486, a 'ret 14h'. Replaced with: take
// the items out and toss them as a pickup.
constexpr uint32_t kZoneControllerVtable = 0x027CEF2C, kOutpostControllerVtable = 0x027D1A94;
constexpr uint32_t kDropSlot = 486, kDropStub = 0x01F6E470;
// A joined player's craft: the implementation looks the item id up in that player's profile (0084FE60, thiscall with the
// FString by value), but the host has only its own player's profile, so nothing was found and nothing made. The lookup
// is wrapped: a joined player's id is named by their loadout from the backend (their profile's schematics), and the
// host's own schematic item of that name stands in for it (every account has every schematic); without one, the recipe
// is made here directly.
constexpr uint32_t kFindProfileItemCall = 0x00871B3D, kFindProfileItem = 0x0084FE60;
constexpr int VtGetItemDefinition = 0x174;  // UFortItem
constexpr int SchematicRequirements = 0x43C, SchematicResult = 0x448, SchematicQuantity = 0x44C;  // UFortSchematicItemDefinition
constexpr int RequirementSize = 0xC, RequirementCount = 0x4, RequirementConsumed = 0x8;  // FSchematicRequirement

uintptr_t DefinitionOf(uintptr_t item) {
    return reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(At<uint32_t>(At<uint32_t>(item, 0), VtGetItemDefinition))(item);
}

// Only the common Striker shares this recipe. Do not alter higher rarity definitions.
bool ReduceStrikerRecipe40(uintptr_t definition) {
    if (!engine::IsA(definition, "FortSchematicItemDefinition") || engine::Name(definition) != "Assault_Auto_T02") return false;
    auto result = mem::ReadOr<uint32_t>(definition + SchematicResult);
    if (!engine::IsA(result, "FortWeaponRangedItemDefinition") || engine::Name(result) != "Assault_Auto_T02") return false;
    const auto requirements = At<engine::TArray>(definition, SchematicRequirements);
    if (requirements.num != 3 || requirements.max < 3 || !mem::Readable(requirements.data, 3 * RequirementSize)) return false;
    struct Ingredient { const char* name; int original, reduced; };
    constexpr Ingredient ingredients[] = {{"Ingredient_Nuts_Bolts", 10, 2}, {"Ingredient_Twine", 5, 1}, {"Ingredient_Ore_Alloy", 5, 1}};
    uintptr_t slots[3]{};
    for (int i=0; i<3; ++i) {
        const auto row = requirements.data + i * RequirementSize;
        auto item = mem::ReadOr<uint32_t>(row);
        if (!engine::IsA(item,"FortIngredientItemDefinition") || !mem::ReadOr<uint8_t>(row+RequirementConsumed)) return false;
        const auto name = engine::Name(item);
        bool found=false;
        for (int j=0; j<3; ++j) if (name==ingredients[j].name && !slots[j]) {
            const auto count=mem::ReadOr<int32_t>(row+RequirementCount);
            if(count!=ingredients[j].original && count!=ingredients[j].reduced) return false;
            slots[j]=row+RequirementCount; found=true; break;
        }
        if(!found)return false;
    }
    bool altered=false;
    for(int i=0;i<3;++i)if(At<int32_t>(slots[i],0)!=ingredients[i].reduced){At<int32_t>(slots[i],0)=ingredients[i].reduced;altered=true;}
    if(altered)LOG("inventory40: common Striker recipe 2 nuts/bolts, 1 twine, 1 alloy");
    return true;
}
int CraftFrom(uintptr_t definition, uintptr_t pc, int level=1);
// The lookup and craft call execute synchronously on the game thread.
// Bind level to the exact controller and item returned by this lookup.
struct CraftSelection51 {uintptr_t pc=0,item=0;int level=1;};
static thread_local CraftSelection51 g_craft51;

int __fastcall Craft(uintptr_t schematic, void*, uintptr_t pc) {
    const int level=g_craft51.pc==pc&&g_craft51.item==schematic?g_craft51.level:1;
    g_craft51={};
    return CraftFrom(DefinitionOf(schematic), pc, level);
}

struct FStringArg {
    const wchar_t* data;
    int32_t num, max;
};

uintptr_t __fastcall FindProfileItem(uintptr_t pc, void*, FStringArg id) {
    std::string itemId;
    for (int32_t i = 0; id.data && i < id.num && id.data[i]; i++) itemId += static_cast<char>(id.data[i]);
    // The original takes the string (and frees it).
    uintptr_t item = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, FStringArg)>(engine::Va(kFindProfileItem))(pc, id);
    g_craft51={};
    const int level=loadout::SchematicLevel(pc,itemId);
    if(item){g_craft51={pc,item,level};return item;}
    if (!game::g_on.inventory || net::IsClient()) return item;
    std::string name = loadout::SchematicName(pc, itemId);
    if (name.empty()) {
        LOG("inventory: %s's item %s is not a schematic of their profile", engine::Name(pc).c_str(), itemId.c_str());
        return 0;
    }
    auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
        return text;
    };
    for (uintptr_t schematic : engine::FindAllA("FortSchematicItem"))
        if (lower(engine::Name(DefinitionOf(schematic))) == name) {g_craft51={pc,schematic,level};return schematic;}
    for (uintptr_t definition : engine::FindAllA("FortSchematicItemDefinition")) {
        if (lower(engine::Name(definition)) != name) continue;
        CraftFrom(definition, pc, level);
        return 0;
    }
    if (name == "outpostupgrade_stormshieldamplifier") {
        uintptr_t def = engine::Load(L"/Game/Loot/Schematics/Misc/OutpostUpgrade_StormShieldAmplifier.OutpostUpgrade_StormShieldAmplifier");
        if (def) { CraftFrom(def,pc); return 0; }
    }
    LOG("inventory: no schematic %s here", name.c_str());
    return 0;
}

int CraftFrom(uintptr_t definition, uintptr_t pc, int level) {
    if (!game::g_on.inventory) return 0;
    uintptr_t result = engine::IsA(definition, "FortSchematicItemDefinition") ? At<uint32_t>(definition, SchematicResult) : 0;
    if (!engine::IsA(pc, "FortPlayerController") || !engine::IsA(result, "FortItemDefinition")) {
        LOG("inventory: can't craft %s (result %s)", engine::Describe(definition).c_str(), engine::Describe(result).c_str());
        return 0;
    }
    ReduceStrikerRecipe40(definition);
    int quantity = (std::max)(1, At<int32_t>(definition, SchematicQuantity));
    engine::TArray& requirements = At<engine::TArray>(definition, SchematicRequirements);
    std::string missing, used;
    struct Need { int consumed = 0, retained = 0; };
    std::map<uintptr_t, Need> needs;
    for (int32_t i = 0; requirements.data && i < requirements.num; i++) {
        uintptr_t requirement = requirements.data + static_cast<uintptr_t>(i) * RequirementSize;
        uintptr_t item = At<uint32_t>(requirement, 0);
        int count = At<int32_t>(requirement, RequirementCount);
        if (!engine::IsA(item, "FortItemDefinition") || count <= 0) return 0;
        auto& need = needs[item];
        if (At<uint8_t>(requirement, RequirementConsumed)) {
            if (count > (std::numeric_limits<int>::max)() - need.consumed) return 0;
            need.consumed += count;
        } else need.retained = (std::max)(need.retained, count);
    }
    for (const auto& c : needs) {
        const int required = (std::max)(c.second.consumed, c.second.retained);
        const int have = player::CountItems(pc, c.first);
        if (have < required) missing += " " + std::to_string(required - have) + " " + engine::Name(c.first);
    }
    if (!missing.empty() && !game::g_on.cheats) {
        LOG("inventory: can't craft %s, missing%s", engine::Name(result).c_str(), missing.c_str());
        return 0;
    }
    player::RefreshOnce once;
    // Create the actual result first, after preflight. If its asset cannot instantiate, do not charge materials.
    // Reject self-consuming recipes (no legitimate such recipe is expected) to avoid using the new result to pay.
    if (needs.count(result) && needs[result].consumed) return 0;
    if (engine::IsA(result,"FortGadgetItemDefinition") && engine::Name(result)=="G_Track") {
        auto pawn=engine::PawnOf(pc);
        auto ability=At<uint32_t>(result,0x5BC);
        if(!engine::IsLive(pawn) || !engine::IsChildOf(ability,"GameplayAbility")) return 0;
        // Link an existing granted spec first; only grant if necessary.
        if(!player::LinkGadget(pc,pawn,result,ability) && !player::GrantAbility(pawn,ability)) return 0;
        if(!player::Receive(pc,result,quantity)) return 0;
        if(!player::LinkGadget(pc,pawn,result,ability)) { player::RemoveItems(pc,result,quantity); return 0; }
    } else if (!player::Receive(pc, result, quantity,
        engine::IsA(result,"FortWeaponItemDefinition")||engine::IsA(result,"FortTrapItemDefinition")?level:-1)) return 0;
    for (const auto& c : needs) {
        if (!c.second.consumed) continue;
        int taken = player::RemoveItems(pc, c.first, c.second.consumed);
        if (taken) used += " " + std::to_string(taken) + " " + engine::Name(c.first);
    }
    LOG("inventory: crafted %d x %s from %s; used%s%s", quantity, engine::Name(result).c_str(), engine::Name(definition).c_str(),
        used.empty() ? " nothing" : used.c_str(), missing.empty() ? "" : (" (missing" + missing + ", free with cheats)").c_str());
    return quantity;
}

void __fastcall SpawnInventoryDrop(uintptr_t pc, void*, uint32_t g0, uint32_t g1, uint32_t g2, uint32_t g3, int32_t count) {
    if (!game::g_on.inventory) return;
    const uint32_t guid[4] = { g0, g1, g2, g3 };
    uintptr_t definition = 0;
    int dropped = player::RemoveItem(pc, guid, count, &definition);
    if (!dropped) {
        LOG("inventory: nothing to drop for that item");
        return;
    }
    bool spawned = player::SpawnPickup(pc, definition, dropped);
    player::AfterDrop(pc, definition, guid);
    LOG("inventory: dropped %d x %s%s", dropped, engine::Name(definition).c_str(), spawned ? "" : " (no pickup could be spawned)");
}

// Disassembling: the inventory screen's Disassemble (FortInventoryContext.DisassembleItem, 02016170) and the server
// request FortPlayerController.ServerDisassembleInventoryItem(ItemGuid) (the controller's slot 461, 00872570) both call
// 0084B210: it checks that the item can be disassembled, plays the feedback and, on a client, sends the request; on the
// server it stops there (the rest is server code). Both calls are wrapped: on the server the item goes and something
// comes back. The item's DisassemblyLootTierKey names loot that only the server's tables have (this client carries
// LootTierData_Client alone; PickLootDrops finds nothing), so it is half of what crafting the item took, rounded up.
constexpr uint32_t kDisassemble = 0x0084B210;  // AFortPlayerController (FGuid by value) -> bool, thiscall, ret 10h
constexpr uint32_t kDisassembleCalls[] = { 0x0087257F, 0x020161BC };
constexpr int ActorRole = 0xC8, kRoleAuthority = 3;
// The native controller quantity query calls this inventory iterator with both flags false.
// Client-created temporary instances can be excluded by that iterator; count real world stock
// directly only when the original found nothing. Preserve the native GUID list contract.
constexpr uint32_t kCountStockCall = 0x0084E63D, kCountStock = 0x0074DAE0;
constexpr uint32_t kConsumeSlot = 0xA14 / 4, kConsume = 0x0086F4E0;
constexpr int StockInstances = 0x30C, StockEntry = 0x4C, StockCount = 0xC, StockDef = 0x10, StockGuid = 0x38;

bool WorldStock(uintptr_t definition) {
    return engine::IsA(definition, "FortAmmoItemDefinition") || engine::IsA(definition, "FortResourceItemDefinition") ||
           engine::IsA(definition, "FortIngredientItemDefinition") ||
           (engine::IsA(definition,"FortItemDefinition") && engine::Name(definition)=="BluGloWorldItemData");
}

int __fastcall CountStock(uintptr_t inv, void*, uintptr_t definition, engine::TArray* guids, uint32_t include, uint32_t account) {
    auto query=reinterpret_cast<int(__thiscall*)(uintptr_t, uintptr_t, engine::TArray*, uint32_t, uint32_t)>(engine::Va(kCountStock));
    if(!game::g_on.inventory || include || account || !WorldStock(definition) || !inv) return query(inv,definition,guids,include,account);
    auto& instances = At<engine::TArray>(inv, StockInstances);
    bool stored=false;
    if(game::Outpost()) for(int i=0;instances.data&&i<instances.num;i++) {
        auto item=At<uint32_t>(instances.data,i*4);
        if(item && At<uint32_t>(item,StockEntry+StockDef)==definition && player::IsStoredItem(item)){stored=true;break;}
    }
    // Do not let a native stock query count stored stacks or return their GUIDs.
    if(!game::Outpost() && !stored) {int original=query(inv,definition,guids,include,account);if(original>0)return original;}
    int count = 0;
    for (int32_t i = 0; instances.data && i < instances.num; ++i) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (!item || player::IsStoredItem(item) || At<uint32_t>(item, StockEntry + StockDef) != definition) continue;
        int quantity = At<int32_t>(item, StockEntry + StockCount);
        if (quantity <= 0) continue;
        if (guids) {
            const void* guid = reinterpret_cast<const void*>(item + StockEntry + StockGuid);
            bool exists = false;
            for (int32_t j = 0; guids->data && j < guids->num; ++j)
                if (memcmp(reinterpret_cast<const void*>(guids->data + j * 16), guid, 16) == 0) { exists = true; break; }
            if (!exists && !engine::Append(*guids, guid, 16)) continue;
        }
        count += quantity;
    }
    return count;
}

// Reload's native caller at 0090773A dispatches the GUID, count and a bool to slot +A14.
// The implementation returns false on authority, only forwarding a client RPC. Restore
// the server's removal for ordinary world stock, preserving other item's original behavior.
bool __fastcall ConsumeStock(uintptr_t pc, void*, uint32_t g0, uint32_t g1, uint32_t g2, uint32_t g3, int32_t count, uint32_t flag) {
    auto original = reinterpret_cast<bool(__thiscall*)(uintptr_t, uint32_t, uint32_t, uint32_t, uint32_t, int32_t, uint32_t)>(engine::Va(kConsume));
    if (!game::g_on.inventory || At<uint8_t>(pc, ActorRole) != kRoleAuthority || count <= 0)
        return original(pc, g0, g1, g2, g3, count, flag);
    const uint32_t guid[4] = {g0,g1,g2,g3};
    uintptr_t inv = At<uint32_t>(pc, 0xA24);
    if (!inv) return false;
    auto& instances = At<engine::TArray>(inv, StockInstances);
    for (int32_t i = 0; instances.data && i < instances.num; ++i) {
        uintptr_t item = At<uint32_t>(instances.data, i * 4);
        if (!item || memcmp(reinterpret_cast<const void*>(item + StockEntry + StockGuid), guid, 16)) continue;
        if(player::IsStoredItem(item)) return false;
        uintptr_t def = At<uint32_t>(item, StockEntry + StockDef);
        if (!WorldStock(def) && !engine::IsA(def,"FortConsumableItemDefinition") && !engine::IsA(def,"FortGadgetItemDefinition") && !engine::IsA(def,"FortTrapItemDefinition") && !engine::IsA(def,"FortDecoItemDefinition")) return original(pc, g0,g1,g2,g3,count,flag);
        if (At<int32_t>(item, StockEntry + StockCount) < count) return false;
        return player::RemoveItem(pc, guid, count, nullptr) == count;
    }
    return false;
}


bool __fastcall Disassemble(uintptr_t pc, void*, uint32_t g0, uint32_t g1, uint32_t g2, uint32_t g3) {
    // Refuse mission-critical items before original disassembly/feedback or any custom refund.
    const uint32_t requested[4]={g0,g1,g2,g3};
    const auto inv=pc?At<uint32_t>(pc,0xA24):0;
    if(inv) {
        const auto& items=At<engine::TArray>(inv,StockInstances);
        for(int i=0;items.data && i<items.num;++i) {
            auto item=At<uint32_t>(items.data,i*4);
            if(!item || memcmp(reinterpret_cast<const void*>(item+StockEntry+StockGuid),requested,16)) continue;
            const auto name=engine::Name(At<uint32_t>(item,StockEntry+StockDef));
            if(name=="OutpostUpgrade_StormShieldAmplifier" || name=="Trap_Floor_Track" || name=="G_Track") {
                LOG("inventory: protected mission item %s cannot be disassembled",name.c_str());return false;
            }
        }
    }
    bool ok = reinterpret_cast<bool(__thiscall*)(uintptr_t, uint32_t, uint32_t, uint32_t, uint32_t)>(engine::Va(kDisassemble))(
        pc, g0, g1, g2, g3);
    if (!ok || !game::g_on.inventory || At<uint8_t>(pc, ActorRole) != kRoleAuthority) return ok;
    const uint32_t guid[4] = { g0, g1, g2, g3 };
    uintptr_t definition = 0;
    if (!player::RemoveItem(pc, guid, 1, &definition)) {
        LOG("inventory: nothing to disassemble for that item");
        return ok;
    }
    uintptr_t recipe = 0;
    for (uintptr_t schematic : engine::FindAllA("FortSchematicItemDefinition"))
        if (At<uint32_t>(schematic, SchematicResult) == definition) recipe = schematic;
    std::string got;
    player::RefreshOnce once;
    engine::TArray* requirements = recipe ? &At<engine::TArray>(recipe, SchematicRequirements) : nullptr;
    for (int32_t i = 0; requirements && requirements->data && i < requirements->num; i++) {
        uintptr_t requirement = requirements->data + static_cast<uintptr_t>(i) * RequirementSize;
        uintptr_t item = At<uint32_t>(requirement, 0);
        int count = (At<int32_t>(requirement, RequirementCount) + 1) / 2;
        if (!At<uint8_t>(requirement, RequirementConsumed) || !engine::IsA(item, "FortItemDefinition") || count <= 0) continue;
        player::Receive(pc, item, count);
        got += " " + std::to_string(count) + " " + engine::Name(item);
    }
    LOG("inventory: %s disassembled %s:%s", engine::Name(pc).c_str(), engine::Name(definition).c_str(),
        got.empty() ? " nothing came back (no recipe for it)" : got.c_str());
    return ok;
}
}  // namespace

// The retail client calls these on use, but both original implementations return on authority.
// Preserve the original client forwarding and call our item mutation only on the host.
void __fastcall DurabilityRpc(uintptr_t pc,void*,uint32_t g0,uint32_t g1,uint32_t g2,uint32_t g3,float delta,uint32_t flag) {
    if (pc && At<uint8_t>(pc,0xC8)==3) {
        uint32_t guid[]={g0,g1,g2,g3}; player::ModDurability(pc,guid,delta); return;
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t,uint32_t,uint32_t,uint32_t,uint32_t,float,uint32_t)>(engine::Va(0x00873290))(pc,g0,g1,g2,g3,delta,flag);
}
void __fastcall DurabilityContext(uintptr_t context,void*,float delta) {
    uintptr_t pc=context?At<uint32_t>(context,0x18):0;
    if (pc&&engine::IsA(pc,"FortPlayerController")&&At<uint8_t>(pc,0xC8)==3) {
        player::ModDurability(pc,reinterpret_cast<const void*>(pc+0xA78),delta);return;
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t,float)>(engine::Va(0x00865600))(context,delta);
}

bool Install() {
    bool durabilityContext = engine::PatchCall(0x00A4498B,0x00865600,reinterpret_cast<void*>(&DurabilityContext));
    int durabilityRpc=0;
    for (uint32_t entry:{0x027CF658u,0x027D21C0u}) durabilityRpc+=engine::PatchPointer(entry,0x00873290,reinterpret_cast<void*>(&DurabilityRpc));
    LOG("inventory: durability context %s, RPC %d/2",durabilityContext?"installed":"NOT installed",durabilityRpc);
    bool craft = engine::PatchPointer(kCraftEntry, kCraftStub, reinterpret_cast<void*>(&Craft));
    bool joined = engine::PatchCall(kFindProfileItemCall, kFindProfileItem, reinterpret_cast<void*>(&FindProfileItem));
    // Both controller kinds that play zones: the Zone one and the outposts' (its own vtable, the same slot).
    int drop = 0, disassemble = 0, consume = 0;
    bool count = engine::PatchCall(kCountStockCall, kCountStock, reinterpret_cast<void*>(&CountStock));
    bool craftCount=engine::PatchCall(0x74c3cc,kCountStock,reinterpret_cast<void*>(&CountStock));
    LOG("inventory: native crafting stock count %s",craftCount?"installed":"NOT installed");
    for (uint32_t vtable : { kZoneControllerVtable, kOutpostControllerVtable }) {
        drop += engine::PatchPointer(vtable + kDropSlot * 4, kDropStub, reinterpret_cast<void*>(&SpawnInventoryDrop));
        consume += engine::PatchPointer(vtable + kConsumeSlot * 4, kConsume, reinterpret_cast<void*>(&ConsumeStock));
    }
    LOG("inventory: stock count fallback %s, native stock consumption %d/2", count ? "installed" : "NOT installed", consume);
    for (uint32_t site : kDisassembleCalls) disassemble += engine::PatchCall(site, kDisassemble, reinterpret_cast<void*>(&Disassemble));
    LOG("inventory: crafting %s%s, dropping %s, disassembling %s", craft ? "restored" : "NOT restored",
        joined ? " (for joined players too)" : "", drop == 2 ? "restored" : "NOT restored", disassemble == 2 ? "restored" : "NOT restored");
    return craft && drop == 2 && count && consume == 2 && durabilityContext && durabilityRpc==2;
}

// `craft [schematic name part]`: the inventory screen's Craft button (FortInventoryContext.CraftSchematic) on the first
// schematic of this player's profile whose definition has the part, with CanCraftSchematic's answer logged first.
void CraftTest(const std::string& part) {
    uintptr_t pc = engine::LocalPlayerController();
    uintptr_t library = engine::FindObject("/Script/FortniteGame.Default__BlueprintContextLibrary", "BlueprintContextLibrary");
    struct {
        uintptr_t object, cls, result;
    } context{ pc, engine::FindClass("/Script/FortniteUI.FortInventoryContext"), 0 };
    engine::ProcessEvent(library, engine::FindFunction("/Script/FortniteGame.BlueprintContextLibrary.GetContext"), &context);
    uintptr_t schematic = 0;
    for (uintptr_t item : engine::FindAllA("FortSchematicItem")) {
        if (part.empty() || engine::Name(DefinitionOf(item)).find(part) != std::string::npos) {
            schematic = item;
            break;
        }
    }
    if (!engine::IsA(context.result, "FortInventoryContext") || !schematic) {
        LOG("inventory: craft needs the inventory context (%s) and a schematic like \"%s\" (%s)", engine::Describe(context.result).c_str(),
            part.c_str(), engine::Describe(schematic).c_str());
        return;
    }
    struct {
        uintptr_t item;
        uint8_t failCause;
        bool result;
        uint8_t pad[2];
    } can{ schematic }, craft{ schematic };
    engine::ProcessEvent(context.result, engine::FindFunction("/Script/FortniteUI.FortInventoryContext.CanCraftSchematic"), &can);
    engine::ProcessEvent(context.result, engine::FindFunction("/Script/FortniteUI.FortInventoryContext.CraftSchematic"), &craft);
    LOG("inventory: craft %s: can craft %d (fail cause %d), craft %d (fail cause %d)", engine::Describe(schematic).c_str(), can.result,
        can.failCause, craft.result, craft.failCause);
}

// `disassemble <item name part>`: the inventory screen's Disassemble (FortInventoryContext.DisassembleItem) on this
// player's first world item whose definition has the part.
void DisassembleTest(const std::string& part) {
    constexpr int PcWorldInventory = 0xA24, InventoryInstances = 0x244 + 0xC8, ItemEntry = 0x4C, EntryDefinition = 0x10;
    uintptr_t pc = engine::LocalPlayerController();
    uintptr_t inventory = pc ? At<uint32_t>(pc, PcWorldInventory) : 0;
    uintptr_t item = 0;
    engine::TArray* instances = inventory ? &At<engine::TArray>(inventory, InventoryInstances) : nullptr;
    for (int32_t i = 0; instances && instances->data && i < instances->num && !item; i++) {
        uintptr_t candidate = At<uint32_t>(instances->data, i * 4);
        if (candidate && engine::Name(At<uint32_t>(candidate, ItemEntry + EntryDefinition)).find(part) != std::string::npos) item = candidate;
    }
    uintptr_t library = engine::FindObject("/Script/FortniteGame.Default__BlueprintContextLibrary", "BlueprintContextLibrary");
    struct {
        uintptr_t object, cls, result;
    } context{ pc, engine::FindClass("/Script/FortniteUI.FortInventoryContext"), 0 };
    engine::ProcessEvent(library, engine::FindFunction("/Script/FortniteGame.BlueprintContextLibrary.GetContext"), &context);
    if (!item || !engine::IsA(context.result, "FortInventoryContext")) {
        LOG("inventory: disassemble needs an item like \"%s\" (%s) and the inventory context", part.c_str(), engine::Describe(item).c_str());
        return;
    }
    struct {
        uintptr_t item;
        bool result;
        uint8_t pad[3];
    } p{ item };
    engine::ProcessEvent(context.result, engine::FindFunction("/Script/FortniteUI.FortInventoryContext.DisassembleItem"), &p);
    LOG("inventory: disassemble %s: %d", engine::Describe(item).c_str(), p.result);
}

// Warm once per stable world, not during the travel callback. Crafting also validates the recipe on demand.
void PrepareStarterRecipe() {
    static uintptr_t preparedWorld=0;
    const auto world=engine::World();
    if(!world||world==preparedWorld)return;
    preparedWorld=world;
    const auto recipe=engine::Load(L"/Game/Loot/Schematics/Ranged/Assault_Auto_T02.Assault_Auto_T02");
    if(recipe&&!mem::Readable(recipe,0x450))mem::Snapshot();
    if(!ReduceStrikerRecipe40(recipe))LOG("inventory40: common Striker recipe layout unavailable; native recipe retained");
}
}  // namespace inventory
