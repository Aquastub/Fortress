#include "update22_policy.h"
#include "update21_policy.h"
// OT65 restoration update 2
#include "engine.h"
#include "polish40_policy.h"
#include "hook.h"
#include "log.h"
#include "mission.h"
#include "memory.h"
#include "reflected_bool.h"
#include "director_safety.h"
#include "alarm_horde.h"
#include "alarm32_policy.h"
#include "ambient_policy.h"
#include "night_policy.h"
#include "survival34_policy.h"
#include "taker35_policy.h"
#include "ue.h"
#include <unordered_map>
#include <cctype>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <array>
#include <cstdlib>
#include <string>
#include <vector>

namespace director {
static void RememberEnemy41(uintptr_t pawn);
static int WorldAvailable41(bool roaming);
static ULONGLONG g_nextRecovery41=0;
static void InstallElementSpawn35();
static void PrepareElement35();
static uintptr_t MarkGoal35(int group);
static bool ActiveMark35(int group);

using engine::At;

// The AI director and goal manager are real code in this client; only their creation and their getters are
// compiled out. The getters were folded into 'xor eax,eax; ret' (00EECAF0, shared by thousands of callers, never
// patched), so each gameplay call site is pointed at a thunk returning what is spawned here (null until then,
// exactly like the stub). Debug and cheat call sites are left alone.
static volatile uintptr_t g_director = 0, g_goalManager = 0;
static volatile uintptr_t g_directorWorld41=0, g_worldSlot41=0;

__declspec(naked) static void ThunkDirector() {
    __asm {
        mov eax, dword ptr [g_worldSlot41]
        test eax,eax
        jz noDirector
        mov eax,dword ptr [eax]
        cmp eax,dword ptr [g_directorWorld41]
        jne noDirector
        mov eax, dword ptr [g_director]
        ret
    noDirector:
        xor eax,eax
        ret
    }
}

__declspec(naked) static void ThunkGoalManager() {
    __asm {
        mov eax, dword ptr [g_worldSlot41]
        test eax,eax
        jz noGoalManager
        mov eax,dword ptr [eax]
        cmp eax,dword ptr [g_directorWorld41]
        jne noGoalManager
        mov eax, dword ptr [g_goalManager]
        ret
    noGoalManager:
        xor eax,eax
        ret
    }
}

namespace {
constexpr uint32_t kNullGetter = 0x00EECAF0;
// Mission encounters (start, from a generated profile, sequences, stop), AI pawn removal, rift register/unregister,
// trap and building notifications, FortGameMode, a goal-manager helper, the patrol-ward EQS test, and the player's
// AI data manager.
const uint32_t kDirectorSites[] = {
    0x00786400, 0x007865E5, 0x0077450D, 0x00787679, 0x0078772E, 0x00807406, 0x00819E3F, 0x006768A6,
    0x006577E3, 0x00658BA7, 0x00636A4E, 0x006F2355, 0x005C93FB, 0x005D484C, 0x00871D20,
};
const uint32_t kGoalManagerSites[] = {
    0x0059D688, 0x0059E246, 0x0059E288, 0x005A40F7, 0x005A6BDA, 0x0059EACC, 0x005B264C, 0x005AA70F, 0x005CD2D8,
    0x0058CD06, 0x005FDF13, 0x007728A5, 0x00772955, 0x0077448A, 0x00775AD8, 0x00784F34, 0x00784FA5, 0x00785015,
    0x0086BFDC,
};
// FortKismetLibrary.GetAIDirector (BP_Atlas registers itself as a patrol ward through it) shares its exec thunk
// with GetAIGoalManager, so only its UFunction's native pointer (+0x74) is wrapped.
constexpr uint32_t kGetterExec = 0x00A2B6B0;
constexpr int FunctionNative = 0x74;

constexpr uint32_t kGEngine = 0x03267DD8;
constexpr int EngineGameSingleton = 0x148, GlobalsEnableNewEncounters = 0x17E;  // UFortGlobals
constexpr int DirectorFlags = 0x7A0;           // bit 2 bRegisteredForDayPhaseChange
constexpr int DirectorEncounterTimer = 0x92C;  // FTimerHandle of the encounter update, -1 until WorldReady
// Patrols ("PATrolls"): husk groups roaming the map besides the objective's waves (EDO_Set_Patrol, EQS_EncounterPatrol*).
// The director's blueprint starts them in OnStartSpawningPATrolls when its bSpawnPATrolls (+0x8EC) is switched on; what
// switched it on is server code that is compiled out. FortCheatManager.ToggleSpawnPATrolls's toggle is used instead.
constexpr uint32_t kTogglePatrols = 0x005B1E70;  // UFortAIDirector: bool (), thiscall: flips the flag, fires the event
constexpr int DirectorSpawnPatrols = 0x8EC;
// Chest guardians: SpawnGuardians gathers every BuildingContainer whose byte at +0x974 is set (the tiered chests) and
// hands them to OnReadyToSpawnGuardians, where the director's blueprint places husks by each one (SpawnAIFromClass, in
// the same call). The director's WorldReady only calls it when the game is started with -guardians, so this build had
// no husks on the map until the Atlas started; it is called here instead, once per director.
constexpr uint32_t kSpawnGuardians = 0x005AF180;  // UFortAIDirector, thiscall, no arguments
// The zone's only navigation bounds are UnitNavMeshBounds, a 1-uu NavMeshBoundsVolume at the origin in the always-loaded
// sublevel /Game/Maps/NavMeshBounds. The server code that sized it is absent, so the husk navmesh stays empty and every
// rift query fails ("Encounter fallback EQS Query failed! Aborting the encounter!"). After scaling the volume over the
// zone, UNavigationSystem::RebuildAll re-gathers the bounds, recreates each navmesh generator for the new box and marks
// every tile dirty in the call; the tiles then build in the background (Build() would do it synchronously, freezing the
// game for ~1500 tiles).
constexpr int WorldNavigationSystem = 0x90;
constexpr int NavMainNavData = 0x1C, NavBuildLock = 0x2A4;  // lock bit 2: the initial lock, released only in the editor
constexpr int NavDataSet = 0x44;                // TArray<ANavigationData*>
constexpr int NavPendingBoundsUpdates = 0x9C;   // PendingNavBoundsUpdates.Num
constexpr int NavDirtyAreas = 0x284;            // DirtyAreas.Num
constexpr int NavDataGenerator = 0x2A8;         // ARecastNavMesh's FRecastNavMeshGenerator
constexpr int GeneratorPendingTiles = 0xD0, GeneratorRunningTiles = 0xDC;  // Num of each tile array
constexpr uint32_t kRebuildAll = 0x0153A8C0;    // UNavigationSystem::RebuildAll, thiscall, no args
constexpr float kZoneNavScale[3] = { 28672.0f, 28672.0f, 8192.0f };  // the 1-uu box at the origin: +-14336 covers 2x2 tiles

uintptr_t NavigationSystem() {
    uintptr_t world = engine::World();
    uintptr_t nav = world ? At<uint32_t>(world, WorldNavigationSystem) : 0;
    return engine::IsA(nav, "NavigationSystem") ? nav : 0;
}

// AFortAIController::Possess is compiled out: its vtable entry (FortAIController vtable 026799EC, slot 0x308) points at a
// shared 'ret 4', so the director's husks and their controllers never join and the husks stand still. The entry is
// pointed at the engine's AAIController::Possess, then the pawn's own behavior tree is started, as the override did.
constexpr uint32_t kAIPossessEntry = 0x02679CF4, kPossessStub = 0x019E8750;
constexpr uint32_t kAIControllerPossess = 0x013A2EF0;  // AAIController::Possess(APawn*), thiscall, ret 4
constexpr int AIPawnBehaviorTree = 0x8E4;              // AFortAIPawn

// Husk goals. The goal manager gives each AI a goal as its Tick (005D9490) walks the AIs in its list (a map at +0x268),
// but whatever put a controller in that list is compiled out, so no husk ever gets one and BT_HuskBase only sleeps
// ("Has NO Goal Actor?"). The possessed husks are followed here instead and given a goal through
// FortAIController.SetGoalActor with its location always known ("Goal is Always Perceived": no hunting): the player
// when close, else the mission's Atlas. The tree then walks them there (BT_MoveToWithUndermining, breaking through
// what is in the way) and picks their melee attacks. MyFortPawn is set by the controller's own SetPawn override.
constexpr int ControllerGoalActor = 0x2F8, ControllerMyFortPawn = 0x358;    // AFortAIController
constexpr int ControllerPerception = 0x2B0, ControllerBlackboard = 0x2B8;  // AAIController
constexpr int ControllerGoalActorKey = 0x34D;                               // blackboard key ids cached at +0x34C..+0x357
constexpr int PawnIsDying = 0x5B8, PawnAbilitySystem = 0x770;              // AFortPawn
constexpr int AbilitySystemAbilityCount = 0x1A0 + 0x80 + 4;                // ActivatableAbilities.Items.Num
constexpr int ObjectName = 0x10, ObjectNameNumber = 0x14;
constexpr float kChaseRange = 4000.0f, kGiveUpRange = 6500.0f;  // a husk this close goes for the player, until this far
constexpr float kRoamerNotice = 3500.0f, kRoamerGiveUp = 6500.0f;  // the same for the groups out on the map
constexpr float kRoamerFar = 14000.0f;  // pursuit radius only, never a lifetime limit
// The Atlas pulls the husks within this distance (the encounter's rifts are near it); a patrol farther off waits where
// it is and goes for the player within kGiveUpRange.
constexpr float kAtlasPullRange = 15000.0f;
constexpr ULONGLONG kGoalUpdateMs = 500, kGoalSummaryMs = 15000;

struct Husk {
    uintptr_t controller;
    int32_t name, number;  // a later object at a recycled address has another name
    bool guard;            // a chest's guardian: it stays by the chest unless the player comes close
    bool roamer;           // one of the groups out on the map: waits where it is until a player comes close
    bool alarm;
    int group=0;
    bool regular=false,taker=false;
    ULONGLONG retryGoalAt=0;
    uintptr_t trackedPawn=0;
    otalarm32::Watch alarmWatch{};
    bool takerWake=false;
    bool smasher=false;
    bool speedTuned=false;
};
std::vector<Husk> g_husks;
// Population accounting follows the spawned pawn, not the controller. A temporarily unpossessed
// living roamer must still occupy its slot, and re-possession must recover its alarm assignment.
struct SpawnedRoamer34 {uintptr_t pawn;int32_t name,number;bool alarm;int group;};
std::vector<SpawnedRoamer34> g_spawnedRoamers34;
bool SameRoamer34(const SpawnedRoamer34& r,uintptr_t pawn){
    return r.pawn==pawn&&engine::IsLive(pawn)&&At<int32_t>(pawn,ObjectName)==r.name&&At<int32_t>(pawn,ObjectNameNumber)==r.number;
}
void RememberRoamer34(uintptr_t pawn,bool alarm,int group){
    if(engine::IsLive(pawn))g_spawnedRoamers34.push_back({pawn,At<int32_t>(pawn,ObjectName),At<int32_t>(pawn,ObjectNameNumber),alarm,group});
}
struct AlarmDrive33 {uintptr_t pawn=0,controller=0,goal=0,movement=0,fn=0;int32_t name=0,number=0;int modeOffset=0;ULONGLONG until=0,nextSight=0;};
static std::vector<AlarmDrive33> g_alarmDrives33;
static size_t g_driveCursor33=0;
ULONGLONG g_nextGoals = 0, g_nextSummary = 0;
size_t g_goalCursor=0;
bool g_goalSweep=false;
int g_goalOnPlayer=0,g_goalOnAtlas=0,g_goalIdle=0;
int g_goalsLogged = 0;
bool g_spawningGuardians = false, g_guardiansSpawned = false, g_spawningRoamers = false, g_spawningAlarm = false;
// A group is prepared and spawned in separate rate-limited game-thread slices.
struct PendingRoamer {
    uintptr_t cls;
    float at[3];
    float yaw;
    bool alarm=false;
    int group=0;
    bool prepared=false, projected=false;
    unsigned terrainStage=0;
    float radius=0.f;
};
std::vector<PendingRoamer> g_pendingRoamers;
int g_guards = 0;
ULONGLONG g_roamersFrom = 0, g_nextRoamers = 0;  // the groups out on the map (UpdateRoamers)
int g_roamerGroupsSpawned = 0;
int g_spawningGroup=0;
// Ambient cells may host multiple groups; density is computed from live pawns.
ULONGLONG g_nextAlarmGroup=0;
bool g_preferAlarm=false;
struct Mark35 {ot35::Identity victim,source; int id=0; int32_t handle=-1; bool attempted=false,notified=false; ULONGLONG noticeUntil=0;};
static std::vector<Mark35> g_marks35;
static std::vector<std::pair<uintptr_t,ot35::Identity>> g_players35;
static int g_markId35=0;
static bool g_applyingMark35=false;
static uintptr_t g_markClass35=0;
static ULONGLONG g_nextMark35=0,g_nextMarkGroup35=0;
static int g_markAlive35=0;
static DWORD g_directorThread35=0;
static uintptr_t g_elementWorld35=0;
static ot35::Element g_element35=ot35::Element::Normal;
static std::unordered_map<uintptr_t,uintptr_t> g_elementClasses35;

// State is reset on world travel. Poll actual audio playback, not merely a car taking damage.
std::vector<std::array<float,3>> g_alarmLocations;
std::vector<std::string> g_alarmCandidatesLogged;
ULONGLONG g_nextAlarmPoll=0, g_nextAlarmScan=0, g_nextPopulation=0, g_nextBoundsSearch=0, g_nextActorSpawn=0;
uintptr_t g_navBounds=0;
bool g_night=false, g_phaseKnown=false;
float g_clockHour=-1.f;
otsurvival34::FirstHusks g_firstHusks34;
uintptr_t g_firstHusksWorld34=0;
uintptr_t g_hudClockWorld34=0;
ULONGLONG g_hudClockNext34=0;
float g_hudHour34=-1.f;int g_hudPhase34=-1;
ULONGLONG g_nextPhase=0, g_nextNightNotice=0, g_nextHandlerSearch=0;
uintptr_t g_cachedHandler=0,g_handlerWorld=0;
int g_observedPhase=-1, g_livePhase=-1, g_nightHits=0;
bool g_phaseFailureLogged=false, g_damageHook=false;
std::vector<uintptr_t> g_nightNotified;
// Exact CL-2870186 FortKismetLibrary.GetCurrentDayPhase native read sequence.
// This is a static library function, NOT a method on the lighting actor.
constexpr uint32_t kPhaseRead=0x007291AD;
const unsigned char kPhaseBytes[]={0x8B,0x86,0x2C,0x03,0,0,0x85,0xC0,0x74,0x09,0x0F,0xB6,0x80,0x4C,0x02,0,0};
bool Matches(uint32_t va,const unsigned char* bytes,size_t size){
    unsigned char actual[32]{};return size<=sizeof(actual)&&mem::Copy(actual,engine::Va(va),size)&&std::memcmp(actual,bytes,size)==0;
}
uintptr_t NativeHandler(){
    const auto world=engine::World(),state=engine::GameState();
    if(!world||!engine::IsLive(state)||!engine::IsA(state,"FortGameState"))return 0;
    if(!Matches(kPhaseRead,kPhaseBytes,sizeof(kPhaseBytes)))return 0;
    auto handler=mem::ReadOr<uint32_t>(state+0x32C);
    if(engine::IsLive(handler)&&engine::IsA(handler,"FortDayNightLightingAndFog"))return handler;
    // Some reconstructed zones never register the lighting actor in GameState.
    // Use the existing native world-scoped actor search, not arbitrary GObjects.
    if(g_handlerWorld!=world){g_handlerWorld=world;g_cachedHandler=0;g_nextHandlerSearch=0;}
    if(engine::IsLive(g_cachedHandler)&&engine::IsA(g_cachedHandler,"FortDayNightLightingAndFog"))return g_cachedHandler;
    const auto now=GetTickCount64();if(now<g_nextHandlerSearch)return 0;g_nextHandlerSearch=now+500;
    auto cls=engine::FindClass("/Script/FortniteGame.FortDayNightLightingAndFog");
    if(!cls)return 0;
    engine::TArray all{};
    reinterpret_cast<void(__cdecl*)(uintptr_t,uintptr_t,engine::TArray*)>(engine::Va(0x016B4FB0))(state,cls,&all);
    int count=0;uintptr_t found=0;
    for(int i=0;all.data&&i<all.num&&i<256;++i){auto actor=mem::ReadOr<uint32_t>(all.data+i*4);if(engine::IsLive(actor)&&engine::IsA(actor,"FortDayNightLightingAndFog")){found=actor;++count;}}
    engine::Free(reinterpret_cast<void*>(all.data));
    if(count==1){g_cachedHandler=found;LOG("night: recovered unregistered lighting actor %s",engine::Name(found).c_str());return found;}
    return 0;
}
int NativePhase(float* hour=nullptr){
    auto handler=NativeHandler();if(!handler)return -1;
    if(hour)*hour=mem::ReadOr<float>(handler+0x244,-1.0f);
    int phase=mem::ReadOr<uint8_t>(handler+0x24C,4);
    return phase<=3?phase:-1;
}
// The exact original launch flag writes FortGlobals+180 = 0. The native director
// despawn branch at 5B308E checks that same global and skips its despawn work when zero.
// Do not change the separate native director spawn-cap flag.
void PreserveLivingEnemies34(){
    static const unsigned char globalsWrite[]={0xc6,0x87,0x80,0x01,0,0,0};
    static const unsigned char despawnCheck[]={0x80,0xb8,0x80,0x01,0,0,0,0x0f,0x84,0x07,0x02,0,0};
    static const bool verified=Matches(0x700d5f,globalsWrite,sizeof(globalsWrite))&&Matches(0x5b308e,despawnCheck,sizeof(despawnCheck));
    if(!verified)return;
    auto eng=mem::ReadOr<uint32_t>(engine::Va(kGEngine));auto globals=eng?mem::ReadOr<uint32_t>(eng+EngineGameSingleton):0;
    if(engine::IsLive(globals)&&engine::IsA(globals,"FortGlobals")&&mem::Readable(globals+0x180,1)){
        if(At<uint8_t>(globals,0x180)!=0){At<uint8_t>(globals,0x180)=0;LOG("director34: disabled native FortGlobals AI despawning");}
    }
}
void UpdateNight(ULONGLONG now,bool active){
    if(!active){g_night=g_phaseKnown=false;g_livePhase=-1;g_observedPhase=-1;g_nextPhase=g_nextNightNotice=0;g_nightNotified.clear();return;}
    if(now<g_nextPhase)return;
    g_nextPhase=now+500;
    float hour=-1.0f;
    int phase=NativePhase(&hour);g_clockHour=hour;
    if(phase<0){g_night=g_phaseKnown=false;g_livePhase=-1;if(!g_phaseFailureLogged){g_phaseFailureLogged=true;LOG("night: native phase unavailable (waiting for world lighting handler)");}return;}
    g_phaseFailureLogged=false;
    const bool night=otnight::IsNight(phase);
    if(!g_phaseKnown||phase!=g_livePhase) LOG("night: phase=%d hour=%.2f active=%d damageHook=%d",phase,hour,night,g_damageHook);
    if(!g_phaseKnown||night!=g_night){
        g_night=night;g_nextRoamers=0;g_nextGoals=0;g_nightHits=0;g_goalsLogged=0;g_nextSummary=0;g_nightNotified.clear();g_nextNightNotice=0;
    }
    g_phaseKnown=true;g_livePhase=phase;
    if(!night||now<g_nextNightNotice)return;
    g_nextNightNotice=now+1500;
    auto controllers=net::JoinedControllers();
    auto local=engine::LocalPlayerController();if(local)controllers.push_back(local);
    for(auto pc:controllers){
        if(!engine::IsLive(pc)||!engine::PawnOf(pc)||std::find(g_nightNotified.begin(),g_nightNotified.end(),pc)!=g_nightNotified.end())continue;
        if(otsafety::NightNotice(pc))g_nightNotified.push_back(pc);
    }
}
// The formula computes final positive damage in [esp+D0], then reads the effect
// level and applies resistance/shield splitting. Scale that single value, NOT
// persistent attributes (scoped attack modifiers can replace those attributes).
// EDI is the validated FortGameplayEffectContext at this exact call site;
// its +14 vtable getter is used by the same formula at 725B14 to get an actor.
constexpr uint32_t kDamageSite=0x0072645B,kDamageGetter=0x01F62D60;
const unsigned char kDamageBefore[]={0x8B,0x8C,0x24,0xC4,0,0,0};
const unsigned char kDamageAfter[]={0x8B,0x4C,0x24,0x60,0x66,0x0F,0x6E,0x80,0x48,0x01,0,0,0x0F,0x5B,0xC0,0xF3,0x0F,0x59,0x84,0x24,0xD0,0,0,0};
bool EnemyActor(uintptr_t actor){
    if(!engine::IsLive(actor))return false;
    if(engine::IsA(actor,"FortAIPawn"))return true;
    if(engine::IsA(actor,"FortAIController"))return engine::IsLive(mem::ReadOr<uint32_t>(actor+ControllerMyFortPawn));
    // Projectiles/weapons can be the effect causer. Only follow the verified
    // Actor.Owner property, bounded to two hops; never boost a player attack.
    if(!engine::IsA(actor,"Actor"))return false;
    for(int hop=0;hop<2;++hop){
        auto owner=otsafety::FieldOf(mem::ReadOr<uint32_t>(actor+0xC),"Owner","ObjectProperty",4);
        if(!owner)return false;
        actor=mem::ReadOr<uint32_t>(actor+owner.off);
        if(!engine::IsLive(actor))return false;
        if(engine::IsA(actor,"FortAIPawn"))return true;
        if(engine::IsA(actor,"FortPlayerPawn"))return false;
    }
    return false;
}
void __cdecl ScaleNightHit(uintptr_t context,float* amount){
    if(!g_night||!g_phaseKnown||!context||!amount||net::IsClient()||endzone::Transitioning())return;
    auto vtable=mem::ReadOr<uint32_t>(context);auto getActor=mem::ReadOr<uint32_t>(vtable+0x14);
    if(!getActor||!mem::Readable(getActor,1))return;
    auto actor=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(getActor)(context);
    if(!EnemyActor(actor))return;
    const float before=*amount;
    *amount=otnight::ScaleDamage(before,true,true);
    if(*amount!=before&&g_nightHits++<12)LOG("night: native enemy damage %.2f -> %.2f (%s)",before,*amount,engine::Name(actor).c_str());
}
__declspec(naked) void NightDamageThunk(){
    __asm {
        pushfd
        pushad
        sub esp, 128
        movdqu [esp], xmm0
        movdqu [esp+16], xmm1
        movdqu [esp+32], xmm2
        movdqu [esp+48], xmm3
        movdqu [esp+64], xmm4
        movdqu [esp+80], xmm5
        movdqu [esp+96], xmm6
        movdqu [esp+112], xmm7
        lea eax, [esp+178h]
        push eax
        push edi
        call ScaleNightHit
        add esp, 8
        movdqu xmm0, [esp]
        movdqu xmm1, [esp+16]
        movdqu xmm2, [esp+32]
        movdqu xmm3, [esp+48]
        movdqu xmm4, [esp+64]
        movdqu xmm5, [esp+80]
        movdqu xmm6, [esp+96]
        movdqu xmm7, [esp+112]
        add esp, 128
        popad
        popfd
        mov eax, [ecx+3Ch]
        ret
    }
}

struct AlarmCandidate { uintptr_t component, cls; int32_t name, number; };
std::vector<AlarmCandidate> g_alarmCandidates;
std::unordered_map<uintptr_t,bool> g_audioClasses;
std::unordered_map<int32_t,bool> g_alarmNames;
int32_t g_alarmCursor=0, g_alarmEnd=0;
int g_ambientAlive=0, g_alarmAlive=0;
static ot40::ReplacementSlots g_replacement40;
static ot40::Cooldown g_smasherCooldown40, g_takerCooldown40;
std::unordered_map<std::string,uintptr_t> g_kindClasses;
void ResetAlarmScan() {
    g_alarmCandidates.clear();g_audioClasses.clear();g_alarmNames.clear();
    g_alarmCursor=g_alarmEnd=0;g_nextAlarmScan=g_nextAlarmPoll=0;
}
bool AlarmNear(const float* at) {
    for(const auto& alarm:g_alarmLocations) if(othorde::Near(at,alarm.data(),othorde::ChaseRadius)) return true;
    return false;
}

void Track(uintptr_t controller,uintptr_t pawn) {
    RememberEnemy41(pawn);
    const auto kind=engine::Name(At<uint32_t>(pawn,ue::obj::Class));
    const bool regular=kind=="HuskPawn_C"||kind=="HuskPawn_Fire_C"||kind=="HuskPawn_Ice_C"||kind=="HuskPawn_Lightning_C",taker=kind.find("Taker")!=std::string::npos||engine::Name(pawn).find("Taker")!=std::string::npos;
    int32_t name = At<int32_t>(controller, ObjectName), number = At<int32_t>(controller, ObjectNameNumber);
    bool isRoamer=g_spawningRoamers,isAlarm=g_spawningAlarm;int group=g_spawningGroup;
    if(!isRoamer){for(const auto& r:g_spawnedRoamers34)if(SameRoamer34(r,pawn)){isRoamer=true;isAlarm=r.alarm;group=r.group;break;}}
    for (auto& husk : g_husks) {
        if (husk.controller == controller) {
            if(husk.name==name&&husk.number==number&&husk.trackedPawn==pawn){
                if(!husk.guard&&g_spawningGuardians)++g_guards;
                husk.guard=husk.guard||g_spawningGuardians;husk.roamer=husk.roamer||isRoamer;husk.alarm=husk.alarm||isAlarm;
                if(group)husk.group=group;husk.regular=regular;husk.taker=taker;husk.smasher=kind.find("Smasher")!=std::string::npos;return;
            }
            husk = { controller, name, number, g_spawningGuardians, isRoamer, isAlarm, group, regular, taker,0,pawn };
            husk.smasher=kind.find("Smasher")!=std::string::npos;
            g_guards += g_spawningGuardians;
            return;
        }
    }
    g_guards += g_spawningGuardians;
    g_husks.push_back({ controller, name, number, g_spawningGuardians, isRoamer, isAlarm, group, regular, taker,0,pawn });
    g_husks.back().smasher=kind.find("Smasher")!=std::string::npos;
}

bool Alive(uintptr_t pawn, float* at) {
    return engine::IsLive(pawn) && !At<uint8_t>(pawn, PawnIsDying) && engine::Location(pawn, at);
}

float Distance(const float* a, const float* b) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

int AbilityCount(uintptr_t pawn) {
    uintptr_t abilitySystem = At<uint32_t>(pawn, PawnAbilitySystem);
    return abilitySystem ? At<int32_t>(abilitySystem, AbilitySystemAbilityCount) : -1;
}

void SetGoal(uintptr_t controller, uintptr_t goal) {
    struct {
        uintptr_t actor;
        bool locationAlwaysKnown;
        uint8_t pad[3];
    } p{ goal, true };
    engine::ProcessEvent(controller, engine::FindFunction("/Script/FortniteGame.FortAIController.SetGoalActor"), &p);
}

// OT6.5 native SetIsSleeping/WakeUp belong to AFortAIController, not AFortAIPawn.
// WakeUp (exec A616E0 -> 5B7FC0) calls SetIsSleeping(false) then resumes the brain at +2AC.
// IsAllowedToSleep reads the pawn's bCanSleep bit (+8F8, mask 0x20) only if there is no goal.
struct AlarmAIInfo { bool sleeping=false, disabled=false; int status=-1, movement=-1; uintptr_t brain=0,movementComponent=0; };
AlarmAIInfo AlarmInfo(uintptr_t pawn,uintptr_t controller){
    AlarmAIInfo a;
    if(!engine::IsLive(pawn)||!engine::IsLive(controller))return a;
    auto cls=At<uint32_t>(pawn,ue::obj::Class),cc=At<uint32_t>(controller,ue::obj::Class);
    auto asleep=reflected::Boolean(cls,"bIsSleeping",mem::ReadOr<int32_t>(cls+0x28));
    a.sleeping=reflected::Get(asleep,pawn);
    auto controllerSleep=reflected::Boolean(cc,"bIsSleeping",mem::ReadOr<int32_t>(cc+0x28));
    if(controllerSleep)a.sleeping=a.sleeping||reflected::Get(controllerSleep,controller);
    auto brain=otsafety::FieldOf(cc,"BrainComponent","ObjectProperty",4);
    if(brain&&brain.off==0x2AC){auto b=mem::ReadOr<uint32_t>(controller+brain.off);if(engine::IsA(b,"BrainComponent"))a.brain=b;}
    auto field=otsafety::FieldOf(cls,"CharacterMovement","ObjectProperty",4);
    if(field){auto m=mem::ReadOr<uint32_t>(pawn+field.off);if(engine::IsA(m,"CharacterMovementComponent")){
        a.movementComponent=m;
        auto mode=otsafety::FieldOf(At<uint32_t>(m,ue::obj::Class),"MovementMode","ByteProperty",1);
        if(mode){a.movement=mem::ReadOr<uint8_t>(m+mode.off,255);a.disabled=a.movement==0;}
    }}
    auto fn=engine::FindFunctionOn(cc,"GetMoveStatus");auto ret=otsafety::FieldOf(fn,"ReturnValue","ByteProperty",1);
    if(ret&&otsafety::Params(fn)){alignas(8) unsigned char p[512]{};engine::ProcessEvent(controller,fn,p);a.status=p[ret.off];}
    return a;
}
bool WakeAlarmHusk(uintptr_t pawn,uintptr_t controller,const AlarmAIInfo& a){
    if(!engine::IsA(controller,"FortAIController")||!engine::IsA(pawn,"FortAIPawn")||At<uint32_t>(controller,ControllerMyFortPawn)!=pawn)return false;
    auto cls=At<uint32_t>(pawn,ue::obj::Class),cc=At<uint32_t>(controller,ue::obj::Class);
    // This is the actual AI sleep permission, not the unrelated rigid-body hard-sleep property.
    auto canSleep=reflected::Boolean(cls,"bCanSleep",mem::ReadOr<int32_t>(cls+0x28));
    if(canSleep&&canSleep.offset==0x8F8&&canSleep.mask==0x20)reflected::Set(canSleep,pawn,false);
    auto wake=engine::FindFunctionOn(cc,"WakeUp");
    if(a.brain&&engine::IsLive(wake)&&mem::ReadOr<int32_t>(wake+0x28,-1)==0&&mem::ReadOr<uint32_t>(wake+FunctionNative)==engine::Va(0xA616E0)){
        engine::ProcessEvent(controller,wake,nullptr);return true;
    }
    auto set=engine::FindFunctionOn(cc,"SetIsSleeping");int bytes=otsafety::Params(set);alignas(8) unsigned char args[512]{};
    if(bytes&&mem::ReadOr<uint32_t>(set+FunctionNative)==engine::Va(0xA57180)&&otsafety::Flag(args,set,"bNewSleepStatus",bytes,false)){
        engine::ProcessEvent(controller,set,args);return true;
    }
    return false;
}
bool AlarmMove(uintptr_t controller,uintptr_t goal,int& result){
    auto move=engine::FindFunctionOn(At<uint32_t>(controller,ue::obj::Class),"MoveToActor");
    auto actor=otsafety::FieldOf(move,"Goal","ObjectProperty",4),radius=otsafety::FieldOf(move,"AcceptanceRadius","FloatProperty",4),ret=otsafety::FieldOf(move,"ReturnValue","ByteProperty",1);
    int bytes=otsafety::Params(move);alignas(8) unsigned char args[512]{};
    if(!bytes||!actor||!radius||!ret||mem::ReadOr<uint32_t>(move+FunctionNative)!=engine::Va(0x143DB00)||
       !otsafety::Put(args,actor,static_cast<uint32_t>(goal))||!otsafety::Put(args,radius,150.0f)||
       !otsafety::Flag(args,move,"bUsePathfinding",bytes,true)||!otsafety::Flag(args,move,"bStopOnOverlap",bytes,true)||
       !otsafety::Flag(args,move,"bCanStrafe",bytes,false)||!otsafety::Flag(args,move,"bAllowPartialPath",bytes,true))return false;
    engine::ProcessEvent(controller,move,args);result=args[ret.off];return true;
}
// A stale actor path can still report Moving. Abort only a confirmed stationary path,
// then try a projected destination if the actor path fails or repeated recovery is required.
static void AlarmStopPath(uintptr_t controller){
    if(!engine::IsLive(controller))return;
    auto fn=engine::FindFunctionOn(At<uint32_t>(controller,ue::obj::Class),"StopMovement");
    if(engine::IsLive(controller)&&fn&&mem::ReadOr<int32_t>(fn+0x28,-1)==0)engine::ProcessEvent(controller,fn,nullptr);
}
static bool AlarmMoveLocation(uintptr_t controller,uintptr_t goal,int& result){
    float dest[3];if(!engine::IsLive(controller)||!engine::IsLive(goal)||!engine::Location(goal,dest))return false;
    auto fn=engine::FindFunctionOn(At<uint32_t>(controller,ue::obj::Class),"MoveToLocation");
    auto d=otsafety::FieldOf(fn,"Dest","StructProperty",12),r=otsafety::FieldOf(fn,"AcceptanceRadius","FloatProperty",4),ret=otsafety::FieldOf(fn,"ReturnValue","ByteProperty",1);
    int n=otsafety::Params(fn);alignas(8) unsigned char args[512]{};
    if(!n||!d||!r||!ret||!otsafety::Put(args,d,dest)||!otsafety::Put(args,r,120.f)||
       !otsafety::Flag(args,fn,"bUsePathfinding",n,true)||!otsafety::Flag(args,fn,"bStopOnOverlap",n,true)||
       !otsafety::Flag(args,fn,"bProjectDestinationToNavigation",n,true)||!otsafety::Flag(args,fn,"bCanStrafe",n,false)||!otsafety::Flag(args,fn,"bAllowPartialPath",n,true))return false;
    engine::ProcessEvent(controller,fn,args);result=args[ret.off];return true;
}
void AlarmEnableMovement(uintptr_t pawn,uintptr_t controller,const AlarmAIInfo& a){
    // Only on a prolonged stalled recovery, never on a healthy chase or during ordinary combat.
    for(auto actor:{pawn,controller}){
        if(!engine::IsLive(actor))continue;
        auto cls=At<uint32_t>(actor,ue::obj::Class);auto get=engine::FindFunctionOn(cls,"IsActorTickEnabled");
        auto r=reflected::Boolean(get,"ReturnValue",otsafety::Params(get));
        if(r){alignas(8) unsigned char q[512]{};engine::ProcessEvent(actor,get,q);if(!reflected::Get(r,reinterpret_cast<uintptr_t>(q))){
            auto set=engine::FindFunctionOn(cls,"SetActorTickEnabled");int n=otsafety::Params(set);alignas(8) unsigned char p[512]{};
            if(n&&otsafety::Flag(p,set,"bEnabled",n,true))engine::ProcessEvent(actor,set,p);
        }}
    }
    for(auto component:{a.movementComponent,a.brain}){
        if(!engine::IsLive(component)||!engine::IsA(component,"ActorComponent"))continue;
        auto cls=At<uint32_t>(component,ue::obj::Class);auto get=engine::FindFunctionOn(cls,"IsComponentTickEnabled");
        auto r=reflected::Boolean(get,"ReturnValue",otsafety::Params(get));
        if(r){alignas(8) unsigned char q[512]{};engine::ProcessEvent(component,get,q);if(!reflected::Get(r,reinterpret_cast<uintptr_t>(q))){
            auto set=engine::FindFunctionOn(cls,"SetComponentTickEnabled");int n=otsafety::Params(set);alignas(8) unsigned char p[512]{};
            if(n&&otsafety::Flag(p,set,"bEnabled",n,true))engine::ProcessEvent(component,set,p);
        }}
    }
    if(engine::IsLive(a.movementComponent)){
        auto cls=At<uint32_t>(a.movementComponent,ue::obj::Class);
        auto speed=otsafety::FieldOf(cls,"MaxWalkSpeed","FloatProperty",4);
        auto values=mem::ReadOr<uint32_t>(pawn+0x75C);
        if(speed&&engine::IsA(values,"FortMovementSet")&&mem::ReadOr<float>(a.movementComponent+speed.off,-1.f)==0.f){
            float run=mem::ReadOr<float>(values+0x24,0.f);if(std::isfinite(run)&&run>=20.f&&run<=800.f){At<float>(a.movementComponent,speed.off)=run;LOG("alarm33: restored uninitialized movement component speed %.0f",run);}
        }
    }
    if(a.disabled&&engine::IsLive(a.movementComponent)){
        auto set=engine::FindFunctionOn(At<uint32_t>(a.movementComponent,ue::obj::Class),"SetMovementMode");
        auto mode=otsafety::FieldOf(set,"NewMovementMode","ByteProperty",1);alignas(8) unsigned char p[512]{};
        if(otsafety::Params(set)&&mode&&otsafety::Put(p,mode,uint8_t(1)))engine::ProcessEvent(a.movementComponent,set,p);
    }
}
// Inspect the same original FortMovementSet as the player setup. A requested path cannot
// move a pawn whose server-side speed bases were never initialized. Repair only a
// completely zero initialized set, once per alarm pawn, never slow/stunned units.
static bool AlarmRestoreSpeed(uintptr_t pawn,float* values,bool repair){
    auto movement=mem::ReadOr<uint32_t>(pawn+0x75C),asc=mem::ReadOr<uint32_t>(pawn+PawnAbilitySystem);
    if(!engine::IsA(movement,"FortMovementSet")||!engine::IsA(asc,"AbilitySystemComponent"))return false;
    auto cls=At<uint32_t>(movement,ue::obj::Class);
    const char* names[]={"WalkSpeed","RunSpeed","SprintSpeed"};
    for(int i=0;i<3;++i){auto field=otsafety::FieldOf(cls,names[i],"FloatProperty",4);if(!field||field.off!=0x20+i*4)return false;values[i]=mem::ReadOr<float>(movement+field.off,-1.f);}
    if(!repair||!otalarm32::UninitializedSpeeds(values[0],values[1],values[2]))return false;
    // Prefer original class defaults if present, otherwise conservative regular-husk speeds.
    float speeds[]={120.f,240.f,300.f};
    auto cdo=mem::ReadOr<uint32_t>(At<uint32_t>(pawn,ue::obj::Class)+0xA8);
    auto defaults=engine::IsLive(cdo)?mem::ReadOr<uint32_t>(cdo+0x75C):0;
    if(engine::IsA(defaults,"FortMovementSet"))for(int i=0;i<3;++i){auto value=mem::ReadOr<float>(defaults+0x20+i*4);if(std::isfinite(value)&&value>=20.f&&value<=800.f)speeds[i]=value;}
    bool ok=true;for(int i=0;i<3;++i)ok=player::SetAttribute(pawn,"/Script/FortniteGame.FortMovementSet",names[i],speeds[i])&&ok;
    auto rep=engine::FindFunctionOn(cls,"OnRep_SpeedMultiplier");if(rep&&mem::ReadOr<int32_t>(rep+0x28)==0)engine::ProcessEvent(movement,rep,nullptr);
    LOG("alarm32: initialized zero movement set on %s, now %.0f/%.0f/%.0f",engine::Name(pawn).c_str(),mem::ReadOr<float>(movement+0x20),mem::ReadOr<float>(movement+0x24),mem::ReadOr<float>(movement+0x28));return ok;
}
static bool AlarmGroundedWalking(uintptr_t pawn,const AlarmAIInfo& a,const float* at){
    // 2 is NavWalking, not Falling. Both modes can stall on this rebuilt navmesh;
    // restore physical walking only with a real floor and a verified native setter.
    if((a.movement!=2&&a.movement!=3)||!engine::IsLive(a.movementComponent))return false;
    auto capField=otsafety::FieldOf(At<uint32_t>(pawn,ue::obj::Class),"CapsuleComponent","ObjectProperty",4);
    auto cap=capField?mem::ReadOr<uint32_t>(pawn+capField.off):0;
    auto fnHeight=engine::FindFunction("/Script/Engine.CapsuleComponent.GetScaledCapsuleHalfHeight");
    auto ret=otsafety::FieldOf(fnHeight,"ReturnValue","FloatProperty",4);
    alignas(8) unsigned char p[512]{};float height=0.f;
    if(engine::IsA(cap,"CapsuleComponent")&&otsafety::Params(fnHeight)&&ret){engine::ProcessEvent(cap,fnHeight,p);std::memcpy(&height,p+ret.off,4);}
    if(!std::isfinite(height)||height<20.f||height>400.f)return false;
    float foot[3]={at[0],at[1],at[2]-height},z=foot[2];
    // Do not change genuine airborne actors or assume a trace succeeded.
    if(!otsafety::GroundSupport(foot,true,pawn)||std::abs(foot[2]-z)>45.f)return false;
    auto fn=engine::FindFunctionOn(At<uint32_t>(a.movementComponent,ue::obj::Class),"SetMovementMode");
    auto mode=otsafety::FieldOf(fn,"NewMovementMode","ByteProperty",1);alignas(8) unsigned char args[512]{};
    if(!otsafety::Params(fn)||!otsafety::Put(args,mode,uint8_t(1)))return false;
    engine::ProcessEvent(a.movementComponent,fn,args);return true;
}
// Keep native collision and movement-input restrictions; do not teleport or force input.
static bool AlarmSight33(uintptr_t controller,uintptr_t goal){
    if(!engine::IsLive(controller)||!engine::IsLive(goal))return false;
    auto fn=engine::FindFunctionOn(At<uint32_t>(controller,ue::obj::Class),"LineOfSightTo");
    int n=otsafety::Params(fn);auto other=otsafety::FieldOf(fn,"Other","ObjectProperty",4);
    auto result=reflected::Boolean(fn,"ReturnValue",n);alignas(8) unsigned char args[512]{};
    if(!n||!other||!result||!otsafety::Put(args,other,static_cast<uint32_t>(goal)))return false;
    engine::ProcessEvent(controller,fn,args);return reflected::Get(result,reinterpret_cast<uintptr_t>(args));
}
static bool ArmAlarmDrive33(uintptr_t pawn,uintptr_t controller,uintptr_t goal,const AlarmAIInfo& a,ULONGLONG now){
    if(g_alarmDrives33.size()>=12||!engine::IsLive(a.movementComponent))return false;
    for(auto& d:g_alarmDrives33)if(d.pawn==pawn)return true;
    float p[3],g[3];if(!Alive(pawn,p)||!Alive(goal,g))return false;
    auto mode=otsafety::FieldOf(At<uint32_t>(a.movementComponent,ue::obj::Class),"MovementMode","ByteProperty",1);
    if(!mode||!otalarm32::DirectEligible(mem::ReadOr<uint8_t>(a.movementComponent+mode.off),std::hypot(g[0]-p[0],g[1]-p[1]),g[2]-p[2],true)||!AlarmSight33(controller,goal))return false;
    auto fn=engine::FindFunctionOn(At<uint32_t>(pawn,ue::obj::Class),"AddMovementInput");
    // Native generated thunk 1ADA840 has exactly FVector, float and bool params (20 bytes).
    if(!engine::IsLive(fn)||mem::ReadOr<uint32_t>(fn+FunctionNative)!=engine::Va(0x1ADA840)||otsafety::Params(fn)!=20)return false;
    auto dir=otsafety::FieldOf(fn,"WorldDirection","StructProperty",12),scale=otsafety::FieldOf(fn,"ScaleValue","FloatProperty",4);
    auto force=reflected::Boolean(fn,"bForce",20);
    if(!dir||dir.off!=0||!scale||scale.off!=12||!force||force.offset!=16)return false;
    AlarmStopPath(controller);
    if(!engine::IsLive(pawn)||!engine::IsLive(controller)||!engine::IsLive(goal))return false;
    g_alarmDrives33.push_back({pawn,controller,goal,a.movementComponent,fn,At<int32_t>(controller,ObjectName),At<int32_t>(controller,ObjectNameNumber),mode.off,now+1800,now+400});
    static ULONGLONG next=0;if(now>=next){next=now+1000;LOG("alarm33: native walking input fallback armed");}return true;
}
static void UpdateAlarmDrives33(ULONGLONG now){
    LARGE_INTEGER start{},current{},freq{};QueryPerformanceCounter(&start);QueryPerformanceFrequency(&freq);
    for(size_t work=0;!g_alarmDrives33.empty()&&work<12&&work<g_alarmDrives33.size();++work){
        if(work){QueryPerformanceCounter(&current);if(freq.QuadPart>0&&(current.QuadPart-start.QuadPart)*1000.0>=freq.QuadPart*.65)break;}
        g_driveCursor33%=g_alarmDrives33.size();auto d=g_alarmDrives33[g_driveCursor33];
        float p[3],g[3];bool valid=now<d.until&&engine::IsLive(d.controller)&&At<int32_t>(d.controller,ObjectName)==d.name&&At<int32_t>(d.controller,ObjectNameNumber)==d.number&&At<uint32_t>(d.controller,ControllerMyFortPawn)==d.pawn&&At<uint32_t>(d.controller,ControllerGoalActor)==d.goal&&engine::IsLive(d.movement)&&engine::IsLive(d.fn)&&Alive(d.pawn,p)&&Alive(d.goal,g);
        float dx=0,dy=0,length=0;
        if(valid){dx=g[0]-p[0];dy=g[1]-p[1];length=std::hypot(dx,dy);valid=otalarm32::DirectEligible(mem::ReadOr<uint8_t>(d.movement+d.modeOffset),length,g[2]-p[2],true);}
        if(valid&&now>=d.nextSight){valid=AlarmSight33(d.controller,d.goal);g_alarmDrives33[g_driveCursor33].nextSight=now+400;}
        if(!valid){g_alarmDrives33.erase(g_alarmDrives33.begin()+g_driveCursor33);continue;}
        struct {float direction[3];float scale;uint32_t force;} args{{dx/length,dy/length,0.f},1.f,0};
        engine::ProcessEvent(d.pawn,d.fn,&args);++g_driveCursor33;
    }
}
void __fastcall FortAIControllerPossess(uintptr_t controller, void*, uintptr_t pawn) {
    reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t)>(engine::Va(kAIControllerPossess))(controller, pawn);
    if (!game::g_on.director || endzone::ReturnLoading() || !engine::IsA(pawn, "FortAIPawn")) return;
    uintptr_t tree = At<uint32_t>(pawn, AIPawnBehaviorTree);
    if (!tree) {Track(controller,pawn);return;}
    struct {
        uintptr_t tree;
        bool ok;
        uint8_t pad[3];
    } p{ tree, false };
    engine::ProcessEvent(controller, engine::FindFunction("/Script/AIModule.AIController.RunBehaviorTree"), &p);
    Track(controller,pawn);
    static int logged = 0;
    if (logged++ < 3) LOG("director: %s possessed %s, behavior tree %s %s", engine::Name(controller).c_str(),
                          engine::Name(pawn).c_str(), engine::Name(tree).c_str(), p.ok ? "running" : "NOT started");
}

void __fastcall ExecGetAIDirector(uintptr_t context, void*, void* stack, void* result) {
    reinterpret_cast<void(__thiscall*)(uintptr_t, void*, void*)>(engine::Va(kGetterExec))(context, stack, result);
    *static_cast<uint32_t*>(result) = engine::World()==g_directorWorld41 ? static_cast<uint32_t>(g_director) : 0;
}
}  // namespace

