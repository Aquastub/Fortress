#include "montage53.h"
#include "void55_policy.h"
#include "update56_policy.h"
#include "update57_policy.h"
#include "update21_policy.h"
#include "population41_policy.h"
#include "legacy_tts.h"
#include "update22_policy.h"
#include "backend.h"
#include "engine.h"
#include "log.h"
#include "mission.h"
#include "trace.h"
#include "director_safety.h"
#include "ue.h"
#include <algorithm>
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <vector>

#pragma comment(lib, "user32.lib")  // GetAsyncKeyState, GetForegroundWindow

namespace endzone {

using engine::At;

namespace {
// The end of a zone is server code that is compiled out: the mission manager's zone-complete slot (vslot 194) is a
// 'ret 4', nothing sets the game state's GameplayState to EndOfZone/LeavingZone, and the results screen's leave request
// ends in FortGameMode vslot 251, a 'ret 8'. The client half survives: GameplayState 2 makes the HUD show the results
// layer ("Victory!"/"Defeat!", "Returning to town map in N s" from VoteTimeLeft), and ClientReturnToMainMenu takes the
// player back to the frontend. The steps here run from world ticks only, never from inside a UI callback.
constexpr uint32_t kZoneCompletedEntry = 0x027428DC, kZoneCompletedStub = 0x019E8750;    // MissionManager (1), ret 4
constexpr uint32_t kGameplayActionEntry = 0x02704EEC, kGameplayActionStub = 0x00947E60;  // FortGameMode (pc, action), ret 8
constexpr uint32_t kTextCtor = 0x00C8BA20;     // FText::FText(), thiscall
constexpr uint32_t kZoneEnded = 0x0201A9C0;    // UFortHUDContext: broadcasts OnZoneCompleted (fallback), thiscall
constexpr int MissionManagerMissions = 0x268, MissionInfo = 0x24C, MissionInfoSecondary = 0x34;
constexpr int MissionStatus = 0x280, MissionGuid = 0x2B4;
constexpr int GameStateGameplayState = 0x330, GameStateVoteTimeLeft = 0x2B4, GameStateLeaveTimeLeft = 0x3D4;
constexpr int GameStateMissionManager = 0x2CC;
constexpr int VtSetGameplayState = 0x320;      // AFortGameState (uint8), ret 4
constexpr int PlayerControllerPlayer = 0x288;  // UFortLocalPlayer
constexpr int LocalPlayerRewardActivities = 0x10C + 0x24;  // CachedRewardReport.RewardActivities
constexpr int ActivitySize = 0x4C, ActivityGuid = 0x4, ActivityTitle = 0x14, ActivityDescription = 0x20, ActivityResult = 0x48;
constexpr ULONGLONG kResultsDelayMs = 3000, kHudFallbackMs = 1000, kWatchdogMs = 6000, kFrontendUiMs = 10000;
constexpr ULONGLONG kClickGraceMs = 2000;  // a click this soon after the results appear is still the fight's
constexpr int kCountdown = 30;

enum Stage { kIdle, kResults, kLeaving };
struct State {
    Stage stage = kIdle;
    bool playerDied = false, deathEffects = false, deathReported = false, dyingHandled = false;
    ot22::DeathGate deathGate;
    uintptr_t deathPawn = 0;
    uintptr_t voidWorld56=0,voidController56=0,voidPawn56=0,voidState56=0;
    bool voidGround56=false;float voidPosition56[3]{};
    int32_t voidIndex57=-1,voidName57=0,voidNumber57=0,voidSerial57=0;
    float deathPosition[3]{}; bool haveDeathPosition=false, beginDeathVisual=false, voidDeath55=false;
    ULONGLONG deathAt = 0, deathVisualUntil=0;
    bool won = false, leaveRequested = false, hudShown = false, hudFallbackDone = false, watchdogDone = false, travelFallbackDone = false;
    bool mouseDown = true;  // a press counts only after a release was seen on the results screen
    int32_t secondsLeft = 0;
    int confirmedDefense=0; // only the native successful primary mission notification or actual defended actor
    uint8_t guid[16] = {};
    ULONGLONG nextDeathPoll = 0, zeroSince = 0;
    ULONGLONG endAt = 0, resultsAt = 0, nextSecond = 0, leaveAt = 0, leaveNotBefore = 0;
    uintptr_t world = 0;
};
State g_state;
uintptr_t g_clientReportWorld = 0;  // a co-op player who joined: the zone whose results they already have
volatile bool g_active = false;   // anything to do on world ticks (keeps the idle path free)
ULONGLONG g_returnedAt = 0;       // left a zone: check the frontend UI once it is loaded
uintptr_t g_returnedFrom = 0;
ot41::ReturnGate g_returnGate41;
uintptr_t g_returnCandidate41=0;

bool IsZone() {
    uintptr_t gameMode = engine::GameMode();
    return gameMode && (engine::Name(At<uint32_t>(gameMode, 0xC)) == "FortGameMode" || game::Outpost() || engine::IsA(engine::LocalPlayerController(),"FortPlayerControllerOutpost"));
}

void SetGameplayState(uintptr_t gameState, uint8_t state) {
    reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t)>(At<uint32_t>(At<uint32_t>(gameState, 0), VtSetGameplayState))(gameState, state);
}

void Call(uintptr_t object, const char* path, void* params) {
    uintptr_t function = engine::FindFunction(path);
    if (engine::IsLive(object) && engine::IsLive(function)) engine::ProcessEvent(object, function, params);
    else LOG("endzone: can't call %s", path);
}

// The results layer takes its title from the local player's cached reward report: a MissionPrimary activity whose
// result byte is 0 for "Victory!" and 1 for "Defeat!".
void WriteRewardReport(uintptr_t pc, bool won, const uint8_t* guid) {
    uintptr_t localPlayer = At<uint32_t>(pc, PlayerControllerPlayer);
    if (!engine::IsA(localPlayer, "FortLocalPlayer")) return;
    engine::TArray& activities = At<engine::TArray>(localPlayer, LocalPlayerRewardActivities);
    for (int32_t i = 0; activities.data && i < activities.num; i++) {
        uintptr_t activity = activities.data + static_cast<uintptr_t>(i) * ActivitySize;
        if (At<uint8_t>(activity, 0) == 1) {
            At<uint8_t>(activity, ActivityResult) = won ? 0 : 1;
            return;
        }
    }
    alignas(4) uint8_t activity[ActivitySize] = {};
    auto textCtor = reinterpret_cast<void*(__thiscall*)(void*)>(engine::Va(kTextCtor));
    textCtor(activity + ActivityTitle);  // the report's owner destroys these texts later, so real empty FTexts
    textCtor(activity + ActivityDescription);
    activity[0] = 1;  // EFortRewardActivityType::MissionPrimary
    memcpy(activity + ActivityGuid, guid, 16);
    activity[ActivityResult] = won ? 0 : 1;
    engine::Append(activities, activity, ActivitySize);
}

// The backend puts the mission's rewards into the player's profile (src/routes/ot65.js in Fortify-Alpha); the client
// picks them up with its next profile call in the lobby. A won outpost (Zone_Outpost_PvE_0N) also completes the
// player's outpost quest of that theater there.
void ReportMission(uintptr_t pc) {
    std::string account = backend::AccountId(pc), zone = backend::ZoneInstanceId();
    std::string theater = backend::JsonField(zone, "theaterId"), mission = backend::JsonField(zone, "theaterMissionId");
    if (account.empty() || theater.empty() || mission.empty()) {
        LOG("endzone: no rewards: account \"%s\", theater \"%s\", mission \"%s\"", account.c_str(), theater.c_str(),
            mission.c_str());
        return;
    }
    std::string outpost = std::to_string(game::OutpostNumber());
    std::string json = "{\"accountId\":\"" + account + "\",\"theaterId\":\"" + theater + "\",\"missionGuid\":\"" + mission +
                       "\",\"victory\":" + (g_state.won ? "true" : "false") + ",\"outpost\":" + outpost + (game::Outpost()?",\"defenseLevel\":"+std::to_string((std::max)(objectives::ObservedDefenseLevel(),g_state.won?g_state.confirmedDefense:0)):"") + "}";
    backend::Post(L"/fortnite/api/game/v2/ot65/mission/end", json, [](int status, const std::string& body) {
        LOG("endzone: rewards: the backend answered %d %s", status, body.substr(0, 300).c_str());
    });
}

// The results layer has no button: the left mouse button, pressed in the game window once the results are up, leaves
// at once instead of waiting for the countdown.
bool ClickedOnResults(ULONGLONG now) {
    bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    bool pressed = down && !g_state.mouseDown;
    g_state.mouseDown = down;
    if (!pressed || now - g_state.resultsAt < kClickGraceMs) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId();
}

// A co-op player who joined goes back to the lobby: their backpack is saved first (the host keeps their inventory),
// then their own copy of the game is told to return, as the host's player is (ClientReturnToMainMenu reaches it).
void SendHome(uintptr_t pc) {
    loadout::Save(pc);
    uint8_t stay[4] = { 1 };
    Call(pc, "/Script/FortniteGame.FortPlayerController.ClientStayWithParty", stay);
    struct {
        const wchar_t* data;
        int32_t num, max;
    } reason{};
    Call(pc, "/Script/Engine.PlayerController.ClientReturnToMainMenu", &reason);
    LOG("endzone: party member return requested");
}

void ShowResults(ULONGLONG now) {
    uintptr_t pc = engine::LocalPlayerController(), gameState = engine::GameState();
    g_state.stage=kResults;g_state.resultsAt=now;g_state.secondsLeft=kCountdown;g_state.nextSecond=now+1000;
    if (engine::IsLive(pc)) ReportMission(pc);
    for (uintptr_t joined : net::JoinedControllers()) if(engine::IsLive(joined))ReportMission(joined);  // every player's rewards, by account
    if (!engine::IsLive(pc) || !engine::IsLive(gameState) || !engine::IsA(gameState, "FortGameStateZone")) {
        LOG("endzone: no Zone game state; skipping the results screen");
        g_state.stage = kResults;
        g_state.secondsLeft = kCountdown;
        g_state.nextSecond = now + 1000;
        return;
    }
    WriteRewardReport(pc, g_state.won, g_state.guid);
    if (game::g_on.results) SetGameplayState(gameState, 2);
    if(engine::World()!=g_state.world||!engine::IsLive(gameState))return;  // EndOfZone: the HUD switches to the results layer
    // After the switch, which resets the vote timer; the countdown is kept here and only shown through these fields.
    g_state.secondsLeft = kCountdown;
    At<int32_t>(gameState, GameStateVoteTimeLeft) = kCountdown;
    At<int32_t>(gameState, GameStateLeaveTimeLeft) = kCountdown;
    g_state.stage = kResults;
    g_state.resultsAt = now;
    g_state.nextSecond = now + 1000;
    LOG("endzone: %s; results %s, back to the lobby in %d s (or press leave)", g_state.won ? "victory" : "defeat",
        game::g_on.results ? "shown" : "off", kCountdown);
}

// The HUD learns about the end through a binding made when its context saw the game state; if that binding was
// missed, the context's own handler is called directly.
void HudFallback() {
    uintptr_t pc = engine::LocalPlayerController();
    uintptr_t library = engine::FindObject("/Script/FortniteGame.Default__BlueprintContextLibrary", "BlueprintContextLibrary");
    uintptr_t contextClass = engine::FindClass("/Script/FortniteUI.FortHUDContext");
    struct {
        uintptr_t object, cls, result;
    } p{ pc, contextClass, 0 };
    Call(library, "/Script/FortniteGame.BlueprintContextLibrary.GetContext", &p);
    if (engine::IsA(p.result, "FortHUDContext")) {
        reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kZoneEnded))(p.result);
        LOG("endzone: the HUD had not reacted; called its zone-completed handler directly");
    }
}

