#include "feedback53.h"
#include "void55_policy.h"
#include "gadget54.h"
#include "game.h"
#include "debugstore.h"
#include "legacy_voice.h"
#include "backend.h"
#include "engine.h"
#include "ue.h"
#include "restoration_assets.h"
#include "director_safety.h"
#include "taker35_policy.h"
#include "reflected_bool.h"
#include "log.h"
#include "mission.h"
#include "memory.h"
#include "trace.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cstring>
#include <functional>
#include <vector>

namespace game {
static thread_local bool g_clockNotice52=false;
bool SuppressClockDebug52(){return g_clockNotice52;}
Switches g_on;
}

namespace zone {

namespace {
// AGameMode::PreInitializeComponents (016BE5F0, FortGameMode vtable slot 120) spawns GameStateClass (+0x29C), and
// Login later spawns PlayerControllerClass (+0x28C) and PlayerStateClass (+0x298). AFortGameMode's constructor
// writes the plain Fort classes into every instance (the class default object never reaches it), so the vtable entry
// writes the Zone classes into the instance first, for a game mode opened with a zone instance id (?zoneid=...).
constexpr uint32_t kPreInitializeEntry = 0x02704CE0, kPreInitialize = 0x016BE5F0;
constexpr int GameModePlayerControllerClass = 0x28C, GameModePlayerStateClass = 0x298, GameModeGameStateClass = 0x29C;
constexpr int FortGameModeZoneInstanceId = 0x2F4;  // FString, parsed by InitGame before this runs
constexpr int GameModeGameState = 0x2A0, GameStateTeams = 0x374;  // TArray<AFortTeamInfo*>
// Nothing in the client creates teams (InitializeTeams has no caller), so login puts the player on Spectator and every
// mission prop (Team HumanCampaign) refuses interaction before its Blueprint is asked. AFortGameMode::CreateTeam
// spawns the team; the native AssignTeam at PostLogin then places the player on it.
constexpr uint32_t kCreateTeam = 0x006EA510;  // thiscall(gm, EFortTeam), ret 4; 0 = HumanCampaign
// AGameMode::ChoosePlayerStart (FortGameMode vtable slot 176) looks only at APlayerStart actors. Only 9 of the 19
// forest tiles have one, so some layouts have none: the pawn then spawns at the world origin over nothing and falls.
// Every tile has PlayerSpawnPlacementActor_C spots (the spawn data the absent server module used); one is the fallback.
constexpr uint32_t kChoosePlayerStartEntry = 0x02704DC0, kChoosePlayerStart = 0x016AF990;  // thiscall(gm, controller), ret 4
constexpr uint32_t kPlacementActorClass = 0x00934570, kPackageFortniteGame = 0x02668A10;
constexpr uint32_t kGetAllActorsOfClass = 0x016B4FB0;
constexpr int GameModeFailedStarts = 0x368;  // TArray<AActor*> of starts SpawnDefaultPawnFor could not use
uintptr_t g_gameState = 0, g_controller = 0, g_playerState = 0;
uintptr_t g_spawnWorld = 0, g_spawnSpot = 0;  // the fallback spot, chosen once per world
// An outpost (its zone instance id names a BP_ZT_TheOutpost theme) gets the outpost's own classes: its storm shield
// core and control panel only answer a FortPlayerControllerOutpost (their CanInteract casts to it). The outpost's game
// mode, FortGameModeOutpost, is in the server module this client lacks, so the plain one gets them like the Zone ones.
uintptr_t g_outpostGameState = 0, g_outpostController = 0, g_outpostPlayerState = 0;

bool IsOutpost(uintptr_t gameMode) {
    auto id = reinterpret_cast<const wchar_t*>(engine::At<uint32_t>(gameMode, FortGameModeZoneInstanceId));
    return id && wcsstr(id, L"/Outposts/BP_ZT_TheOutpost");
}

bool OutpostClasses() {
    if (!g_outpostController) {
        g_outpostController = engine::Load(L"/Game/TheOutpost/Blueprints/BP_PlayerControllerOutpost.BP_PlayerControllerOutpost_C");
        if (!g_outpostController) g_outpostController = engine::FindClass("/Script/FortniteGame.FortPlayerControllerOutpost");
    }
    return g_outpostGameState && g_outpostController && g_outpostPlayerState;
}

void __fastcall PreInitializeComponents(uintptr_t gameMode, void*) {
    bool zone = game::g_on.zone && engine::At<int32_t>(gameMode, FortGameModeZoneInstanceId + 4) > 1;
    if (zone) {
        bool outpost = IsOutpost(gameMode) && OutpostClasses();
        engine::At<uint32_t>(gameMode, GameModeGameStateClass) = static_cast<uint32_t>(outpost ? g_outpostGameState : g_gameState);
        engine::At<uint32_t>(gameMode, GameModePlayerControllerClass) = static_cast<uint32_t>(outpost ? g_outpostController : g_controller);
        engine::At<uint32_t>(gameMode, GameModePlayerStateClass) = static_cast<uint32_t>(outpost ? g_outpostPlayerState : g_playerState);
        LOG("zone: %s spawns the %s game state, player controller and player state", engine::Describe(gameMode).c_str(),
            outpost ? "Outpost" : "Zone");
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kPreInitialize))(gameMode);  // spawns the game state
    uintptr_t gameState = engine::At<uint32_t>(gameMode, GameModeGameState);
    if (zone && engine::IsA(gameState, "FortGameState")) {
        reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t)>(engine::Va(kCreateTeam))(gameMode, 0);
        LOG("zone: created the HumanCampaign team (%d team(s))", engine::At<int32_t>(gameState, GameStateTeams + 4));
    }
}

// SpawnDefaultPawnFor retries up to 5 times, listing the starts it could not spawn at in GM+0x368; a listed spot is
// skipped so a retry gets another one.
bool FailedStart(uintptr_t gameMode, uintptr_t actor) {
    uintptr_t failed = engine::At<uint32_t>(gameMode, GameModeFailedStarts);
    int32_t count = engine::At<int32_t>(gameMode, GameModeFailedStarts + 4);
    for (int32_t i = 0; failed && i < count && i < 16; i++)
        if (engine::At<uint32_t>(failed, i * 4) == actor) return true;
    return false;
}

uintptr_t FallbackSpawn(uintptr_t gameMode) {
    uintptr_t world = engine::World();
    if (world != g_spawnWorld) {
        g_spawnWorld = world;
        g_spawnSpot = 0;
    }
    if (g_spawnSpot && engine::IsLive(g_spawnSpot) && !FailedStart(gameMode, g_spawnSpot)) return g_spawnSpot;
    auto package = reinterpret_cast<const wchar_t*>(engine::Va(kPackageFortniteGame));
    uintptr_t placementClass = reinterpret_cast<uintptr_t(__cdecl*)(const wchar_t*)>(engine::Va(kPlacementActorClass))(package);
    engine::TArray all{};
    reinterpret_cast<void(__cdecl*)(uintptr_t, uintptr_t, engine::TArray*)>(engine::Va(kGetAllActorsOfClass))(
        gameMode, placementClass, &all);
    std::vector<uintptr_t> spots;
    for (int32_t i = 0; all.data && i < all.num; i++) {
        uintptr_t actor = engine::At<uint32_t>(all.data, i * 4);
        if (actor && engine::Name(engine::At<uint32_t>(actor, 0xC)) == "PlayerSpawnPlacementActor_C" && !FailedStart(gameMode, actor))
            spots.push_back(actor);
    }
    engine::Free(reinterpret_cast<void*>(all.data));
    if (spots.empty()) return 0;  // tiles not in yet (at Login): the engine falls back, OnWorldReady asks again
    g_spawnSpot = spots[GetTickCount() % spots.size()];
    float at[3] = {};
    engine::Location(g_spawnSpot, at);
    LOG("zone: no player start in this layout; spawning at %s (%.0f, %.0f, %.0f), one of %zu spawn spots",
        engine::Name(g_spawnSpot).c_str(), at[0], at[1], at[2], spots.size());
    return g_spawnSpot;
}

uintptr_t __fastcall ChoosePlayerStart(uintptr_t gameMode, void*, uintptr_t controller) {
    uintptr_t start = reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, uintptr_t)>(engine::Va(kChoosePlayerStart))(
        gameMode, controller);
    return start || !game::g_on.zone ? start : FallbackSpawn(gameMode);
}
// Original AFortGameMode::RestartPlayer (net.cpp: slot +0x3DC, file VA 00708A90).
// FortGameMode vtable base 02704B00 follows from its verified slot 120 at 02704CE0.
void __fastcall RestartPlayer56(uintptr_t gm,void*,uintptr_t pc){
    if(game::VoidRestart56(gm,pc))return;
    reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t)>(engine::Va(0x00708A90))(gm,pc);
}
}  // namespace

uintptr_t SpawnSpot() {
    return g_spawnSpot && engine::World() == g_spawnWorld && engine::IsLive(g_spawnSpot) ? g_spawnSpot : 0;
}