static void InstallNativeMarkGuard();
bool Install() {
    InstallNativeMarkGuard();
    InstallElementSpawn35();
    bool possess = engine::PatchPointer(kAIPossessEntry, kPossessStub, reinterpret_cast<void*>(&FortAIControllerPossess));
    LOG("director: FortAIController.Possess %s", possess ? "restored" : "NOT restored");
    uintptr_t function = engine::FindFunction("/Script/FortniteGame.FortKismetLibrary.GetAIDirector");
    if (!function || At<uint32_t>(function, FunctionNative) != engine::Va(kGetterExec)) {
        LOG("director: FortKismetLibrary.GetAIDirector not found or not the expected native: left alone");
        return false;
    }
    At<uint32_t>(function, FunctionNative) = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&ExecGetAIDirector));
    LOG("director: FortKismetLibrary.GetAIDirector wrapped");
    return possess;
}

bool PatchCallSites() {
    g_worldSlot41=engine::Va(0x03268BEC); // same GWorld slot as engine::World
    g_directorThread35=GetCurrentThreadId();
    int done = 0, total = 0;
    for (uint32_t site : kDirectorSites) {
        total++;
        done += engine::PatchCall(site, kNullGetter, reinterpret_cast<void*>(&ThunkDirector));
    }
    for (uint32_t site : kGoalManagerSites) {
        total++;
        done += engine::PatchCall(site, kNullGetter, reinterpret_cast<void*>(&ThunkGoalManager));
    }
    g_damageHook=Matches(kDamageSite-7,kDamageBefore,sizeof(kDamageBefore))&&Matches(kDamageSite+5,kDamageAfter,sizeof(kDamageAfter))&&engine::PatchCall(kDamageSite,kDamageGetter,reinterpret_cast<void*>(&NightDamageThunk));
    LOG("night: native damage formula hook %s",g_damageHook?"installed":"NOT installed (signature mismatch)");
    LOG("director: %d of %d getter call sites now return the spawned director / goal manager", done, total);
    return done == total;
}