void Leave(ULONGLONG now) {
    if(g_state.stage==kLeaving) return;
    g_state.stage=kLeaving;
    g_state.leaveAt=now;
    g_returnedAt=now;
    g_returnedFrom=g_state.world;
    g_returnGate41.Reset();g_returnCandidate41=0;
    if(game::Outpost()) objectives::SaveObservedDefense();
    uintptr_t pc = engine::LocalPlayerController(), gameState = engine::GameState();
    const auto joinedPlayers=net::JoinedControllers();
    for (uintptr_t joined : joinedPlayers) if(engine::World()==g_state.world&&engine::IsLive(joined))SendHome(joined);  // before the host's world (their server) goes
    if(engine::World()!=g_state.world||!engine::IsLive(pc))return;
    if (IsZone()) loadout::Save(pc);  // before the world and its inventory go
    net::PrepareForReturn();
    legacytts::Stop();
    if(engine::World()!=g_state.world||!engine::IsLive(pc))return;
    if (engine::IsA(gameState, "FortGameStateZone")) {
        SetGameplayState(gameState, 4);  // LeavingZone: no more respawns
        if(engine::World()!=g_state.world||!engine::IsLive(gameState))return;
        At<int32_t>(gameState, GameStateVoteTimeLeft) = -1;
        At<int32_t>(gameState, GameStateLeaveTimeLeft) = 0;
    }
    // Keep director getters valid through native teardown; SyncWorld resets them when the world actually changes.
    if(engine::World()!=g_state.world||!engine::IsLive(pc))return;
    uint8_t stay[4] = { 1 };
    Call(pc, "/Script/FortniteGame.FortPlayerController.ClientStayWithParty", stay);
    struct {
        const wchar_t* data;
        int32_t num, max;
    } reason{};
    if(engine::World()!=g_state.world||!engine::IsLive(pc))return;
    LOG("return41: invoking native ClientReturnToMainMenu");
    Call(pc, "/Script/Engine.PlayerController.ClientReturnToMainMenu", &reason);
    LOG("endzone: returning to the lobby");
}

// If the return did not start (a session or party path refused), travel to the frontend map directly.
void Watchdog() {
    uintptr_t pc = engine::LocalPlayerController();
    struct {
        const wchar_t* data;
        int32_t num, max;
        uint8_t travelType, seamless, pad[2];
        uint8_t guid[16];
    } p{ L"/Game/Maps/FortniteEntry", sizeof(L"/Game/Maps/FortniteEntry")/sizeof(wchar_t), sizeof(L"/Game/Maps/FortniteEntry")/sizeof(wchar_t), 0 /*TRAVEL_Absolute*/, 0, {}, {} };
    Call(pc, "/Script/Engine.PlayerController.ClientTravel", &p);
    LOG("endzone: still in the zone; travelling to /Game/Maps/FortniteEntry directly");
}