bool Install() {
    g_gameState = engine::FindClass("/Script/FortniteGame.FortGameStateZone");
    g_controller = engine::FindClass("/Script/FortniteGame.FortPlayerControllerZone");
    g_playerState = engine::FindClass("/Script/FortniteGame.FortPlayerStateZone");
    g_outpostGameState = engine::FindClass("/Script/FortniteGame.FortGameStateOutpost");
    g_outpostPlayerState = engine::FindClass("/Script/FortniteGame.FortPlayerStateOutpost");
    if (!g_gameState || !g_controller || !g_playerState) {
        LOG("zone: the Zone classes were not found; left alone");
        return false;
    }
    bool ok = engine::PatchPointer(kPreInitializeEntry, kPreInitialize, reinterpret_cast<void*>(&PreInitializeComponents));
    bool spawn = engine::PatchPointer(kChoosePlayerStartEntry, kChoosePlayerStart, reinterpret_cast<void*>(&ChoosePlayerStart));
    const bool restart=engine::PatchPointer(0x02704EDC,0x00708A90,reinterpret_cast<void*>(&RestartPlayer56));
    LOG("void56: native FortGameMode.RestartPlayer guard %s",restart?"installed":"NOT installed (layout mismatch)");
    LOG("zone: FortGameMode PreInitializeComponents %s, ChoosePlayerStart %s", ok ? "replaced" : "NOT replaced",
        spawn ? "replaced" : "NOT replaced");
    return ok;
}

}  // namespace zone