namespace {
uintptr_t g_bluWorld = 0;
struct BluSpot { uintptr_t actor; std::array<float, 3> point; };
std::vector<BluSpot> g_bluSpots;
size_t g_bluSpawned = 0;
ULONGLONG g_nextBlu = 0;
constexpr size_t kBluSpots = 16, kBluTotal = 20;
std::array<int,otambient::CellCount> g_bluVisits{};
unsigned g_bluCursor=0;
std::vector<std::array<float,3>> g_bluHistory;
}
void ObserveDayPhase(uintptr_t object,uintptr_t function,void* params){
    if(!params||!engine::IsA(object,"FortAIDirector"))return;
    auto f=otsafety::FieldOf(function,"NewPhase","ByteProperty",1);
    if(!f)f=otsafety::FieldOf(function,"NewDayPhase","ByteProperty",1);
    if(!f)f=otsafety::FieldOf(function,"DayPhase","ByteProperty",1);
    // The original delegate takes one EFortDayPhase byte, with no out parameters.
    if(!f&&otsafety::Params(function)!=1)return;
    int phase=At<uint8_t>(reinterpret_cast<uintptr_t>(params),f?f.off:0);
    if(phase>=0&&phase<=3){g_observedPhase=phase;g_nextPhase=0;}
}
void UpdateNightState(bool active){UpdateNight(GetTickCount64(),active&&!net::IsClient());}
void DebugNightPhase(bool night){
    if(game::Tutorial()||game::Outpost()||net::IsClient()){LOG("nightphase: regular hosted mission only");return;}
    auto handler=NativeHandler();
    if(!handler){LOG("nightphase: no current lighting actor");return;}
    // The original SetDayPhase accepts a decimal FString (0..3), not an enum parameter.
    auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(handler+0xC),"SetDayPhase");
    auto field=otsafety::FieldOf(fn,"DayPhase","StrProperty",12);
    if(otsafety::Params(fn)!=12||!field||field.off!=0){LOG("nightphase: native SetDayPhase layout unavailable");return;}
    static const wchar_t day[]=L"1",dark[]=L"3";
    struct FString32{uint32_t data;int32_t num,max;} p{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(night?dark:day)),2,2};
    engine::ProcessEvent(handler,fn,&p);
    g_nextPhase=0;
    LOG("nightphase: original SetDayPhase requested %d, immediate native phase=%d",night?3:1,NativePhase());
}
bool ClockRead(float& hour,int& phase){
    const auto world=engine::World();const auto now=GetTickCount64();
    if(!world)return false;
    if(g_hudClockWorld34!=world){g_hudClockWorld34=world;g_hudClockNext34=0;g_hudHour34=-1;g_hudPhase34=-1;}
    if(now>=g_hudClockNext34||!otsurvival34::ClockValid(g_hudHour34,g_hudPhase34)){
        g_hudClockNext34=now+250;
        float nativeHour=-1.f;int nativePhase=NativePhase(&nativeHour);
        if(otsurvival34::ClockValid(nativeHour,nativePhase)){g_hudHour34=nativeHour;g_hudPhase34=nativePhase;}
    }
    hour=g_hudHour34;phase=g_hudPhase34;return otsurvival34::ClockValid(hour,phase);
}
bool StormNoticeVisible34(){return g_firstHusksWorld34==engine::World()&&g_firstHusks34.Visible(GetTickCount64());}
void KeepHusks34(){if(!net::IsClient())PreserveLivingEnemies34();}
void NightStatus(){float hour=-1;int phase=NativePhase(&hour);LOG("nightstatus: native=%d hour=%.2f known=%d active=%d damageHook=%d scaledHits=%d ambient=%d alarm=%d notified=%zu",phase,hour,g_phaseKnown,g_night,g_damageHook,g_nightHits,g_ambientAlive,g_alarmAlive,g_nightNotified.size());}
void Reset() {
    g_bluWorld = 0; g_bluSpots.clear(); g_bluSpawned = 0; g_nextBlu = 0; g_bluVisits={};g_bluCursor=0;g_bluHistory.clear();
    g_director = 0;
    g_goalManager = 0;
    g_directorWorld41=0;
    g_husks.clear();g_spawnedRoamers34.clear();g_replacement40={};g_smasherCooldown40={};g_takerCooldown40={};g_alarmDrives33.clear();g_driveCursor33=0;
    g_nextGoals = g_nextSummary = 0;g_nextRecovery41=0;
    g_goalCursor=0;g_goalSweep=false;g_goalOnPlayer=g_goalOnAtlas=g_goalIdle=0;
    g_goalsLogged = 0;
    g_spawningGuardians = g_guardiansSpawned = g_spawningRoamers = g_spawningAlarm = false;
    g_pendingRoamers.clear();
    g_alarmLocations.clear(); ResetAlarmScan();
    g_firstHusks34={};g_firstHusksWorld34=0;g_hudClockWorld34=0;g_hudClockNext34=0;g_hudHour34=-1;g_hudPhase34=-1;
    g_clockHour=-1.f;g_night=g_phaseKnown=false;g_nextPhase=g_nextNightNotice=0;g_livePhase=g_observedPhase=-1;g_phaseFailureLogged=false;g_nightHits=0;g_nightNotified.clear();g_cachedHandler=g_handlerWorld=0;g_nextHandlerSearch=0;
    g_navBounds=0;g_nextBoundsSearch=g_nextPopulation=g_nextActorSpawn=g_nextAlarmGroup=0;g_ambientAlive=g_alarmAlive=0;g_kindClasses.clear();
    g_guards = 0;
    g_roamersFrom = g_nextRoamers = 0;
    g_roamerGroupsSpawned = 0;
    g_spawningGroup=0; g_nextAlarmGroup=0;g_preferAlarm=false;
    g_marks35.clear();g_players35.clear();g_markClass35=0;g_markId35=0;g_elementWorld35=0;g_element35=ot35::Element::Normal;g_elementClasses35.clear();g_applyingMark35=false;g_nextMark35=g_nextMarkGroup35=0;g_markAlive35=0;
}

void Check() {
    if (g_director && !engine::IsLive(g_director)) {
        LOG("director: the AI director is gone");
        g_director = 0;
    }
    if (g_goalManager && !engine::IsLive(g_goalManager)) g_goalManager = 0;
}