// Back in the frontend: its level blueprint normally switches the UI to FrontEnd (3); if it did not, do it.
void CheckFrontend(ULONGLONG now) {
    if (ReturnLoading() || now - g_returnedAt < kFrontendUiMs || engine::World() == g_returnedFrom) return;
    g_returnedAt = 0;
    int state = player::UiState();
    if (state == 3 || state < 0) {
        LOG("endzone: back in the lobby (UI state %d)", state);
        return;
    }
    uintptr_t pc = engine::LocalPlayerController();
    uintptr_t action = engine::FindObject("/Script/FortniteUI.Default__FortAsyncAction_SetUIState", "FortAsyncAction_SetUIState");
    struct {
        uintptr_t context;
        uint8_t state, pad[3];
        uintptr_t result;
    } p{ pc, 3 /*EFortUIState::FrontEnd*/ };
    Call(action, "/Script/FortniteUI.FortAsyncAction_SetUIState.SetUIState", &p);
    if (p.result) Call(p.result, "/Script/Engine.BlueprintAsyncActionBase.Activate", nullptr);
    LOG("endzone: the lobby UI was in state %d; switched it to FrontEnd", state);
}

void __fastcall OnZoneCompleted(uintptr_t manager, void*, uint32_t) {
    // Runs inside SetMissionStatus: only record here. Called for every finished primary mission, in the lobby too.
    if (!game::g_on.endzone || g_state.endAt || g_state.stage != kIdle || !IsZone()) return;
    uintptr_t gameState = engine::GameState();
    if(!engine::IsLive(gameState)||!engine::IsLive(manager)||At<uint32_t>(gameState,GameStateMissionManager)!=manager)return;
    uint8_t gameplay = gameState ? At<uint8_t>(gameState, GameStateGameplayState) : 0;
    if (gameplay == 2 || gameplay == 4) return;
    uintptr_t missions = At<uint32_t>(manager, MissionManagerMissions);
    int32_t count = At<int32_t>(manager, MissionManagerMissions + 4);
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if(!engine::IsLive(mission))continue;
        uintptr_t info = At<uint32_t>(mission, MissionInfo);
        uint8_t status = At<uint8_t>(mission, MissionStatus);
        if (!engine::IsLive(info) || At<uint8_t>(info, MissionInfoSecondary) || (status != 2 && status != 3)) continue;
        g_state.won = status == 2;
        if(g_state.won && game::Outpost() && engine::IsA(mission,"Mission_OutpostSetup_C"))
            g_state.confirmedDefense=objectives::ActiveDefenseForMission(mission);
        memcpy(g_state.guid, reinterpret_cast<const void*>(mission + MissionGuid), 16);
        g_state.world = engine::World();
        g_state.endAt = GetTickCount64() + kResultsDelayMs;
        g_active = true;
        LOG("endzone: the zone is complete (%s with %s); results in %llu s", g_state.won ? "victory" : "defeat",
            engine::Name(mission).c_str(), kResultsDelayMs / 1000);
        return;
    }
}

void __fastcall HandleRequestedGameplayAction(uintptr_t gameMode, void*, uintptr_t pc, uint32_t action) {
    action &= 0xFF;  // EFortGameplayAction: 4 LeaveZone, 5 ReturnToMainMenu, 6 QuitGame
    LOG("endzone: gameplay action %u requested by %s", action, engine::Name(pc).c_str());
    bool leave = action == 4 || action == 5 || action == 6;
    if (pc && pc != engine::LocalPlayerController()) {  // a co-op player who joined: only they leave
        if (leave) SendHome(pc);
        return;
    }
    if (g_state.stage == kResults && leave) g_state.leaveRequested = true;
    if(leave&&pc==engine::LocalPlayerController()&&IsZone()&&g_state.stage==kIdle&&!g_state.endAt)RequestLeave();
}

// The zone's primary mission, if it ended: true and its result (won) and GUID.
bool PrimaryResult(uintptr_t manager, bool* won, uint8_t* guid) {
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if(!engine::IsLive(mission))continue;
        uintptr_t info = At<uint32_t>(mission, MissionInfo);
        uint8_t status = At<uint8_t>(mission, MissionStatus);
        if (!engine::IsLive(info) || At<uint8_t>(info, MissionInfoSecondary) || (status != 2 && status != 3)) continue;
        *won = status == 2;
        memcpy(guid, reinterpret_cast<const void*>(mission + MissionGuid), 16);
        return true;
    }
    return false;
}
}  // namespace

// A co-op player who joined: the host's results screen comes with the replicated game state (GameplayState 2); the
// results report the screen reads is this copy's own (its local player's), written here from the replicated mission
// as soon as it ended (the screen picks Victory or Defeat the moment GameplayState arrives, a few seconds later).
void ClientCheck() {
    uintptr_t world = engine::World(), gameState = engine::GameState(), pc = engine::LocalPlayerController();
    if (!pc || world == g_clientReportWorld || !engine::IsA(gameState, "FortGameStateZone")) return;
    bool won = false;
    uint8_t guid[16] = {};
    if (!PrimaryResult(At<uint32_t>(gameState, GameStateMissionManager), &won, guid)) return;
    g_clientReportWorld = world;
    WriteRewardReport(pc, won, guid);
    LOG("endzone: the host's zone ended (%s); the results report is written", won ? "victory" : "defeat");
}

// A co-op player who joined is back from the host's zone: the lobby UI gets the same check as after a local zone.
void ClientReturned(uintptr_t zoneWorld) {
    g_returnedAt = GetTickCount64();
    g_returnedFrom = zoneWorld;
    g_returnGate41.Reset();g_returnCandidate41=0;
    g_active = true;
}

bool Install() {
    bool completed = engine::PatchPointer(kZoneCompletedEntry, kZoneCompletedStub, reinterpret_cast<void*>(&OnZoneCompleted));
    bool action = engine::PatchPointer(kGameplayActionEntry, kGameplayActionStub, reinterpret_cast<void*>(&HandleRequestedGameplayAction));
    LOG("endzone: zone-complete %s, gameplay actions %s", completed ? "hooked" : "NOT hooked", action ? "hooked" : "NOT hooked");
    return completed && action;
}

void Reset() {
    g_state = State{};
    g_active = g_returnedAt != 0;
}

void OnHudZoneCompleted() {
    g_state.hudShown = true;
}