namespace game {

using engine::At;

namespace {
enum Event { kNone, kMatchState, kRestartPlayer, kHudEnterState, kPickup, kExecuteItem, kConsoleCommand, kWorldTick,
             kHudZoneCompleted, kCraftRequest, kDisassembleRequest, kSwapRequest, kEquipRequest, kBuildingDamaged,
             kLeaveZone, kLeaveOutpost, kLeaveOutpostConfirmed, kStormshieldUsed, kPlayerDeath, kAmplifierCanInteract, kAttemptInteract, kOutpostWaveStart, kDeathEffects, kDyingState, kLegacyHudDraw, kGround57, kCreateBuildingActor };
struct PendingBuildingPlacement { uintptr_t pc=0, buildingClass=0; float location[3]{}; std::vector<uintptr_t> existingActors; bool valid=false; };
PendingBuildingPlacement g_pendingBuildingPlacement;
const struct {
    const char* path;
    Event event;
} kEvents[] = {
    { "/Script/Engine.GameMode.K2_OnSetMatchState", kMatchState },
    { "/Script/Engine.GameMode.K2_OnRestartPlayer", kRestartPlayer },
    { "/Script/Engine.Character.OnLanded", kGround57 },
    { "/Script/Engine.Character.K2_OnMovementModeChanged", kGround57 },
    { "/Game/UI/Master_Layouts/NewHUD.NewHUD_C.OnEnterState", kHudEnterState },
    { "/Game/Effects/Fort_Effects/Gameplay/Pickups/B_Pickups.B_Pickups_C.OnAboutToEnterBackpack", kPickup },
    { "/Script/FortniteGame.FortPlayerController.ServerExecuteInventoryItem", kExecuteItem },
    { "/Script/FortniteGame.FortPlayerController.ServerCreateBuildingActor", kCreateBuildingActor },
    // The console's way into the DLL: `cheatscript <command>` (its native body only looks up an ini section).
    { "/Script/FortniteGame.FortCheatManager.CheatScript", kConsoleCommand },
    // Actor ticks are world-tick time: the end of the zone changes the HUD and travels only from here.
    { "/Script/Engine.Actor.ReceiveTick", kWorldTick },
    { "/Script/Engine.HUD.ReceiveDrawHUD", kLegacyHudDraw },
    { "/Game/UI/Master_Layouts/NewHUD.NewHUD_C.HandleZoneCompleted", kHudZoneCompleted },
    // The inventory screen's requests, logged to see which of them work.
    { "/Script/FortniteGame.FortPlayerController.ServerCraftSchematic", kCraftRequest },
    { "/Script/FortniteGame.FortPlayerController.ServerDisassembleInventoryItem", kDisassembleRequest },
    { "/Script/FortniteGame.FortQuickBars.ServerSwapItemsInternal", kSwapRequest },
    { "/Script/FortniteGame.FortPawn.ServerInternalEquipWeapon", kEquipRequest },
    // A building (tree, car, wall) took damage: its health bar learns of it only through the health set's OnRep.
    { "/Script/FortniteGame.BuildingActor.OnDamageServer", kBuildingDamaged },
    { "/Script/FortniteGame.FortPawn.OnDeathServer", kPlayerDeath },
    { "/Script/FortniteGame.FortPawn.OnDeathPlayEffects", kDeathEffects },
    { "/Script/FortniteGame.FortPawn.HandleIsDying", kDyingState },
    // The menu's Leave Zone (LeaveButton): the backpack is saved before the zone goes.
    { "/Script/FortniteGame.FortPlayerController.ServerReturnToMainMenu", kLeaveZone },
    { "/Script/FortniteGame.FortPlayerControllerOutpost.ServerLeaveOutpostAsParty", kLeaveOutpost },
    { "/Game/UI/Main/LeaveButton.LeaveButton_C.OnConfirmed_A9AA3A5B453A4DE8A2BCA6AA5D014B79", kLeaveOutpostConfirmed },
    { "/Script/FortniteGame.FortPlayerController.ServerAttemptInteract", kAttemptInteract },
    { "/Game/Missions/GenericObjectives/GenericObjective_Defense/GenericObjective_Defense.GenericObjective_Defense_C.HandleMissionEvent_StartObjective", kOutpostWaveStart },
    { "/Game/Missions/GenericObjectives/GenericObjective_TextDisplay/GenericObjective_TextDisplay.GenericObjective_TextDisplay_C.HandleMissionEvent_StartObjective", kOutpostWaveStart },
    { "/Script/FortniteGame.BuildingActor.BlueprintCanInteract", kAmplifierCanInteract },
    { "/Game/TheOutpost/Blueprints/BP_StormShield_Amplifier.BP_StormShield_Amplifier_C.BlueprintCanInteract", kAmplifierCanInteract },
    { "/Game/TheOutpost/Blueprints/BP_StormShield_Core.BP_StormShield_Core_C.BlueprintCanInteract", kAmplifierCanInteract },
    // A player used an outpost's storm shield core or amplifier (objectives::OnStormshieldUsed).
    { "/Game/TheOutpost/Blueprints/BP_StormShield_Core.BP_StormShield_Core_C.BlueprintOnInteract", kStormshieldUsed },
    { "/Game/TheOutpost/Blueprints/BP_StormShield_Amplifier.BP_StormShield_Amplifier_C.BlueprintOnInteract", kStormshieldUsed },
};

const struct {
    const char* name;
    bool* on;
} kSwitches[] = {
    { "zone", &g_on.zone }, { "player", &g_on.player }, { "atlas", &g_on.atlas }, { "objectives", &g_on.objectives },
    { "director", &g_on.director }, { "autostart", &g_on.autostart }, { "ui", &g_on.ui }, { "cheats", &g_on.cheats },
    { "endzone", &g_on.endzone }, { "results", &g_on.results }, { "inventory", &g_on.inventory },
    { "host", &g_on.host }, { "roamers", &g_on.roamers },
};

constexpr wchar_t kDefaultMission[] = L"/Game/Blueprints/Adventures/Gate/GateWithBluGlo.GateWithBluGlo";
// `play`: Close the Gate in Stonewood, the zone the lobby's Start Mission button would open if a server answered
// matchmaking.
constexpr char kPlayUrl[] =
    "/Game/Maps/Zones/Zone_Temperate_Forest?game=/Script/FortniteGame.FortGameMode?zoneid={\"worldId\":\"\","
    "\"theaterId\":\"33A2311D4AE64B361CCE27BC9F313C8B\",\"theaterMissionId\":\"240487D1CE39E94760999521942A2B37\","
    "\"zoneThemeClass\":\"/Game/World/ZoneThemes/ZT_TheForest/BP_ZT_TheForest.BP_ZT_TheForest_C\"}";
constexpr int GameStateWorldManager = 0x328, WorldManagerState = 0x268;  // state 5: Running
constexpr int GameStateGameplayState = 0x330;  // EFortGameplayState: 2 EndOfZone, 4 LeavingZone
constexpr ULONGLONG kTickMs = 200, kPawnWaitMs = 3000, kRunningWaitMs = 3000, kDirectorWaitMs = 15000, kUiWaitMs = 10000;
constexpr ULONGLONG kStasisWaitMs = 1500, kNavigationWaitMs = 120000, kNavigationIdleMs = 10000;
constexpr ULONGLONG kHeroWaitMs = 6000;  // the setup waits this long for the backend's answer about the lobby hero
constexpr int PawnCharacterMovement = 0x288, MovementMode = 0x120;  // EMovementMode: 1 Walking
constexpr uint32_t kGEngine = 0x03267DD8;
constexpr int EngineConsoleClass = 0x90, EngineGameViewport = 0x42C, ViewportConsole = 0x24;
constexpr int PlayerControllerCheatManager = 0x2F0;

// What happened in the current world. Reset when GWorld changes.
struct Zone {
    uintptr_t world = 0;
    int32_t worldIndex=-1,worldSerial=0;
    bool inProgress = false, restarted = false;
    uintptr_t setupPawn = 0, releasedPawn = 0;
    ULONGLONG pawnSince = 0, setupAt = 0, runningSince = 0, directorAt = 0, inProgressAt = 0;
    bool directorRequested = false, directorReadyLogged = false, missionLoaded = false, uiForced = false, hostTried = false,
         recordTried = false;
    // The navmesh: requested once the world manager runs; ready when its pending work, once seen, drains.
    bool navigationRequested = false, navigationBusy = false, navigationReady = false;
    ULONGLONG navigationAt = 0, navigationLogAt = 0;
    ULONGLONG clockAt = 0;
    int lastClockDay = -1;
    float initialWorldDays = 0.0f, initialDifficulty = -1.0f, lastLightingHour = -1.0f;

};
Zone g_zone;
// Separate lightweight AI work from the 200ms mission maintenance tick.
ULONGLONG g_nextDirectorWork=0;
constexpr ULONGLONG kDirectorWorkMs=16;
std::vector<std::function<void()>> g_queue;  // filled by commands under the lock, run by Tick without it

void LoadMission(const std::wstring& path) {
    uintptr_t info = engine::Load(path);
    uintptr_t library = engine::FindObject("/Script/FortniteGame.Default__FortMissionLibrary", "FortMissionLibrary");
    uintptr_t function = engine::FindFunction("/Script/FortniteGame.FortMissionLibrary.LoadMission");
    uintptr_t gameMode = engine::GameMode();
    if (!info || !library || !function || !gameMode) {
        LOG("game: can't load the mission %ls", path.c_str());
        return;
    }
    if (g_on.director) director::UseOldEncounters(!Outpost());
    LOG("game: LoadMission(%s)", engine::Describe(info).c_str());
    struct {
        uintptr_t context, info;
    } p{ gameMode, info };
    engine::ProcessEvent(library, function, &p);
    objectives::List();
}

// Damaged buildings, refreshed on the next world tick (their health is final by then). Game thread only.
std::vector<uintptr_t> g_damagedBuildings;
constexpr int BuildingAttributeSet = 0x2E0;  // ABuildingActor.BuildingAttributeSet, a UFortHealthSet

// On a client the health set's replication (OnRep_Health) tells the building's health bar; damage done here never
// replicates, so the bar stayed as it was when the building was first looked at.
void RefreshBuildingHealth() {
    std::vector<uintptr_t> buildings;
    buildings.swap(g_damagedBuildings);
    uintptr_t onRep = engine::FindFunction("/Script/FortniteGame.FortHealthSet.OnRep_Health");
    for (uintptr_t building : buildings) {
        uintptr_t set = engine::IsLive(building) ? engine::At<uint32_t>(building, BuildingAttributeSet) : 0;
        if (engine::IsA(set, "FortHealthSet") && onRep) engine::ProcessEvent(set, onRep, nullptr);
    }
}

bool IsZone(uintptr_t gameMode) {
    return gameMode && (engine::Name(At<uint32_t>(gameMode, 0xC)) == "FortGameMode" || game::Outpost());
}

// Starts over when GWorld changes; called before events are recorded too, so none is lost to a late reset.
void SyncWorld() {
    uintptr_t world = engine::World();
    const int32_t index=world?mem::ReadOr<int32_t>(world+ue::obj::Index,-1):-1;
    const int32_t serial=index>=0&&index<ue::g.maxObjects?mem::ReadOr<int32_t>(ue::g.objects+static_cast<uintptr_t>(index)*ue::g.objectItemSize+8):0;
    if (world == g_zone.world && index==g_zone.worldIndex && serial==g_zone.worldSerial) return;
    if(g_zone.world){std::lock_guard<std::recursive_mutex> guard(engine::Lock());g_queue.clear();g_damagedBuildings.clear();}
    LOG("return41: world state reset %08X -> %08X",static_cast<unsigned>(g_zone.world),static_cast<unsigned>(world));
    g_zone = Zone{};g_zone.worldIndex=index;g_zone.worldSerial=serial;
    g_nextDirectorWork=0;
    g_zone.world = world;
    director::Reset();
    net::Reset();
    loadout::Reset();
    player::Reset();
    objectives::Reset();
    endzone::Reset();
    LOG("return41: world state reset complete");
}

// The game's console (` key) and a cheat manager, so `cheatscript <command>` reaches the DLL; the shipping client
// creates neither.
void EnsureConsole(uintptr_t pc) {
    uintptr_t gEngine = At<uint32_t>(engine::Va(kGEngine), 0);
    uintptr_t viewport = gEngine ? At<uint32_t>(gEngine, EngineGameViewport) : 0;
    if (viewport && !At<uint32_t>(viewport, ViewportConsole)) {
        uintptr_t console = engine::SpawnObject(At<uint32_t>(gEngine, EngineConsoleClass), viewport);
        At<uint32_t>(viewport, ViewportConsole) = static_cast<uint32_t>(console);
        LOG("game: created the console %s (open it with `)", engine::Describe(console).c_str());
    }
    if (pc && engine::IsLive(pc) && !At<uint32_t>(pc, PlayerControllerCheatManager)) {
        uintptr_t cls = engine::FindClass("/Script/FortniteGame.FortCheatManager");
        uintptr_t cheats = engine::SpawnObject(cls, pc);
        At<uint32_t>(pc, PlayerControllerCheatManager) = static_cast<uint32_t>(cheats);
        LOG("game: created the cheat manager %s", engine::Describe(cheats).c_str());
    }
}

// The navmesh: sized once the world manager runs (the tiles are in), then followed until its work drains.
void AdvanceNavigation(ULONGLONG now) {
    if (!g_zone.navigationRequested) {
        g_zone.navigationRequested = true;
        g_zone.navigationAt = now;
        if (!director::ExpandNavigation()) g_zone.navigationReady = true;  // nothing to wait for
        return;
    }
    if (g_zone.navigationReady) return;
    int pending = director::NavigationPending();
    if (pending > 0) g_zone.navigationBusy = true;
    if (pending > 0 && now - g_zone.navigationLogAt > 5000) {
        g_zone.navigationLogAt = now;
        LOG("game: navmesh building, %d item(s) pending", pending);
    }
    bool idle = !g_zone.navigationBusy && now - g_zone.navigationAt > kNavigationIdleMs;  // no work ever showed up
    if ((g_zone.navigationBusy && pending == 0) || idle || pending < 0 || now - g_zone.navigationAt > kNavigationWaitMs) {
        g_zone.navigationReady = true;
        LOG("game: navmesh %s after %llu s", pending == 0 ? "built" : "not finished, going on anyway",
            (now - g_zone.navigationAt) / 1000);
    }
}

// The DLL's own share of a frame: a tick that takes longer than kSlowTickMs is logged with its slowest step (at most
// one line every 10 s), so hitches it causes show in the log. Mark() closes a step; it costs a counter read.
constexpr double kSlowTickMs = 4.0;
constexpr ULONGLONG kSlowTickLogMs = 10000;
struct TickTimer {
    LARGE_INTEGER start{}, last{};
    const char* slowest = "";
    double slowestMs = 0.0;
};
TickTimer* g_timer = nullptr;

double Milliseconds(const LARGE_INTEGER& from, const LARGE_INTEGER& to) {
    static LARGE_INTEGER frequency{};
    if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
    return static_cast<double>(to.QuadPart - from.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
}

void Mark(const char* step) {
    if (!g_timer) return;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double ms = Milliseconds(g_timer->last, now);
    if (ms > g_timer->slowestMs) {
        g_timer->slowestMs = ms;
        g_timer->slowest = step;
    }
    g_timer->last = now;
}

// Advance only at a native lighting midnight crossing, not on a fixed wall-clock schedule.
// Guard debug notifications emitted synchronously by the native world-day setter.
void AdvanceDayClock(uintptr_t pc, uintptr_t state, ULONGLONG now) {
    if (net::IsClient() || Tutorial() || !g_zone.missionLoaded || !engine::IsA(state,"FortGameState") || !engine::IsLive(pc)) return;
    auto manager=At<uint32_t>(state,GameStateWorldManager);
    if (!engine::IsLive(manager)) return;
    auto record=At<uint32_t>(manager,0x41C);
    if (!engine::IsA(record,"FortWorldRecord")) return;
    auto cheat=At<uint32_t>(pc,PlayerControllerCheatManager);
    if (!engine::IsA(cheat,"FortCheatManager")) return;
    const float recorded=At<float>(record,0x3C);
    if (!std::isfinite(recorded) || recorded<0 || recorded>10000) return;
    float hour=-1.f;int phase=-1;
    if(!director::ClockRead(hour,phase))return;
    if (!g_zone.clockAt) {
        g_zone.clockAt=now; g_zone.initialWorldDays=recorded; g_zone.lastClockDay=static_cast<int>(recorded);g_zone.lastLightingHour=hour;
        LOG("clock52: day counter synchronized to native lighting hour %.2f, world day %.2f",hour,recorded);
        // GetGameDifficulty is native and must return one float. Don't invent a base if the function is unavailable.
        auto get=engine::FindFunctionOn(At<uint32_t>(state,0xC),"GetGameDifficulty");
        auto ret=get?engine::FindPropertyOn(get,"ReturnValue"):0;
        if (engine::IsA(ret,"FloatProperty") && At<int32_t>(ret,0x3C)==0) {
            float value=-1; engine::ProcessEvent(state,get,&value);
            if(std::isfinite(value)&&value>0 && value<10000) g_zone.initialDifficulty=value;
        }
        return;
    }
    if (now<g_zone.clockAt) return;
    const bool wrapped=g_zone.lastLightingHour>=22.f&&hour<=2.f&&hour<g_zone.lastLightingHour;
    g_zone.lastLightingHour=hour;
    const int day=(std::max)(static_cast<int>(recorded),g_zone.lastClockDay+(wrapped?1:0));
    if (day<=g_zone.lastClockDay) return;
    // These are the original x86 exec thunks' verified float thiscall targets.
    if (recorded<static_cast<float>(day)) {
        struct Guard {Guard(){g_clockNotice52=true;}~Guard(){g_clockNotice52=false;}} guard;
        reinterpret_cast<void(__thiscall*)(uintptr_t,float)>(engine::Va(0x00877C70))(cheat,static_cast<float>(day));
    }
    otsafety::FixedNotice<4>(pc);
    // Provisional difficulty increase, no compounding or override on an unknown base.
    if (!game::Outpost() && g_zone.initialDifficulty>0) {
        float difficulty=g_zone.initialDifficulty+0.5f*(day-static_cast<int>(g_zone.initialWorldDays));
        reinterpret_cast<void(__thiscall*)(uintptr_t,float)>(engine::Va(0x008769D0))(cheat,difficulty);
    }
    g_zone.lastClockDay=day;
    LOG("game: day %d recorded; base difficulty %.2f",day,g_zone.initialDifficulty);
}

// Called only on the game thread, under Tick's reentry guard. 16ms is a wall-clock
// rate limit, not a guarantee of one invocation per rendered frame.
void DirectorWork(ULONGLONG now, uint8_t gameplayState) {
    if(endzone::Transitioning()||endzone::DeathPresentation()||gameplayState==2||gameplayState==4)return;
    if(g_zone.missionLoaded && now<g_nextDirectorWork)return;
    g_nextDirectorWork=now+kDirectorWorkMs;
    const bool alarmAllowed=g_zone.missionLoaded && gameplayState!=2 && gameplayState!=4;
    feedback53::Music(engine::World(),engine::PawnOf(engine::LocalPlayerController()),alarmAllowed&&!Tutorial()&&!Outpost(),now);
    director::UpdateNightState(alarmAllowed && !Tutorial() && !Outpost());
    director::UpdateGoals();
    Mark("AI goal updates");
    director::UpdateRoamers(alarmAllowed && !Tutorial() && !Outpost(),alarmAllowed);
    Mark("AI roaming and alarms");
}

void Advance(ULONGLONG now) {
    SyncWorld();
    // Prioritize a persisted fallen-hero notice before ordinary frontend work.
    if(!lobby::LaunchPending()&&(engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")||engine::IsA(engine::GameState(),"FortGameStateFrontEnd")))
        player::FrontendDeathNotice56(engine::LocalPlayerController(),now);
    if((endzone::Transitioning()||endzone::DeathPresentation())&&IsZone(engine::GameMode()))return;
    debugstore::Tick();
    legacytts::Tick(engine::World(),engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")&&!lobby::LaunchPending());
    director::Check();
    if(IsZone(engine::GameMode()))director::KeepHusks34();
    uintptr_t pc = engine::LocalPlayerController();
    EnsureConsole(pc);
    const auto worldBeforeLobby=engine::World();
    lobby::Advance(now);
    net::AdvanceClient(now);
    if(engine::World()!=worldBeforeLobby)return;
    if(endzone::Transitioning()&&IsZone(engine::GameMode()))return;
    Mark("the lobby");
    if (engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")||engine::IsA(engine::GameState(),"FortGameStateFrontEnd")) {
        if(!lobby::LaunchPending())player::FrontendVariants(pc,now);Mark("frontend previews");return;
    }
    if (!IsZone(engine::GameMode())) {if(!lobby::LaunchPending())player::FrontendVariants(pc,now);Mark("frontend previews");return;}
    // Prewarm the independent HUD clock while the mission is loading, before the first visible frame.
    float hudHour;int hudPhase;director::ClockRead(hudHour,hudPhase);
    uintptr_t pawn = engine::PawnOf(pc);
    if(g_zone.setupPawn==pawn&&pawn){player::TickHarvest();player::MaintainRecruitVariant(pc,pawn,now);}
    Mark("player appearance maintenance");

    // 0. Hosting: from the zone's first tick its net driver records the placed actors the zone takes away as it sets
    // up (bushes and trees cleared around the spawn and the mission's pieces), for joining players; it listens once the
    // mission is loaded (a world that listens while it generates doesn't).
    if (g_on.host && !g_zone.recordTried && !Tutorial()) {
        g_zone.recordTried = true;
        net::Prepare();
    }

    // 1. The player, once RestartPlayer has possessed the pawn (or the pawn has been there a while) and the backend has
    // said what the lobby has (hero, materials). During travel the local player can still point at the last world's
    // controller, hence the liveness checks.
    if (g_on.player && engine::IsLive(pc)) {
        loadout::Fetch(pc);
        loadout::Resolve(pc);
    }
    if(g_zone.releasedPawn && (pawn!=g_zone.releasedPawn || mem::ReadOr<uint32_t>(pc+0x244)!=g_zone.releasedPawn) && endzone::BlockRestart56(pc))return;
    if (g_on.player && pawn && pawn != g_zone.setupPawn && engine::IsLive(pc) && engine::IsLive(pawn)) {
        if (!g_zone.pawnSince) g_zone.pawnSince = now;
        bool heroKnown = loadout::Settled(pc) || now - g_zone.pawnSince > kHeroWaitMs;
        if ((g_zone.restarted || now - g_zone.pawnSince > kPawnWaitMs) && heroKnown) {
            g_zone.setupPawn = pawn;
            g_zone.setupAt = now;
            g_zone.pawnSince = 0;
            player::Setup(pc, pawn);
            inventory::PrepareStarterRecipe();
            if (!Tutorial() && !Outpost()) director::PreloadRoamers();  // the loading screen is still up
        }
    }
    Mark("the player's setup");
    uintptr_t gameState = engine::GameState();
    uint8_t gameplayState = gameState ? At<uint8_t>(gameState, GameStateGameplayState) : 0;
    if (g_on.player && pawn && pawn == g_zone.setupPawn && engine::IsLive(pawn)) {
        // Never rescue a released mission hero from KillZ. The native death/restart
        // path owns that decision. Keep the old loading-only spawn safeguard.
        if(!g_zone.releasedPawn){
            float at[3]{},spot[3]{};const auto start=zone::SpawnSpot();
            if(engine::Location(pawn,at)&&ot55::BelowWorld(at[2])&&engine::IsLive(start)&&engine::Location(start,spot)&&
               std::isfinite(spot[0])&&std::isfinite(spot[1])&&std::isfinite(spot[2])&&!ot55::BelowWorld(spot[2])){
                spot[2]+=300.f;engine::Teleport(pawn,spot);
                auto move=mem::ReadOr<uint32_t>(pawn+PawnCharacterMovement);
                if(engine::IsLive(move))engine::ProcessEvent(move,engine::FindFunction("/Script/Engine.MovementComponent.StopMovementImmediately"),nullptr);
                LOG("void57: loading-only spawn rescue");
            }
        }
        // The stasis players spawn in is released by the absent FortGameModeZone once the match starts; here once per
        // pawn, after InProgress and once it stands (or 1.5 s later). Not at the end of the zone or while leaving it.
        uintptr_t movement = At<uint32_t>(pawn, PawnCharacterMovement);
        bool standing = movement && At<uint8_t>(movement, MovementMode) == 1;
        if (g_zone.inProgress && pawn != g_zone.releasedPawn && gameplayState != 2 && gameplayState != 4 &&
            (standing || now - g_zone.inProgressAt > kStasisWaitMs)) {
            g_zone.releasedPawn = pawn;
            player::ReleaseStasis(pawn);
        }
        // Arm once from the existing 200ms maintenance loop, without a position poll.
        // Landing/movement-mode events update the loot anchor; RestartPlayer catches native deaths.
        if(g_zone.missionLoaded&&g_zone.releasedPawn==pawn)endzone::ArmVoid56(pc,pawn,nullptr);
        player::FixEffectMeshes(pawn);
        if (gameplayState != 2 && gameplayState != 4) loadout::AutoSave(pc, now);
    }
    Mark("the player");

    // 2. The AI director, once the match runs; it gets WorldReady on the world manager's next Running tick.
    if (g_on.director && g_zone.inProgress && !g_zone.directorRequested) {
        g_zone.directorRequested = true;
        g_zone.directorAt = now;
        director::Spawn();
    }
    if (!g_zone.directorReadyLogged && director::Ready()) {
        g_zone.directorReadyLogged = true;
        LOG("game: the AI director got WorldReady; its encounter timer runs");
    }
    if (gameplayState != 2 && gameplayState != 4) AdvanceDayClock(pc,gameState,now);
    Mark("AI setup and day clock");
    DirectorWork(now,gameplayState);

    // 3. The mission, once the tiles are in (world manager Running), the navmesh is built, the player is set up and
    // the director is ready (or clearly won't be). A rift query made before the navmesh exists aborts the encounter.
    uintptr_t worldManager = gameState ? At<uint32_t>(gameState, GameStateWorldManager) : 0;
    bool running = worldManager && At<uint8_t>(worldManager, WorldManagerState) == 5;
    if (running && !g_zone.runningSince) g_zone.runningSince = now;
    if (g_on.director && g_zone.runningSince && now - g_zone.runningSince > kRunningWaitMs) AdvanceNavigation(now);
    bool directorSettled = !g_on.director || director::Ready() || (g_zone.directorAt && now - g_zone.directorAt > kDirectorWaitMs);
    bool navigationSettled = !g_on.director || g_zone.navigationReady;
    if (g_on.autostart && !g_zone.missionLoaded && g_zone.inProgress && g_zone.runningSince &&
        now - g_zone.runningSince > kRunningWaitMs && (g_zone.setupPawn || !g_on.player) && directorSettled &&
        navigationSettled) {
        g_zone.missionLoaded = true;
        if (g_on.director && !director::Ready()) LOG("game: starting the mission without a ready AI director");
        std::wstring chosen = lobby::MissionInfo();  // the Play tab's mission, else Close the Gate
        LoadMission(chosen.empty() ? std::wstring(kDefaultMission) : chosen);
        if (Outpost()) { objectives::LinkOutpost(); loadout::RestoreOutpostBuilds(engine::LocalPlayerController()); }
        lobby::ForgetMission();
        // The husks outside the objective too, now that their spawn queries have a navmesh.
        if (g_on.director && director::Ready() && !Tutorial() && !Outpost()) {
            director::StartAmbient();
            director::WarmNavigation();
        }
    }
    Mark("the navmesh and the mission's start");
    if (g_on.host && g_zone.missionLoaded && !g_zone.hostTried && !Tutorial()) {
        g_zone.hostTried = true;
        if (net::Host(0)) net::Open();
    }
    net::Advance(now);
    Mark("co-op");
    static ULONGLONG nextOutpostCheck = 0;
    if (g_zone.missionLoaded && Outpost() && now >= nextOutpostCheck) {
        nextOutpostCheck = now + 1000;
        loadout::RestoreOutpostBuilds(engine::LocalPlayerController());
        objectives::OutpostTick();
    }
    gameplay::TickShieldRegen(now);
    Mark("the outpost");

    // 4. The HUD, if it still hasn't come up.
    if (g_on.ui && g_zone.setupAt && !g_zone.uiForced && now - g_zone.setupAt > kUiWaitMs && player::UiState() == 0) {
        g_zone.uiForced = true;
        LOG("game: the HUD is still not up; forcing the in-game UI");
        player::ForceInGameUI();
    }
}
}  // namespace

void Install() {
    zone::Install();
    atlas::Install();
    objectives::Install();
    director::Install();
    endzone::Install();
    inventory::Install();
    weapons::Install();
    lobby::Install();
    loadout::Install();
    gameplay::Install();
    net::Install();
}

bool IsWorldTickEvent(int event){return event==kWorldTick;}
int EventFor(const std::string& functionPath) {
    for (auto& e : kEvents)
        if (functionPath == e.path) return e.event;
    return kNone;
}

// Do not enable another socket, spend an item from a guest, or treat a UI query as a placement request.
bool LocalAmplifierRequest(uintptr_t object,uintptr_t pc) {
    if(!game::Outpost() || net::IsClient() || !engine::IsLive(pc) || pc!=engine::LocalPlayerController() ||
       !engine::IsLive(object) || !engine::IsA(object,"BP_StormShield_Amplifier_C") || object!=objectives::NextAmplifier(pc)) return false;
    auto item=loadout::AmplifierDefinition();
    return item && player::CountItems(pc,item)>0;
}
bool DeferLeaveEvent(int event,uintptr_t object){
    return (event==kLeaveZone||event==kLeaveOutpost)&&!net::IsClient()&&object==engine::LocalPlayerController()&&IsZone(engine::GameMode());
}
void BeforeEvent(int event,uintptr_t object,uintptr_t function,void* params) {
    if(event==kCreateBuildingActor) {
        g_pendingBuildingPlacement = {};
        if(net::IsClient() || !params || !engine::IsLive(object) || !engine::IsA(object,"FortPlayerController")) return;
        const uintptr_t buildingClass = At<uint32_t>(reinterpret_cast<uintptr_t>(params),0);
        const std::string material = player::BuildingMaterialName(buildingClass);
        if(material.empty() || !player::CanBuildWithMaterials(object,buildingClass)) {
            At<uint32_t>(reinterpret_cast<uintptr_t>(params),0)=0; // The native RPC rejects a null build class.
            LOG("building: placement refused for %s; material %s is unavailable or the class is unsupported",
                engine::Name(buildingClass).c_str(), material.empty()?"unknown":material.c_str());
            return;
        }
        g_pendingBuildingPlacement.pc=object;
        g_pendingBuildingPlacement.buildingClass=buildingClass;
        std::memcpy(g_pendingBuildingPlacement.location,reinterpret_cast<unsigned char*>(params)+12,sizeof(g_pendingBuildingPlacement.location));
        for(uintptr_t actor:engine::FindAllA("BuildingSMActor")) {
            if(!engine::IsLive(actor) || At<uint32_t>(actor,0xC)!=buildingClass) continue;
            float location[3]{}; if(!engine::Location(actor,location)) continue;
            const float dx=location[0]-g_pendingBuildingPlacement.location[0],dy=location[1]-g_pendingBuildingPlacement.location[1],dz=location[2]-g_pendingBuildingPlacement.location[2];
            if(dx*dx+dy*dy+dz*dz<=256.f) g_pendingBuildingPlacement.existingActors.push_back(actor);
        }
        g_pendingBuildingPlacement.valid=true;
    }
    if(event==kRestartPlayer&&params&&object==engine::GameMode()){
        auto f=otsafety::FieldOf(function,"NewPlayer","ObjectProperty",4);
        if(f){auto pc=mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(params)+f.off);if(pc&&pc==engine::LocalPlayerController())endzone::BlockRestart56(pc);}
    }
    if(event==kOutpostWaveStart) objectives::OnWaveStartEvent(object,function,params);
    if(event==kPlayerDeath)endzone::AfterPlayerDeath(object,function,params);

}
// Reconstructed early-style mission clock: uses the native OT6.5 lighting time and HUD canvas.
// This is not a recovered copy of the pre-OT6.5 widget. No game state is advanced by drawing it.
static bool g_legacyClock32=true;
// OT6.5 native AHUD::DrawText: const FString&, FLinearColor by value, x, y, font, scale, bool.
// Generated exec at 1AF2840 calls 16DEA30, which checks Canvas at +280 and returns with ret 28h.
static void DrawLegacyClock32(uintptr_t hud,uintptr_t eventFn,void* params){
    if(!g_on.ui||!params||endzone::Transitioning()||endzone::DeathPresentation())return;
    if(!g_legacyClock32)return;
    const auto world=engine::World(),state=engine::GameState();
    if(!world||!engine::IsLive(state)||!(IsZone(engine::GameMode())||engine::IsA(state,"FortGameStateZone")||engine::IsA(state,"FortGameStateOutpost")))return;
    const auto pc=engine::LocalPlayerController();if(!engine::IsLive(pc)||!engine::IsLive(engine::PawnOf(pc)))return;
    const auto gameplay=mem::ReadOr<uint8_t>(state+GameStateGameplayState);if(gameplay==2||gameplay==4)return;
    if(!engine::IsLive(hud)||!engine::IsA(hud,"HUD")||!engine::IsA(mem::ReadOr<uint32_t>(hud+0x280),"Canvas")){static bool reported=false;if(!reported){reported=true;LOG("clock33: HUD draw callback has no live native Canvas");}return;}
    static const bool verified=[](){const unsigned char a[]={0x81,0xec,0x68,0x01,0,0};const unsigned char b[]={0xc2,0x28,0};const unsigned char c[]={0xe8,0x0c,0xc0,0xbe,0xff};unsigned char r[6]{};return mem::Copy(r,engine::Va(0x16dea30),sizeof(a))&&!memcmp(r,a,sizeof(a))&&mem::Copy(r,engine::Va(0x16debcb),sizeof(b))&&!memcmp(r,b,sizeof(b))&&mem::Copy(r,engine::Va(0x1af2a1f),sizeof(c))&&!memcmp(r,c,sizeof(c));}();
    static bool failed=false;if(!verified||mem::ReadOr<int32_t>(eventFn+0x28)!=8){if(!failed){failed=true;LOG("clock33: original HUD draw layout rejected");}return;}
    float hour=-1;int phase=-1;const bool clockKnown=director::ClockRead(hour,phase);
    // Generated ReceiveDrawHUD parameter constructor: SizeX +0, SizeY +4.
    int w=0,h=0;std::memcpy(&w,params,4);std::memcpy(&h,static_cast<unsigned char*>(params)+4,4);
    if(w<320||h<200||w>16384||h>16384)return;
    // Native HUD cadence is a more useful hitch measure than custom Tick timings alone.
    static uintptr_t perfWorld=0;static ULONGLONG prev=0,report=0;static unsigned frames=0,hitches=0;static ULONGLONG sum=0,worst=0;
    const auto now=GetTickCount64();if(perfWorld!=world){perfWorld=world;prev=now;report=now+10000;frames=hitches=0;sum=worst=0;}
    if(now>prev){auto dt=now-prev;++frames;sum+=dt;worst=(std::max)(worst,dt);if(dt>=50)++hitches;prev=now;}
    if(now>=report&&frames){LOG("perf33: HUD intervals=%u average=%.1f ms worst=%llu ms >=50ms=%u",frames,double(sum)/frames,(unsigned long long)worst,hitches);frames=hitches=0;sum=worst=0;report=now+10000;}
    struct String32{uint32_t data;int32_t num,max;};struct LinearColor{float r,g,b,a;};
    static wchar_t text[64]{};static int lastMinute=-2,lastPhase=-2;static String32 str{};
    const int minutes=clockKnown?static_cast<int>(hour*60.f)%1440:-1;
    if(!clockKnown)phase=-1;
    if(lastMinute!=minutes||lastPhase!=phase){const wchar_t* label=phase==3?L"Night":phase==2?L"Evening":phase==0?L"Morning":L"Day";
        int n=clockKnown?std::swprintf(text,64,L"%ls  %02d:%02d",label,minutes/60,minutes%60):std::swprintf(text,64,L"Time  --:--");if(n<=0||n>=64)return;
        str={static_cast<uint32_t>(reinterpret_cast<uintptr_t>(text)),n+1,n+1};lastMinute=minutes;lastPhase=phase;}
    using Draw=void(__thiscall*)(uintptr_t,const String32*,LinearColor,float,float,uintptr_t,float,bool);
    auto draw=reinterpret_cast<Draw>(engine::Va(0x16dea30));
    const float scale=(std::max)(1.f,h/900.f)*1.25f,x=w*.44f,y=h*.065f;
    draw(hud,&str,{0.f,0.f,0.f,.85f},x+1.5f,y+1.5f,0,scale,false);
    draw(hud,&str,phase==3?LinearColor{.75f,.85f,1.f,1.f}:LinearColor{1.f,.94f,.75f,1.f},x,y,0,scale,false);
    static uintptr_t lastWorld=0;if(lastWorld!=world){lastWorld=world;LOG("clock34: first mission HUD draw submitted (%dx%d, native time=%d, missionLoaded=%d)",w,h,clockKnown,g_zone.missionLoaded);}
    if(director::TakerNoticeVisible35()){
        static String32 notice{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ot35::MarkNotice)),static_cast<int32_t>(sizeof(ot35::MarkNotice)/sizeof(wchar_t)),static_cast<int32_t>(sizeof(ot35::MarkNotice)/sizeof(wchar_t))};
        const float nx=w*.23f,ny=h*.125f;
        draw(hud,&notice,{0.f,0.f,0.f,.85f},nx+1.5f,ny+1.5f,0,scale,false);
        draw(hud,&notice,{1.f,.94f,.75f,1.f},nx,ny,0,scale,false);
    }
}
void AfterEvent(int event,uintptr_t object,uintptr_t function,void* params) {
    if(event==kCreateBuildingActor) {
        const auto pending=g_pendingBuildingPlacement;
        g_pendingBuildingPlacement={};
        if(!pending.valid || pending.pc!=object || !engine::IsLive(pending.pc)) return;
        bool placed=false;
        for(uintptr_t actor:engine::FindAllA("BuildingSMActor")) {
            if(!engine::IsLive(actor) || At<uint32_t>(actor,0xC)!=pending.buildingClass ||
               std::find(pending.existingActors.begin(),pending.existingActors.end(),actor)!=pending.existingActors.end()) continue;
            float location[3]{};
            if(!engine::Location(actor,location)) continue;
            const float dx=location[0]-pending.location[0],dy=location[1]-pending.location[1],dz=location[2]-pending.location[2];
            if(dx*dx+dy*dy+dz*dz<=256.f) { placed=true; break; }
        }
        if(!placed) return; // Invalid placement: do not charge.
        const bool freeBuild=player::BuildingMaterialsFree(pending.pc);
        if(!freeBuild && !player::ChargeBuildingMaterials(pending.pc,pending.buildingClass)) {
            LOG("building: placed %s but the local material debit failed; zone snapshot will reconcile stock",
                engine::Name(pending.buildingClass).c_str());
            return;
        }
        if(freeBuild) { LOG("building: free-build mode; no material debit for %s",engine::Name(pending.buildingClass).c_str()); return; }
        const std::string material=player::BuildingMaterialName(pending.buildingClass);
        const std::string account=backend::AccountId(pending.pc);
        if(account.size()==32 && !material.empty()) {
            // The backend route is the profile-level ledger. The live inventory was charged above;
            // the ordered zone snapshot later writes that exact balance rather than charging twice.
            const std::string body="{\"accountId\":\""+account+"\",\"placed\":[{\"name\":\"itemdata.wall_"+material+"\",\"cost\":{\""+material+"\":10}}]}";
            backend::Put(L"/fortnite/api/game/v2/ot65/zone/build",body,[](int status,const std::string& response){
                if(status!=200) LOG("building: backend cost ledger returned HTTP %d: %s",status,response.substr(0,180).c_str());
            });
        }
        LOG("building: charged 10 %s for %s",material.c_str(),engine::Name(pending.buildingClass).c_str());
        return;
    }
    if(event==kGround57){
        // Native movement-mode transition/landing only, no periodic position reads.
        if(object&&object==g_zone.releasedPawn&&DeathReady(object)&&engine::IsLive(object)){
            auto move=mem::ReadOr<uint32_t>(object+PawnCharacterMovement);
            bool ground=engine::IsLive(move)&&mem::ReadOr<uint8_t>(move+MovementMode)==1;
            auto prev=otsafety::FieldOf(function,"PrevMovementMode","ByteProperty",1);
            if(!prev)prev=otsafety::FieldOf(function,"PreviousMovementMode","ByteProperty",1);
            if(prev&&params&&mem::ReadOr<uint8_t>(reinterpret_cast<uintptr_t>(params)+prev.off)==1)ground=true;
            float at[3]{};if(ground&&engine::Location(object,at))endzone::ArmVoid56(engine::LocalPlayerController(),object,at);
        }
        return;
    }
    if(event==kLegacyHudDraw){DrawLegacyClock32(object,function,params);return;}
    if(event==kPlayerDeath){endzone::OnPlayerDeath(object);endzone::AfterPlayerDeath(object,function,params);return;}
    if(event!=kAmplifierCanInteract || !params || !game::Outpost()) return;
    if(!engine::IsA(object,"BP_StormShield_Amplifier_C") && !engine::IsA(object,"BP_StormShield_Core_C")) return;
    auto pc=engine::LocalPlayerController();
    const bool blocked=objectives::ShieldInteractionBlocked(object);
    if(!blocked && !LocalAmplifierRequest(object,pc) && !objectives::ReadyAmplifier(object,pc)) return;
    // Require the real local instigator and a reflected, standalone native bool return; otherwise leave Blueprint alone.
    uintptr_t p=reinterpret_cast<uintptr_t>(params);
    auto user=mem::ReadOr<uint32_t>(p);
    if(!user || (user!=pc && user!=engine::PawnOf(pc))) return;
    auto ret=reflected::Boolean(function,"ReturnValue",64);
    if(ret && ret.offset>=4) reflected::Set(ret,p,!blocked);
}
void OnEvent(int event, uintptr_t object, void* params) {
    if(event==kLegacyHudDraw||event==kGround57)return;
    if (event == kWorldTick) {  // dozens per frame: kept lock-free while there is nothing to do
        if(g_zone.world!=engine::World())return;
        if(endzone::Transitioning()&&!net::IsClient())return;
        net::OnWorldTick();
        if (net::IsClient()) return;
        if (!g_damagedBuildings.empty()) RefreshBuildingHealth();
        return;
    }
    SyncWorld();
    if (net::IsClient()) return;  // joined to a host: its server runs the zone
    if(endzone::Transitioning()&&event!=kLeaveZone&&event!=kLeaveOutpost&&event!=kLeaveOutpostConfirmed&&event!=kHudZoneCompleted&&event!=kDeathEffects)return;
    if(endzone::DeathPresentation()&&(event==kPickup||event==kExecuteItem||event==kRestartPlayer))return;
    switch (event) {
    case kHudZoneCompleted:
        endzone::OnHudZoneCompleted();
        break;
    case kMatchState:
        if (params && !g_zone.inProgress && engine::NameOf(*static_cast<const int32_t*>(params)) == "InProgress") {
            g_zone.inProgress = true;
            g_zone.inProgressAt = GetTickCount64();
        }
        break;
    case kConsoleCommand:
        if (params) {
            const wchar_t* text = *static_cast<const wchar_t* const*>(params);
            int32_t length = static_cast<const int32_t*>(params)[1];
            std::string line;
            for (int32_t i = 0; text && i < length - 1 && i < 1000; i++) line.push_back(text[i] < 0x80 ? static_cast<char>(text[i]) : '?');
            if (!line.empty()) trace::Execute(line);
        }
        break;
    case kRestartPlayer:
        g_zone.restarted = true;
        break;
    case kHudEnterState:
        player::OnHudEnterState();
        break;
    case kPickup:
        player::OnPickup(object);
        break;
    case kExecuteItem:
        if (params) player::OnExecuteItem(object, params);
        break;
    case kDyingState:
        endzone::ObserveDying(object);
        break;
    case kDeathEffects:
        endzone::ObserveDeathEffects(object);
        break;
    case kPlayerDeath:
        endzone::OnPlayerDeath(object);
        break;
    case kBuildingDamaged:
        if(engine::IsLive(object)&&engine::IsA(object,"BuildingActor")){auto cls=At<uint32_t>(object,0xC);auto flag=reflected::Boolean(cls,"bAllowWeakSpots",mem::ReadOr<int32_t>(cls+0x28));reflected::Set(flag,object,false);}
        if (object && std::find(g_damagedBuildings.begin(), g_damagedBuildings.end(), object) == g_damagedBuildings.end())
            g_damagedBuildings.push_back(object);
        break;
    case kLeaveZone:
        if (object && object == engine::LocalPlayerController() && IsZone(engine::GameMode())) {
            endzone::RequestLeave();
        }
        break;
    case kLeaveOutpost:
        if (object && object==engine::LocalPlayerController() && !net::IsClient()) endzone::RequestLeave();
        break;
    case kLeaveOutpostConfirmed:
        if (engine::IsA(engine::LocalPlayerController(),"FortPlayerControllerOutpost")) {
            LOG("game: confirmed Outpost Leave dialog; queue return");
            endzone::RequestLeave();
        }
        break;
    case kAttemptInteract:
        if(params && object==engine::LocalPlayerController()) {
            auto target=mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(params));
            if(!Outpost() && engine::IsLive(target)) LOG("game: regular mission interaction target %s",engine::Describe(target).c_str());
            bool placing=LocalAmplifierRequest(target,object);
            if(placing || objectives::ReadyAmplifier(target,object)) {
                float a[3],b[3];auto pawn=engine::PawnOf(object);
                if(engine::Location(pawn,a) && engine::Location(target,b)) {
                    float x=a[0]-b[0],y=a[1]-b[1],z=a[2]-b[2];
                    if(x*x+y*y+z*z<=450.0f*450.0f) g_queue.push_back([target,object,placing] {
                        if(placing && LocalAmplifierRequest(target,object)) gameplay::TryInstallAmplifier(target,object);
                        else if(!placing && objectives::ReadyAmplifier(target,object)) objectives::OnStormshieldUsed(target);
                    });
                }
            }
        }
        break;
    case kStormshieldUsed:  // defer until the blueprint's own interaction has run
        if (engine::IsLive(object)) {
            if(At<uint8_t>(object,0x951)) { objectives::NoteShieldActivation(object); g_queue.push_back([object] { objectives::OnStormshieldUsed(object); }); }
            else if(params && engine::IsA(object,"BP_StormShield_Amplifier_C")) {
                auto pc=engine::LocalPlayerController();
                auto user=mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(params));
                if(pc && user && (user==pc || user==engine::PawnOf(pc))) g_queue.push_back([object,pc] {
                    if(engine::IsLive(object) && !At<uint8_t>(object,0x951)) gameplay::TryInstallAmplifier(object,pc);
                });
            }
        }
        break;
    case kCraftRequest:
    case kDisassembleRequest:
    case kSwapRequest:
    case kEquipRequest: {
        static const char* const kActions[] = { "craft", "disassemble", "swap", "equip" };
        LOG("inventory: %s asks to %s", engine::Name(object).c_str(), kActions[event - kCraftRequest]);
        break;
    }
    }
}