void Spawn() {
    if (g_director) {
        LOG("director: already spawned (%s)", engine::Describe(g_director).c_str());
        return;
    }
    PreserveLivingEnemies34();
    PrepareElement35();
    uintptr_t goalClass = engine::Load(L"/Game/AI/GoalSelection/AIGoalManager.AIGoalManager_C");
    uintptr_t directorClass = engine::Load(L"/Game/AIDirector/AIDirector_Fortnite.AIDirector_Fortnite_C");
    if (!engine::IsChildOf(goalClass, "FortAIGoalManager") || !engine::IsChildOf(directorClass, "FortAIDirector")) {
        LOG("director: unexpected classes (%s, %s)", engine::Describe(goalClass).c_str(), engine::Describe(directorClass).c_str());
        return;
    }
    g_directorWorld41=engine::World();
    if (!g_goalManager) g_goalManager = engine::SpawnActor(goalClass, 0);
    g_director = engine::SpawnActor(directorClass, 0);  // registers itself for WorldReady in PostInitializeComponents
    PreserveLivingEnemies34();
    LOG("director: spawned %s and %s", engine::Describe(g_goalManager).c_str(), engine::Describe(g_director).c_str());
}

bool Spawned() {
    return g_director != 0;
}

bool Ready() {
    uintptr_t director = g_director;
    return director && (At<uint8_t>(director, DirectorFlags) & 4) && At<int32_t>(director, DirectorEncounterTimer) != -1;
}

void StartAmbient() {
    uintptr_t director = g_director;
    if (!director || !engine::IsLive(director)) return;
    PreserveLivingEnemies34();
    if (!At<uint8_t>(director, DirectorSpawnPatrols)) {
        bool on = reinterpret_cast<bool(__thiscall*)(uintptr_t)>(engine::Va(kTogglePatrols))(director);
        LOG("director: patrols %s", on ? "on: husk groups roam the map" : "still off");
    }
    if (g_guardiansSpawned) return;
    g_guardiansSpawned = true;
    int before = g_guards;
    g_spawningGuardians = true;
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kSpawnGuardians))(director);
    g_spawningGuardians = false;
    LOG("director: chest guardians: %d husk(s) placed by the chests", g_guards - before);
}

// Use the original named Taker effect and task, not a blanket ability filter.
static bool IsTakerPawn(uintptr_t pawn){
    return engine::IsLive(pawn)&&engine::IsA(pawn,"FortAIPawn")&&
        engine::Name(At<uint32_t>(pawn,ue::obj::Class)).find("Taker")!=std::string::npos;
}
// A mark belongs to the actual pawn that dealt damage, not the nearest Taker.
static ot35::Identity Identity35(uintptr_t pawn){
    if(!engine::IsLive(pawn))return {};
    int32_t index=At<int32_t>(pawn,ue::obj::Index);
    if(index<0||index>=ue::g.maxObjects)return {};
    auto item=ue::g.objects+static_cast<uintptr_t>(index)*ue::g.objectItemSize;
    return {pawn,index,mem::ReadOr<int32_t>(item+8),At<int32_t>(pawn,ObjectName),At<int32_t>(pawn,ObjectNameNumber)};
}
static bool Same35(const ot35::Identity& id){return id==Identity35(id.object);}
static bool Living35(const ot35::Identity& id){
    if(!Same35(id)||At<uint8_t>(id.object,PawnIsDying))return false;
    const auto h=mem::ReadOr<uint32_t>(id.object+0x754);
    if(engine::IsLive(h)&&engine::IsA(h,"FortHealthSet")){
        const float hp=mem::ReadOr<float>(h+0x20),maxHp=mem::ReadOr<float>(h+0x24);
        if(std::isfinite(hp)&&std::isfinite(maxHp)&&maxHp>0.f&&hp<=0.f)return false;
    }return true;
}
static Mark35* FindMark35(uintptr_t victim){for(auto& m:g_marks35)if(m.victim.object==victim&&Same35(m.victim))return &m;return nullptr;}
static uintptr_t MarkGoal35(int group){for(const auto& m:g_marks35)if(group==-m.id&&Living35(m.victim)&&Living35(m.source))return m.victim.object;return 0;}
static bool ActiveMark35(int group){return MarkGoal35(group)!=0;}
static uintptr_t TakerFromActor35(uintptr_t actor){
    for(int i=0;i<3&&engine::IsLive(actor);++i){
        if(IsTakerPawn(actor))return actor;
        if(engine::IsA(actor,"FortAIController")){auto p=mem::ReadOr<uint32_t>(actor+ControllerMyFortPawn);return IsTakerPawn(p)?p:0;}
        if(!engine::IsA(actor,"Actor"))break;
        auto owner=otsafety::FieldOf(At<uint32_t>(actor,ue::obj::Class),"Owner","ObjectProperty",4);
        if(!owner)break;actor=mem::ReadOr<uint32_t>(actor+owner.off);
    }return 0;
}
static uintptr_t SpecTaker35(uintptr_t spec){
    static auto type=engine::FindObject("/Script/GameplayAbilities.GameplayEffectSpec","ScriptStruct");
    static auto context=[](uintptr_t t){auto f=otsafety::FieldOf(t,"EffectContext","StructProperty",12);return f?f:otsafety::FieldOf(t,"Context","StructProperty",12);}(type);
    // Native FortDamageFormulaExecutionCalculation reads this context handle's pointer at spec+19C (725822).
    static const unsigned char readContext[]={0x8b,0x88,0x9c,0x01,0,0,0x89,0x4a,0x04,0x8b,0x80,0xa0,0x01,0,0};
    if(!context&&!Matches(0x725822,readContext,sizeof(readContext)))return 0;
    auto ctx=mem::ReadOr<uint32_t>(spec+(context?context.off+4:0x19C));
    if(!ctx||!mem::Readable(ctx,4))return 0;
    auto vt=mem::ReadOr<uint32_t>(ctx);auto fn=mem::ReadOr<uint32_t>(vt+0x14);
    if(!fn||fn<engine::Va(0x401000)||fn>=engine::Va(0x2630000)||!mem::Readable(fn,1))return 0;
    return TakerFromActor35(reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(fn)(ctx));
}
static bool Health35(uintptr_t pawn,float& hp,float& shield){
    auto h=mem::ReadOr<uint32_t>(pawn+0x754);if(!engine::IsA(h,"FortHealthSet"))return false;
    hp=mem::ReadOr<float>(h+0x20);shield=mem::ReadOr<float>(h+0x28);return std::isfinite(hp)&&std::isfinite(shield);
}
static void RecordMark35(uintptr_t victim,uintptr_t source){
    auto v=Identity35(victim),s=Identity35(source);if(!Living35(v)||!Living35(s)||FindMark35(victim))return;
    g_marks35.push_back({v,s,++g_markId35});g_nextMarkGroup35=0;g_nextPopulation=0;
    g_pendingRoamers.erase(std::remove_if(g_pendingRoamers.begin(),g_pendingRoamers.end(),[](const PendingRoamer& p){return !p.alarm;}),g_pendingRoamers.end());g_preferAlarm=true;
    LOG("taker35: damage confirmed: %s marked by %s (source %d:%d, mark %d)",engine::Name(victim).c_str(),engine::Name(source).c_str(),s.index,s.serial,g_markId35);
}
// Native ApplyGameplayEffectSpecToSelf: hidden result, const spec&, 12-byte prediction key.
struct MarkPredictionKey { uint32_t data[3]; };
using MarkApplySelf=int32_t*(__thiscall*)(uintptr_t,int32_t*,uintptr_t,MarkPredictionKey);
static void* g_nativeMarkOriginal=nullptr;
static int32_t* __fastcall NativeMarkApply(uintptr_t target,void*,int32_t* result,uintptr_t spec,MarkPredictionKey key){
    auto original=reinterpret_cast<MarkApplySelf>(g_nativeMarkOriginal);
    if(!g_director||!g_directorThread35||GetCurrentThreadId()!=g_directorThread35||net::IsClient()||endzone::Transitioning()||!spec||!result)return original(target,result,spec,key);
    auto effect=mem::ReadOr<uint32_t>(spec); // native Def at offset zero, verified by 1F46B68
    const auto effectClass=mem::ReadOr<uint32_t>(effect+ue::obj::Class);
    const bool mark=g_markClass35?effectClass==g_markClass35:engine::IsLive(effect)&&engine::Name(effectClass)=="GE_TakerMarkForDeath_C";
    if(mark){if(!g_applyingMark35){*result=-1;return result;}return original(target,result,spec,key);}
    uintptr_t victim=0;
    for(const auto& p:g_players35)if(p.first==target&&Same35(p.second)){victim=p.second.object;break;}
    if(!victim)return original(target,result,spec,key);
    float hp=0,shield=0,afterHP=0,afterShield=0;
    const bool observe=!FindMark35(victim)&&Health35(victim,hp,shield);
    const auto victimId=observe?Identity35(victim):ot35::Identity{};
    auto out=original(target,result,spec,key);
    if(observe&&Same35(victimId)&&Health35(victim,afterHP,afterShield)&&ot35::Hit(hp,shield,afterHP,afterShield)){
        auto source=SpecTaker35(spec);if(source)RecordMark35(victim,source);
    }
    return out;
}
static void InstallNativeMarkGuard(){
    if(g_nativeMarkOriginal)return;
    static const unsigned char start[]={0x55,0x8b,0xec,0x83,0xe4,0xc0};
    static const unsigned char ret[]={0xc2,0x14,0x00};
    bool ok=Matches(0x1f46c4e,ret,sizeof(ret))&&hook::Install(engine::Va(0x1f46aa0),start,sizeof(start),reinterpret_cast<void*>(&NativeMarkApply),&g_nativeMarkOriginal);
    LOG("taker35: native hit/mark gate %s",ok?"installed":"NOT installed");
}
bool RejectTakerMark(uintptr_t source,uintptr_t fn,void* params){
    if(!params||!g_director||!engine::IsLive(source)||!engine::IsLive(fn)||endzone::Transitioning())return false;
    const auto name=engine::Name(fn);auto p=reinterpret_cast<uintptr_t>(params);
    // The autonomous mark task may select a player anywhere, but may never apply the mark on sight.
    if((name=="ReceiveExecuteAI"||name=="ReceiveExecute")&&engine::Name(At<uint32_t>(source,ue::obj::Class))=="TakerMarkForDeath_C"){
        auto finish=engine::FindFunctionOn(At<uint32_t>(source,ue::obj::Class),"FinishExecute");int n=otsafety::Params(finish);
        alignas(8) unsigned char out[512]{};
        if(n&&otsafety::Flag(out,finish,"bSuccess",n,true)){engine::ProcessEvent(source,finish,out);return true;}
    }
    if((name=="OnActive"||name=="WhileActive"||name=="OnExecute")&&engine::Name(At<uint32_t>(source,ue::obj::Class))=="GCN_TakerMarkedForDeath_C"){
        auto t=otsafety::FieldOf(fn,"MyTarget","ObjectProperty",4);if(!t)t=otsafety::FieldOf(fn,"Target","ObjectProperty",4);
        auto target=t?mem::ReadOr<uint32_t>(p+t.off):0;
        for(const auto& v:g_players35)if(v.second.object==target&&Same35(v.second)&&!FindMark35(target)){
            auto ret=reflected::Boolean(fn,"ReturnValue",otsafety::Params(fn));if(ret)reflected::Set(ret,p,false);return true;
        }
    }
    if(!g_applyingMark35&&(name=="BP_ApplyGameplayEffectToTarget"||name=="BP_ApplyGameplayEffectSpecToTarget")){
        uintptr_t cls=0;
        auto e=otsafety::FieldOf(fn,"GameplayEffectClass","ClassProperty",4);
        if(e)cls=mem::ReadOr<uint32_t>(p+e.off);
        else if(name=="BP_ApplyGameplayEffectSpecToTarget"){
            auto handle=otsafety::FieldOf(fn,"SpecHandle","StructProperty",8);
            auto st=handle?mem::ReadOr<uint32_t>(handle.prop+0x50):0;
            if(engine::IsLive(st)&&engine::Name(st)=="GameplayEffectSpecHandle"){
                auto spec=mem::ReadOr<uint32_t>(p+handle.off);auto effect=mem::ReadOr<uint32_t>(spec);
                if(engine::IsLive(effect))cls=mem::ReadOr<uint32_t>(effect+ue::obj::Class);
            }
        }
        if(engine::IsLive(cls)&&engine::Name(cls)=="GE_TakerMarkForDeath_C"){
            auto ret=otsafety::FieldOf(fn,"ReturnValue","StructProperty");
            if(ret&&ret.size>=4&&ret.size<=32){std::memset(reinterpret_cast<void*>(p+ret.off),0,ret.size);At<int32_t>(p,ret.off)=-1;return true;}
        }
    }
    return false;
}
static bool ApplyMark35(Mark35& m){
    auto victim=m.victim.object,source=m.source.object;
    auto asc=mem::ReadOr<uint32_t>(victim+PawnAbilitySystem),src=mem::ReadOr<uint32_t>(source+PawnAbilitySystem);
    if(!g_nativeMarkOriginal||!engine::IsA(asc,"AbilitySystemComponent")||!engine::IsA(src,"AbilitySystemComponent"))return false;
    if(!engine::IsLive(g_markClass35))g_markClass35=engine::Load(L"/Game/Abilities/NPC/Taker/GE_TakerMarkForDeath.GE_TakerMarkForDeath_C");
    const auto mark=g_markClass35;if(!engine::IsChildOf(mark,"GameplayEffect"))return false;
    auto cdo=mem::ReadOr<uint32_t>(mark+0xA8);auto duration=otsafety::FieldOf(mark,"DurationPolicy","ByteProperty",1);
    if(!engine::IsLive(cdo)||!duration){LOG("taker35: original mark duration layout unavailable");return false;}
    // Original EGameplayEffectDurationType::Infinite = 1. Only this specific effect uses the new lifetime policy.
    auto apply=engine::FindFunction("/Script/GameplayAbilities.AbilitySystemComponent.BP_ApplyGameplayEffectToSelf");
    auto cls=otsafety::FieldOf(apply,"GameplayEffectClass","ClassProperty",4),level=otsafety::FieldOf(apply,"Level","FloatProperty",4),context=otsafety::FieldOf(apply,"EffectContext","StructProperty",12),ret=otsafety::FieldOf(apply,"ReturnValue","StructProperty");
    if(!context)context=otsafety::FieldOf(apply,"Context","StructProperty",12);
    if(!otsafety::Params(apply)||!cls||!level||!context||!ret||ret.size<4){LOG("taker35: reflected mark apply layout unavailable");return false;}
    alignas(8) unsigned char args[512]{};
    otsafety::Put(args,cls,static_cast<uint32_t>(mark));otsafety::Put(args,level,1.f);
    reinterpret_cast<void*(__thiscall*)(uintptr_t,void*)>(engine::Va(0x1F696E0))(src,args+context.off);
    auto ctx=mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(args)+context.off+4);
    if(!ctx)return false;
    auto add=mem::ReadOr<uint32_t>(mem::ReadOr<uint32_t>(ctx)+8);if(!add||!mem::Readable(add,1))return false;
    reinterpret_cast<void(__thiscall*)(uintptr_t,uintptr_t,uintptr_t)>(add)(ctx,source,source);
    At<uint8_t>(cdo,duration.off)=1;
    At<int32_t>(reinterpret_cast<uintptr_t>(args),ret.off)=-1;
    g_applyingMark35=true;engine::ProcessEvent(asc,apply,args);g_applyingMark35=false;
    m.handle=mem::ReadOr<int32_t>(reinterpret_cast<uintptr_t>(args)+ret.off,-1);
    LOG("taker35: original skull effect application handle=%d",m.handle);return m.handle>=0;
}
static void RemoveMark35(const Mark35& m){
    if(!Same35(m.victim)||m.handle<0)return;
    auto asc=mem::ReadOr<uint32_t>(m.victim.object+PawnAbilitySystem);if(!engine::IsA(asc,"AbilitySystemComponent"))return;
    auto fn=engine::FindFunction("/Script/GameplayAbilities.AbilitySystemComponent.RemoveActiveGameplayEffect");
    auto h=otsafety::FieldOf(fn,"Handle","StructProperty");auto stacks=otsafety::FieldOf(fn,"StacksToRemove","IntProperty",4);
    if(otsafety::Params(fn)&&h&&h.size>=4&&stacks){alignas(8) unsigned char args[512]{};At<int32_t>(reinterpret_cast<uintptr_t>(args),h.off)=m.handle;otsafety::Put(args,stacks,int32_t(-1));engine::ProcessEvent(asc,fn,args);}
    else otsafety::ClearTakerMark(m.victim.object); // only our single tracked mark can exist for this victim
}
static void UpdateMarks35(ULONGLONG now){
    for(size_t i=0;i<g_marks35.size();){
        auto& m=g_marks35[i];
        if(!Living35(m.source)||!Living35(m.victim)){
            RemoveMark35(m);const int id=m.id;
            g_pendingRoamers.erase(std::remove_if(g_pendingRoamers.begin(),g_pendingRoamers.end(),[&](const PendingRoamer& p){return p.group==-id;}),g_pendingRoamers.end());
            LOG("taker35: mark %d ended; further reinforcements canceled (living husks retained)",id);g_marks35.erase(g_marks35.begin()+i);g_nextPopulation=0;continue;
        }
        if(!m.attempted){m.attempted=true;m.noticeUntil=now+8000;if(!ApplyMark35(m))LOG("taker35: original effect not applied; horde tracking remains active");}
        if(!m.notified&&now<m.noticeUntil){
            auto local=engine::LocalPlayerController();
            if(engine::IsLive(local)&&engine::PawnOf(local)==m.victim.object)
                m.notified=otsafety::FixedNotice<3>(local);
            else for(auto pc:net::JoinedControllers())if(engine::PawnOf(pc)==m.victim.object){m.notified=otsafety::FixedNotice<3>(pc);break;}
        }
        ++i;
    }
}
bool TakerNoticeVisible35(){if(g_marks35.empty())return false;auto m=FindMark35(engine::PawnOf(engine::LocalPlayerController()));return m&&!m->notified&&GetTickCount64()<m->noticeUntil;}
static void ObserveSmasher40(ULONGLONG now);
void UpdateGoals() {
    ULONGLONG now = GetTickCount64();
    if (!game::g_on.director){g_goalSweep=false;g_goalCursor=0;g_alarmDrives33.clear();return;}
    UpdateAlarmDrives33(now);
    if(now>=g_nextMark35){g_nextMark35=now+100;g_directorThread35=GetCurrentThreadId();g_players35.clear();
        for(auto p:net::PlayerPawns())if(engine::IsLive(p))g_players35.push_back({mem::ReadOr<uint32_t>(p+PawnAbilitySystem),Identity35(p)});
        ObserveSmasher40(now);
        UpdateMarks35(now);
    }
    if(!g_goalSweep){
        if(now<g_nextGoals)return;
        g_nextGoals=now+kGoalUpdateMs;g_goalSweep=true;g_goalCursor=0;
        g_goalOnPlayer=g_goalOnAtlas=g_goalIdle=0;
    }
    // Every player in the zone (co-op: the host's pawn and the joined players'); each husk goes for the nearest.
    struct Player {
        uintptr_t pawn;
        float at[3];
    };
    std::vector<Player> players;
    for (const auto& entry : g_players35) {
        if(!Same35(entry.second))continue;
        Player p{ entry.second.object };
        if (Alive(p.pawn, p.at)) players.push_back(p);
    }
    const bool outpost=game::Outpost();
    uintptr_t atlasGoal = objectives::DefenseTarget();
    if(!atlasGoal&&!outpost)atlasGoal=objectives::MissionDefenseTarget(now);
    float atlasAt[3];
    bool atlasKnown = atlasGoal && engine::Location(atlasGoal, atlasAt);
    auto& onPlayer=g_goalOnPlayer;auto& onAtlas=g_goalOnAtlas;auto& idle=g_goalIdle;
    // Keep the 500ms scheduling cadence but distribute controller work over frames.
    size_t i=g_goalCursor;int retries=0;
    LARGE_INTEGER sliceStart{},sliceNow{},sliceFreq{};QueryPerformanceCounter(&sliceStart);QueryPerformanceFrequency(&sliceFreq);
    for (int work=0;i<g_husks.size()&&work<ot40::GoalWork;++work) {
        if(work){QueryPerformanceCounter(&sliceNow);if(sliceFreq.QuadPart>0&&(sliceNow.QuadPart-sliceStart.QuadPart)*1000.0>=sliceFreq.QuadPart*ot40::GoalBudgetMs)break;}
        uintptr_t controller = g_husks[i].controller;
        if (!engine::IsLive(controller) || At<int32_t>(controller, ObjectName) != g_husks[i].name ||
            At<int32_t>(controller, ObjectNameNumber) != g_husks[i].number) {
            const auto& lost=g_husks[i];
            if(lost.taker&&(!engine::IsLive(lost.trackedPawn)||At<uint8_t>(lost.trackedPawn,PawnIsDying)))
                g_takerCooldown40.Removed(now,ot40::TakerRespawnMs);
            g_husks.erase(g_husks.begin() + i);
            continue;
        }
        bool guard = g_husks[i].guard, roamer = g_husks[i].roamer;
        Husk& husk = g_husks[i];
        i++;
        uintptr_t pawn = At<uint32_t>(controller, ControllerMyFortPawn);
        float at[3];
        if (!Alive(pawn, at)) {
            // Dead controllers must not consume the goal budget forever. Retain a live pawn that is only temporarily unlocated.
            if(!engine::IsLive(pawn)||At<uint8_t>(pawn,PawnIsDying)){
                if(husk.taker)g_takerCooldown40.Removed(now,ot40::TakerRespawnMs);
                g_husks.erase(g_husks.begin()+--i);
            }
            continue;
        }
        const bool night=g_night&&!outpost;
        uintptr_t current = At<uint32_t>(controller, ControllerGoalActor);
        // The nearest player; the one it is chasing counts as nearer within the give-up range, so it doesn't flip.
        uintptr_t player = 0;
        float toPlayer = 0.0f, best = 0.0f;
        for (const Player& p : players) {
            float d = Distance(at, p.at), score = p.pawn == current && d < otnight::Range(roamer ? kRoamerGiveUp : kGiveUpRange,night) ? 0.0f : d;
            if (!player || score < best) {
                player = p.pawn;
                best = score;
                toPlayer = d;
            }
        }
        uintptr_t goal = 0;
        if((husk.taker||husk.smasher) && player) goal=player; // Special enemies pursue across the entire zone.
        else if(husk.alarm&&husk.group<0&&(goal=MarkGoal35(husk.group))){float markAt[3];if(Alive(goal,markAt)){player=goal;toPlayer=Distance(at,markAt);}
        }
        else if (!guard && atlasGoal && !husk.alarm) goal=atlasGoal;
        else if (roamer) {
            if (player && (ot21::AlarmPursues(husk.alarm,!g_alarmLocations.empty(),toPlayer,kRoamerFar) || (husk.regular && AlarmNear(at)) || toPlayer < otnight::Range(kRoamerNotice,night) || (current == player && toPlayer < otnight::Range(kRoamerGiveUp,night)))) goal = player;
        } else if (!guard && outpost && atlasGoal) goal=atlasGoal; // attack the actual activated defense, regardless of distance
        else if (player && (toPlayer < otnight::Range(kChaseRange,night) || (current == player && toPlayer < otnight::Range(kGiveUpRange,night)))) goal = player;
        else if (guard) goal = 0;  // back to waiting where it is
        else if (atlasGoal && (!atlasKnown || Distance(at, atlasAt) < kAtlasPullRange)) goal = atlasGoal;
        else if (player && toPlayer < otnight::Range(kGiveUpRange,night)) goal = player;
        if (!goal) idle++;
        else if (goal == player) onPlayer++;
        else onAtlas++;
        // Ground AI shares the same recovery path whenever it has an actual target.
        // Takers retain the native flying behavior; never force them into walking mode.
        if(!husk.taker && (husk.alarm || goal || husk.alarmWatch.initialized)){
            if(husk.trackedPawn!=pawn)continue;
            float goalAt[3];
            const float distanceToGoal=goal&&engine::Location(goal,goalAt)?Distance(at,goalAt):toPlayer;
            const float recoveryRange=(husk.regular||husk.smasher||husk.alarm)?otalarm32::CombatCm:1800.f;
            // Alarm controllers need the actual native wake path even on their first assignment.
            // Do not clear an unchanged goal: it makes the native AI eligible for sleep again.
            const bool changed=goal!=current;
            auto w=husk.alarmWatch;
            const int32_t alarmName=husk.name,alarmNumber=husk.number;
            auto storeWatch=[&](){if(i&&i<=g_husks.size()){
                auto& h=g_husks[i-1];if(h.controller==controller&&h.trackedPawn==pawn&&h.name==alarmName&&h.number==alarmNumber)h.alarmWatch=w;
            }};
            if(changed)SetGoal(controller,goal);
            if(!goal){const bool checked=w.speedChecked;otalarm32::Reset(w);w.speedChecked=checked;storeWatch();continue;}
            if(!engine::IsLive(controller)||!engine::IsLive(goal)||!engine::IsLive(pawn))continue;
            if(changed){const bool speedChecked=w.speedChecked;otalarm32::Reset(w);w.speedChecked=speedChecked;}
            if(w.initialWakePending||otalarm32::SampleDue(w,now)){
                otalarm32::Sample(w,now,at);
                // No reflection or controller RPCs for a healthy moving pawn.
                if(!w.initialWakePending&&(now<w.nextAction||distanceToGoal<=recoveryRange||now-w.stationarySince<otalarm32::StalledMs)){storeWatch();continue;}
                if(retries>=1||now<g_nextRecovery41){storeWatch();continue;}
                auto info=AlarmInfo(pawn,controller);
                auto action=otalarm32::Decide(w,now,distanceToGoal,info.sleeping,info.status,info.movement);
                // Bound expensive recovery: one pawn per AI slice. Initial wake also submits a path.
                if(action!=otalarm32::Action::None&&retries<1){
                    ++retries;g_nextRecovery41=now+ot41::RecoveryMs;bool submitted=false,grounded=false,speed=false;int result=-1;float values[3]={-1,-1,-1};
                    if(action==otalarm32::Action::Initialize||action==otalarm32::Action::Repair){
                        if(engine::IsLive(pawn)&&engine::IsLive(controller)&&(info.sleeping||action==otalarm32::Action::Initialize))submitted=WakeAlarmHusk(pawn,controller,info);
                        if(engine::IsLive(pawn)&&engine::IsLive(controller))AlarmEnableMovement(pawn,controller,info);
                        if(engine::IsLive(pawn)&&engine::IsLive(controller)){
                            speed=AlarmRestoreSpeed(pawn,values,!w.speedChecked);if(speed||values[0]>0||values[1]>0||values[2]>0)w.speedChecked=true;
                            if(action==otalarm32::Action::Repair)grounded=AlarmGroundedWalking(pawn,info,at);
                        }
                    }
                    if(engine::IsLive(pawn)&&engine::IsLive(controller)&&engine::IsLive(goal)){
                        if(action==otalarm32::Action::Repair)AlarmStopPath(controller);
                        if(action==otalarm32::Action::Repair&&engine::IsLive(controller)&&info.brain&&info.sleeping&&w.recoveries==2){
                            auto brain=info.brain;auto restart=engine::FindFunctionOn(At<uint32_t>(brain,ue::obj::Class),"RestartLogic");
                            if(engine::IsLive(brain)&&restart&&mem::ReadOr<int32_t>(restart+0x28,-1)==0){engine::ProcessEvent(brain,restart,nullptr);if(engine::IsLive(controller)&&engine::IsLive(goal)){SetGoal(controller,0);if(engine::IsLive(controller)&&engine::IsLive(goal))SetGoal(controller,goal);}}
                        }
                        if(!info.brain&&action==otalarm32::Action::Repair&&engine::IsLive(controller)&&engine::IsLive(pawn)){
                            auto tree=mem::ReadOr<uint32_t>(pawn+AIPawnBehaviorTree);auto run=engine::FindFunction("/Script/AIModule.AIController.RunBehaviorTree");
                            if(engine::IsA(tree,"BehaviorTree")&&run){struct {uint32_t tree;bool ok;uint8_t pad[3];} p{static_cast<uint32_t>(tree),false,{}};engine::ProcessEvent(controller,run,&p);if(p.ok&&engine::IsLive(controller)&&engine::IsLive(goal)){SetGoal(controller,0);if(engine::IsLive(controller)&&engine::IsLive(goal))SetGoal(controller,goal);}}
                        }
                        // MoveToActor must run even for a path falsely reporting Moving. Never
                        // reissue it for a pawn which is actually making horizontal progress.
                        if(distanceToGoal>recoveryRange&&engine::IsLive(controller)&&engine::IsLive(goal)){
                            const bool useLocation=action==otalarm32::Action::Repair&&w.recoveries>=2&&w.recoveries%2==0;
                            bool moved=useLocation?AlarmMoveLocation(controller,goal,result):AlarmMove(controller,goal,result);
                            // A failed path is retried by the next watchdog recovery, not a second synchronous path in this frame.
                            submitted=submitted||moved;
                            if(husk.regular&&goal==player&&action==otalarm32::Action::Repair&&w.recoveries>=1)submitted=ArmAlarmDrive33(pawn,controller,goal,info,now)||submitted;
                        }
                    }
                    otalarm32::Acted(w,now,action);
                    static ULONGLONG nextAlarmLog=0;if(now>=nextAlarmLog){nextAlarmLog=now+1000;
                        LOG("alarm32: %s action=%d sleep=%d mode=%d path=%d brain=%d submitted=%d result=%d range=%.0f speeds=%.0f/%.0f/%.0f speedRepair=%d groundRepair=%d",engine::Name(pawn).c_str(),static_cast<int>(action),info.sleeping,info.movement,info.status,info.brain!=0,submitted,result,distanceToGoal,values[0],values[1],values[2],speed,grounded);}
                }
            }
            storeWatch();
            continue;
        }
        const bool changed=goal!=current;
        if(husk.taker&&!husk.speedTuned&&engine::IsLive(pawn)){
            // Apply once to initialized movement attributes, not per tick or per re-possession.
            auto movement=mem::ReadOr<uint32_t>(pawn+0x75C);
            if(engine::IsA(movement,"FortMovementSet")&&engine::IsA(mem::ReadOr<uint32_t>(pawn+PawnAbilitySystem),"AbilitySystemComponent")){
                auto cls=At<uint32_t>(movement,ue::obj::Class);float speeds[3]{};bool ready=true;
                const char* names[]={"WalkSpeed","RunSpeed","SprintSpeed"};
                for(int n=0;n<3;++n){auto f=otsafety::FieldOf(cls,names[n],"FloatProperty",4);speeds[n]=f?mem::ReadOr<float>(movement+f.off):0.f;ready=ready&&std::isfinite(speeds[n])&&speeds[n]>0.f;}
                if(ready){
                    husk.speedTuned=true;
                    for(int n=0;n<3;++n)player::SetAttribute(pawn,"/Script/FortniteGame.FortMovementSet",names[n],ot40::FasterTaker(speeds[n]));
                    // Flight uses the native movement component, not just ground speeds.
                    if(engine::IsLive(pawn)){
                        const auto f=otsafety::FieldOf(At<uint32_t>(pawn,ue::obj::Class),"CharacterMovement","ObjectProperty",4);
                        auto component=f?mem::ReadOr<uint32_t>(pawn+f.off):0;
                        if(engine::IsA(component,"CharacterMovementComponent")){
                            const auto fly=otsafety::FieldOf(At<uint32_t>(component,ue::obj::Class),"MaxFlySpeed","FloatProperty",4);
                            if(fly){auto& speed=At<float>(component,fly.off);speed=ot40::FasterTaker(speed);}
                        }
                    }
                }
            }
        }
        const bool wakeTaker=husk.taker&&goal&&(changed||!husk.takerWake);
        if(wakeTaker)husk.takerWake=true;
        if(!changed&&!wakeTaker)continue;
        if(changed)SetGoal(controller,goal);
        if(wakeTaker&&engine::IsLive(pawn)&&engine::IsLive(controller)){
            // Wake the AI controller once on acquisition; retain native flying/melee behavior.
            auto info=AlarmInfo(pawn,controller);WakeAlarmHusk(pawn,controller,info);
        }
        if (g_goalsLogged < 4) {
            g_goalsLogged++;
            LOG("director: %s (%s, %d abilities) -> goal %s, %.0f away; now %s (perception %s, blackboard %s, key %d)",
                engine::Name(controller).c_str(), engine::Name(pawn).c_str(), AbilityCount(pawn), engine::Name(goal).c_str(),
                goal == player ? toPlayer : 0.0f, engine::Name(At<uint32_t>(controller, ControllerGoalActor)).c_str(),
                engine::Describe(At<uint32_t>(controller, ControllerPerception)).c_str(),
                engine::Name(At<uint32_t>(controller, ControllerBlackboard)).c_str(), At<uint8_t>(controller, ControllerGoalActorKey));
        }
    }
    g_goalCursor=i;
    if(i<g_husks.size())return;
    g_goalSweep=false;g_goalCursor=0;
    if (now >= g_nextSummary && onPlayer + onAtlas + idle > 0) {
        g_nextSummary = now + kGoalSummaryMs;
        LOG("director: %d husk(s): %d after the player, %d on the Atlas, %d idle (night=%d)", onPlayer + onAtlas + idle, onPlayer,
            onAtlas, idle,g_night);
    }
}

