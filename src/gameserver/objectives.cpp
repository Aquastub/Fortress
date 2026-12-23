#include "engine.h"
#include "director_safety.h"
#include "memory.h"
#include "ue.h"
#include <vector>
#include <cctype>
#include "reflected_bool.h"
#include "outpost_wave.h"
#include "log.h"
#include "mission.h"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <set>
#include <tuple>

namespace objectives {

using engine::At;

namespace {
// AFortObjectiveBase's server side is compiled out: in its vtable (02754320, shared with FortPvPObjective, _CTF and
// _3PtDomination) slots 177 ActivateObjective and 178 StartPlayingObjective point at a shared 'mov al,1; ret 4', and
// slot 190 StopObjective at a stub that only frees its by-value tag container. Only those three entries change.
constexpr uint32_t kActivateEntry = 0x027545E4, kStartPlayingEntry = 0x027545E8, kStopEntry = 0x02754618;
constexpr uint32_t kTrueStub = 0x01F64F20, kStopStub = 0x007B2140;
constexpr uint32_t kOnRepObjectiveStatus = 0x007AA810;  // AFortObjectiveBase::OnRep_ObjectiveStatus, thiscall
// AFortMission (vtable 02741E98, every mission class) slot 197 SetMissionStatus(uint8, cause), thiscall, ret 8:
// wrapped to log status changes.
constexpr uint32_t kSetMissionStatusEntry = 0x027421AC, kSetMissionStatus = 0x0077F920;
constexpr int VtHandleObjectiveStatusChanged = 0x308;  // AFortMission slot 194 (objective, status), ret 8
constexpr int VtSetMissionStatus = 0x314;
constexpr int ObjectiveStatus = 0x28C, ActorOwner = 0x5C;
constexpr int MissionStatus = 0x280, MissionActiveObjectives = 0x274;
constexpr int EventFocus = 0x20, EventInstigator = 0x28;  // FFortMissionEvent
constexpr int WorldGameState = 0x34, GameStateMissionManager = 0x2CC, MissionManagerMissions = 0x268;

// K2_RemoveItemFromPlayer's implementation (007341E0) ends in a 'return 0' stub, so a BluGlo deposit never counts.
// Patch the shared implementation, so native callers and the blueprint exec both remove real items.
constexpr uint32_t kDepositCall = 0x007341F5, kRemoveItem = 0x00F4A270;
constexpr uint32_t kCountItem = 0x007340E0;  // cdecl int(PC, ItemDef): K2_DoesPlayerHaveItem's implementation

const char* const kStatus[] = { "created", "in progress", "succeeded", "failed", "neutral" };

const char* StatusName(uint8_t status) {
    return status < 5 ? kStatus[status] : "?";
}

bool Finished(uint8_t status) {
    return status >= 2 && status <= 4;
}

struct EventParams {  // BlueprintOnActivated / BlueprintOnStartPlaying
    uintptr_t focus;
    uintptr_t instigator;
};

EventParams FromEvent(uintptr_t event) {
    EventParams p{};
    if (!event) return p;
    uintptr_t focus = At<uint32_t>(event, EventFocus), instigator = At<uint32_t>(event, EventInstigator);
    if (engine::IsA(focus, "Actor")) p.focus = focus;
    if (engine::IsA(instigator, "FortPawn")) p.instigator = instigator;
    return p;
}

// BP events are found on the object's own class, where the blueprint overrides them.
void CallEvent(uintptr_t object, const char* name, void* params) {
    uintptr_t function = engine::FindFunctionOn(At<uint32_t>(object, 0xC), name);
    if (function) engine::ProcessEvent(object, function, params);
}

void OnRepStatus(uintptr_t objective) {
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(kOnRepObjectiveStatus))(objective);
}

// Objectives activated so far, by address and name (a later object at a recycled address gets another name number).
std::set<std::tuple<uintptr_t, int32_t, int32_t>> g_activated;
uintptr_t g_enabledAmplifier = 0;
uintptr_t g_defenseTarget=0, g_defenseMission=0;
int g_defenseLevel=0;
outpost_wave::Cycle g_amplifierWave;
struct DefenseFocus40 {uintptr_t objective=0,actor=0;int32_t objectiveName=0,objectiveNumber=0,actorName=0,actorNumber=0;};
std::vector<DefenseFocus40> g_defenseFocus40;
uintptr_t g_missionGoal40=0;
ULONGLONG g_nextMissionGoal40=0;
bool DefenseActor40(uintptr_t actor){
    if(!engine::IsLive(actor)||!engine::IsA(actor,"Actor")||engine::IsA(actor,"Pawn"))return false;
    if(engine::IsA(actor,"BuildingActor"))return !(At<uint8_t>(actor,0x33C)&1);
    const auto kind=engine::Name(At<uint32_t>(actor,ue::obj::Class));
    return kind=="BP_Atlas_C"||kind=="BP_DeadDrop_Balloon_C"||kind=="BP_DamageBalloon_C"||kind=="BP_Stockpile_C"||kind=="BP_Refinery_C"||kind=="BP_Siphon_C"||kind=="BP_SiphonTank_C"||kind=="BP_StormShield_C"||kind=="BP_ReactorControl_C";
}
bool DefenseStep40(uintptr_t objective){
    auto name=engine::Name(At<uint32_t>(objective,ue::obj::Class));
    std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    return name.find("defend")!=std::string::npos||name.find("defense")!=std::string::npos||name.find("protect")!=std::string::npos;
}
void CaptureDefense40(uintptr_t objective,uintptr_t actor){
    if(!DefenseStep40(objective)||!DefenseActor40(actor))return;
    g_defenseFocus40.push_back({objective,actor,At<int32_t>(objective,0x10),At<int32_t>(objective,0x14),At<int32_t>(actor,0x10),At<int32_t>(actor,0x14)});
    g_nextMissionGoal40=0;
}


// Only the first amplifier's two-wave defense is covered by this repair.
// Other missions, the initial core defense and later defense legs retain their
// current lifecycle. The owner check excludes unrelated objective events.
outpost_wave::Kind WaveKind(uintptr_t objective) {
    using outpost_wave::Kind;
    if(g_defenseLevel!=2 || !g_defenseTarget || !game::Outpost() || net::IsClient() ||
       !engine::IsLive(g_defenseTarget) || !engine::IsLive(objective)) return Kind::Other;
    const auto owner=At<uint32_t>(objective,ActorOwner);
    if(owner!=g_defenseMission || !engine::IsLive(owner) || !engine::IsA(owner,"Mission_OutpostSetup_C") ||
       At<uint8_t>(owner,MissionStatus)!=1) return Kind::Other;
    if(engine::IsA(objective,"GenericObjective_Defense_C")) return Kind::Defense;
    if(engine::IsA(objective,"GenericObjective_TextDisplay_C")) return Kind::Breather;
    return Kind::Other;
}

bool ReopenWaveObjective(uintptr_t objective) {
    if(At<uint8_t>(objective,ObjectiveStatus)!=2) return false;
    auto kind=WaveKind(objective);
    const bool wasCore=g_amplifierWave.AttackCore();
    if(!g_amplifierWave.Reopen(objective,kind)) return false;
    // The Blueprint is explicitly starting the same actor for the next wave.
    // Reset only the server-side lifecycle flag; its existing start handler
    // owns timer setup, direction selection and encounter initialization.
    At<uint8_t>(objective,ObjectiveStatus)=0;
    LOG("objectives: amplifier wave 2 rearming %s",engine::Name(objective).c_str());
    if(!wasCore && g_amplifierWave.AttackCore())
        LOG("objectives: amplifier wave 2 uses the main Storm Shield as AI goal");
    return true;
}

bool __fastcall ActivateObjective(uintptr_t objective, void*, uintptr_t event) {
    if (!game::g_on.objectives || At<uint8_t>(objective, ObjectiveStatus) != 0) return true;
    if (!g_activated.emplace(objective, At<int32_t>(objective, 0x10), At<int32_t>(objective, 0x14)).second) return true;
    LOG("objectives: activate %s", engine::Describe(objective).c_str());
    EventParams p = FromEvent(event);
    CallEvent(objective, "BlueprintOnActivated", &p);
    return true;
}

bool __fastcall StartPlayingObjective(uintptr_t objective, void*, uintptr_t event) {
    if (!game::g_on.objectives) return true;
    uint8_t status = At<uint8_t>(objective, ObjectiveStatus);
    if (Finished(status) && !ReopenWaveObjective(objective)) return false;
    if (status == 1) return true;
    g_amplifierWave.Started(objective,WaveKind(objective));
    At<uint8_t>(objective, ObjectiveStatus) = 1;
    OnRepStatus(objective);
    LOG("objectives: start %s", engine::Describe(objective).c_str());
    EventParams p = FromEvent(event);
    CaptureDefense40(objective,p.focus);
    g_nextMissionGoal40=0;
    CallEvent(objective, "BlueprintOnStartPlaying", &p);
    return true;
}

// The missions that run on mission events (the outpost, Deliver the Goods, Launch the Rocket, the radar grid, the
// siphon) move on when they hear that an objective succeeded: the server's mission manager called their
// HandleMissionEvent_ObjectiveSucceeded(MissionGuid, ObjectiveHandle, ...) with the objective's handle tags, and their
// blueprint matches those against its own handles (the outpost's DeployCoreObjectiveHandle, ActivateObjectiveHandle..).
// Called the same way here; the event copies what it reads, so the objective's own container is lent to it.
constexpr int PropertyOffset = 0x3C, GuidSize = 16, TagContainerSize = 24;

void SendSucceeded(uintptr_t mission, uintptr_t objective, const void* completionTags) {
    uintptr_t handler = engine::FindFunctionOn(At<uint32_t>(mission, 0xC), "HandleMissionEvent_ObjectiveSucceeded");
    if (!handler) return;
    uintptr_t guidParam = engine::FindPropertyOn(handler, "MissionGuid"), handleParam = engine::FindPropertyOn(handler, "ObjectiveHandle");
    uintptr_t guid = engine::FindPropertyOn(At<uint32_t>(mission, 0xC), "MissionGuid");
    uintptr_t handle = engine::FindPropertyOn(At<uint32_t>(objective, 0xC), "ObjectiveHandle");
    if (!guidParam || !handleParam || !guid || !handle) {
        LOG("objectives: %s not told that %s succeeded (its parameters weren't found)", engine::Name(mission).c_str(),
            engine::Name(objective).c_str());
        return;
    }
    alignas(8) uint8_t params[0x200] = {};
    memcpy(params + At<int32_t>(guidParam, PropertyOffset), reinterpret_cast<const void*>(mission + At<int32_t>(guid, PropertyOffset)), GuidSize);
    memcpy(params + At<int32_t>(handleParam, PropertyOffset), reinterpret_cast<const void*>(objective + At<int32_t>(handle, PropertyOffset)),
           TagContainerSize);
    // StopObjective's original completion tags were previously discarded. Forward them
    // when the actual Blueprint handler exposes the matching reflected struct parameter.
    if(completionTags) for(const char* name : {"ObjectiveCompletionTags","CompletionTags"}) {
        auto prop=engine::FindPropertyOn(handler,name);
        if(!engine::IsA(prop,"StructProperty")) continue;
        auto off=At<int32_t>(prop,PropertyOffset);
        if(off>=0 && off<=int(sizeof(params))-TagContainerSize && At<int32_t>(prop,0x24)==TagContainerSize) {
            memcpy(params+off,completionTags,TagContainerSize);
            LOG("objectives: forwarded %s to %s",name,engine::Name(mission).c_str());break;
        }
    }
    LOG("objectives: %s hears that %s succeeded", engine::Name(mission).c_str(), engine::Name(objective).c_str());
    engine::ProcessEvent(mission, handler, params);
}

void Stop(uintptr_t objective, uint8_t status, const void* completionTags=nullptr) {
    // Already finished, also when the mission's reaction below stops it again.
    if (Finished(At<uint8_t>(objective, ObjectiveStatus))) return;
    // Record the genuine completed wave before sending its synchronous success
    // event; the mission may immediately start the next preparation phase.
    if(status==2) {
        const bool wasCore=g_amplifierWave.AttackCore();
        g_amplifierWave.Succeeded(objective,WaveKind(objective));
        if(!wasCore && g_amplifierWave.AttackCore())
            LOG("objectives: amplifier wave 2 breather complete; AI goal is main Storm Shield");
    }
    g_nextMissionGoal40=0;
    g_missionGoal40=0;
    At<uint8_t>(objective, ObjectiveStatus) = status;  // before the mission reads it
    OnRepStatus(objective);
    LOG("objectives: %s %s", StatusName(status), engine::Describe(objective).c_str());
    uint8_t param[4] = { status };
    CallEvent(objective, "BlueprintOnObjectiveEnd", param);
    uintptr_t mission = At<uint32_t>(objective, ActorOwner);
    // A finished mission is not told: a required objective failing after success would turn it into a failure.
    if (engine::IsA(mission, "FortMission") && !Finished(At<uint8_t>(mission, MissionStatus))) {
        auto changed = reinterpret_cast<void(__thiscall*)(uintptr_t, uintptr_t, uint32_t)>(
            At<uint32_t>(At<uint32_t>(mission, 0), VtHandleObjectiveStatusChanged));
        changed(mission, objective, status);
        if (status == 2) SendSucceeded(mission, objective, completionTags);
    }
}

struct TagContainer {  // FGameplayTagContainer passed by value: two TArrays
    uint32_t tags, tagsNum, tagsMax;
    uint32_t names, namesNum, namesMax;
};

// void StopObjective(EFortObjectiveStatus, const FString& Description, FGameplayTagContainer CompletionTags,
// UFortBadgeItemDefinition* Badge): the callee pops 24h and owns the container copy, which is freed on every path.
void __fastcall StopObjective(uintptr_t objective, void*, uint32_t status, const void* description, TagContainer tags,
                              uintptr_t badge) {
    if (game::g_on.objectives) Stop(objective, static_cast<uint8_t>(status), &tags);
    engine::Free(reinterpret_cast<void*>(tags.names));
    engine::Free(reinterpret_cast<void*>(tags.tags));
}

void __fastcall SetMissionStatus(uintptr_t mission, void*, uint32_t status, uintptr_t cause) {
    uint8_t before = At<uint8_t>(mission, MissionStatus);
    reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t, uintptr_t)>(engine::Va(kSetMissionStatus))(mission, status, cause);
    uint8_t after = At<uint8_t>(mission, MissionStatus);
    if (after != before) {
        LOG("objectives: mission %s: %s -> %s", engine::Describe(mission).c_str(), StatusName(before), StatusName(after));
        if (after == 2) LOG("objectives: *** MISSION SUCCEEDED ***");
    }
}