bool Tutorial() {
    uintptr_t world = engine::World();
    return world && engine::Name(world) == "Zone_Onboarding_FarmsteadFort";
}

bool Outpost() {
    return OutpostNumber()!=0;
}

int OutpostNumber() {
    auto number=[](const std::string& text,const std::string& prefix) {
        auto at=text.find(prefix); if(at==std::string::npos) return 0;
        at+=prefix.size();return at<text.size() && text[at]>='1' && text[at]<='4' ? text[at]-'0':0;
    };
    int n=number(engine::Name(engine::World()),"Zone_Outpost_PvE_0");
    if(n) return n;
    if(engine::GameMode() && !engine::IsA(engine::GameMode(),"FortGameModeFrontEnd"))
        return number(backend::ZoneInstanceId(),"BP_ZT_TheOutpost_PvE_0");
    return 0;
}

bool VoidRestart56(uintptr_t gm,uintptr_t pc){
    if(!engine::Ready()||gm!=engine::GameMode()||g_zone.world!=engine::World()||!pc||pc!=engine::LocalPlayerController())return false;
    return endzone::BlockRestart56(pc);
}

bool DeathReady(uintptr_t pawn) {
    const auto pc=engine::LocalPlayerController();
    return pawn && engine::IsLive(pc) && mem::ReadOr<uint32_t>(pc+0x244)==pawn && g_zone.world==engine::World() && g_zone.inProgress && g_zone.missionLoaded &&
        g_zone.setupPawn==pawn && g_zone.releasedPawn==pawn && IsZone(engine::GameMode());
}