void ListHusks() {
    LOG("director: %zu husk(s) followed; Atlas %s", g_husks.size(), engine::Describe(atlas::Goal()).c_str());
    for (auto& husk : g_husks) {
        uintptr_t controller = husk.controller;
        if (!engine::IsLive(controller)) continue;
        uintptr_t pawn = At<uint32_t>(controller, ControllerMyFortPawn), goal = At<uint32_t>(controller, ControllerGoalActor);
        float at[3] = {}, goalAt[3] = {};
        bool alive = Alive(pawn, at);
        bool located = goal && engine::Location(goal, goalAt);
        LOG("  %s: %s%s %s at (%.0f, %.0f, %.0f), %d abilities, goal %s%s", engine::Name(controller).c_str(),
            engine::Name(pawn).c_str(), husk.guard ? " (chest guardian)" : "", alive ? "alive" : "dead/gone", at[0], at[1],
            at[2], pawn ? AbilityCount(pawn) : -1, engine::Name(goal).c_str(),
            located ? (" " + std::to_string(static_cast<int>(Distance(at, goalAt))) + " away").c_str() : "");
        if(husk.alarm&&alive&&husk.trackedPawn==pawn){auto a=AlarmInfo(pawn,controller);LOG("    alarm32: sleeping=%d movement=%d path=%d brain=%d wakePending=%d recoveries=%u",a.sleeping,a.movement,a.status,a.brain!=0,husk.alarmWatch.initialWakePending,husk.alarmWatch.recoveries);}
    }
}

namespace {
// The enemy blueprints under /Game/Characters/Enemies/, by a short name for `spawnhusk`.
struct HuskKind {
    const char* name;
    const wchar_t* folder;
    const wchar_t* asset;
};
const HuskKind kHuskKinds[] = {
    { "husk", L"Husk", L"HuskPawn" },
    { "fire", L"Husk", L"HuskPawn_Fire" },
    { "ice", L"Husk", L"HuskPawn_Ice" },
    { "lightning", L"Husk", L"HuskPawn_Lightning" },
    { "pitcher", L"Husk", L"HuskPawn_Pitcher" },
    { "husky", L"Husk", L"HuskPawn_Husky" },
    { "husky_fire", L"Husk", L"HuskPawn_Husky_Fire" },
    { "husky_ice", L"Husk", L"HuskPawn_Husky_Ice" },
    { "husky_lightning", L"Husk", L"HuskPawn_Husky_Lightning" },
    { "dwarf", L"Husk", L"HuskPawn_Dwarf" },
    { "dwarf_fire", L"Husk", L"HuskPawn_Dwarf_Fire" },
    { "dwarf_ice", L"Husk", L"HuskPawn_Dwarf_Ice" },
    { "dwarf_lightning", L"Husk", L"HuskPawn_Dwarf_Lightning" },
    { "beehive", L"Husk", L"HuskPawn_Beehive" },
    { "bombshell", L"Husk", L"HuskPawn_Bombshell" },
    { "poison", L"Husk", L"HuskPawn_Bombshell_Poison" },
    { "sploder", L"Husk", L"HuskPawn_Sploder" },
    { "trashman", L"Husk", L"HuskPawn_Trashman" },
    { "blaster", L"Husk", L"BlasterPawn" },
    { "flinger", L"Flinger", L"FlingerPawn" },
    { "smasher", L"Smasher", L"SmasherPawn" },
    { "smasher_fire", L"Smasher", L"SmasherPawn_Fire" },
    { "smasher_ice", L"Smasher", L"SmasherPawn_Ice" },
    { "smasher_lightning", L"Smasher", L"SmasherPawn_Lightning" },
    { "smasher_boss", L"Smasher", L"SmasherPawn_Boss" },
    { "taker", L"Taker", L"TakerPawn" },
    { "troll", L"Thief", L"TrollPawn" },
    { "werewolf", L"Transylvania/Werewolf", L"WerewolfPawn" },
};
constexpr float kSpawnAhead = 600.0f, kSpawnSpacing = 150.0f, kSpawnLift = 50.0f;
constexpr int kMaxSpawnCount = 10;
}  // namespace