bool LocalAuthority(uintptr_t pc) {
    return !net::IsClient() && engine::IsLive(pc) && pc == engine::LocalPlayerController() && At<uint8_t>(pc,0xC8)==3;
}
int __fastcall CountObjectiveItem(uintptr_t pc, void*, uintptr_t definition, uint32_t flags) {
    if (game::g_on.objectives && LocalAuthority(pc) && engine::IsA(definition,"FortItemDefinition") && engine::Name(definition)=="BluGloWorldItemData")
        {
        auto canonical=engine::Load(L"/Game/Missions/Secondary/BluGlo/BluGloWorldItemData.BluGloWorldItemData");
        return player::CountItems(pc,canonical?canonical:definition);
    }
    return reinterpret_cast<int(__thiscall*)(uintptr_t,uintptr_t,uint32_t)>(engine::Va(0x0084E5B0))(pc,definition,flags);
}
int __fastcall DeviceLevel(uintptr_t pc,void*,uintptr_t definition) {
    if (LocalAuthority(pc) && engine::IsA(definition,"FortOutpostItemDefinition")) {
        int level=player::StructureLevel(pc,definition);
        if(level>0) return level;
    }
    return reinterpret_cast<int(__thiscall*)(uintptr_t,uintptr_t)>(engine::Va(0x0089EA70))(pc,definition);
}
int __fastcall RemoveItemFromPlayer(uintptr_t pc, void*, uintptr_t definition, int32_t amount) {
    if (!game::g_on.objectives || !engine::IsA(pc, "FortPlayerController") || net::IsClient() || At<uint8_t>(pc,0xC8)!=3 ||
        !engine::IsA(definition, "FortItemDefinition") || amount <= 0) return 0;
    if (engine::Name(definition)=="BluGloWorldItemData") {
        auto canonical=engine::Load(L"/Game/Missions/Secondary/BluGlo/BluGloWorldItemData.BluGloWorldItemData");
        if (canonical) definition=canonical;
    }
    int have = player::CountItems(pc, definition);
    int taken = (std::min)(amount, have);
    int removed = taken > 0 ? player::RemoveItems(pc, definition, taken) : 0;
    LOG("objectives: deposit %d x %s: the player has %d, %d taken from the inventory", amount,
        engine::Name(definition).c_str(), have, removed);
    return removed;
}