// Arm only after a healthy, released pawn has actually entered this mission. Do not interpret
// the old pawn, zero-valued attributes during load, or frontend exhibit teardown as a player death.
static bool CurrentDeathPawn(uintptr_t pawn) {
    auto world=engine::World(),gs=engine::GameState(),pc=engine::LocalPlayerController();
    if(!game::DeathReady(pawn)||!engine::IsLive(pc)||!engine::IsLive(gs)||!engine::IsLive(pawn)||
       !engine::IsA(pawn,"FortPlayerPawn")||pawn!=engine::PawnOf(pc)||!engine::IsA(gs,"FortGameStateZone"))return false;
    auto index=At<int32_t>(pawn,ue::obj::Index),name=At<int32_t>(pawn,ue::obj::Name),number=At<int32_t>(pawn,ue::obj::NameNumber);
    return g_state.deathGate.Matches(world,gs,pc,pawn,index,name,number);
}
// A void death can unpossess the original pawn before the world tick. Retain the
// exact armed UObject identity (including its object-array serial) for visuals only.
static int32_t ObjectSerial57(uintptr_t pawn){
    const int32_t index=mem::ReadOr<int32_t>(pawn+ue::obj::Index,-1);
    if(index<0||index>=ue::g.maxObjects||!ue::g.objects)return -1;
    return mem::ReadOr<int32_t>(ue::g.objects+static_cast<uintptr_t>(index)*ue::g.objectItemSize+8,-1);
}
static bool ArmedPawn57(uintptr_t pawn){
    return pawn&&pawn==g_state.voidPawn56&&engine::IsLive(pawn)&&engine::IsA(pawn,"FortPlayerPawn")&&
        ot56::SameZone(g_state.voidWorld56,g_state.voidState56,g_state.voidController56,engine::World(),engine::GameState(),engine::LocalPlayerController())&&
        ot57::SamePawnIdentity(g_state.voidIndex57,g_state.voidSerial57,g_state.voidName57,g_state.voidNumber57,
            mem::ReadOr<int32_t>(pawn+ue::obj::Index,-1),ObjectSerial57(pawn),mem::ReadOr<int32_t>(pawn+ue::obj::Name),mem::ReadOr<int32_t>(pawn+ue::obj::NameNumber));
}
static bool VisualPawn57(uintptr_t pawn){
    if(!g_state.voidDeath55)return CurrentDeathPawn(pawn);
    const auto pc=engine::LocalPlayerController();
    if(!g_state.playerDied||!ArmedPawn57(pawn)||!engine::IsLive(pc)||g_state.deathPawn!=pawn)return false;
    // Do not touch the previous pawn if a new one has already been possessed.
    const auto current=mem::ReadOr<uint32_t>(pc+0x244);
    return ot57::CanAnimateOriginal(current,pawn);
}
static bool QueueVoid56(uintptr_t pc,const char* cause);
void OnPlayerDeath(uintptr_t pawn) {
    if (!game::g_on.endzone || !IsZone() || game::Tutorial() || net::IsClient() ||
        g_state.stage!=kIdle || g_state.endAt || !net::JoinedControllers().empty()) return;
    if(g_state.playerDied)return;
    const bool ordinary=CurrentDeathPawn(pawn)&&!game::Outpost();
    const bool armed=ArmedPawn57(pawn);
    if(!ordinary&&!armed)return;
    const auto health=engine::IsLive(pawn)?mem::ReadOr<uint32_t>(pawn+0x754):0;
    const bool dead=engine::IsLive(health)&&engine::IsA(health,"FortHealthSet")&&ot22::Dead(At<float>(health,0x20),At<float>(health,0x24));
    // One position read in the actual native death callback, not a timer.
    // Preserve the last ground anchor for a KillZ death that also zeroed health.
    float at[3]{};const bool havePosition=ordinary&&dead&&engine::Location(pawn,at);
    if(!ordinary||!dead||(havePosition&&ot55::BelowWorld(at[2])&&armed)){
        // A genuine native death callback may occur without a zero-health update
        // (e.g. KillZ). Only accept the exact armed local hero, not arbitrary actors.
        if(armed&&QueueVoid56(engine::LocalPlayerController(),"native OnDeathServer"))return;
        if(!ordinary||!dead)return;
    }
    g_state.playerDied=true;g_state.deathPawn=pawn;g_state.deathAt=GetTickCount64();g_state.world=engine::World();
    g_state.haveDeathPosition=havePosition;
    if(havePosition)memcpy(g_state.deathPosition,at,sizeof(at));
    LOG("endzone: current armed player death accepted");
}