namespace { bool OnNavigation(const float* point,float* out); static bool FlatFootprintProbe34(const float* center,float radius,unsigned index); }
void SpawnHusk(const std::string& arg) {
    size_t space = arg.find(' ');
    std::string type = arg.substr(0, space);
    int count = space == std::string::npos ? 1 : atoi(arg.c_str() + space + 1);
    count = count < 1 ? 1 : count > kMaxSpawnCount ? kMaxSpawnCount : count;
    PrepareElement35();
    if(const char* mapped=ot35::Kind(type,g_element35))type=mapped;
    if(type=="taker"&&!g_takerCooldown40.Ready(GetTickCount64())){LOG("taker40: replacement cooldown active");return;}
    const HuskKind* kind = nullptr;
    std::string names;
    for (auto& k : kHuskKinds) {
        if (type == k.name) kind = &k;
        names += std::string(" ") + k.name;
    }
    if (!kind) {
        LOG("director: spawnhusk <type> [count], %d at most; types:%s", kMaxSpawnCount, names.c_str());
        return;
    }
    uintptr_t pawn = engine::PawnOf(engine::LocalPlayerController());
    float at[3];
    if (!Alive(pawn, at)) {
        LOG("director: spawnhusk needs the player's pawn in a zone");
        return;
    }
    std::wstring path = std::wstring(L"/Game/Characters/Enemies/") + kind->folder + L"/Blueprints/" + kind->asset + L"." +
                        kind->asset + L"_C";
    uintptr_t cls = engine::Load(path);
    if (!engine::IsChildOf(cls, "FortAIPawn")) {
        LOG("director: %ls is not a husk class (%s)", path.c_str(), engine::Describe(cls).c_str());
        return;
    }
    // In a row across the player's view, kSpawnAhead in front, facing the player.
    float forward[3] = {};
    engine::ProcessEvent(pawn, engine::FindFunction("/Script/Engine.Actor.GetActorForwardVector"), forward);
    float length = std::sqrt(forward[0] * forward[0] + forward[1] * forward[1]);
    if (length < 0.01f) forward[0] = 1.0f, forward[1] = 0.0f, length = 1.0f;
    forward[0] /= length;
    forward[1] /= length;
    float rotation[3] = { 0.0f, std::atan2(-forward[1], -forward[0]) * 57.2957795f, 0.0f };
    uintptr_t spawnController = engine::FindFunction("/Script/Engine.Pawn.SpawnDefaultController");
    int spawned = 0;
    for (int i = 0; i < count; i++) {
        float side = (i - (count - 1) * 0.5f) * kSpawnSpacing;
        float location[3] = { at[0] + forward[0] * kSpawnAhead - forward[1] * side,
                              at[1] + forward[1] * kSpawnAhead + forward[0] * side, at[2] + kSpawnLift };
        float floor[3];if(!OnNavigation(location,floor)||!otsafety::GroundSupport(floor,true,0,otsurvival34::MinUpNormal))continue;
        bool safe=true;const float radius=(std::max)(otsurvival34::MinProbeRadius,1.35f*otsafety::SpawnRadius(cls,90.f));
        for(unsigned j=0;j<otsurvival34::ProbeCount&&safe;++j)safe=FlatFootprintProbe34(floor,radius,j);
        if(!safe)continue;floor[2]+=otsafety::SpawnHalfHeight(cls,92.f)+3.f;
        uintptr_t husk=engine::SpawnActorAt(cls,0,floor,rotation,4 /* DontSpawnIfColliding */);
        if (!husk) continue;
        engine::ProcessEvent(husk, spawnController, nullptr);  // an AI controller possesses it, as SpawnAIFromClass does
        spawned++;
    }
    LOG("director: spawned %d of %d %s (%ls)", spawned, count, kind->name, kind->asset);
}