uintptr_t MissionManager() {
    uintptr_t gameState = engine::GameState();
    return gameState ? At<uint32_t>(gameState, GameStateMissionManager) : 0;
}
}  // namespace

void Reset() {
    g_activated.clear();
    g_defenseFocus40.clear();g_missionGoal40=0;g_nextMissionGoal40=0;
    g_enabledAmplifier=0;
    g_defenseTarget=0; g_defenseMission=0; g_defenseLevel=0; g_amplifierWave.Reset();
}

bool Install() {
    bool ok = engine::PatchPointer(kActivateEntry, kTrueStub, reinterpret_cast<void*>(&ActivateObjective));
    ok &= engine::PatchPointer(kStartPlayingEntry, kTrueStub, reinterpret_cast<void*>(&StartPlayingObjective));
    ok &= engine::PatchPointer(kStopEntry, kStopStub, reinterpret_cast<void*>(&StopObjective));
    ok &= engine::PatchPointer(kSetMissionStatusEntry, kSetMissionStatus, reinterpret_cast<void*>(&SetMissionStatus));
    LOG("objectives: Activate/StartPlaying/StopObjective and SetMissionStatus %s", ok ? "replaced" : "NOT all replaced");
    return ok;
}

bool PatchDeposit() {
    bool ok = engine::PatchCall(kDepositCall, kRemoveItem, reinterpret_cast<void*>(&RemoveItemFromPlayer));
    bool count=engine::PatchCall(0x007340F3,0x0084E5B0,reinterpret_cast<void*>(&CountObjectiveItem));
    bool device=engine::PatchCall(0x00695800,0x0089EA70,reinterpret_cast<void*>(&DeviceLevel));
    LOG("objectives: deposit removal=%d count=%d device level=%d",int(ok),int(count),int(device));
    ok &= count && device;
    return ok;
}

void List() {
    uintptr_t manager = MissionManager();
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    LOG("objectives: %d mission(s)", count);
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if (!engine::IsLive(mission)) continue;
        LOG("  %s: %s", engine::Describe(mission).c_str(), StatusName(At<uint8_t>(mission, MissionStatus)));
        uintptr_t objectives = At<uint32_t>(mission, MissionActiveObjectives);
        int32_t num = At<int32_t>(mission, MissionActiveObjectives + 4);
        for (int32_t k = 0; objectives && k < num && k < 32; k++) {
            uintptr_t objective = At<uint32_t>(objectives, k * 4);
            if (engine::IsLive(objective))
                LOG("    %s: %s", engine::Name(objective).c_str(), StatusName(At<uint8_t>(objective, ObjectiveStatus)));
        }
    }
}

void ForceSuccess() {
    uintptr_t manager = MissionManager();
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if (!engine::IsLive(mission) || Finished(At<uint8_t>(mission, MissionStatus))) continue;
        auto set = reinterpret_cast<void(__thiscall*)(uintptr_t, uint32_t, uintptr_t)>(
            At<uint32_t>(At<uint32_t>(mission, 0), VtSetMissionStatus));
        set(mission, 2, 0);
    }
}

void SucceedInProgress(const char* missionClass) {
    uintptr_t manager = MissionManager();
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if (!engine::IsLive(mission) || !engine::IsA(mission, missionClass)) continue;
        uintptr_t objectives = At<uint32_t>(mission, MissionActiveObjectives);
        int32_t num = At<int32_t>(mission, MissionActiveObjectives + 4);
        std::vector<uintptr_t> running;  // collected first: the mission's reaction changes the list
        for (int32_t k = 0; objectives && k < num && k < 32; k++) {
            uintptr_t objective = At<uint32_t>(objectives, k * 4);
            if (engine::IsLive(objective) && At<uint8_t>(objective, ObjectiveStatus) == 1) running.push_back(objective);
        }
        for (uintptr_t objective : running) Stop(objective, 2);
    }
}