void Tick() {
    static bool busy = false, patched = false;  // engine calls below come back through ProcessEvent
    static ULONGLONG next = 0;
    if (busy || !engine::Ready() || endzone::ReturnLoading()) return;
    ULONGLONG now = GetTickCount64();
    const bool maintenance=now>=next;
    if(!maintenance){
        if(!patched||!g_on.director||!g_zone.missionLoaded||now<g_nextDirectorWork)return;
        // Never run cached world state after travel, or run local AI on a joined client.
        if(!g_zone.world||engine::World()!=g_zone.world||!director::Ready()||net::IsClient())return;
        auto state=engine::GameState();
        if(!engine::IsLive(state))return;
        auto gameplayState=At<uint8_t>(state,GameStateGameplayState);
        if(gameplayState==2||gameplayState==4)return;
        busy=true;
        TickTimer timer;QueryPerformanceCounter(&timer.start);timer.last=timer.start;g_timer=&timer;
        DirectorWork(now,gameplayState);
        g_timer=nullptr;
        LARGE_INTEGER end;QueryPerformanceCounter(&end);
        const double total=Milliseconds(timer.start,end);
        static ULONGLONG nextDirectorSlowLog=0;
        if(total>kSlowTickMs&&now>=nextDirectorSlowLog){nextDirectorSlowLog=now+kSlowTickLogMs;LOG("game: a slow AI slice, %.1f ms (%s: %.1f ms)",total,timer.slowest,timer.slowestMs);}
        busy=false;
        return;
    }
    busy = true;
    next = now + kTickMs;
    if (!patched) {  // call sites are rewritten on the thread that runs them
        patched = true;
        director::PatchCallSites();
        objectives::PatchDeposit();
        gameplay::PatchCallSites();
        LOG("loadout: shield defended query %s",loadout::PatchOutpostShield()?"hooked":"NOT hooked");
        net::PatchCallSites();
        legacyvoice::InstallNativeAudio();
        gadget54::Install();
        debugstore::Install();
        player::InstallHarvestUi();
        player::InstallFrontendVariantHook();
    }
    SyncWorld();
    std::vector<std::function<void()>> queue;
    {
        std::lock_guard<std::recursive_mutex> guard(engine::Lock());
        queue.swap(g_queue);
    }
    TickTimer timer;
    QueryPerformanceCounter(&timer.start);
    timer.last = timer.start;
    g_timer = &timer;
    const auto queueWorld=engine::World();
    for (auto& action : queue){if(engine::World()!=queueWorld||endzone::ReturnLoading())break;action();}
    Mark("commands and queued work");
    if(!gadget54::original){static ULONGLONG nextGadget54=0;if(now>=nextGadget54){nextGadget54=now+5000;gadget54::Install();}}
    gadget54::Tick();
    legacyvoice::TickPitch54();
    Advance(now);
    g_timer = nullptr;
    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);
    double total = Milliseconds(timer.start, end);
    static ULONGLONG nextSlowLog = 0;
    if (total > kSlowTickMs && now >= nextSlowLog) {
        nextSlowLog = now + kSlowTickLogMs;
        LOG("game: a slow tick, %.1f ms (%s: %.1f ms)", total, timer.slowest, timer.slowestMs);
    }
    busy = false;
}