// Arm from an initialized, healthy local hero; retain identity across native unpossession.
void ArmVoid56(uintptr_t pc,uintptr_t pawn,const float* ground){
    if(!ground&&pawn&&g_state.voidPawn56==pawn&&g_state.voidWorld56==engine::World())return;
    if(!game::g_on.endzone||!IsZone()||game::Tutorial()||net::IsClient()||g_state.playerDied||g_state.stage!=kIdle||g_state.endAt||g_state.leaveRequested||!game::DeathReady(pawn))return;
    if(g_state.voidWorld56!=engine::World()||g_state.voidPawn56!=pawn){
        if(!engine::IsLive(pc)||!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn")||!net::JoinedControllers().empty())return;
        if(!loadout::PermadeathReady55(pc,true)){static ULONGLONG next=0;auto now=GetTickCount64();if(now>=next){next=now+5000;LOG("void56: released pawn, but validated permadeath loadout unavailable");}return;}
        g_state.voidWorld56=engine::World();g_state.voidState56=engine::GameState();g_state.voidController56=pc;g_state.voidPawn56=pawn;g_state.voidGround56=false;
        g_state.voidIndex57=mem::ReadOr<int32_t>(pawn+ue::obj::Index,-1);g_state.voidSerial57=ObjectSerial57(pawn);
        g_state.voidName57=mem::ReadOr<int32_t>(pawn+ue::obj::Name);g_state.voidNumber57=mem::ReadOr<int32_t>(pawn+ue::obj::NameNumber);
        // One initial sample, not a position timer. Later samples come from movement events.
        float first[3]{};auto movement=mem::ReadOr<uint32_t>(pawn+0x288);
        if(!ground&&engine::IsLive(movement)&&mem::ReadOr<uint8_t>(movement+0x120)==1&&engine::Location(pawn,first)&&std::isfinite(first[0])&&std::isfinite(first[1])&&!ot55::BelowWorld(first[2])&&std::isfinite(first[2])){
            memcpy(g_state.voidPosition56,first,sizeof(first));g_state.voidGround56=true;
        }
        LOG("void57: armed released solo hero; native death/restart only");
    }
    if(ground&&ArmedPawn57(pawn)&&g_state.voidSerial57==0){auto serial=ObjectSerial57(pawn);if(serial>0)g_state.voidSerial57=serial;}
    if(ground&&ArmedPawn57(pawn)&&std::isfinite(ground[0])&&std::isfinite(ground[1])&&std::isfinite(ground[2])&&!ot55::BelowWorld(ground[2])){
        memcpy(g_state.voidPosition56,ground,sizeof(g_state.voidPosition56));g_state.voidGround56=true;
    }
}
static bool QueueVoid56(uintptr_t pc,const char* cause){
    const auto world=engine::World();
    if(!ot56::SameZone(g_state.voidWorld56,g_state.voidState56,g_state.voidController56,world,engine::GameState(),pc)||pc!=engine::LocalPlayerController())return false;
    // Once committed, every subsequent restart in this world remains blocked.
    if(g_state.playerDied&&g_state.world==world)return true;
    if(!engine::IsLive(pc)||!engine::IsLive(g_state.voidState56))return false;
    const auto phase=mem::ReadOr<uint8_t>(g_state.voidState56+GameStateGameplayState);
    if(!ot56::CanQueue(game::g_on.endzone,IsZone(),game::Tutorial(),!net::IsClient()&&net::JoinedControllers().empty(),g_state.stage!=kIdle||g_state.endAt||g_state.leaveRequested,loadout::PermadeathReady55(pc,true),phase))return false;
    g_state.playerDied=true;g_state.voidDeath55=true;g_state.deathPawn=g_state.voidPawn56;g_state.world=world;g_state.deathAt=GetTickCount64();
    if(g_state.voidGround56){memcpy(g_state.deathPosition,g_state.voidPosition56,sizeof(g_state.deathPosition));g_state.haveDeathPosition=true;}
    else{auto spot=zone::SpawnSpot();g_state.haveDeathPosition=engine::IsLive(spot)&&engine::Location(spot,g_state.deathPosition);}
    g_active=true;
    LOG("void57: %s accepted; suppressing respawn and queueing one permadeath report",cause);
    // Do not call inventory or travel code inside the native restart stack.
    return true;
}
bool BlockRestart56(uintptr_t pc){return QueueVoid56(pc,"native restart/replaced pawn");}
static bool TryOriginalDeathAnimation(uintptr_t pawn);
// Forward the real death event's data to its original visual callback, not a synthetic montage.
void ObserveDeathEffects(uintptr_t pawn){
    if(CurrentDeathPawn(pawn)||VisualPawn57(pawn))g_state.deathEffects=true;
}
void ObserveDying(uintptr_t pawn){
    if(CurrentDeathPawn(pawn)||VisualPawn57(pawn))g_state.dyingHandled=true;
}
void AfterPlayerDeath(uintptr_t pawn,uintptr_t function,void* params){
    if(!g_state.playerDied||g_state.world!=engine::World()||g_state.deathPawn!=pawn||!VisualPawn57(pawn)||!params)return;
    if(!g_state.deathEffects){
        // The pawn is often already gone by the next world tick. Try the authored montage while it is still live.
        LOG("endzone54: attempting death animation before native death effects");
        TryOriginalDeathAnimation(pawn);
        if(!VisualPawn57(pawn))return;
        auto visual=engine::FindFunctionOn(At<uint32_t>(pawn,ue::obj::Class),"OnDeathPlayEffects");
        const int size=otsafety::Params(function);
        bool same=visual&&visual!=function&&size>0&&size==otsafety::Params(visual);
        for(const char* key:{"EffectContext","DamageCauser","InstigatedBy","HitInfo","Momentum","DamageTags","Damage"}){
            auto a=engine::FindPropertyOn(function,key),b=engine::FindPropertyOn(visual,key);
            if(!a||!b){same=false;break;}
            auto type=ue::ClassName(a);auto x=otsafety::FieldOf(function,key,type.c_str()),y=otsafety::FieldOf(visual,key,type.c_str());
            if(!x||!y||x.off!=y.off||x.size!=y.size||type!=ue::ClassName(b)){same=false;break;}
        }
        if(same){g_state.deathEffects=true;engine::ProcessEvent(pawn,visual,params);LOG("endzone: native death effects forwarded with real damage context");}
        else LOG("endzone: native death effects layout mismatch; not fabricating an animation");
    }
}
// Use only genuine player animation candidates. Older builds put player animation packages
// under both Animation and Characters; the old hardcoded MainPlayer prefix skipped these.
static bool DeathAssetName(std::string n){
    std::transform(n.begin(),n.end(),n.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    if(n.rfind("/game/",0)!=0)return false;
    if(n.find("/animation/")==std::string::npos&&n.find("/animations/")==std::string::npos&&n.find("/characters/")==std::string::npos&&n.find("/abilities/player/")==std::string::npos)return false;
    for(auto word:{"/enemies/","/npc/","/npcs/","/husk/","/weapons/","/menu/","/camera/","/effects/","/sound/","/sounds/","/animals/","/wildlife/","_menu","revive","dbno","downed","recovery","particle","ragdollterminate"})if(n.find(word)!=std::string::npos)return false;
    const auto slash=n.find_last_of('/');auto base=n.substr(slash==std::string::npos?0:slash+1);
    return n.find("/mainplayer/reacts/deaths/")!=std::string::npos||base.find("death")!=std::string::npos||base.find("dying")!=std::string::npos||base.find("_die")!=std::string::npos||base.rfind("die",0)==0;
}
static uintptr_t DeathMasterMesh(uintptr_t pawn){
    auto f=otsafety::FieldOf(At<uint32_t>(pawn,ue::obj::Class),"Mesh","ObjectProperty",4);
    auto mesh=f?At<uint32_t>(pawn,f.off):0;
    if(!engine::IsLive(mesh)||!engine::IsA(mesh,"SkeletalMeshComponent"))return 0;
    return mesh;
}
static uintptr_t DeathMeshAsset(uintptr_t mesh){
    auto f=otsafety::FieldOf(At<uint32_t>(mesh,ue::obj::Class),"SkeletalMesh","ObjectProperty",4);
    auto asset=f?At<uint32_t>(mesh,f.off):0;
    return engine::IsLive(asset)&&engine::IsA(asset,"SkeletalMesh")?asset:0;
}
static uintptr_t SkeletonOf(uintptr_t asset){
    if(!engine::IsLive(asset))return 0;
    auto f=otsafety::FieldOf(At<uint32_t>(asset,ue::obj::Class),"Skeleton","ObjectProperty",4);
    auto sk=f?At<uint32_t>(asset,f.off):0;
    return engine::IsLive(sk)&&engine::IsA(sk,"Skeleton")?sk:0;
}
static void StopDyingMovement(uintptr_t pawn){
    auto cls=At<uint32_t>(pawn,ue::obj::Class);
    auto f=otsafety::FieldOf(cls,"CharacterMovement","ObjectProperty",4);
    auto move=f?At<uint32_t>(pawn,f.off):0;
    if(!engine::IsLive(move)||!engine::IsA(move,"CharacterMovementComponent"))return;
    for(auto name:{"StopMovementImmediately","DisableMovement"}){
        auto fn=engine::FindFunctionOn(At<uint32_t>(move,ue::obj::Class),name);
        if(engine::IsLive(fn)&&mem::ReadOr<int32_t>(fn+0x28,-1)==0)engine::ProcessEvent(move,fn,nullptr);
    }
}
static void StopDeathMontages(uintptr_t pawn){
    auto fn=engine::FindFunctionOn(At<uint32_t>(pawn,ue::obj::Class),"StopAnimMontage");
    auto montage=otsafety::FieldOf(fn,"AnimMontage","ObjectProperty",4);
    if(otsafety::Params(fn)==4&&montage){uint32_t none=0;engine::ProcessEvent(pawn,fn,&none);}
}
static bool TryOriginalDeathAnimation(uintptr_t pawn){
    if(!VisualPawn57(pawn))return false;
    auto cls=At<uint32_t>(pawn,ue::obj::Class);auto mesh=DeathMasterMesh(pawn);
    if(!mesh){LOG("endzone: death master mesh unavailable");return false;}
    auto meshClass=At<uint32_t>(mesh,ue::obj::Class);auto skinned=DeathMeshAsset(mesh);
    auto skeleton=SkeletonOf(skinned);
    if(!skeleton){auto master=mem::ReadOr<uint32_t>(pawn+0x284);if(engine::IsLive(master)&&engine::IsA(master,"SkeletalMeshComponent")){auto anim=mem::ReadOr<uint32_t>(master+0x5a8);if(engine::IsLive(anim)&&engine::IsA(anim,"AnimInstance"))skeleton=mem::ReadOr<uint32_t>(anim+0x20);}}
    if(!engine::IsLive(skeleton)||!engine::IsA(skeleton,"Skeleton")){LOG("endzone: death skeleton unavailable");return false;}
    std::vector<std::string> paths{
        "/Game/Animation/Game/MainPlayer/Montages/General/DeathMontage.DeathMontage",
        "/Game/Animation/Game/MainPlayer/Reacts/Deaths/FromStanding_InFront.FromStanding_InFront"
    };
    HMODULE self=nullptr;wchar_t file[MAX_PATH]{};
    if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&TryOriginalDeathAnimation),&self)&&GetModuleFileNameW(self,file,MAX_PATH)){
        std::wstring dir=file;dir=dir.substr(0,dir.find_last_of(L'\\')+1)+L"death-assets.txt";
        if(FILE* f=_wfopen(dir.c_str(),L"r")){char line[512]{};while(paths.size()<256&&fgets(line,sizeof(line),f)){std::string path=line;while(!path.empty()&&(path.back()=='\r'||path.back()=='\n'))path.pop_back();if(DeathAssetName(path)&&path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-")==std::string::npos)paths.push_back(path);}fclose(f);}
    }
    LOG("endzone: looking for original death animation; master=%s skeleton=%s indexed=%zu",engine::Name(skinned).c_str(),engine::Name(skeleton).c_str(),paths.size());
    auto montageFn=engine::FindFunctionOn(cls,"PlayAnimMontage");int mn=otsafety::Params(montageFn);
    auto montageArg=otsafety::FieldOf(montageFn,"AnimMontage","ObjectProperty",4),rate=otsafety::FieldOf(montageFn,"InPlayRate","FloatProperty",4),duration=otsafety::FieldOf(montageFn,"ReturnValue","FloatProperty",4);
    auto seqFn=engine::FindFunctionOn(meshClass,"PlayAnimation");int sn=otsafety::Params(seqFn);auto seqArg=otsafety::FieldOf(seqFn,"NewAnimToPlay","ObjectProperty",4);
    auto looping=reflected::Boolean(seqFn,"bLooping",sn);
    auto modeFn=engine::FindFunctionOn(meshClass,"SetAnimationMode");auto modeArg=otsafety::FieldOf(modeFn,"InAnimationMode","ByteProperty",1);if(!modeArg)modeArg=otsafety::FieldOf(modeFn,"AnimationMode","ByteProperty",1);
    if(!mn||!montageArg||!rate||!duration)LOG("endzone: native montage playback layout unavailable");
    if(!sn||!seqArg||!looping)LOG("endzone: native sequence playback layout unavailable");
    uintptr_t sequence=0;int resolved=0,compatible=0;
    auto attempt=[&](uintptr_t a){if(!engine::IsLive(a)||!DeathAssetName(ue::PathName(a))||!VisualPawn57(pawn))return false;
        if(!engine::IsA(a,"AnimMontage")&&!engine::IsA(a,"AnimSequence"))return false;++resolved;
        if(engine::IsA(a,"AnimMontage")){
            auto d=montage53::Play(pawn,a);if(d>0.f){g_state.deathVisualUntil=GetTickCount64()+static_cast<ULONGLONG>((std::min)(12.f,d)*1000.f);LOG("endzone53: original native death montage %s (%.2fs)",ue::PathName(a).c_str(),d);return true;}
        }
        if(SkeletonOf(a)!=skeleton)return false;++compatible;
        if(engine::IsA(a,"AnimMontage")&&mn&&montageArg&&rate&&duration){
            StopDeathMontages(pawn);if(!VisualPawn57(pawn))return false;
            alignas(8) unsigned char args[512]{};otsafety::Put(args,montageArg,static_cast<uint32_t>(a));otsafety::Put(args,rate,1.f);engine::ProcessEvent(pawn,montageFn,args);
            float d=0;std::memcpy(&d,args+duration.off,4);if(std::isfinite(d)&&d>0){g_state.deathVisualUntil=GetTickCount64()+static_cast<ULONGLONG>((std::min)(12.f,d)*1000.f);LOG("endzone: playing original death montage %s (%.2fs)",ue::PathName(a).c_str(),d);return true;}
        }
        if(!sequence&&engine::IsA(a,"AnimSequence"))sequence=a;return false;
    };
    for(const auto& path:paths){if(!VisualPawn57(pawn))return false;std::wstring w(path.begin(),path.end());auto a=engine::Load(w);if(attempt(a))return true;}
    if(!sequence){for(auto a:engine::FindAllA("AnimMontage"))if(attempt(a))return true;
        for(auto a:engine::FindAllA("AnimSequence"))attempt(a);}
    if(engine::IsLive(sequence)&&engine::IsLive(mesh)&&VisualPawn57(pawn)&&sn&&seqArg&&looping){
        StopDeathMontages(pawn);if(!VisualPawn57(pawn))return false;
        // Force SingleNode mode (EAnimationMode::AnimationSingleNode=1) so the old locomotion
        // animation blueprint cannot keep replaying its last pose over the death sequence.
        if(otsafety::Params(modeFn)&&modeArg){alignas(8) unsigned char mode[512]{};otsafety::Put(mode,modeArg,uint8_t(1));engine::ProcessEvent(mesh,modeFn,mode);}
        if(!engine::IsLive(mesh)||!VisualPawn57(pawn))return false;
        alignas(8) unsigned char args[512]{};otsafety::Put(args,seqArg,static_cast<uint32_t>(sequence));reflected::Set(looping,reinterpret_cast<uintptr_t>(args),false);engine::ProcessEvent(mesh,seqFn,args);
        auto length=otsafety::FieldOf(At<uint32_t>(sequence,ue::obj::Class),"SequenceLength","FloatProperty",4);float d=length?At<float>(sequence,length.off):3.f;
        if(std::isfinite(d)&&d>0)g_state.deathVisualUntil=GetTickCount64()+static_cast<ULONGLONG>((std::min)(12.f,d)*1000.f);
        LOG("endzone: playing original non-looping death sequence %s",ue::PathName(sequence).c_str());return true;
    }
    LOG("endzone: no playable skeleton-compatible death animation (%zu indexed, %d resolved, %d compatible)",paths.size(),resolved,compatible);return false;
}
// If no authored animation is usable, a real physics collapse is preferable to an infinite
// running/swinging loop. This is a custom fallback, not an original authored death montage.
static bool TryDeathPhysics(uintptr_t pawn){
    if(!VisualPawn57(pawn))return false;
    auto mesh=DeathMasterMesh(pawn);if(!mesh)return false;
    auto meshClass=At<uint32_t>(mesh,ue::obj::Class);auto asset=DeathMeshAsset(mesh);
    auto overrideField=otsafety::FieldOf(meshClass,"PhysicsAssetOverride","ObjectProperty",4);
    auto physics=overrideField?At<uint32_t>(mesh,overrideField.off):0;
    if(!engine::IsA(physics,"PhysicsAsset")&&asset){auto f=otsafety::FieldOf(At<uint32_t>(asset,ue::obj::Class),"PhysicsAsset","ObjectProperty",4);physics=f?At<uint32_t>(asset,f.off):0;}
    if(!engine::IsLive(physics)||!engine::IsA(physics,"PhysicsAsset")){LOG("endzone: death ragdoll unavailable: no original physics asset");return false;}
    auto coll=engine::FindFunctionOn(meshClass,"SetCollisionEnabled"),sim=engine::FindFunctionOn(meshClass,"SetAllBodiesSimulatePhysics"),blend=engine::FindFunctionOn(meshClass,"SetAllBodiesPhysicsBlendWeight");
    auto collArg=otsafety::FieldOf(coll,"NewType","ByteProperty",1);if(!collArg)collArg=otsafety::FieldOf(coll,"CollisionEnabled","ByteProperty",1);
    int cn=otsafety::Params(coll),sn=otsafety::Params(sim),bn=otsafety::Params(blend);auto simArg=reflected::Boolean(sim,"bNewSimulate",sn);if(!simArg)simArg=reflected::Boolean(sim,"bSimulate",sn);
    auto blendArg=otsafety::FieldOf(blend,"PhysicsBlendWeight","FloatProperty",4);
    if(!cn||!collArg||!sn||!simArg||!bn||!blendArg){LOG("endzone: death ragdoll native layout unavailable");return false;}
    StopDeathMontages(pawn);if(!VisualPawn57(pawn))return false;
    alignas(8) unsigned char args[512]{};otsafety::Put(args,collArg,uint8_t(3));engine::ProcessEvent(mesh,coll,args);
    if(!engine::IsLive(mesh)||!VisualPawn57(pawn))return false;
    // Set all bodies to simulated physics, not only the root (the modular body follows its master pose).
    std::memset(args,0,sizeof(args));reflected::Set(simArg,reinterpret_cast<uintptr_t>(args),true);engine::ProcessEvent(mesh,sim,args);
    if(!engine::IsLive(mesh)||!VisualPawn57(pawn))return false;
    std::memset(args,0,sizeof(args));otsafety::Put(args,blendArg,1.f);engine::ProcessEvent(mesh,blend,args);
    g_state.deathVisualUntil=GetTickCount64()+3500;LOG("endzone: original physics asset death-collapse fallback requested");return true;
}
static void BeginDyingVisuals(uintptr_t pawn){
    if(!VisualPawn57(pawn))return;
    auto cls=At<uint32_t>(pawn,ue::obj::Class);
    auto flag=reflected::Boolean(cls,"bIsDying",mem::ReadOr<int32_t>(cls+0x28));
    auto handler=engine::FindFunctionOn(cls,"HandleIsDying");
    if(!g_state.beginDeathVisual){
        g_state.beginDeathVisual=true;
        // Force the actual replicated dying state once, even if a prior callback occurred before the flag was set.
        if(flag&&reflected::Set(flag,pawn,true)){
            if(engine::IsLive(handler)&&mem::ReadOr<int32_t>(handler+0x28,-1)==0){
                g_state.dyingHandled=true;engine::ProcessEvent(pawn,handler,nullptr);
                LOG("endzone: native HandleIsDying called with bIsDying=true");
            }
            // Some Blueprint animation state machines respond to the native replication notification.
            if(engine::IsLive(pawn)){
                auto notify=engine::FindFunctionOn(cls,"OnRep_IsDying");
                if(engine::IsLive(notify)&&notify!=handler&&mem::ReadOr<int32_t>(notify+0x28,-1)==0)engine::ProcessEvent(pawn,notify,nullptr);
            }
        }else LOG("endzone: could not resolve original dying-state flag");
        if(VisualPawn57(pawn)){
            StopDyingMovement(pawn);
            StopDeathMontages(pawn);
            if(!TryOriginalDeathAnimation(pawn)&&VisualPawn57(pawn))TryDeathPhysics(pawn);
        }
    }

}
// Fail the primary mission when a solo player dies; native event survives pawn destruction, polling is a fallback.
void CheckSoloDeath() {
    const auto now = GetTickCount64();
    if (!g_state.playerDied && now < g_state.nextDeathPoll) return;
    g_state.nextDeathPoll = now + 50;
    if (!game::g_on.endzone || g_state.stage != kIdle || g_state.endAt ||
        !IsZone() || game::Tutorial() || (game::Outpost()&&!g_state.voidDeath55) || net::IsClient()) return;
    const uintptr_t gs = engine::GameState();
    if (!engine::IsLive(gs)||(!engine::IsA(gs,"FortGameStateZone")&&!g_state.voidDeath55)) return;
    const auto phase = At<uint8_t>(gs, GameStateGameplayState);
    if ((phase == 2 || phase == 4)&&!g_state.voidDeath55) return;
    const uintptr_t pc = engine::LocalPlayerController();
    if (!engine::IsLive(pc)) return;
    const uintptr_t pawn = engine::PawnOf(pc);
    if (!net::JoinedControllers().empty()) return;
    if (!g_state.playerDied) {
        if (!game::DeathReady(pawn)||!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn")) return;
        const uintptr_t health=At<uint32_t>(pawn,0x754);
        if(!engine::IsLive(health)||!engine::IsA(health,"FortHealthSet"))return;
        float hp=At<float>(health,0x20),maxhp=At<float>(health,0x24);
        bool wasArmed=CurrentDeathPawn(pawn);
        g_state.deathGate.Observe(engine::World(),gs,pc,pawn,At<int32_t>(pawn,ue::obj::Index),At<int32_t>(pawn,ue::obj::Name),At<int32_t>(pawn,ue::obj::NameNumber),true,hp,maxhp);
        if(!wasArmed&&CurrentDeathPawn(pawn))LOG("endzone: death armed on initialized live mission pawn");
        if(!CurrentDeathPawn(pawn)||!ot22::Dead(hp,maxhp)){g_state.zeroSince=0;return;}
        if(!g_state.zeroSince){g_state.zeroSince=now;return;}
        if(now-g_state.zeroSince<350)return;
        OnPlayerDeath(pawn);
    }
    if(!g_state.playerDied||g_state.world!=engine::World())return;
    if(g_state.voidDeath55){if(g_state.voidState56!=gs||g_state.voidController56!=pc)return;}
    else if(g_state.deathGate.state!=gs||g_state.deathGate.controller!=pc)return;
    // Do not fail the mission immediately: SetMissionStatus itself can stop gameplay and hide the pawn.
    if(!g_state.deathReported){g_state.deathReported=true;loadout::OnHeroDeath(pc,g_state.haveDeathPosition?g_state.deathPosition:nullptr,g_state.voidDeath55);}
    // Give both normal and native void deaths the same existing death animation.
    // If native KillZ already destroyed the pawn, never animate a replacement or
    // resurrect it; proceed after the normal presentation delay instead.
    if(g_state.voidDeath55&&!g_state.beginDeathVisual){
        if(VisualPawn57(g_state.deathPawn)){
            LOG("void57: playing existing death presentation on the original pawn");
            // Stop the dying pawn below the world; never move or respawn a living hero.
            // Loot still uses the saved ground position from the original death transaction.
            BeginDyingVisuals(g_state.deathPawn);
        }else{
            g_state.beginDeathVisual=true;LOG("void57: native KillZ already removed original pawn; animation unavailable");
        }
    }else if(!g_state.voidDeath55)BeginDyingVisuals(g_state.deathPawn);
    if(!ot22::DeathDelayElapsed(now,g_state.deathAt)||now<g_state.deathVisualUntil)return;
    // An outpost is a persistent homebase, not an ordinary one-shot mission.
    // End the visit without marking its setup objectives failed or changing defenses.
    if(g_state.voidDeath55&&game::Outpost()){Finish(false);return;}
    const uintptr_t manager = At<uint32_t>(gs, GameStateMissionManager);
    if (!engine::IsLive(manager)){if(g_state.voidDeath55)Finish(false);return;}
    const auto data = At<uint32_t>(manager, MissionManagerMissions);
    const auto count = At<int32_t>(manager, MissionManagerMissions + 4);
    for (int i = 0; data && i < count && i < 16; ++i) {
        const uintptr_t mission = At<uint32_t>(data, i * 4);
        if (!engine::IsLive(mission) || At<uint8_t>(mission, MissionStatus) != 1) continue;
        const auto info = At<uint32_t>(mission, MissionInfo);
        if (!engine::IsLive(info) || At<uint8_t>(info, MissionInfoSecondary)) continue;
        const auto setStatus = reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t, uintptr_t)>(
            At<uint32_t>(At<uint32_t>(mission, 0), 0x314));
        if (!setStatus){if(g_state.voidDeath55)Finish(false);return;}
        // Schedule the real results flow before changing status, so the callback cannot schedule it twice.
        g_state.won = false;
        std::memcpy(g_state.guid, reinterpret_cast<const void*>(mission + MissionGuid), 16);
        g_state.world = engine::World();
        // Allow the native visual sequence time to run before showing the overlay.
        g_state.endAt = now + kHudFallbackMs;
        g_active = true;
        setStatus(mission, 3, 0);
        LOG("endzone: solo player died; primary mission failed");
        return;
    }
    if(g_state.voidDeath55)Finish(false); // no active primary; still return as defeat
}

bool ReturnLoading(){return g_returnedAt&&!g_returnGate41.released&&engine::World()!=g_returnedFrom;}
void ObserveReturnLoading(bool worldTick){
    if(!ReturnLoading())return;
    const auto world=engine::World();
    if(world!=g_returnCandidate41){g_returnCandidate41=world;g_returnGate41.Reset();LOG("return41: loading barrier entered for world %08X",static_cast<unsigned>(world));}
    static ULONGLONG next=0;const auto now=GetTickCount64();if(now<next)return;next=now+100;
    const auto mode=engine::GameMode(),state=engine::GameState(),pc=engine::LocalPlayerController();
    const auto level=mem::ReadOr<uint32_t>(pc+ue::obj::Outer);
    const bool currentController=level&&mem::ReadOr<uint32_t>(level+ue::obj::Outer)==world;
    const bool ready=currentController&&engine::IsLive(world)&&engine::IsLive(mode)&&engine::IsLive(state)&&engine::IsLive(pc)&&
        engine::IsA(mode,"FortGameModeFrontEnd")&&engine::IsA(state,"FortGameStateFrontEnd")&&
        engine::IsA(pc,"FortPlayerControllerFrontEnd");
    // Require sustained valid native frontend objects: 2.5 seconds with a tick, 5 seconds without.
    if(g_returnGate41.Observe(now,ready,worldTick))LOG("return41: stable frontend; restoration callbacks resumed");
}
bool DeathPresentation(){return g_state.playerDied&&g_state.world!=0&&g_state.world==engine::World()&&!g_state.endAt&&g_state.stage==kIdle;}
bool Transitioning(){return g_state.world!=0&&g_state.world==engine::World()&&(g_state.endAt||g_state.leaveRequested||g_state.stage!=kIdle);}
void OnWorldTick() {
    static bool busy=false;
    if(busy) return;
    struct Guard { bool& b; Guard(bool& v):b(v){b=true;} ~Guard(){b=false;} } guard(busy);
    if(g_state.world&&g_state.world!=engine::World()){Reset();return;}
    if(g_state.deathGate.armed&&g_state.deathGate.world!=engine::World()){Reset();return;}
    if(!Transitioning())CheckSoloDeath();
    if (!g_active) return;
    ULONGLONG now = GetTickCount64();
    // The old mission pawn is still valid for several ticks after requesting return.
    // Do not cancel the loading barrier just because that old pawn is DeathReady.
    if(g_returnedAt&&engine::World()!=g_returnedFrom&&g_state.stage==kIdle&&IsZone()&&game::DeathReady(engine::PawnOf(engine::LocalPlayerController())))g_returnedAt=0;
    if (g_returnedAt && g_state.stage == kIdle && engine::IsA(engine::GameMode(),"FortGameModeFrontEnd")) CheckFrontend(now);
    switch (g_state.stage) {
    case kIdle:
        if (g_state.leaveRequested && now >= g_state.leaveNotBefore && IsZone() && !g_state.endAt && g_state.world == engine::World()) {
            Leave(now);
            break;
        }
        if (g_state.endAt && now >= g_state.endAt) ShowResults(now);
        break;
    case kResults:
        if (game::g_on.results && !g_state.hudShown && !g_state.hudFallbackDone && now - g_state.resultsAt > kHudFallbackMs) {
            g_state.hudFallbackDone = true;
            if(engine::World()==g_state.world&&engine::IsLive(engine::LocalPlayerController()))HudFallback();
        }
        if (!g_state.leaveRequested && ClickedOnResults(now)) {
            g_state.leaveRequested = true;
            LOG("endzone: clicked on the results; returning now");
        }
        if (g_state.leaveRequested) {
            Leave(now);
        } else if (now >= g_state.nextSecond) {
            g_state.nextSecond = now + 1000;
            int32_t left = --g_state.secondsLeft;
            uintptr_t gameState = engine::GameState();
            if (engine::IsA(gameState, "FortGameStateZone")) {
                At<int32_t>(gameState, GameStateVoteTimeLeft) = left;
                At<int32_t>(gameState, GameStateLeaveTimeLeft) = left;
            }
            if (left <= 0) Leave(now);
        }
        break;
    case kLeaving:
        if (g_state.watchdogDone && !g_state.travelFallbackDone && now-g_state.leaveAt>2*kWatchdogMs && engine::World()==g_state.world) {
            g_state.travelFallbackDone=true;
            LOG("endzone: return still pending after watchdog; no overlapping SwitchLevel request");
        }
        if (!g_state.watchdogDone && now - g_state.leaveAt > kWatchdogMs && engine::World() == g_state.world) {
            g_state.watchdogDone = true;
            Watchdog();
        }
        break;
    }
    if (g_state.stage == kIdle && !g_state.leaveRequested && !g_state.endAt && !g_returnedAt) g_active = false;
}

void FinishObservedOutpost(uintptr_t mission,int level) {
    if(!game::g_on.endzone || !IsZone() || !game::Outpost() || g_state.stage!=kIdle || g_state.endAt ||
       !engine::IsA(mission,"Mission_OutpostSetup_C") || level<1 || level>6 ||
       level!=loadout::ExpectedDefenseLevel(engine::LocalPlayerController()) || objectives::ObservedDefenseLevel()<level ||
       At<uint8_t>(mission,MissionStatus)==3) return;
    g_state.won=true;g_state.confirmedDefense=level;
    memcpy(g_state.guid,reinterpret_cast<const void*>(mission+MissionGuid),16);
    g_state.world=engine::World();g_state.endAt=GetTickCount64()+kResultsDelayMs;g_active=true;
    LOG("endzone: native shield defended flag confirmed level %d; queued results",level);
}
void Finish(bool won) {
    if (!IsZone()) {
        LOG("endzone: not in a zone");
        return;
    }
    g_state.won = won;
    g_state.world = engine::World();
    g_state.endAt = GetTickCount64();
    g_state.stage = kIdle;
    g_active = true;
}

void RequestLeave() {
    if (g_state.stage==kLeaving || !IsZone() || g_state.leaveRequested) return;
    g_state.leaveNotBefore=GetTickCount64()+200; // allow the UI confirmation and RPC to unwind
    g_state.world=engine::World();
    g_state.leaveRequested=true;
    g_active=true;
    // Capture before the original UI/RPC can unload the world. The final leave also saves;
    // both reports are absolute snapshots and the backend serializes them.
    // Snapshot once in Leave, after the confirmation event has unwound.
    LOG("endzone: leave requested; deferred until tick");
}

}  // namespace endzone