namespace {
// The outpost's activate step (Mission_OutpostSetup): after the deploy the core has to be used again ("Activate to
// Defend!") to start the defense. Its prompt stayed off (the mission's own re-enable never came) and using it only ran
// the core's blueprint; the server counted the use for the step. Both are done here, for the step in progress whose
// handle tags are the mission's ActivateObjectiveHandle.
constexpr int StormshieldDefended = 0x950, StormshieldBuilt = 0x951;
constexpr int TagSize = 8;  // FGameplayTag: an FName

uintptr_t ObjectProperty(uintptr_t object, const char* name) {
    uintptr_t property = engine::FindPropertyOn(At<uint32_t>(object, 0xC), name);
    return property ? At<uint32_t>(object, At<int32_t>(property, PropertyOffset)) : 0;
}

// The tags of a container property (the TArray at its start).
bool SameTags(uintptr_t a, uintptr_t b) {
    int32_t num = At<int32_t>(a, 4);
    if (num <= 0 || num != At<int32_t>(b, 4)) return false;
    for (int32_t i = 0; i < num; i++) {
        bool found = false;
        for (int32_t k = 0; k < num && !found; k++)
            found = memcmp(reinterpret_cast<const void*>(At<uint32_t>(a, 0) + i * TagSize),
                           reinterpret_cast<const void*>(At<uint32_t>(b, 0) + k * TagSize), TagSize) == 0;
        if (!found) return false;
    }
    return true;
}

// The outpost mission's objective in progress whose handle tags are the mission's handle property of that name.
uintptr_t StepInProgress(uintptr_t* outpostMission, const char* handleName) {
    uintptr_t manager = MissionManager();
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if (!engine::IsLive(mission) || !engine::IsA(mission, "Mission_OutpostSetup_C")) continue;
        uintptr_t handleProperty = engine::FindPropertyOn(At<uint32_t>(mission, 0xC), handleName);
        if (!handleProperty) return 0;
        uintptr_t wanted = mission + At<int32_t>(handleProperty, PropertyOffset);
        uintptr_t objectives = At<uint32_t>(mission, MissionActiveObjectives);
        int32_t num = At<int32_t>(mission, MissionActiveObjectives + 4);
        for (int32_t k = 0; objectives && k < num && k < 32; k++) {
            uintptr_t objective = At<uint32_t>(objectives, k * 4);
            if (!engine::IsLive(objective) || At<uint8_t>(objective, ObjectiveStatus) != 1) continue;
            uintptr_t handle = engine::FindPropertyOn(At<uint32_t>(objective, 0xC), "ObjectiveHandle");
            if (handle && SameTags(objective + At<int32_t>(handle, PropertyOffset), wanted)) {
                *outpostMission = mission;
                return objective;
            }
        }
    }
    return 0;
}

// Some Blueprint handlers inspect ObjectiveStatus before calling the native
// StartPlayingObjective slot. Reopen only an actual start event addressed to
// the same objective and mission (using reflected GUID/handle parameters).
void BeforeWaveStartEvent(uintptr_t objective,uintptr_t function,void* raw) {
    if(!raw || !game::g_on.objectives || !engine::IsLive(objective) ||
       At<uint8_t>(objective,ObjectiveStatus)!=2 ||
       !g_amplifierWave.CanReopen(objective,WaveKind(objective))) return;
    auto mission=At<uint32_t>(objective,ActorOwner);
    auto guid=engine::FindPropertyOn(At<uint32_t>(mission,0xC),"MissionGuid");
    auto handle=engine::FindPropertyOn(At<uint32_t>(objective,0xC),"ObjectiveHandle");
    auto eventGuid=engine::FindPropertyOn(function,"MissionGuid");
    auto eventHandle=engine::FindPropertyOn(function,"ObjectiveHandle");
    if(!guid || !handle || !eventGuid || !eventHandle) return; // native slot is the fallback
    if(At<int32_t>(guid,0x24)!=GuidSize || At<int32_t>(eventGuid,0x24)!=GuidSize ||
       At<int32_t>(handle,0x24)!=TagContainerSize || At<int32_t>(eventHandle,0x24)!=TagContainerSize) return;
    auto data=reinterpret_cast<uintptr_t>(raw);
    auto a=data+At<int32_t>(eventGuid,PropertyOffset), b=mission+At<int32_t>(guid,PropertyOffset);
    auto c=data+At<int32_t>(eventHandle,PropertyOffset), d=objective+At<int32_t>(handle,PropertyOffset);
    if(!mem::Readable(a,GuidSize) || !mem::Readable(b,GuidSize) ||
       !mem::Readable(c,TagContainerSize) || !mem::Readable(d,TagContainerSize) ||
       memcmp(reinterpret_cast<const void*>(a),reinterpret_cast<const void*>(b),GuidSize)!=0) return;
    int n=At<int32_t>(c,4);
    if(n<=0 || n>64 || n!=At<int32_t>(d,4) ||
       !mem::Readable(At<uint32_t>(c,0),n*TagSize) || !mem::Readable(At<uint32_t>(d,0),n*TagSize)) return;
    if(SameTags(c,d)) ReopenWaveObjective(objective);
}

uintptr_t ActivateStep(uintptr_t* outpostMission) {
    return StepInProgress(outpostMission, "ActivateObjectiveHandle");
}

uintptr_t DefenseActivationStep(uintptr_t* mission,int level) {
    if(level>1 && level<=6) {
        const std::string handle="ActivateLeg"+std::to_string(level);
        if(auto step=StepInProgress(mission,handle.c_str())) return step;
    }
    return ActivateStep(mission);
}
uintptr_t OutpostMission() {
    uintptr_t manager = MissionManager();
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if (engine::IsLive(mission) && engine::IsA(mission, "Mission_OutpostSetup_C")) return mission;
    }
    return 0;
}

// A later visit: the server rebuilt the outpost as the finished legs left it, from the player's saved structures (their
// levels, which this client looks up and doesn't find). The mission reads its legs' quests itself (HasCompletedLeg1-5)
// and from then on expects the core (leg 1) and amplifiers 1-4 (legs 2-5) built and defended; only then does it turn
// the control panels on (with no outpost quest running, Ray sends the player there). Each is built and defended here
// once the mission knows its leg is done.
void RestoreFinishedLegs(uintptr_t mission) {
    static const char* const kLegs[][2] = {
        { "HasCompletedLeg1", "BP_StormShieldCore" }, { "HasCompletedLeg2", "BP_StormShieldAmp_1" },
        { "HasCompletedLeg3", "BP_StormShieldAmp_2" }, { "HasCompletedLeg4", "BP_StormShieldAmp_3" },
        { "HasCompletedLeg5", "BP_StormShieldAmp_4" }, { "HasCompletedLeg6", "BP_StormShieldAmp_5" },
    };
    if (!engine::IsLive(mission)) return;
    int savedDefended = loadout::DefendedOutpostLevel(engine::LocalPlayerController());
    int legNumber = 0;
    for (const auto& leg : kLegs) {
        ++legNumber;
        if (savedDefended < legNumber) continue; // never turn a transient Blueprint leg flag into earned defense progress
        uintptr_t structure = ObjectProperty(mission, leg[1]);
        if (!engine::IsLive(structure)) continue;
        bool built = At<uint8_t>(structure, StormshieldBuilt) != 0, defended = At<uint8_t>(structure, StormshieldDefended) != 0;
        if (built && defended) continue;
        struct {
            bool flag;
            uint8_t padding[15];
        } build{ true };
        if (!built) CallEvent(structure, "EmergencySetBuildFlag", &build);
        if (!defended) CallEvent(structure, "WasDefended", nullptr);
        LOG("objectives: %s stands built and defended (%s)", engine::Name(structure).c_str(), leg[0]);
    }
}