namespace {
// Husk groups out on the map. The director's own patrols (OnStartSpawningPATrolls, switched on in StartAmbient) start
// but never place a husk in this build, so a zone had none outside the chests' guardians and the Atlas's waves. Groups
// are placed here instead: on the navmesh, somewhere a player could walk to, out of every player's sight range, more
// of them with more players. A group waits where it is until a player comes within kRoamerNotice, then hunts them
// (UpdateGoals); all groups stay across the zone until killed or normal mission teardown. Mostly
// plain husks, with pitchers, huskies, dwarfs, beehives, sploders and bombshells; now and then an elemental group,
// a smasher or a blaster. Only kinds whose behavior tree goes for the goal given here (BT_HuskBase, BT_HuskRanged,
// BT_Smasher): the flinger's BT_Flinger circles its goal-manager assignment and throws the husks around it, which
// nothing hands out here, so a flinger on its own stood still even with a player beside it; the taker's BT_Taker
// wasn't seen to attack either. (The troll and the werewolf come without abilities in this build; the boss smasher
// isn't used.)
struct RoamerGroup {
    int weight;
    const char* pool[5];  // each member is drawn from these (a null entry ends the pool)
    int minSize, maxSize;
};
const RoamerGroup kRoamerGroups[] = {
    { 36, { "husk", "husk", "husk", "pitcher" }, 2, 4 },
    { 18, { "husk", "husky", "dwarf", "pitcher", "beehive" }, 2, 3 },
    { 12, { "husk", "sploder", "bombshell", "poison", "trashman" }, 2, 3 },
    { 7, { "fire", "husky_fire", "dwarf_fire" }, 1, 3 },
    { 7, { "ice", "husky_ice", "dwarf_ice" }, 1, 3 },
    { 7, { "lightning", "husky_lightning", "dwarf_lightning" }, 1, 3 },
    { 5, { "smasher", "smasher_fire", "smasher_ice", "smasher_lightning" }, 1, 1 },
    { 3, { "blaster" }, 1, 2 },
    { 2, { "taker" }, 1, 1 }, // experimental: class exists, its attack behavior still needs validation
};
constexpr int kAlarmRoamersMax = othorde::MaxAlive;
constexpr ULONGLONG kRoamerFirstMs = otambient::FirstMs, kRoamerGroupMs = otambient::GroupMs;
// Alarm-relative ring is reserved for car-alarm spawns.
constexpr float kRoamerSpawnMin = 3500.0f, kRoamerSpawnNear = 4000.0f, kRoamerSpawnFar = 7000.0f, kRoamerMemberSpacing = 160.0f;
constexpr float kRoamerProjectXY = 400.0f, kRoamerProjectZ = 900.0f, kRoamerLift = 92.0f;
constexpr int kRoamerTries = 12;
uint32_t g_random = 0;
// One small batch per zone, on verified navmesh points. These are native item pickups,
// not the original specialized BluGlo clusters (the original manager's spawn logic remains absent).


uint32_t Random(uint32_t below) {
    if (!g_random) g_random = static_cast<uint32_t>(GetTickCount64()) | 1;
    g_random = g_random * 1664525u + 1013904223u;
    return below ? (g_random >> 8) % below : 0;
}

uintptr_t KindClass(const char* name) {
    auto cached=g_kindClasses.find(name);
    if(cached!=g_kindClasses.end()&&engine::IsLive(cached->second)) return cached->second;
    for (auto& k : kHuskKinds) {
        if (std::string(name) != k.name) continue;
        std::wstring path = std::wstring(L"/Game/Characters/Enemies/") + k.folder + L"/Blueprints/" + k.asset + L"." + k.asset + L"_C";
        uintptr_t cls = engine::Load(path);
        if(engine::IsChildOf(cls,"FortAIPawn")){g_kindClasses[name]=cls;return cls;}
        return 0;
    }
    return 0;
}

} // namespace
static void PrepareElement35(){
    if(net::IsClient()||game::Tutorial()||game::Outpost())return;
    auto world=engine::World();if(!world||g_elementWorld35==world)return;
    g_directorThread35=GetCurrentThreadId();g_elementWorld35=world;
    if(!engine::IsLive(g_markClass35))g_markClass35=engine::Load(L"/Game/Abilities/NPC/Taker/GE_TakerMarkForDeath.GE_TakerMarkForDeath_C");
    std::vector<ot35::Element> available;
    for(unsigned i=0;i<4;++i){auto e=static_cast<ot35::Element>(i);bool valid=true;
        for(auto kind:{"husk","husky","dwarf","smasher"})if(!KindClass(ot35::Kind(kind,e)))valid=false;
        if(valid)available.push_back(e);
    }
    g_element35=available.empty()?ot35::Element::Normal:available[Random(static_cast<uint32_t>(available.size()))];
    g_elementClasses35.clear();
    for(const auto& kind:kHuskKinds){const char* mapped=ot35::Kind(kind.name,g_element35);if(!mapped)continue;
        auto from=KindClass(kind.name),to=KindClass(mapped);if(from&&to)g_elementClasses35[from]=to;}
    LOG("element35: mission element=%s (available %zu, native class mappings %zu)",ot35::Name(g_element35),available.size(),g_elementClasses35.size());
}
using WorldSpawn35=uintptr_t(__thiscall*)(uintptr_t,uintptr_t,const void*,const void*);
static void* g_spawnOriginal35=nullptr;
// Keep the fast path independent of controller possession and ambient population limits.
static ot35::Identity g_smasherWorld39{},g_smasher39{};
static bool g_smasherSpawning39=false;
static std::unordered_map<uintptr_t,std::pair<int32_t,bool>> g_smasherClasses40;
static ULONGLONG g_smasherNextLog39=0;
static bool SmasherClassUncached40(uintptr_t cls){
    for(int depth=0;cls&&depth<32;++depth){
        const auto name=engine::Name(cls);
        if(name=="SmasherPawn_C"||name=="SmasherPawn_Fire_C"||name=="SmasherPawn_Ice_C"||
           name=="SmasherPawn_Lightning_C"||name=="SmasherPawn_Boss_C")return true;
        if(name=="FortAIPawn"||name=="Actor"||name=="Object")break;
        cls=mem::ReadOr<uint32_t>(cls+ue::strct::Super);
    }
    return false;
}
static bool SmasherClass39(uintptr_t cls){
    if(!cls)return false;
    const auto name=mem::ReadOr<int32_t>(cls+ue::obj::Name,-1);
    auto found=g_smasherClasses40.find(cls);
    if(found!=g_smasherClasses40.end()&&found->second.first==name)return found->second.second;
    const bool match=SmasherClassUncached40(cls);
    g_smasherClasses40[cls]={name,match};return match;
}
static bool SmasherLiving39(uintptr_t pawn){
    return engine::IsLive(pawn)&&!At<uint8_t>(pawn,PawnIsDying)&&
           SmasherClass39(At<uint32_t>(pawn,ue::obj::Class));
}
static void ObserveSmasher40(ULONGLONG now){
    if(g_smasherWorld39==Identity35(engine::World())&&g_smasher39.object&&(!Same35(g_smasher39)||!SmasherLiving39(g_smasher39.object))){
        g_smasher39={};g_smasherCooldown40.Removed(now,ot40::SmasherRespawnMs);
        LOG("smasher40: slot released; replacement in 90 seconds");
    }
}
static bool SmasherOccupied39(uintptr_t world){
    if(Same35(g_smasher39)&&SmasherLiving39(g_smasher39.object))return true;
    if(g_smasher39.object) {
        g_smasher39={};
        g_smasherCooldown40.Removed(GetTickCount64(),ot40::SmasherRespawnMs);
    }
    if(!g_smasherCooldown40.Ready(GetTickCount64()))return true;
    // Reconcile world actors whenever the slot becomes empty, including placed/streamed
    // actors and unpossessed pawns. No global UObject scan and no forced despawns.
    const auto base=engine::FindClass("/Script/FortniteGame.FortAIPawn");
    if(!base)return true; // fail closed rather than allow an unaccounted second Smasher
    engine::TArray all{};
    reinterpret_cast<void(__cdecl*)(uintptr_t,uintptr_t,engine::TArray*)>(engine::Va(0x016B4FB0))(world,base,&all);
    for(int32_t i=0;all.data&&i<all.num;++i){
        auto pawn=mem::ReadOr<uint32_t>(all.data+i*4);
        if(SmasherLiving39(pawn)){g_smasher39=Identity35(pawn);break;}
    }
    engine::Free(reinterpret_cast<void*>(all.data));
    return g_smasher39.object!=0;
}
// Per-world native spawn budget; includes all supported hostile families and placed/possessed pawns.
static ot35::Identity g_populationWorld41{};
static std::vector<ot35::Identity> g_population41;
static unsigned g_reserved41=0;
static ULONGLONG g_nextPrune41=0,g_nextCapLog41=0;
struct EnemyClass41 {int32_t name,index;bool hostile;};
static std::unordered_map<uintptr_t,EnemyClass41> g_enemyClasses41;
static bool EnemyClass41Match(uintptr_t cls){
    if(!cls)return false;
    auto name=mem::ReadOr<int32_t>(cls+ue::obj::Name,-1),index=mem::ReadOr<int32_t>(cls+ue::obj::Index,-1);
    auto found=g_enemyClasses41.find(cls);
    if(found!=g_enemyClasses41.end()&&found->second.name==name&&found->second.index==index)return found->second.hostile;
    const auto key=cls;bool hostile=false;
    if(engine::IsChildOf(cls,"FortAIPawn")){
        for(int depth=0;cls&&depth<32;++depth){
            auto n=engine::Name(cls);
            for(auto prefix:{"HuskPawn","BlasterPawn","FlingerPawn","SmasherPawn","TakerPawn","TrollPawn","WerewolfPawn"})
                if(n.find(prefix)==0){hostile=true;break;}
            if(hostile||n=="FortAIPawn")break;
            cls=mem::ReadOr<uint32_t>(cls+ue::strct::Super);
        }
    }
    g_enemyClasses41[key]={name,index,hostile};return hostile;
}
static void SyncPopulation41(uintptr_t world){
    const auto id=Identity35(world);
    if(id==g_populationWorld41)return;
    g_populationWorld41=id;g_population41.clear();g_enemyClasses41.clear();g_reserved41=0;g_nextPrune41=g_nextCapLog41=0;
}
static void RememberEnemy41(uintptr_t pawn){
    if(!engine::IsLive(pawn)||!EnemyClass41Match(At<uint32_t>(pawn,ue::obj::Class)))return;
    SyncPopulation41(engine::World());
    const auto id=Identity35(pawn);
    if(id.object&&std::find(g_population41.begin(),g_population41.end(),id)==g_population41.end())g_population41.push_back(id);
}
static int WorldAvailable41(bool roaming){
    SyncPopulation41(engine::World());
    const auto now=GetTickCount64();
    if(now>=g_nextPrune41){
        g_nextPrune41=now+500;
        g_population41.erase(std::remove_if(g_population41.begin(),g_population41.end(),[](const ot35::Identity& id){return !Same35(id)||At<uint8_t>(id.object,PawnIsDying);}),g_population41.end());
    }
    return ot41::Available(static_cast<int>(g_population41.size()),static_cast<int>(g_reserved41),g_night,roaming);
}
static uintptr_t __fastcall SpawnElement35(uintptr_t world,void*,uintptr_t cls,const void* transform,const void* parameters){
    // Native transform overload is shared by ordinary spawn paths. Do not substitute explicit actor templates.
    if(world==g_elementWorld35&&g_directorThread35&&GetCurrentThreadId()==g_directorThread35&&!net::IsClient()&&!endzone::Transitioning()){
        auto it=g_elementClasses35.find(cls);
        if(it!=g_elementClasses35.end()&&engine::IsLive(it->second)&&parameters&&mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(parameters)+8)==0)cls=it->second;
    }
    auto original=reinterpret_cast<WorldSpawn35>(g_spawnOriginal35);
    // All five Smasher variants share one living slot in the authoritative world.
    // Use the effective class after elemental substitution, including inherited variants.
    if(!world||!cls||world!=engine::World()||endzone::ReturnLoading()||net::IsClient())return original(world,cls,transform,parameters);
    if(!g_directorThread35||GetCurrentThreadId()!=g_directorThread35)return original(world,cls,transform,parameters);
    // Takers also respect the replacement delay on native encounter requests.
    if(!g_takerCooldown40.Ready(GetTickCount64())&&engine::IsChildOf(cls,"FortAIPawn")&&engine::Name(cls).find("TakerPawn")!=std::string::npos)return 0;
    // Only apply to authoritative current-world hostile pawns; never to allies or objects.
    const bool counted=game::g_on.director&&world==engine::World()&&!endzone::Transitioning()&&EnemyClass41Match(cls);
    if(counted&&!WorldAvailable41(g_spawningRoamers)){
        const auto now=GetTickCount64();if(now>=g_nextCapLog41){g_nextCapLog41=now+5000;LOG("population41: spawn deferred at shared cap (%zu living, %d max, roaming=%d)",g_population41.size(),ot41::SpawnCap(g_night,g_spawningRoamers),g_spawningRoamers);}
        return 0;
    }
    auto spawnCounted=[&](){
        const auto id=g_populationWorld41;
        if(counted)++g_reserved41;
        auto pawn=original(world,cls,transform,parameters);
        if(counted&&world==engine::World()&&id==g_populationWorld41){if(g_reserved41)--g_reserved41;RememberEnemy41(pawn);}
        return pawn;
    };
    if(!SmasherClass39(cls))return spawnCounted();
    const auto worldId=Identity35(world);
    if(!(g_smasherWorld39==worldId)){
        g_smasherWorld39=worldId;g_smasher39={};g_smasherNextLog39=0;g_smasherCooldown40={};g_smasherClasses40.clear();
    }
    if(g_smasherSpawning39||SmasherOccupied39(world)){
        const auto now=GetTickCount64();
        if(now>=g_smasherNextLog39){LOG("smasher40: spawn blocked (living slot occupied or cooldown active)");g_smasherNextLog39=now+5000;}
        return 0;
    }
    // Reserve before entering native SpawnActor: construction can itself trigger spawning.
    g_smasherSpawning39=true;
    auto pawn=spawnCounted();
    g_smasherSpawning39=false;
    if(engine::IsLive(pawn))g_smasher39=Identity35(pawn);
    return pawn;
}
static void InstallElementSpawn35(){
    static const unsigned char start[]={0x55,0x8b,0xec,0x83,0xe4,0xf0},ret[]={0xc2,0x0c,0x00};
    if(!g_spawnOriginal35){bool ok=Matches(0x1753921,ret,sizeof(ret))&&hook::Install(engine::Va(0x1752d70),start,sizeof(start),reinterpret_cast<void*>(&SpawnElement35),&g_spawnOriginal35);LOG("element35: native spawn family substitution / Smasher and population41 caps %s",ok?"installed":"NOT installed");}
}
namespace {
// A point on the navmesh near this one: NavigationSystem.ProjectPointToNavigation(WorldContext, Point, NavData,
// FilterClass, QueryExtent) -> FVector, the point itself when nothing is in reach. (GetRandomReachablePointInRadius
// gave the same spot every time here.)
bool OnNavigation(const float* point, float* out) {
    static uintptr_t function = engine::FindFunction("/Script/Engine.NavigationSystem.ProjectPointToNavigation");
    static uintptr_t defaults = engine::FindObject("/Script/Engine.Default__NavigationSystem", "NavigationSystem");
    if (!function || !defaults) return false;
    struct {
        uintptr_t context;
        float point[3];
        uintptr_t navData, filter;
        float extent[3];
        float result[3];
    } p{ engine::GameMode(), { point[0], point[1], point[2] }, 0, 0, { kRoamerProjectXY, kRoamerProjectXY, kRoamerProjectZ }, {} };
    engine::ProcessEvent(defaults, function, &p);
    if (p.result[0] == point[0] && p.result[1] == point[1] && p.result[2] == point[2]) return false;
    if (p.result[0] == 0.0f && p.result[1] == 0.0f && p.result[2] == 0.0f) return false;
    for (int k = 0; k < 3; k++) if (!std::isfinite(p.result[k])) return false;
    if (std::abs(p.result[2]-point[2]) > kRoamerProjectZ ||
        std::hypot(p.result[0]-point[0],p.result[1]-point[1]) > kRoamerProjectXY*1.42f) return false;
    for (int k = 0; k < 3; k++) out[k] = p.result[k];
    return true;
}

using PlayerSpots = std::vector<std::array<float, 3>>;

std::string Lower(std::string text) {
    for(char& c:text) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
// Discover alarm components in bounded slices instead of walking hundreds of thousands of
// objects every half second. Poll only discovered candidates; never call Unreal off-thread.
bool HasAlarmName(uintptr_t object) {
    const int32_t id=mem::ReadOr<int32_t>(object+ue::obj::Name,-1);
    if(id<0)return false;
    auto it=g_alarmNames.find(id);
    if(it!=g_alarmNames.end())return it->second;
    bool alarm=Lower(engine::NameOf(id)).find("alarm")!=std::string::npos;
    return g_alarmNames.emplace(id,alarm).first->second;
}
void DiscoverAlarmSlice(int soundOffset,ULONGLONG now) {
    std::lock_guard<std::recursive_mutex> lock(engine::Lock());
    if(g_alarmCursor>=g_alarmEnd) {
        if(now<g_nextAlarmScan)return;
        ue::Refresh();g_alarmCursor=0;g_alarmEnd=ue::g.numObjects;
        g_audioClasses.clear(); // class addresses may be reused after GC
    }
    LARGE_INTEGER start{},freq{},current{};QueryPerformanceCounter(&start);QueryPerformanceFrequency(&freq);
    int examined=0;
    while(g_alarmCursor<g_alarmEnd&&examined<4096) {
        if((examined&63)==0&&examined){QueryPerformanceCounter(&current);if((current.QuadPart-start.QuadPart)*1000.0>=freq.QuadPart*0.75)break;}
        ++examined;
        auto component=ue::ObjectAt(g_alarmCursor++);
        if(!component)continue;
        auto cls=mem::ReadOr<uint32_t>(component+ue::obj::Class);
        if(!cls)continue;
        auto it=g_audioClasses.find(cls);
        if(it==g_audioClasses.end())it=g_audioClasses.emplace(cls,engine::IsA(component,"AudioComponent")).first;
        if(!it->second)continue;
        auto sound=mem::ReadOr<uint32_t>(component+soundOffset);
        if(!sound||(!HasAlarmName(sound)&&!HasAlarmName(component))||!engine::IsLive(component)||!engine::IsLive(sound))continue;
        if(engine::Name(component).rfind("Default__",0)==0)continue;
        AlarmCandidate candidate{component,cls,mem::ReadOr<int32_t>(component+ue::obj::Name),mem::ReadOr<int32_t>(component+ue::obj::NameNumber)};
        auto old=std::find_if(g_alarmCandidates.begin(),g_alarmCandidates.end(),[&](const AlarmCandidate& a){return a.component==component;});
        if(old==g_alarmCandidates.end())g_alarmCandidates.push_back(candidate);else *old=candidate;
    }
    if(g_alarmCursor>=g_alarmEnd)g_nextAlarmScan=now+othorde::PollMs;
}
void PollCarAlarms(const PlayerSpots& players, ULONGLONG now) {
    if(players.empty()){g_alarmLocations.clear();return;}
    static const auto cls=engine::FindClass("/Script/Engine.AudioComponent");
    static const auto soundProp=engine::FindPropertyOn(cls,"Sound");
    static const auto playing=engine::FindFunction("/Script/Engine.AudioComponent.IsPlaying");
    static const auto ret=reflected::Boolean(playing,"ReturnValue",16);
    static const auto location=engine::FindFunction("/Script/Engine.SceneComponent.K2_GetComponentLocation");
    static const auto ownerFn=engine::FindFunction("/Script/Engine.ActorComponent.GetOwner");
    static const auto ownerReturn=engine::FindPropertyOn(ownerFn,"ReturnValue");
    static const auto locationReturn=engine::FindPropertyOn(location,"ReturnValue");
    static const bool ownerOk=engine::IsA(ownerReturn,"ObjectProperty") && mem::ReadOr<int32_t>(ownerReturn+0x3c,-1)==0 && mem::ReadOr<int32_t>(ownerReturn+0x24)==4;
    static const bool locationOk=engine::IsA(locationReturn,"StructProperty") && mem::ReadOr<int32_t>(locationReturn+0x3c,-1)==0 && mem::ReadOr<int32_t>(locationReturn+0x24)==12;
    static const int soundOffset=mem::ReadOr<int32_t>(soundProp+0x3c,-1);
    static const bool valid=engine::IsA(soundProp,"ObjectProperty") && soundOffset>=0 && soundOffset<=0x1000 && ret && location && ownerFn && ownerOk && locationOk;
    if(!valid){static bool logged=false;if(!logged){logged=true;LOG("alarm: missing reflected audio fields; horde disabled");}return;}
    DiscoverAlarmSlice(soundOffset,now);
    if(now<g_nextAlarmPoll)return;
    g_nextAlarmPoll=now+othorde::PollMs;
    const bool wasActive=!g_alarmLocations.empty();
    g_alarmLocations.clear();
    for(size_t i=0;i<g_alarmCandidates.size();) {
        const auto candidate=g_alarmCandidates[i];auto component=candidate.component;
        if(!engine::IsLive(component)||mem::ReadOr<uint32_t>(component+ue::obj::Class)!=candidate.cls||mem::ReadOr<int32_t>(component+ue::obj::Name)!=candidate.name||mem::ReadOr<int32_t>(component+ue::obj::NameNumber)!=candidate.number){g_alarmCandidates[i]=g_alarmCandidates.back();g_alarmCandidates.pop_back();continue;}
        ++i;
        auto sound=mem::ReadOr<uint32_t>(component+soundOffset);
        if(!engine::IsLive(sound)||(!HasAlarmName(sound)&&!HasAlarmName(component)))continue;
        uint8_t result[16]{};engine::ProcessEvent(component,playing,result);
        if(!reflected::Get(ret,reinterpret_cast<uintptr_t>(result)))continue;
        std::string soundName=Lower(engine::Describe(sound)),componentName=Lower(engine::Name(component));
        uint32_t owner=0;engine::ProcessEvent(component,ownerFn,&owner);
        std::string ownerName=engine::IsLive(owner)?Lower(engine::Describe(owner)):std::string{};
        const bool carAlarm=othorde::IsCarAlarm(soundName,componentName,ownerName);
        if(!carAlarm)continue;
        std::array<float,3> at{};engine::ProcessEvent(component,location,at.data());
        if(!std::isfinite(at[0])||!std::isfinite(at[1])||!std::isfinite(at[2]))continue;
        bool playerNearby=false;for(const auto& player:players)if(othorde::Near(player.data(),at.data(),othorde::ChaseRadius)){playerNearby=true;break;}
        if(!playerNearby)continue;
        if(g_alarmCandidatesLogged.size()<32&&std::find(g_alarmCandidatesLogged.begin(),g_alarmCandidatesLogged.end(),soundName)==g_alarmCandidatesLogged.end()){
            g_alarmCandidatesLogged.push_back(soundName);LOG("alarm: playing candidate %s owner %s (recognized car alarm)",soundName.c_str(),ownerName.c_str());
        }
        g_alarmLocations.push_back(at);
    }
    const bool active=!g_alarmLocations.empty();
    if(wasActive!=active){
        g_nextPopulation=0;
        LOG("alarm: car alarm %s; %zu active locations",active?"started: maximum roaming horde":"stopped: no further alarm reinforcements",g_alarmLocations.size());
        if(active){g_nextRoamers=now;g_pendingRoamers.erase(std::remove_if(g_pendingRoamers.begin(),g_pendingRoamers.end(),[](const PendingRoamer& r){return !r.alarm;}),g_pendingRoamers.end());otsafety::AlarmNotice();}
    }
    if(!active)g_pendingRoamers.erase(std::remove_if(g_pendingRoamers.begin(),g_pendingRoamers.end(),[](const PendingRoamer& r){return r.alarm&&r.group>=0;}),g_pendingRoamers.end());
}


void PopulateBluGlo(const PlayerSpots& players, ULONGLONG now) {
    if (g_bluWorld != engine::World()) { g_bluWorld = engine::World(); g_bluSpots.clear(); g_bluSpawned = 0; g_nextBlu = 0; g_bluVisits={};g_bluCursor=0;g_bluHistory.clear(); }
    g_bluSpots.erase(std::remove_if(g_bluSpots.begin(), g_bluSpots.end(), [](const BluSpot& p) { return !engine::IsLive(p.actor); }), g_bluSpots.end());
    if (players.empty() || g_bluSpots.size() >= kBluSpots || g_bluSpawned >= kBluTotal || now < g_nextBlu) return;
    g_nextBlu = now + 650;
    if(!engine::IsLive(g_navBounds)&&now>=g_nextBoundsSearch){g_nextBoundsSearch=now+5000;g_navBounds=engine::FindFirstOfClass("NavMeshBoundsVolume");}
    float center[3];if(!engine::IsLive(g_navBounds)||!engine::Location(g_navBounds,center))return;
    uintptr_t definition=engine::Load(L"/Game/Missions/Secondary/BluGlo/BluGloWorldItemData.BluGloWorldItemData");
    if(!engine::IsA(definition,"FortWorldItemDefinition"))return;
    constexpr float half=kZoneNavScale[0]*0.5f;
    // Round-robin least-attempted map cells, not player-centred rings. One projection per slice.
    int cell=static_cast<int>(g_bluCursor++%otambient::CellCount);
    for(int i=0;i<otambient::CellCount;++i)if(g_bluVisits[i]<g_bluVisits[cell])cell=i;
    ++g_bluVisits[cell];
    float guess[3];otambient::Sample(cell,center,half,0.12f+Random(760)/1000.0f,0.12f+Random(760)/1000.0f,center[2],guess);
    std::array<float,3> point{};
    if(!OnNavigation(guess,point.data())||otambient::Cell(point.data(),center,half)!=cell||!otsafety::GroundSupport(point.data()))return;
    for(const auto& old:g_bluHistory)if(otambient::WithinXY(old.data(),point.data(),2500.0f))return;
    for(const auto& player:players)if(otambient::WithinXY(player.data(),point.data(),1000.0f))return;
    float raised[3]={point[0],point[1],point[2]+120.0f};
    if(auto pickup=player::SpawnPickupAt(definition,1,raised,point.data(),0,0)){
        g_bluSpots.push_back({pickup,point});g_bluHistory.push_back(point);++g_bluSpawned;
        LOG("director: map BluGlo cell %d (%zu/%zu)",cell,g_bluSpawned,kBluTotal);
    }
}

// A candidate is rejected *before* SpawnActor. Never destroy a living pawn to repair placement.
// A small nav projection at each footprint point prevents spawning on a cliff lip or an isolated ledge.
static bool FlatFootprintProbe34(const float* center,float radius,unsigned index){
    constexpr float directions[4][2]={{1,0},{-1,0},{0,1},{0,-1}};
    float raw[3]={center[0]+radius*directions[index][0],center[1]+radius*directions[index][1],center[2]+30.f};
    float nav[3];if(!OnNavigation(raw,nav)||!otsurvival34::NearNav(raw[0],raw[1],nav[0],nav[1])||!std::isfinite(nav[2])||std::abs(center[2]-nav[2])>65.f)return false;
    float ground[3]={raw[0],raw[1],center[2]};
    return otsafety::GroundSupport(ground,true,0,otsurvival34::MinUpNormal)&&otsurvival34::SameLevel(center[2],ground[2]);
}
// Check the original navigation path, not just a successful point projection. A full, nonpartial route
// from the candidate to at least one nearby player ground point rules out disconnected navmesh islands.
static bool ConnectedToPlayer34(const float* start,const PlayerSpots& players){
    auto fn=engine::FindFunction("/Script/Engine.NavigationSystem.FindPathToLocationSynchronously");
    auto lib=engine::FindObject("/Script/Engine.Default__NavigationSystem","NavigationSystem");
    auto ctx=otsafety::FieldOf(fn,"WorldContextObject","ObjectProperty",4),a=otsafety::FieldOf(fn,"PathStart","StructProperty",12),b=otsafety::FieldOf(fn,"PathEnd","StructProperty",12),ret=otsafety::FieldOf(fn,"ReturnValue","ObjectProperty",4);
    if(!lib||!otsafety::Params(fn)||!ctx||!a||!b||!ret){static bool logged=false;if(!logged){logged=true;LOG("director34: path query unavailable; retaining strict footprint/navmesh checks");}return true;}
    // Use the nearest player's projected floor; do not make a path toward the player's capsule centre.
    if(players.empty())return false;
    auto nearest=std::min_element(players.begin(),players.end(),[&](const auto& x,const auto& y){return Distance(start,x.data())<Distance(start,y.data());});
    float goal[3];if(!OnNavigation(nearest->data(),goal))return false;
    alignas(8) unsigned char buf[512]{};otsafety::Put(buf,ctx,static_cast<uint32_t>(engine::GameMode()));
    std::memcpy(buf+a.off,start,12);std::memcpy(buf+b.off,goal,12);engine::ProcessEvent(lib,fn,buf);
    uint32_t path=0;std::memcpy(&path,buf+ret.off,4);if(!engine::IsLive(path)||!engine::IsA(path,"NavigationPath"))return false;
    auto pc=At<uint32_t>(path,ue::obj::Class);auto valid=engine::FindFunctionOn(pc,"IsValid"),partial=engine::FindFunctionOn(pc,"IsPartial");
    auto v=reflected::Boolean(valid,"ReturnValue",otsafety::Params(valid)),p=reflected::Boolean(partial,"ReturnValue",otsafety::Params(partial));
    if(!v||!p){static bool logged=false;if(!logged){logged=true;LOG("director34: native path status unavailable; requiring valid path object and footprint");}return true;}
    alignas(8) unsigned char va[512]{},pa[512]{};engine::ProcessEvent(path,valid,va);engine::ProcessEvent(path,partial,pa);
    return reflected::Get(v,reinterpret_cast<uintptr_t>(va))&&!reflected::Get(p,reinterpret_cast<uintptr_t>(pa));
}
static bool FarFromPlayers34(const PendingRoamer& member,const float* point,const PlayerSpots& players){
    for(const auto& player:players)if(member.alarm?Distance(point,player.data())<kRoamerSpawnMin:otambient::WithinXY(point,player.data(),otnight::PlayerBuffer(g_night)))return false;
    return true;
}
void SpawnNextRoamer(const PlayerSpots& players) {
    if (g_pendingRoamers.empty()) return;
    auto& head=g_pendingRoamers.front();
    if(head.group<0&&!ActiveMark35(head.group)){g_pendingRoamers.erase(g_pendingRoamers.begin());return;}
    if(!head.prepared){
        bool valid=true;
        if(head.terrainStage==0){
            float point[3];
            if(head.projected)std::copy(head.at,head.at+3,point);else valid=OnNavigation(head.at,point);
            if(valid)valid=FarFromPlayers34(head,point,players)&&otsafety::GroundSupport(point,true,0,otsurvival34::MinUpNormal);
            if(valid){std::copy(point,point+3,head.at);head.radius=(std::max)(otsurvival34::MinProbeRadius,1.35f*otsafety::SpawnRadius(head.cls,90.f));}
        }else if(head.terrainStage<=otsurvival34::ProbeCount){
            valid=FlatFootprintProbe34(head.at,head.radius,head.terrainStage-1);
        }else{
            if(head.group<0){std::array<float,3> at{};auto goal=MarkGoal35(head.group);valid=Alive(goal,at.data())&&ConnectedToPlayer34(head.at,PlayerSpots{at});}
            else valid=ConnectedToPlayer34(head.at,players);
            if(valid){head.at[2]+=otsafety::SpawnHalfHeight(head.cls,kRoamerLift)+3.0f;head.prepared=true;}
        }
        if(!valid){g_pendingRoamers.erase(g_pendingRoamers.begin());return;}
        ++head.terrainStage;return;
    }
    const auto now=GetTickCount64();
    if(now<g_nextActorSpawn)return;
    g_nextActorSpawn=now+ot40::SpawnIntervalMs;
    PendingRoamer member=head;g_pendingRoamers.erase(g_pendingRoamers.begin());
    if(!engine::IsLive(member.cls)||!FarFromPlayers34(member,member.at,players))return;
    // Recheck centre in case terrain/building support changed while queued. Collision mode 4 rejects
    // overlaps without relocating an actor to a slope or wall. There is deliberately no post-spawn destruction.
    float foot[3]={member.at[0],member.at[1],member.at[2]-otsafety::SpawnHalfHeight(member.cls,kRoamerLift)-3.f};
    const float priorZ=foot[2];if(!otsafety::GroundSupport(foot,true,0,otsurvival34::MinUpNormal)||!otsurvival34::SameLevel(priorZ,foot[2]))return;
    float rotation[3]={0.f,member.yaw,0.f};
    g_spawningRoamers=true;g_spawningAlarm=member.alarm;g_spawningGroup=member.group;
    uintptr_t husk=engine::SpawnActorAt(member.cls,0,member.at,rotation,4 /* DontSpawnIfColliding */);
    if(engine::IsLive(husk)){
        RememberRoamer34(husk,member.alarm,member.group);
        if(!member.alarm&&g_firstHusks34.Record(now)){
            g_firstHusksWorld34=engine::World();
            LOG("director52: first storm husk spawned; requesting native notification");
            auto local=engine::LocalPlayerController();
            if(local)otsafety::FixedNotice<2>(local);
            for(auto pc:net::JoinedControllers())if(pc!=local)otsafety::FixedNotice<2>(pc);
        }
        float actual[3];
        if(!engine::Location(husk,actual))std::copy(member.at,member.at+3,actual);
        engine::ProcessEvent(husk,engine::FindFunction("/Script/Engine.Pawn.SpawnDefaultController"),nullptr);
        if(engine::IsLive(husk)){
            auto field=otsafety::FieldOf(At<uint32_t>(husk,ue::obj::Class),"Controller","ObjectProperty",4);
            auto controller=field?At<uint32_t>(husk,field.off):0;
            if(engine::IsLive(controller)&&engine::IsA(controller,"FortAIController")&&At<uint32_t>(controller,ControllerMyFortPawn)==husk){
                Track(controller,husk);
                if(member.alarm){
                    uintptr_t target=member.group<0?MarkGoal35(member.group):0;float best=target?0.f:1.e30f;
                    for(auto candidate:net::PlayerPawns()){float p[3];if(!Alive(candidate,p))continue;float d=Distance(actual,p);if(d<best){best=d;target=candidate;}}
                    if(target){auto canSleep=reflected::Boolean(At<uint32_t>(husk,ue::obj::Class),"bCanSleep",mem::ReadOr<int32_t>(At<uint32_t>(husk,ue::obj::Class)+0x28));
                        if(canSleep&&canSleep.offset==0x8F8&&canSleep.mask==0x20)reflected::Set(canSleep,husk,false);
                        SetGoal(controller,target);}
                }
            }
        }
    }
    g_spawningRoamers=g_spawningAlarm=false;g_spawningGroup=0;
}

int SpawnRoamerGroup(const PlayerSpots& players, int remaining, bool alarm=false,int markGroup=0) {
    LARGE_INTEGER frequency, started, searched, queued;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&started);
    float spot[3];
    bool found = false;
    
    if (alarm) {
        for (int t = 0; t < 4 && !found; t++) {
            std::array<float,3> from{};
            if(markGroup<0){if(!Alive(MarkGoal35(markGroup),from.data()))return 0;}
            else {if(g_alarmLocations.empty())return 0;from=g_alarmLocations[Random(static_cast<uint32_t>(g_alarmLocations.size()))];}
            float angle = static_cast<float>(Random(3600)) * 0.00174533f;
            float distance = kRoamerSpawnNear + static_cast<float>(Random(static_cast<uint32_t>(kRoamerSpawnFar - kRoamerSpawnNear)));
            float guess[3] = { from[0] + std::cos(angle) * distance, from[1] + std::sin(angle) * distance, from[2] };
            if (!OnNavigation(guess, spot)) continue;
            found = true;
            for (const auto& p : players) if (Distance(spot, p.data()) < kRoamerSpawnMin) found = false;
        }
    } else {
        // Sample the same zone-wide navigation bounds that ExpandNavigation establishes.
        // No player-centred XY origin; choose the least occupied cells first.
        float center[3];
        if(!engine::IsLive(g_navBounds)&&GetTickCount64()>=g_nextBoundsSearch){g_nextBoundsSearch=GetTickCount64()+5000;g_navBounds=engine::FindFirstOfClass("NavMeshBoundsVolume");}
        if(!engine::IsLive(g_navBounds)||!engine::Location(g_navBounds,center))return 0;
        constexpr float half=kZoneNavScale[0]*0.5f;
        int density[otambient::CellCount]{};
        std::vector<std::array<float,3>> occupied;
        auto countSpot=[&](const float* at) {
            int cell=otambient::Cell(at,center,half);
            if(cell>=0) ++density[cell];
            occupied.push_back({at[0],at[1],at[2]});
        };
        for(const auto& r:g_spawnedRoamers34){
            float at[3];if(SameRoamer34(r,r.pawn)&&Alive(r.pawn,at))countSpot(at);
        }
        for(const auto& member:g_pendingRoamers) countSpot(member.at);
        std::array<int,otambient::CellCount> cells{};
        for(int i=0;i<otambient::CellCount;++i) cells[i]=i;
        for(int i=otambient::CellCount-1;i>0;--i) std::swap(cells[i],cells[Random(static_cast<uint32_t>(i+1))]);
        std::stable_sort(cells.begin(),cells.end(),[&](int a,int b){return density[a]<density[b];});
        auto clearOf=[&](const float* at,const std::vector<std::array<float,3>>& others,float radius) {
            for(const auto& other:others) if(otambient::WithinXY(at,other.data(),radius)) return false;
            return true;
        };
        int queries=0;
        for(int t=0;t<otambient::CellCount && !found && queries<4;++t) {
            float guess[3];
            // Vary the query elevation without using the player's horizontal position.
            float z= t%2==0 ? players[Random(static_cast<uint32_t>(players.size()))][2] : center[2]+static_cast<float>(Random(6001))-3000.0f;
            otambient::Sample(cells[t],center,half,0.12f+Random(761)*0.001f,0.12f+Random(761)*0.001f,z,guess);
            if(!clearOf(guess,players,otnight::PlayerBuffer(g_night)) || !clearOf(guess,occupied,otnight::GroupBuffer(g_night))) continue;
            ++queries;
            if(!OnNavigation(guess,spot) || otambient::Cell(spot,center,half)!=cells[t]) continue;
            found=clearOf(spot,players,otnight::PlayerBuffer(g_night)) && clearOf(spot,occupied,otnight::GroupBuffer(g_night));
        }
    }
    QueryPerformanceCounter(&searched);
    if (!found) return 0;
    int total = 0;
    for (const auto& g : kRoamerGroups) total += g.weight;
    int pick = static_cast<int>(Random(static_cast<uint32_t>(total)));
    const RoamerGroup* group = &kRoamerGroups[0];
    for (const auto& g : kRoamerGroups) {
        if (pick < g.weight) {
            group = &g;
            break;
        }
        pick -= g.weight;
    }
    int poolSize = 0;
    while (poolSize < 5 && group->pool[poolSize]) poolSize++;
    int size = alarm ? othorde::GroupSize : group->minSize + static_cast<int>(Random(static_cast<uint32_t>(group->maxSize - group->minSize + 1)));
    if(!alarm)size*=g_night?4:2;
    float yaw = static_cast<float>(Random(360));
    std::string names;
    int spawned = 0;
    for (int i = 0; i < size && spawned < remaining; i++) {
        const char* kind = alarm ? othorde::EnemyKind : group->pool[Random(static_cast<uint32_t>(poolSize))];
        const char* mapped=ot35::Kind(kind,g_element35);if(mapped)kind=mapped;
        if(std::strcmp(kind,"taker")==0&&!g_takerCooldown40.Ready(GetTickCount64()))continue;
        if(std::strncmp(kind,"smasher",7)==0&&!g_smasherCooldown40.Ready(GetTickCount64()))continue;
        uintptr_t cls = KindClass(kind);
        if (!cls) continue;
        // Around the spot, each on the navmesh too (on a slope a point beside it can be inside the ground).
        float angle = (i * 360.0f / size + yaw) * 0.0174533f;
        const float spacing=alarm?600.0f:(std::max)(kRoamerMemberSpacing, size*45.0f);
        float beside[3] = { spot[0] + std::cos(angle) * spacing, spot[1] + std::sin(angle) * spacing, spot[2] };
        if(alarm){float xy[2];otalarm32::Scatter(i,Random(1000)/1000.f,Random(1000)/1000.f,yaw,xy);beside[0]=spot[0]+xy[0];beside[1]=spot[1]+xy[1];}
        // Save raw guesses only. Projection/ground checks run one candidate per frame.
        PendingRoamer member{ cls, { (alarm||i)?beside[0]:spot[0], (alarm||i)?beside[1]:spot[1], (alarm||i)?beside[2]:spot[2] }, yaw, alarm, alarm?markGroup:g_roamerGroupsSpawned+1, false, !alarm&&i==0 };
        g_pendingRoamers.push_back(member);
        names += std::string(" ") + kind;
        spawned++;
    }
    float nearest = 0.0f;
    for (const auto& p : players) {
        float d = Distance(spot, p.data());
        if (!nearest || d < nearest) nearest = d;
    }
    QueryPerformanceCounter(&queued);
    auto ms = [&](const LARGE_INTEGER& from, const LARGE_INTEGER& to) {
        return static_cast<double>(to.QuadPart - from.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
    };
    if (spawned) {
        g_roamerGroupsSpawned++;
        LOG("director: %s group %d out on the map at (%.0f, %.0f, %.0f), %.0f from the nearest player:%s (spot %.0f ms, members %.0f ms)",
            markGroup<0?"taker horde":alarm?"alarm":g_night?"night ambient":"ambient", g_roamerGroupsSpawned, spot[0], spot[1], spot[2], nearest, names.c_str(), ms(started, searched), ms(searched, queued));
    }
    return spawned;
}
}  // namespace

void UpdateRoamers(bool active,bool alarmAllowed) {
    ULONGLONG now = GetTickCount64();
    if (!game::g_on.director || !game::g_on.roamers || !alarmAllowed || !g_director || !Ready()) {
        g_roamersFrom = 0;
        g_pendingRoamers.clear();
        g_alarmLocations.clear(); ResetAlarmScan();g_nextPopulation=g_nextActorSpawn=g_nextAlarmGroup=g_nextMarkGroup35=0;g_ambientAlive=g_alarmAlive=g_markAlive35=0;
        if (g_bluWorld != engine::World()) { g_bluWorld = 0; g_bluSpots.clear(); g_bluSpawned = 0; g_nextBlu = 0; g_bluVisits={};g_bluCursor=0;g_bluHistory.clear(); }
        return;
    }
    if (!g_roamersFrom) g_roamersFrom = now + kRoamerFirstMs;
    if(now>=g_nextPopulation){g_nextPopulation=now+750;
    // Living alarm and ambient husks remain in the world and count toward their cap.
    int ambientAlive=0, alarmAlive=0, markAlive=0;
    auto count=[&](bool alarm,int group) {if(alarm){if(group<0)++markAlive;else ++alarmAlive;}else ++ambientAlive;};
    for(const auto& pending:g_pendingRoamers) count(pending.alarm,pending.group);
    // Only prune bookkeeping for dead/invalid actors; no actor is deleted by population management.
    g_spawnedRoamers34.erase(std::remove_if(g_spawnedRoamers34.begin(),g_spawnedRoamers34.end(),[now](const SpawnedRoamer34& r){
        if(SameRoamer34(r,r.pawn)&&!At<uint8_t>(r.pawn,PawnIsDying))return false;
        g_replacement40.Removed(ot40::PopulationPool(r.alarm,r.group),now);
        return true;
    }),g_spawnedRoamers34.end());
    for(const auto& r:g_spawnedRoamers34)count(r.alarm,r.group);
    g_ambientAlive=ambientAlive;g_alarmAlive=alarmAlive;g_markAlive35=markAlive;
    }
    PlayerSpots players;
    for (uintptr_t pawn : net::PlayerPawns()) {
        std::array<float, 3> at{};
        if (Alive(pawn, at.data())) players.push_back(at);
    }
    PollCarAlarms(players,now);
    if (players.empty()) return;
    const bool carAlarm=!g_alarmLocations.empty();
    std::vector<int> activeMarks;for(const auto& m:g_marks35)if(ActiveMark35(-m.id))activeMarks.push_back(-m.id);
    const bool alarm=carAlarm||!activeMarks.empty();
    if(!active && !alarm) {g_pendingRoamers.clear();return;}
    // Do not plan another group or BluGlo on a frame spent preparing/spawning a member.
    if(!g_pendingRoamers.empty()){
        if(!WorldAvailable41(true)){g_pendingRoamers.clear();g_nextPopulation=0;return;}
        if(alarm){auto first=std::find_if(g_pendingRoamers.begin(),g_pendingRoamers.end(),[](const PendingRoamer& r){return r.alarm;});
            if(first!=g_pendingRoamers.end()&&first!=g_pendingRoamers.begin())std::rotate(g_pendingRoamers.begin(),first,first+1);}
        SpawnNextRoamer(players);if(g_pendingRoamers.empty())g_nextPopulation=0;return;
    }
    if(active && now>=g_nextBlu && g_bluSpots.size()<kBluSpots && g_bluSpawned<kBluTotal && (!g_night||now<g_nextRoamers||g_ambientAlive>=otnight::Target(static_cast<int>(players.size()),true))){PopulateBluGlo(players,now);return;}
    if ((now < g_roamersFrom && activeMarks.empty()) || !g_nextPopulation) return;
    const int target=otnight::Target(static_cast<int>(players.size()),g_night);
    const int room=WorldAvailable41(true);
    const int ambientAvailable=(std::min)(room,target-g_ambientAlive-g_replacement40.Cooling(ot40::Pool::Ambient,now));
    const int alarmAvailable=(std::min)(room,kAlarmRoamersMax-g_alarmAlive-g_replacement40.Cooling(ot40::Pool::Alarm,now));
    const int markAvailable=(std::min)(room,kAlarmRoamersMax-g_markAlive35-g_replacement40.Cooling(ot40::Pool::Mark,now));
    const bool ambientDue=active && now>=g_roamersFrom && now>=g_nextRoamers && ambientAvailable>0;
    const bool carDue=carAlarm&&now>=g_roamersFrom&&now>=g_nextAlarmGroup&&alarmAvailable>0;
    const bool markDue=!activeMarks.empty()&&now>=g_nextMarkGroup35&&markAvailable>0;
    const bool alarmDue=carDue||markDue;
    static ULONGLONG nextCountLog=0;if(now>=nextCountLog){nextCountLog=now+10000;LOG("director: ambient %d/%d (%s), alarm %d/%d, taker horde %d/%d, marks=%zu, shared spawn room=%d/%d",g_ambientAlive,target,g_night?"night":"day",g_alarmAlive,kAlarmRoamersMax,g_markAlive35,kAlarmRoamersMax,activeMarks.size(),room,ot41::SpawnCap(g_night,true));}
    if(!ambientDue&&!alarmDue)return;
    const bool chooseAlarm=alarmDue&&(!ambientDue||g_preferAlarm);
    g_preferAlarm=!chooseAlarm;
    if(chooseAlarm){
        // Independent live caps prevent a car alarm from starving the Taker's reinforcements.
        static unsigned origin=0;static bool preferMark=true;
        const bool chooseMark=markDue&&(!carDue||preferMark);preferMark=!chooseMark;
        if(chooseMark){g_nextMarkGroup35=now+othorde::ReinforceMs;
            const int group=activeMarks[origin++%activeMarks.size()];
            if(!SpawnRoamerGroup(players,markAvailable,true,group))g_nextMarkGroup35=now+othorde::PollMs;
        }else{g_nextAlarmGroup=now+othorde::ReinforceMs;
            if(!SpawnRoamerGroup(players,alarmAvailable,true))g_nextAlarmGroup=now+othorde::PollMs;}
    }else {g_nextRoamers=now+(g_night?otnight::GroupMs:kRoamerGroupMs);if(!SpawnRoamerGroup(players,ambientAvailable,false))g_nextRoamers=now+250;}

}

// The first navigation query sets the navigation system up (some 80 ms): made at the mission's start, which pauses
// anyway, instead of with the first group out on the map half a minute later.
void WarmNavigation() {
    uintptr_t pawn = engine::PawnOf(engine::LocalPlayerController());
    float at[3], out[3];
    if (pawn && engine::Location(pawn, at) && OnNavigation(at, out)) otsafety::GroundSupport(out);
}

void PreloadRoamers() {
    if (!game::g_on.director || !game::g_on.roamers) return;
    PrepareElement35();
    otsafety::FixedNotice<0>(engine::LocalPlayerController(),true);
    otsafety::FixedNotice<1>(engine::LocalPlayerController(),true);
    otsafety::FixedNotice<3>(engine::LocalPlayerController(),true);
    otsafety::FixedNotice<2>(engine::LocalPlayerController(),true);
    engine::FindClass("/Script/Engine.AudioComponent");
    for(auto path:{"/Script/Engine.AudioComponent.IsPlaying","/Script/Engine.SceneComponent.K2_GetComponentLocation","/Script/Engine.ActorComponent.GetOwner","/Script/Engine.Pawn.SpawnDefaultController","/Script/FortniteGame.FortAIController.SetGoalActor"})engine::FindFunction(path);
    int loaded = 0, kinds = 0;
    std::vector<std::string> done;
    for (const auto& g : kRoamerGroups) {
        for (const char* kind : g.pool) {
            if (!kind || std::find(done.begin(), done.end(), kind) != done.end()) continue;
            done.push_back(kind);
            kinds++;
            if (KindClass(kind)) loaded++;
        }
    }
    LOG("director: %d of %d roaming husk kinds loaded ahead", loaded, kinds);
}

// Mission_Gates' encounter otherwise goes through generated encounter profiles, which this client may not be able
// to build; with the flag off it starts BaseGateEncounter_C, which needs only the director. The outpost defenses have
// no old path: they need the flag on (the engine generates their profiles only then).
void UseOldEncounters(bool old) {
    uintptr_t gEngine = At<uint32_t>(engine::Va(kGEngine), 0);
    uintptr_t globals = gEngine ? At<uint32_t>(gEngine, EngineGameSingleton) : 0;
    if (!engine::IsA(globals, "FortGlobals")) {
        LOG("director: FortGlobals not found (%s)", engine::Describe(globals).c_str());
        return;
    }
    At<uint8_t>(globals, GlobalsEnableNewEncounters) = old ? 0 : 1;
}

bool ExpandNavigation() {
    uintptr_t nav = NavigationSystem();
    uintptr_t volume = engine::FindFirstOfClass("NavMeshBoundsVolume");
    g_navBounds=volume;
    if (!nav || !volume) {
        LOG("director: navigation system %s, bounds volume %s: can't build the navmesh", engine::Describe(nav).c_str(),
            engine::Describe(volume).c_str());
        return false;
    }
    if (At<int32_t>(nav, NavDataSet + 4) < 1) {
        LOG("director: no navigation data in this world; RebuildAll would not create any");
        return false;
    }
    float scale[3] = { kZoneNavScale[0], kZoneNavScale[1], kZoneNavScale[2] };
    engine::ProcessEvent(volume, engine::FindFunction("/Script/Engine.Actor.SetActorScale3D"), scale);
    At<uint8_t>(nav, NavBuildLock) &= ~4;  // only the initial lock; rifts wait for this byte to be 0
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kRebuildAll))(nav);
    LOG("director: navigation bounds %s scaled over the zone; the navmesh (%s) rebuilds in the background, %d item(s) "
        "pending, lock %02X", engine::Describe(volume).c_str(), engine::Describe(At<uint32_t>(nav, NavMainNavData)).c_str(),
        NavigationPending(), At<uint8_t>(nav, NavBuildLock));
    return true;
}

int NavigationPending() {
    uintptr_t nav = NavigationSystem();
    if (!nav) return -1;
    int pending = At<int32_t>(nav, NavPendingBoundsUpdates) + At<int32_t>(nav, NavDirtyAreas);
    uintptr_t data = At<uint32_t>(nav, NavDataSet);
    int32_t count = At<int32_t>(nav, NavDataSet + 4);
    for (int32_t i = 0; data && i < count && i < 8; i++) {
        uintptr_t navData = At<uint32_t>(data, i * 4);
        uintptr_t generator = navData ? At<uint32_t>(navData, NavDataGenerator) : 0;
        if (generator) pending += At<int32_t>(generator, GeneratorPendingTiles) + At<int32_t>(generator, GeneratorRunningTiles);
    }
    return pending;
}

}  // namespace director