bool Command(const std::string& cmd, const std::string& arg) {
    if(cmd=="legacyclock"){if(arg=="on"||arg=="off")g_legacyClock32=arg=="on";LOG("legacyclock: %s",g_legacyClock32?"on":"off");}
    else if (cmd == "fix") {
        size_t space = arg.find(' ');
        std::string name = arg.substr(0, space), value = space == std::string::npos ? "" : arg.substr(space + 1);
        for (auto& s : kSwitches) {
            if (name == s.name && (value == "on" || value == "off")) *s.on = value == "on";
        }
        std::string all;
        for (auto& s : kSwitches) all += std::string(" ") + s.name + (*s.on ? " on," : " off,");
        LOG("fix:%s", all.substr(0, all.size() - 1).c_str());
    } else if (cmd == "mission") {
        std::wstring path = arg.empty() ? std::wstring(kDefaultMission) : std::wstring(arg.begin(), arg.end());
        g_queue.push_back([path] {
            if (IsZone(engine::GameMode())) LoadMission(path);
            else LOG("game: missions load only in a zone (travel there first)");
        });
    } else if (cmd == "sidequest") {
        g_queue.push_back([arg] {
            if(arg.empty()||arg=="list") {
                int count=0;for(auto path:otassets::SideMissions){if(!path)break;LOG("sidequest candidate: %ls",path);++count;}
                LOG("sidequest: %d indexed candidates; sidequest load <exact asset name> (experimental, normal zones only)",count);return;
            }
            if(arg.rfind("load ",0)!=0){LOG("sidequest: use list or load <exact asset name>");return;}
            if(!g_zone.missionLoaded||!IsZone(engine::GameMode())||Tutorial()||Outpost()){LOG("sidequest: wait for a normal mission to start");return;}
            std::string name=arg.substr(5);std::wstring wanted(name.begin(),name.end()),chosen;
            for(auto path:otassets::SideMissions){if(!path)break;std::wstring candidate(path);auto dot=candidate.rfind(L'.');if(candidate==wanted||(dot!=std::wstring::npos&&candidate.substr(dot+1)==wanted)){if(!chosen.empty()){LOG("sidequest: ambiguous name, use full path");return;}chosen=candidate;}}
            if(chosen.empty()){LOG("sidequest: no indexed candidate with that name");return;}
            auto info=engine::Load(chosen);
            // Same secondary flag used by endzone.cpp; refuse primary assets and wrong classes.
            if(!engine::IsLive(info)||!engine::IsA(info,"FortMissionInfo")||!mem::ReadOr<uint8_t>(info+0x34)){LOG("sidequest: candidate is not a secondary FortMissionInfo; not loaded");return;}
            for(auto m:engine::FindAllA("FortMission"))if(engine::IsLive(m)&&mem::ReadOr<uint32_t>(m+0x24C)==info){LOG("sidequest: already loaded");return;}
            LoadMission(chosen);LOG("sidequest: native LoadMission submitted for %ls; objectives and reward completion not yet validated",chosen.c_str());
        });
    } else if (cmd == "patrolassets") {
        g_queue.push_back([] {int n=0;for(auto p:otassets::PatrolAssets){if(!p)break;LOG("patrol asset: %ls",p);++n;}LOG("patrol assets: %d",n);n=0;for(auto p:otassets::SpawnGroups){if(!p)break;LOG("spawn-group asset: %ls",p);++n;}LOG("spawn-group assets: %d",n);});
    } else if (cmd == "harvestrestore") {
        g_queue.push_back([] {player::RestoreHarvestTool();});
    } else if (cmd == "nightstatus") {
        g_queue.push_back([] {director::NightStatus();});
    } else if (cmd == "nightphase") {
        if(arg=="night"||arg=="day")g_queue.push_back([arg] {director::DebugNightPhase(arg=="night");});
        else LOG("nightphase: use cheatscript nightphase day or night");
    } else if (cmd == "nightnotice") {
        g_queue.push_back([] {otsafety::NightNotice(engine::LocalPlayerController());});
    } else if (cmd == "alarmnotice") {
        g_queue.push_back([] {otsafety::AlarmNotice();});
    } else if (cmd == "play") {
        trace::Execute(std::string("travel ") + kPlayUrl);
    } else if (cmd == "director") {
        g_queue.push_back([] { director::Spawn(); });
    } else if (cmd == "nav") {
        g_queue.push_back([] { director::ExpandNavigation(); });
    } else if (cmd == "husks") {
        g_queue.push_back([] { director::ListHusks(); });
    } else if (cmd == "spawnhusk") {
        g_queue.push_back([arg] { director::SpawnHusk(arg); });
    } else if (cmd == "host") {
        int port = atoi(arg.c_str());
        g_queue.push_back([port] { if (net::Host(port)) net::Open(); });
    } else if (cmd == "join") {
        if (arg.empty()) net::JoinAny();
        else net::Join(arg);
    } else if (cmd == "netstat") {
        g_queue.push_back([] { net::Status(); });
    } else if (cmd == "bring") {
        g_queue.push_back([] { net::Bring(); });
    } else if (cmd == "outpost") {
        int n = atoi(arg.c_str());
        g_queue.push_back([n] { lobby::Outpost(n); });
    } else if (cmd == "playmission" && !arg.empty()) {
        g_queue.push_back([arg] { lobby::PlayMission(arg); });
    } else if (cmd == "disassemble" && !arg.empty()) {
        g_queue.push_back([arg] { inventory::DisassembleTest(arg); });
    } else if (cmd == "craft") {
        g_queue.push_back([arg] { inventory::CraftTest(arg); });
    } else if (cmd == "find" && !arg.empty()) {  // `find <class>`: the live objects of a class (and its children)
        g_queue.push_back([arg] {
            std::vector<uintptr_t> found = engine::FindAllA(arg.c_str());
            for (size_t i = 0; i < found.size() && i < 20; i++) LOG("  %s", engine::Describe(found[i]).c_str());
            LOG("find: %zu %s", found.size(), arg.c_str());
        });
    } else if (cmd == "items") {
        g_queue.push_back([] { player::ListItems(); });
    } else if (cmd == "party") {
        g_queue.push_back([arg] { lobby::PartyTest(arg); });
    } else if (cmd == "lobbyplay") {
        g_queue.push_back([arg] { lobby::PlayFromTab(arg); });
    } else if (cmd == "drop" && !arg.empty()) {
        g_queue.push_back([arg] { player::ExecuteByName(engine::LocalPlayerController(), arg, true); });
    } else if (cmd == "equip" && !arg.empty()) {
        g_queue.push_back([arg] { player::ExecuteByName(engine::LocalPlayerController(), arg); });
    } else if (cmd == "build") {
        g_queue.push_back([] { net::Build(); });
    } else if (cmd == "walk") {
        net::Walk(atoi(arg.c_str()));
    } else if (cmd == "levels") {
        g_queue.push_back([] { net::ListLevels(); });
    } else if (cmd == "netdormancy") {
        net::SetSkipInitialDormant(arg != "off");
    } else if (cmd == "netactor" && !arg.empty()) {
        g_queue.push_back([arg] { net::Inspect(arg); });
    } else if (cmd == "netdestroyed" && !arg.empty()) {
        g_queue.push_back([arg] { net::InspectDestroyed(arg); });
    } else if (cmd == "gadget" && !arg.empty()) {
        g_queue.push_back([arg] { loadout::GiveLobbyGadget(arg); });
    } else if (cmd == "announcer") {
        g_queue.push_back([arg] { legacyvoice::Command(arg); });
    } else if (cmd == "feedback" && !arg.empty()) {
        g_queue.push_back([arg] { player::TestFeedback(arg); });
    } else if (cmd == "editcheck") {
        g_queue.push_back([] { player::EditCheck(); });
    } else if (cmd == "team") {
        g_queue.push_back([] { player::EnsureTeam(engine::LocalPlayerController()); });
    } else if (cmd == "give" && !arg.empty()) {
        size_t space = arg.find(' ');
        std::string path = arg.substr(0, space);
        int count = space == std::string::npos ? 1 : atoi(arg.c_str() + space + 1);
        bool everyone = arg.size() > 4 && arg.compare(arg.size() - 4, 4, " all") == 0;  // the joined players too
        std::wstring wide(path.begin(), path.end());
        g_queue.push_back([wide, count, everyone] { player::Give(wide, count > 0 ? count : 1, everyone); });
    } else if (cmd == "setup") {
        g_queue.push_back([] {
            uintptr_t pc = engine::LocalPlayerController();
            player::Setup(pc, engine::PawnOf(pc));
        });
    } else if (cmd == "abilities") {
        g_queue.push_back([] { player::GrantAbilities(); });
    } else if (cmd == "ui") {
        g_queue.push_back([] { player::ForceInGameUI(); });
    } else if (cmd == "outfit" || cmd == "hero") {
        g_queue.push_back([] {
            uintptr_t pc = engine::LocalPlayerController();
            player::ApplyHero(pc, engine::PawnOf(pc));
        });
    } else if (cmd == "objectives") {
        objectives::List();
    } else if (cmd == "win") {
        g_queue.push_back([] { objectives::ForceSuccess(); });
    } else if (cmd == "endzone") {
        bool won = arg != "lose";
        g_queue.push_back([won] { endzone::Finish(won); });
    } else if (cmd == "leave" || cmd == "lobby") {
        g_queue.push_back([] { endzone::RequestLeave(); });
    } else {
        return false;
    }
    return true;
}

}  // namespace game