// An installed amplifier can survive a revisit before the defense is won.
void RestorePendingAmplifier(uintptr_t mission,uintptr_t pc) {
    int level=loadout::InstalledOutpostLevel(pc);
    if(!engine::IsLive(mission) || level<2 || level>6 || level!=loadout::DefendedOutpostLevel(pc)+1) return;
    const std::string name="BP_StormShieldAmp_"+std::to_string(level-1);
    auto pad=ObjectProperty(mission,name.c_str());
    if(engine::IsLive(pad) && !At<uint8_t>(pad,StormshieldBuilt)) {
        struct {bool flag;uint8_t pad[15];} build{true};
        CallEvent(pad,"EmergencySetBuildFlag",&build);
        LOG("objectives: restored installed but undefended amplifier %d",level-1);
    }
}
// The defenses start their waves with StartMissionAIEncounterFromGeneratedProfile(CurrentDefenseNum), which reads the
// mission's GeneratedMissionOptions.GeneratedEncounterProfiles; the server's mission generator sized that array, one per
// MissionInfo encounter profile, and here it stayed empty, so no wave ever started (no husks, no countdown, no end). It
// gets those entries here, with each profile's index and type tags and no difficulty yet: the engine fills in the rest
// (difficulty, points, encounter options) when a defense starts, as it does when the difficulty changed.
constexpr int MissionInfoProperty = 0x24C, MissionGeneratedProfiles = 0x368 + 0x28;
constexpr int InfoEncounterProfiles = 0x1E0, InfoProfileSize = 0x3C, InfoProfileTags = 0x24;  // FFortEncounterProfile
constexpr int GeneratedProfileSize = 0x38, GeneratedProfileTags = 0x14, GeneratedProfileIndex = 0x34;
constexpr int TagContainerParents = 0xC;  // FGameplayTagContainer: GameplayTags, then ParentTags

void CopyTags(uintptr_t from, uintptr_t to) {
    for (int part : { 0, TagContainerParents }) {
        engine::TArray& target = At<engine::TArray>(to, part);
        for (int32_t i = 0; i < At<int32_t>(from, part + 4) && i < 64; i++)
            engine::Append(target, reinterpret_cast<const void*>(At<uint32_t>(from, part) + i * TagSize), TagSize);
    }
}

void AddEncounterProfiles(uintptr_t mission) {
    uintptr_t info = At<uint32_t>(mission, MissionInfoProperty);
    engine::TArray& profiles = At<engine::TArray>(mission, MissionGeneratedProfiles);
    if (!engine::IsLive(info) || profiles.num < 0 || profiles.num > 16) return;
    int32_t count = At<int32_t>(info, InfoEncounterProfiles + 4);
    if (profiles.num >= count || !At<uint32_t>(info, InfoEncounterProfiles)) return;
    for (int32_t i = profiles.num; i < count && i < 16; i++) {
        uint8_t profile[GeneratedProfileSize] = {};
        *reinterpret_cast<int32_t*>(profile + GeneratedProfileIndex) = i;
        if (!engine::Append(profiles, profile, GeneratedProfileSize)) break;
        CopyTags(At<uint32_t>(info, InfoEncounterProfiles) + i * InfoProfileSize + InfoProfileTags,
                 profiles.data + i * GeneratedProfileSize + GeneratedProfileTags);
    }
    LOG("objectives: %s has %d encounter profiles for its defenses (from %s)", engine::Name(mission).c_str(), profiles.num,
        engine::Name(info).c_str());
}
}  // namespace

void OnWaveStartEvent(uintptr_t objective,uintptr_t function,void* params) {
    BeforeWaveStartEvent(objective,function,params);
}

// The outpost mission works on the structures placed in the outpost's tiles through its own references to them
// (BP_StormShieldCore, the five amplifiers, Console1-4 for the control panels, the fabricator, harvesting optimizer,
// crafting table and storage vault), which the server's mission generator filled in; here they stayed null, so the
// mission never reached its core (no prompt, no defended state). They are filled in here, each from the live actors of
// its class in a fixed order.
void LinkOutpost() {
    static const struct {
        const char* property;
        const char* cls;
        int index;
    } kLinks[] = {
        { "BP_StormShieldCore", "BP_StormShield_Core_C", 0 },
        { "BP_StormShieldAmp_1", "BP_StormShield_Amplifier_C", 0 }, { "BP_StormShieldAmp_2", "BP_StormShield_Amplifier_C", 1 },
        { "BP_StormShieldAmp_3", "BP_StormShield_Amplifier_C", 2 }, { "BP_StormShieldAmp_4", "BP_StormShield_Amplifier_C", 3 },
        { "BP_StormShieldAmp_5", "BP_StormShield_Amplifier_C", 4 },
        { "Console1", "BP_Outpost_ControlPanel_C", 0 }, { "Console2", "BP_Outpost_ControlPanel_C", 1 },
        { "Console3", "BP_Outpost_ControlPanel_C", 2 }, { "Console4", "BP_Outpost_ControlPanel_C", 3 },
        { "Fabricator", "BP_Fabricator_C", 0 }, { "HarvestingOptimizer", "BP_HarvestingOptimizer_C", 0 },
        { "CraftingTable", "BP_CraftingTable_C", 0 }, { "StorageVault", "BP_StorageVault_C", 0 },
    };
    std::vector<std::string> classes;
    for (const auto& link : kLinks)
        if (std::find(classes.begin(), classes.end(), link.cls) == classes.end()) classes.push_back(link.cls);
    std::vector<std::vector<uintptr_t>> actors = engine::FindAllOf(classes);  // one pass: a scan per class took seconds
    for (auto& ofClass : actors)
        std::sort(ofClass.begin(), ofClass.end(), [](uintptr_t a, uintptr_t b) { return engine::Name(a) < engine::Name(b); });
    uintptr_t manager = MissionManager();
    uintptr_t missions = manager ? At<uint32_t>(manager, MissionManagerMissions) : 0;
    int32_t count = manager ? At<int32_t>(manager, MissionManagerMissions + 4) : 0;
    for (int32_t i = 0; missions && i < count && i < 16; i++) {
        uintptr_t mission = At<uint32_t>(missions, i * 4);
        if (!engine::IsLive(mission) || !engine::IsA(mission, "Mission_OutpostSetup_C")) continue;
        std::string linked, missing;
        for (const auto& link : kLinks) {
            uintptr_t property = engine::FindPropertyOn(At<uint32_t>(mission, 0xC), link.property);
            if (!property || At<uint32_t>(mission, At<int32_t>(property, PropertyOffset))) continue;
            const auto& ofClass = actors[std::find(classes.begin(), classes.end(), link.cls) - classes.begin()];
            if (link.index >= static_cast<int>(ofClass.size())) {
                missing += std::string(" ") + link.property;
                continue;
            }
            At<uint32_t>(mission, At<int32_t>(property, PropertyOffset)) = static_cast<uint32_t>(ofClass[link.index]);
            linked += std::string(" ") + link.property;
        }
        if (!linked.empty() || !missing.empty())
            LOG("objectives: %s linked to its structures:%s%s%s", engine::Name(mission).c_str(), linked.c_str(),
                missing.empty() ? "" : "; none for", missing.c_str());
        AddEncounterProfiles(mission);
    }
}

uintptr_t OutpostCore() {
    uintptr_t mission = OutpostMission();
    uintptr_t core = mission ? ObjectProperty(mission, "BP_StormShieldCore") : 0;
    return engine::IsLive(core) ? core : 0;
}

int ObservedDefenseLevel() {
    uintptr_t mission=OutpostMission();
    if(!engine::IsLive(mission)) return 0;
    const char* names[]={"BP_StormShieldCore","BP_StormShieldAmp_1","BP_StormShieldAmp_2","BP_StormShieldAmp_3","BP_StormShieldAmp_4","BP_StormShieldAmp_5"};
    int level=0;
    for(auto name:names) {
        auto structure=ObjectProperty(mission,name);
        if(!engine::IsLive(structure) || !At<uint8_t>(structure,StormshieldBuilt) || !At<uint8_t>(structure,StormshieldDefended)) break;
        ++level;
    }
    return level;
}
uintptr_t NextAmplifier(uintptr_t pc) {
    if(!game::Outpost() || net::IsClient() || pc!=engine::LocalPlayerController() || !engine::IsLive(pc) || At<uint8_t>(pc,0xC8)!=3) return 0;
    const int defended=loadout::DefendedOutpostLevel(pc),level=defended+1;
    int active=loadout::ActiveDefenseLevel(pc),installed=loadout::InstalledOutpostLevel(pc);
    if(defended<1 || defended>=6 || active!=level || installed>=level) {
        static std::tuple<int,int,int> last{-1,-1,-1};
        auto state=std::make_tuple(defended,active,installed);
        if(last!=state) {LOG("objectives: amplifier gate defended=%d active=%d installed=%d expected=%d",defended,active,installed,level);last=state;}
        return 0;
    }
    auto mission=OutpostMission();if(!engine::IsLive(mission)) return 0;
    const std::string name="BP_StormShieldAmp_"+std::to_string(defended);
    auto pad=ObjectProperty(mission,name.c_str());
    return engine::IsLive(pad) && !At<uint8_t>(pad,StormshieldBuilt) ? pad : 0;
}
void AmplifierBuilt(uintptr_t core) {
    // EmergencySetBuildFlag fires the original built event. Never complete arbitrary objectives here.
    LOG("objectives: amplifier built: %s; defense still required",engine::Name(core).c_str());
    if(!game::Outpost() || net::IsClient() || !engine::IsLive(core) || !At<uint8_t>(core,StormshieldBuilt)) return;
    auto pc=engine::LocalPlayerController();int level=loadout::InstalledOutpostLevel(pc);
    auto mission=OutpostMission();
    if(level<2 || level>6 || !engine::IsLive(mission) || ObjectProperty(mission,("BP_StormShieldAmp_"+std::to_string(level-1)).c_str())!=core) return;
    // Some legs reuse the deploy handle. Only advance a matching, active deployment objective.
    uintptr_t owner=0;
    if(auto step=StepInProgress(&owner,"DeployCoreObjectiveHandle")) if(owner==mission) Stop(step,2);
    if(!At<uint8_t>(core,StormshieldDefended) && !g_defenseTarget) {
        auto f=reflected::Boolean(At<uint32_t>(core,0xC),"CanInteract",0x2000);
        CallEvent(core,"EnableInteract",nullptr);if(f)reflected::Set(f,core,true);
    }

}
void SaveObservedDefense() {
    if(!game::Outpost() || net::IsClient()) return;
    auto pc=engine::LocalPlayerController();
    loadout::ReportDefense(pc,ObservedDefenseLevel());
}
void SyncDeviceActors(uintptr_t mission,uintptr_t pc) {
    if(!LocalAuthority(pc) || !engine::IsLive(mission)) return;
    const char* names[]={"HarvestingOptimizer","Fabricator","CraftingTable","StorageVault"};
    for(auto name:names) {
        auto actor=ObjectProperty(mission,name);
        if(!engine::IsLive(actor) || !engine::IsA(actor,"OutpostStructureBase")) continue;
        auto property=engine::FindPropertyOn(At<uint32_t>(actor,0xC),"OutpostOwnerStructureLevel");
        if(!property || At<int32_t>(property,PropertyOffset)!=0x948) continue;
        auto definition=At<uint32_t>(actor,0x94C);
        if(!engine::IsA(definition,"FortOutpostItemDefinition")) continue;
        int level=player::StructureLevel(pc,definition);
        if(level<=0 || At<int32_t>(actor,0x948)==level) continue;
        At<int32_t>(actor,0x948)=level;
        reinterpret_cast<void(__thiscall*)(uintptr_t)>(engine::Va(0x006968A0))(actor);
        LOG("objectives: restored physical device %s level %d",name,level);
    }
}
// Keep the interaction gate separate from installation and actual defense completion.
void DisableShieldPrompt(uintptr_t actor) {
    if (!engine::IsLive(actor)) return;
    auto f=reflected::Boolean(At<uint32_t>(actor,0xC),"CanInteract",0x2000);
    if (!f || !reflected::Get(f,actor)) return;
    CallEvent(actor,"DisableInteract",nullptr);
    reflected::Set(f,actor,false);
}
bool ShieldInteractionBlocked(uintptr_t actor) {
    return game::Outpost() && engine::IsLive(actor) && (actor==g_defenseTarget ||
        (engine::IsA(actor,"BP_StormShield_Amplifier_C") && At<uint8_t>(actor,StormshieldDefended)));
}
bool ReadyAmplifier(uintptr_t actor,uintptr_t pc) {
    if(!LocalAuthority(pc) || !game::Outpost() || g_defenseTarget || !engine::IsLive(actor) || !engine::IsA(actor,"BP_StormShield_Amplifier_C"))return false;
    int level=loadout::ExpectedDefenseLevel(pc);
    if(level<2 || level>6 || loadout::InstalledOutpostLevel(pc)!=level || loadout::ActiveDefenseLevel(pc)!=level) return false;
    auto mission=OutpostMission();
    if(!engine::IsLive(mission) || ObjectProperty(mission,("BP_StormShieldAmp_"+std::to_string(level-1)).c_str())!=actor) return false;
    auto enabled=reflected::Boolean(At<uint32_t>(actor,0xC),"CanInteract",0x2000);
    return At<uint8_t>(actor,StormshieldBuilt) && !At<uint8_t>(actor,StormshieldDefended) && reflected::Get(enabled,actor);
}
int ActiveDefenseForMission(uintptr_t mission) {
    if(!game::Outpost() || !g_defenseTarget || !engine::IsLive(g_defenseTarget) || mission!=OutpostMission()) return 0;
    return g_defenseLevel;
}
uintptr_t MissionDefenseTarget(uint64_t now) {
    if(game::Outpost()||net::IsClient())return 0;
    if(now<g_nextMissionGoal40&&DefenseActor40(g_missionGoal40))return g_missionGoal40;
    if(now<g_nextMissionGoal40)return 0;
    g_nextMissionGoal40=now+2000;g_missionGoal40=0;
    bool defending=false;
    std::string activeMission;
    const auto manager=MissionManager();
    if(!engine::IsLive(manager))return 0;
    const auto missions=At<uint32_t>(manager,MissionManagerMissions);
    const int count=At<int32_t>(manager,MissionManagerMissions+4);
    // Use real active defense objectives, not arbitrary scenic actors or mission locate steps.
    const char* const fields[]={"DefenseTarget","DefendActor","TargetActor","ObjectiveActor","BuildingActor","Atlas","BP_Atlas","Balloon","DamageBalloon","DeadDropBalloon","BP_DeadDrop_Balloon","Stockpile","BP_Stockpile","Refinery","BP_Refinery","Siphon","BP_Siphon","SiphonTank","StormShield","BP_StormShield","ReactorControl"};
    for(int i=0;missions&&i<count&&i<32;++i){
        auto mission=At<uint32_t>(missions,i*4);
        if(!engine::IsLive(mission)||At<uint8_t>(mission,MissionStatus)!=1)continue;
        const auto array=At<uint32_t>(mission,MissionActiveObjectives);const int num=At<int32_t>(mission,MissionActiveObjectives+4);
        for(int j=0;array&&j<num&&j<64;++j){
            auto obj=At<uint32_t>(array,j*4);
            if(!engine::IsLive(obj)||At<uint8_t>(obj,ObjectiveStatus)!=1||!DefenseStep40(obj))continue;
            defending=true;activeMission=engine::Name(At<uint32_t>(mission,ue::obj::Class));
            for(const auto& f:g_defenseFocus40){
                if(f.objective==obj&&f.objectiveName==At<int32_t>(obj,0x10)&&f.objectiveNumber==At<int32_t>(obj,0x14)&&DefenseActor40(f.actor)&&f.actorName==At<int32_t>(f.actor,0x10)&&f.actorNumber==At<int32_t>(f.actor,0x14))return g_missionGoal40=f.actor;
            }
            for(auto owner:{obj,mission})for(auto name:fields){
                auto field=otsafety::FieldOf(At<uint32_t>(owner,ue::obj::Class),name,"ObjectProperty",4);
                auto actor=field?At<uint32_t>(owner,field.off):0;
                if(DefenseActor40(actor))return g_missionGoal40=actor;
            }
        }
    }
    if(!defending)return 0;
    struct Candidate {const char* mission;const char* path;};
    constexpr Candidate known[]={
        {"Mission_DeadDrop_C","/Game/Missions/Primary/DeadDrop/BP_DamageBalloon.BP_DamageBalloon_C"},
        {"Mission_DeadDrop_C","/Game/Missions/Primary/DeadDrop/BP_DeadDrop_Balloon.BP_DeadDrop_Balloon_C"},
        {"Mission_DeliverGoods_C","/Game/Missions/Primary/DeliverGoods/Props/BP_Refinery.BP_Refinery_C"},
        {"Mission_DeliverGoods_C","/Game/Missions/Primary/DeliverGoods/Props/BP_Stockpile.BP_Stockpile_C"},
        {"Mission_Gates_C","/Game/Blueprints/Adventures/Gate/BP_Atlas.BP_Atlas_C"},
        {"Mission_ScoutAndSupply_C","/Game/Missions/Primary/ScoutAndSupply/Props/BP_ReactorControl.BP_ReactorControl_C"},
        {"Mission_StormShield_C","/Game/Missions/Primary/StormShield/Props/BP_StormShield.BP_StormShield_C"},
        {"Mission_BluGloSiphon_C","/Game/Missions/Secondary/BluGloSiphon/Props/BP_SiphonTank.BP_SiphonTank_C"},
        {"Mission_BluGloSiphon_C","/Game/Missions/Secondary/BluGloSiphon/Props/BP_Siphon.BP_Siphon_C"},
    };
    for(const auto& candidate:known){
        if(activeMission!=candidate.mission)continue;
        auto cls=engine::FindClass(candidate.path);if(!cls)continue;
        engine::TArray actors{};
        reinterpret_cast<void(__cdecl*)(uintptr_t,uintptr_t,engine::TArray*)>(engine::Va(0x016B4FB0))(engine::World(),cls,&actors);
        uintptr_t target=0;int valid=0;
        for(int i=0;actors.data&&i<actors.num;++i){auto actor=At<uint32_t>(actors.data,i*4);if(DefenseActor40(actor)){target=actor;++valid;}}
        engine::Free(reinterpret_cast<void*>(actors.data));
        if(valid==1)return g_missionGoal40=target;
    }
    // A cached ATLAS is only a fallback in an ATLAS/launcher defense, not for other missions.
    if(activeMission.find("Atlas")!=std::string::npos||activeMission.find("Gate")!=std::string::npos)
        if(auto actor=atlas::Goal();DefenseActor40(actor))return g_missionGoal40=actor;
    return 0;
}
uintptr_t DefenseTarget() {
    if (!engine::IsLive(g_defenseTarget) || At<uint8_t>(g_defenseTarget,StormshieldDefended)) return 0;
    if(g_defenseLevel==2 && g_amplifierWave.AttackCore()) {
        auto core=OutpostCore();
        return g_amplifierWave.Goal(g_defenseTarget,
            engine::IsLive(core) && At<uint8_t>(core,StormshieldBuilt) ? core : 0);
    }
    return g_defenseTarget;
}
void NoteShieldActivation(uintptr_t structure) {
    if (!game::Outpost() || net::IsClient() || g_defenseTarget || !engine::IsLive(structure) ||
        !At<uint8_t>(structure,StormshieldBuilt) || At<uint8_t>(structure,StormshieldDefended)) return;
    uintptr_t mission=0;
    auto pc=engine::LocalPlayerController();
    if (!DefenseActivationStep(&mission,loadout::ExpectedDefenseLevel(pc))) {
        // A resumed installed amplifier can expose its original activation prompt without
        // recreating the deploy/activate objective. Track its real interaction, not a fabricated objective.
        mission=OutpostMission();
        auto enabled=reflected::Boolean(At<uint32_t>(structure,0xC),"CanInteract",0x2000);
        if(!engine::IsLive(mission) || !reflected::Get(enabled,structure) || loadout::ActiveDefenseLevel(pc)!=loadout::ExpectedDefenseLevel(pc)) return;
    }
    int level=loadout::ExpectedDefenseLevel(pc);
    if(level<1 || level>6) return;
    std::string name=level==1 ? "BP_StormShieldCore" : "BP_StormShieldAmp_"+std::to_string(level-1);
    if(ObjectProperty(mission,name.c_str())!=structure) return;
    g_amplifierWave.Reset();g_defenseTarget=structure;g_defenseMission=mission;g_defenseLevel=level;
    LOG("objectives: defense %d activated at %s",level,engine::Name(structure).c_str());
}
void OutpostTick() {
    static std::string lastWhy;
    auto why = [](const std::string& reason) {
        if (reason != lastWhy) LOG("objectives: outpost check: %s", reason.c_str());
        lastWhy = reason;
    };
    if (g_defenseTarget) {
        auto m=OutpostMission();
        if(engine::IsLive(m)) {
            AddEncounterProfiles(m);
            static uint64_t nextPhaseLog=0;
            if(GetTickCount64()>=nextPhaseLog) {
                nextPhaseLog=GetTickCount64()+15000;
                LOG("objectives: defense progress expected=%d observed=%d generated profiles=%d mission status=%d",g_defenseLevel,ObservedDefenseLevel(),At<engine::TArray>(m,MissionGeneratedProfiles).num,At<uint8_t>(m,MissionStatus));
                List();
            }
        }
        if (engine::IsLive(g_defenseTarget)) DisableShieldPrompt(g_defenseTarget);
        if (g_defenseLevel>0 && ObservedDefenseLevel()>=g_defenseLevel) {
            endzone::FinishObservedOutpost(m,g_defenseLevel);
            g_defenseTarget=0;g_defenseMission=0;g_defenseLevel=0;g_amplifierWave.Reset();
        } else if (!engine::IsLive(g_defenseTarget) || (engine::IsLive(m) && Finished(At<uint8_t>(m,MissionStatus)))) {
            g_defenseTarget=0;g_defenseMission=0;g_defenseLevel=0;g_amplifierWave.Reset();
        }
    }
    SaveObservedDefense();
    loadout::SyncOutpostShield(engine::LocalPlayerController());
    RestoreFinishedLegs(OutpostMission());
    auto pc=engine::LocalPlayerController();
    RestorePendingAmplifier(OutpostMission(),pc);
    SyncDeviceActors(OutpostMission(),pc);
    if(auto pad=NextAmplifier(pc)) {
        auto item=loadout::AmplifierDefinition();
        if(engine::IsA(item,"FortIngredientItemDefinition") && player::CountItems(pc,item)>0) {
            auto enabled=reflected::Boolean(At<uint32_t>(pad,0xC),"CanInteract",0x2000);
            if(g_enabledAmplifier!=pad || (enabled && !reflected::Get(enabled,pad))) {
                bool first=g_enabledAmplifier!=pad;g_enabledAmplifier=pad;
                CallEvent(pad,"EnableInteract",nullptr);
                if(enabled) reflected::Set(enabled,pad,true);
                if(first) LOG("objectives: eligible amplifier socket enabled: %s (inventory=%d, reflected flag=%d)",engine::Name(pad).c_str(),player::CountItems(pc,item),int(bool(enabled)));
            }
        } else g_enabledAmplifier=0;
    } else g_enabledAmplifier=0;
    uintptr_t mission = 0;
    // The core deployed before its step started (a co-op player, or the same moment): the step counts it.
    if (uintptr_t deploy = StepInProgress(&mission, "DeployCoreObjectiveHandle")) {
        int expected=loadout::ExpectedDefenseLevel(pc);
        const std::string name=expected==1?"BP_StormShieldCore":"BP_StormShieldAmp_"+std::to_string(expected-1);
        uintptr_t deployed=expected>=1&&expected<=6?ObjectProperty(mission,name.c_str()):0;
        if (engine::IsLive(deployed) && At<uint8_t>(deployed, StormshieldBuilt)) {
            LOG("objectives: %s stands already: the deploy step succeeds", engine::Name(deployed).c_str());
            Stop(deploy, 2);
        }
    }
    if (g_defenseTarget) return why("defense active; activate prompt disabled");
    // Defended shields must never be re-enabled by this fallback.
    auto outpost=OutpostMission();
    if(engine::IsLive(outpost)) for(int i=1;i<=6;i++) {
        std::string name=i==1 ? "BP_StormShieldCore" : "BP_StormShieldAmp_"+std::to_string(i-1);
        auto shield=ObjectProperty(outpost,name.c_str());
        if(i>1 && engine::IsLive(shield) && At<uint8_t>(shield,StormshieldDefended)) DisableShieldPrompt(shield);
    }
    int expected=loadout::ExpectedDefenseLevel(pc);
    if (!DefenseActivationStep(&mission,expected)) {
        // A saved, un-defended amplifier is still a valid activation target after re-entering the outpost.
        if(expected<2 || expected!=loadout::InstalledOutpostLevel(pc) || expected!=loadout::ActiveDefenseLevel(pc)) return why("no activate step in progress");
        mission=OutpostMission();if(!engine::IsLive(mission))return;
    }
    uintptr_t core = 0;
    if(expected>=1 && expected<=6) {
        std::string name=expected==1?"BP_StormShieldCore":"BP_StormShieldAmp_"+std::to_string(expected-1);
        core=ObjectProperty(mission,name.c_str());
    }
    if (!engine::IsLive(core)) return why("the mission has no built, undefended shield");
    if (!At<uint8_t>(core, StormshieldBuilt) || At<uint8_t>(core, StormshieldDefended)) return why("the core isn't built, or is defended");
    auto canInteract=reflected::Boolean(At<uint32_t>(core,0xC),"CanInteract",0x2000);
    if (!canInteract) return why("the core has no CanInteract");
    if (reflected::Get(canInteract,core)) return why("the core's prompt is on");
    CallEvent(core,"EnableInteract",nullptr);
    reflected::Set(canInteract,core,true);
    LOG("objectives: %s can be activated now", engine::Name(core).c_str());
}

void OnStormshieldUsed(uintptr_t structure) {
    uintptr_t mission = 0;
    NoteShieldActivation(structure);
    uintptr_t step = DefenseActivationStep(&mission,loadout::ExpectedDefenseLevel(engine::LocalPlayerController()));
    if (g_defenseTarget!=structure || !engine::IsLive(structure) || !At<uint8_t>(structure, StormshieldBuilt) || At<uint8_t>(structure, StormshieldDefended))
        return;
    LOG("objectives: %s activated", engine::Name(structure).c_str());
    DisableShieldPrompt(structure);
    if(step) Stop(step, 2);
    List();
}

}  // namespace objectives
