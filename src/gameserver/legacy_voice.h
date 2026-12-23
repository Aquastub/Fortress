#pragma once
#include "engine.h"
#include "mission.h"
#include "hook.h"
#include <windows.h>
#include <set>
#include <map>
#include <cctype>
#include "log.h"
#include "memory.h"
#include "ue.h"
#include "legacy_voice_data.h"
#include "legacy_tts.h"
#include "legacy_tts_data.h"
#include <cmath>
#include <algorithm>
#include <cstring>
#include <string>

namespace legacyvoice {
// Reviewed original recordings; route directly to exported SoundWave assets.
// Original recordings first; offline male TTS for missing lines.
inline bool g_enabled=true;
inline bool g_contextual=true;  // broader matching requested; strict disables new approximate pairs
inline bool g_loading=false;  // game-thread only
inline DWORD g_audioGameThread=0;
inline bool g_nativeAudioInstalled=false;
inline std::wstring AssetPath(const std::string& name) {
    std::wstring w(name.begin(),name.end());
    return L"/Game/Sounds/Fort_Human_VO/Announcer/"+w+L"."+w;
}
inline bool AudioCall(const std::string& path) {
    return path=="/Script/Engine.GameplayStatics.PlaySound2D" ||
           path=="/Script/Engine.GameplayStatics.PlaySoundAtLocation" ||
           path=="/Script/Engine.GameplayStatics.SpawnSound2D" ||
           path=="/Script/Engine.GameplayStatics.CreateSound2D" ||
           path=="/Script/Engine.GameplayStatics.SpawnSoundAtLocation" ||
           path=="/Script/Engine.GameplayStatics.SpawnSoundAttached" ||
           path=="/Script/Engine.AudioComponent.SetSound" ||
           path=="/Script/Engine.AudioComponent.Play";
}
inline bool OriginalAnnouncerPath(const std::string& full) {
    return voice30::BankOf(full)==voice30::Bank::Announcer;
}
inline bool OriginalRayPath(const std::string& full) {
    return voice30::BankOf(full)==voice30::Bank::Ray;
}
inline int SoundOffset(uintptr_t owner,const char* name,int limit,const char* type="ObjectProperty") {
    const auto p=engine::FindPropertyOn(owner,name);
    if(!p||!engine::IsA(p,type)) return -1;
    const int off=mem::ReadOr<int32_t>(p+0x3c,-1);
    const int actualSize=mem::ReadOr<int32_t>(owner+0x28,-1); // UStruct::PropertiesSize
    if(off<0||off>limit-4||actualSize<4||off>actualSize-4||mem::ReadOr<int32_t>(p+0x24)!=4) return -1;
    return off;
}
inline uintptr_t LoadSound(const std::string& name) {
    if(g_loading) return 0;
    struct LoadingGuard {LoadingGuard(){g_loading=true;} ~LoadingGuard(){g_loading=false;}} guard;
    const auto sound=engine::Load(AssetPath(name));
    if(sound&&!mem::Readable(sound,0x1c))mem::Snapshot();
    return sound && engine::IsA(sound,"SoundBase")?sound:0;
}
inline uintptr_t LoadOriginalWave(const char* name) {
    if(!name||!IsOriginalWave(name)) return 0;
    const auto sound=LoadSound(name);
    if(!sound||!engine::IsLive(sound)||!engine::IsA(sound,"SoundWave")) return 0;
    std::lock_guard<std::recursive_mutex> lock(engine::Lock());
    return OriginalAnnouncerPath(ue::PathName(sound))?sound:0;
}
struct Swap {
    uintptr_t slot=0;
    uint32_t previous=0,replacement=0;
    void Restore() const {
        if(slot && mem::Readable(slot,4) && mem::ReadOr<uint32_t>(slot)==replacement)
            engine::At<uint32_t>(slot,0)=previous;
    }
};
inline std::set<std::string> g_unmappedVoice;
inline std::set<std::string> g_failedVoice;
inline std::set<std::string> g_unverifiedOriginalCue;
inline unsigned g_mutedVoice=0;
inline unsigned g_nativeSwaps=0;
inline unsigned g_originalCueSwaps=0;
inline unsigned g_exactTextSwaps=0;
inline unsigned g_reflectedSwaps=0;
inline unsigned g_missingVolume=0;
inline Swap ChangeVolume(uintptr_t slot,float value) {
    if(!slot||!mem::Readable(slot,4))return {};
    const auto old=mem::ReadOr<float>(slot,-1.0f);
    if(!std::isfinite(old)||old<0.0f||old>1000.0f)return {};
    uint32_t previous=0,replacement=0;std::memcpy(&previous,&old,4);std::memcpy(&replacement,&value,4);
    engine::At<uint32_t>(slot,0)=replacement;
    return {slot,previous,replacement};
}
// Apply the hero-specific multiplier only to a reflected playback owned by
// the current local mission pawn. Do not edit shared SoundCue assets.
inline bool g_pitchApplied53=false;
// Many Blueprint calls use native exec directly instead of ProcessEvent. For solo
// missions, use the authored SoundCue PitchMultiplier when reflection exposes it.
// This is scoped to the current hero/world, restored before any other world or
// multiplayer playback. No guessed FActiveSound pitch offset or PAK edits.
inline bool HeroVoicePath54(const std::string& path,uintptr_t pc,bool ownerKnown=false){
    const auto bank=loadout::HeroVoiceBank53(pc);const int gender=loadout::HeroGender53(pc);
    if(bank.empty()||(gender!=1&&gender!=2))return false;
    const std::string root="/Game/Sounds/Fort_Human_VO/";
    if(path.rfind(root,0)!=0)return false;
    const auto relative=path.substr(root.size());
    if(relative.rfind("Male_01/",0)==0)return gender==1;
    if(relative.rfind(bank+(gender==2?"/Female/":"/Male/"),0)==0)return true;
    if(ownerKnown)for(const auto* other:{"Soldier","Constructor","Ninja","Outlander"})if(relative.rfind(std::string(other)+(gender==2?"/Female/":"/Male/"),0)==0)return true;
    return false;
}
inline bool SoloPitch54(){return g_nativeAudioInstalled&&!net::IsClient()&&net::JoinedControllers().empty()&&!endzone::ReturnLoading()&&engine::IsA(engine::GameState(),"FortGameStateZone");}
inline int CuePitchOffset54(uintptr_t sound){
    if(!engine::IsLive(sound)||!engine::IsA(sound,"SoundCue"))return -1;
    return SoundOffset(mem::ReadOr<uint32_t>(sound+ue::obj::Class),"PitchMultiplier",0x1000,"FloatProperty");
}
inline bool CuePitchAvailable54(uintptr_t sound,uintptr_t pc){return SoloPitch54()&&CuePitchOffset54(sound)>=0&&HeroVoicePath54(ue::PathName(sound),pc);}
struct CuePitchRecord54{int index=-1,name=-1,number=-1,offset=-1;float original=1.f,applied=1.f;};
inline std::map<uintptr_t,CuePitchRecord54> g_cuePitch54;
inline uintptr_t g_pitchWorld54=0,g_pitchPawn54=0;
inline int g_voiceValue54=100;
inline bool SameCue54(uintptr_t sound,const CuePitchRecord54& r){return engine::IsLive(sound)&&mem::ReadOr<int32_t>(sound+ue::obj::Index,-1)==r.index&&mem::ReadOr<int32_t>(sound+ue::obj::Name,-1)==r.name&&mem::ReadOr<int32_t>(sound+ue::obj::NameNumber,-1)==r.number&&CuePitchOffset54(sound)==r.offset;}
inline void RestoreCuePitch54(){
    for(auto& e:g_cuePitch54){auto sound=e.first;auto& r=e.second;
        if(SameCue54(sound,r)&&mem::ReadOr<float>(sound+r.offset)==r.applied)engine::At<float>(sound,r.offset)=r.original;
    }g_cuePitch54.clear();
}
inline void TickPitch54(){
    if(!engine::Ready())return;
    auto w=engine::World();auto pc=engine::LocalPlayerController(),pawn=engine::PawnOf(pc);
    const int pitch=engine::IsLive(pc)?loadout::HeroVoicePitch(pc):100;
    if(w!=g_pitchWorld54||pawn!=g_pitchPawn54||pitch!=g_voiceValue54||(!g_cuePitch54.empty()&&!SoloPitch54()))RestoreCuePitch54();
    g_pitchWorld54=w;g_pitchPawn54=pawn;g_voiceValue54=pitch;
}
inline void NativePitch54(uintptr_t sound){
    if(!engine::IsLive(sound)||!engine::IsA(sound,"SoundBase"))return;
    auto name=engine::Name(sound);std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    if(name.rfind("soldier_",0)&&name.rfind("male_01",0)&&name.rfind("cons_",0)&&name.rfind("ninja_",0)&&name.rfind("outlander_",0))return;
    TickPitch54();
    auto pc=engine::LocalPlayerController();if(!engine::IsLive(pc)||!SoloPitch54()||!HeroVoicePath54(ue::PathName(sound),pc))return;
    const int off=CuePitchOffset54(sound);if(off<0){static std::set<std::string> missing;if(missing.size()<200&&missing.insert(name).second)LOG("voice54: native voice %s has no reflected cue pitch; awaiting active-sound layout",name.c_str());return;}
    auto old=g_cuePitch54.find(sound);if(old!=g_cuePitch54.end()&&SameCue54(sound,old->second))return;
    if(old!=g_cuePitch54.end())g_cuePitch54.erase(old);
    const float base=mem::ReadOr<float>(sound+off,-1.f);if(!std::isfinite(base)||base<.2f||base>4.f)return;
    if(g_cuePitch54.size()>=512)return;
    const float applied=base*g_voiceValue54/100.f;
    g_cuePitch54.emplace(sound,CuePitchRecord54{mem::ReadOr<int32_t>(sound+ue::obj::Index,-1),mem::ReadOr<int32_t>(sound+ue::obj::Name,-1),mem::ReadOr<int32_t>(sound+ue::obj::NameNumber,-1),off,base,applied});
    engine::At<float>(sound,off)=applied;
    LOG("voice54: native cue %s hero pitch %d%% (%.3f -> %.3f)",name.c_str(),g_voiceValue54,base,applied);
}
inline Swap HeroPitch52(uintptr_t object,uintptr_t function,void* params) {
    if(g_pitchApplied53||g_loading||endzone::ReturnLoading()||!engine::IsA(engine::GameState(),"FortGameStateZone")||!engine::IsLive(function))return {};
    const auto name=engine::Name(function);if(name!="Play"&&name!="SpawnSoundAttached"&&name!="PlaySound2D"&&name!="SpawnSound2D"&&name!="CreateSound2D"&&name!="PlaySoundAtLocation"&&name!="SpawnSoundAtLocation")return {};
    auto pc=engine::LocalPlayerController();if(!engine::IsLive(pc))return {};
    auto pawn=engine::PawnOf(pc);
    if(!engine::IsLive(pawn)||!engine::IsA(pawn,"FortPlayerPawn"))return {};
    uintptr_t soundSlot=0,pitchSlot=0,owner=0;
    if(name=="Play"&&engine::IsLive(object)&&engine::IsA(object,"AudioComponent")){
        auto cls=mem::ReadOr<uint32_t>(object+ue::obj::Class);
        auto f=engine::FindFunctionOn(cls,"GetOwner");
        if(!engine::IsLive(f)||mem::ReadOr<int32_t>(f+0x28)!=4||SoundOffset(f,"ReturnValue",4)!=0)return {};
        uint32_t result=0;engine::ProcessEvent(object,f,&result);owner=result;
        auto s=SoundOffset(cls,"Sound",0x1000),p=SoundOffset(cls,"PitchMultiplier",0x1000,"FloatProperty");
        if(s>=0&&p>=0){soundSlot=object+s;pitchSlot=object+p;}
    }else if(name=="SpawnSoundAttached"&&params){
        auto a=SoundOffset(function,"AttachToComponent",0x200),s=SoundOffset(function,"Sound",0x200),p=SoundOffset(function,"PitchMultiplier",0x200,"FloatProperty");
        if(a<0||s<0||p<0)return {};
        auto base=reinterpret_cast<uintptr_t>(params);auto comp=mem::ReadOr<uint32_t>(base+a);
        if(!engine::IsLive(comp))return {};
        auto f=engine::FindFunctionOn(mem::ReadOr<uint32_t>(comp+ue::obj::Class),"GetOwner");
        if(!engine::IsLive(f)||mem::ReadOr<int32_t>(f+0x28)!=4||SoundOffset(f,"ReturnValue",4)!=0)return {};
        uint32_t result=0;engine::ProcessEvent(comp,f,&result);owner=result;soundSlot=base+s;pitchSlot=base+p;
    }else if(params){
        auto s=SoundOffset(function,"Sound",0x200),p=SoundOffset(function,"PitchMultiplier",0x200,"FloatProperty"),c=SoundOffset(function,"WorldContextObject",0x200);
        // Context-only play is safe for the local pawn; unowned 2D voice is only attributed in solo play.
        if(s<0||p<0||c<0)return {};
        const auto base=reinterpret_cast<uintptr_t>(params);owner=mem::ReadOr<uint32_t>(base+c);
        if(owner==pc)owner=pawn;
        if(owner!=pawn&&!net::IsClient()&&net::JoinedControllers().empty())owner=pawn;
        soundSlot=base+s;pitchSlot=base+p;
    }
    const bool solo=!net::IsClient()&&net::JoinedControllers().empty();
    if((owner!=pawn&&!solo)||!soundSlot||!pitchSlot)return {};
    auto sound=mem::ReadOr<uint32_t>(soundSlot);if(!engine::IsLive(sound)||!engine::IsA(sound,"SoundBase"))return {};
    const auto path=ue::PathName(sound);
    if(!HeroVoicePath54(path,pc,owner==pawn&&!solo))return {};
    const auto bank=loadout::HeroVoiceBank53(pc);
    // Native cue path already covers this asset. Do not multiply twice.
    if(CuePitchAvailable54(sound,pc))return {};
    const auto pitch=loadout::HeroVoicePitch(pc);const auto original=mem::ReadOr<float>(pitchSlot,-1.f);
    if(!std::isfinite(original)||original<0.2f||original>4.f)return {};
    static int logged=-1;if(logged!=pitch){logged=pitch;LOG("hero53: local %s voice pitch %d%% applied via %s",bank.c_str(),pitch,name.c_str());}
    return ChangeVolume(pitchSlot,original*pitch/100.f);
}
inline const char* MatchVoice(voice30::Bank bank,uintptr_t sound,const std::string& name,bool& exactText){
    const auto* match=bank==voice30::Bank::Ray?Replacement(name,false):OriginalWaveForCue(name);
    if(!match&&bank==voice30::Bank::Ray){
        struct Guard{Guard(){g_loading=true;}~Guard(){g_loading=false;}} guard;
        match=legacytts::FindExactOriginal(sound,name);exactText=match!=nullptr;
    }
    if(!match&&bank==voice30::Bank::Ray&&g_contextual&&(!legacytts::g_enabled||!legacytts::AuthoredText(name)))match=Replacement(name,true);
    return match;
}
inline bool KnownOriginal(voice30::Bank bank,uintptr_t sound,const std::string& name){
    return bank==voice30::Bank::Announcer&&IsOriginalWave(name)&&engine::IsA(sound,"SoundWave");
}
inline void LogMuted(voice30::Bank bank,uintptr_t sound,const std::string& path,const std::string& name){
    ++g_mutedVoice;
    auto& seen=bank==voice30::Bank::Ray?g_unmappedVoice:g_unverifiedOriginalCue;
    if(seen.insert(path).second){
        LOG("announcer30: no authentic match; muted %s",path.c_str());
        // Log the original line's available subtitle/notification or previous paraphrase,
        // without playing TTS. This aids future mapping and never changes UI or quest data.
        struct Guard{Guard(){g_loading=true;}~Guard(){g_loading=false;}} guard;
        legacytts::LogUnmatched(sound,name);
    }
}
inline Swap Before(uintptr_t object,uintptr_t function,void* params) {
    // Native device route is authoritative. Only use reflected fallback if it failed to install.
    if(g_nativeAudioInstalled||!g_enabled||g_loading||!function) return {};
    const auto name=engine::Name(function);
    uintptr_t slot=0,volumeSlot=0;
    if(name=="Play") {
        if(!engine::IsA(object,"AudioComponent")) return {};
        const auto cls=mem::ReadOr<uint32_t>(object+ue::obj::Class);
        const int offset=SoundOffset(cls,"Sound",0x1000);
        if(offset>=0) slot=object+offset;
        const int v=SoundOffset(cls,"VolumeMultiplier",0x1000,"FloatProperty");
        if(v>=0)volumeSlot=object+v;
    } else if(params) {
        int offset=SoundOffset(function,name=="SetSound"?"NewSound":"Sound",0x200);
        if(offset<0 && name=="SetSound") offset=SoundOffset(function,"Sound",0x200);
        if(offset>=0) slot=reinterpret_cast<uintptr_t>(params)+offset;
        const int v=SoundOffset(function,"VolumeMultiplier",0x200,"FloatProperty");
        if(v>=0)volumeSlot=reinterpret_cast<uintptr_t>(params)+v;
    }
    if(!slot||!mem::Readable(slot,4)) return {};
    const auto old=mem::ReadOr<uint32_t>(slot);
    if(!old||!engine::IsLive(old)||!engine::IsA(old,"SoundBase")) return {};
    std::string path;
    {std::lock_guard<std::recursive_mutex> lock(engine::Lock());path=ue::PathName(old);}
    auto bank=voice30::BankOf(path);if(bank==voice30::Bank::Other)return {};
    const auto oldName=engine::Name(old);
    if(KnownOriginal(bank,old,oldName))return {};
    bool exactText=false;
    const auto* match=MatchVoice(bank,old,oldName,exactText);
    auto replacement=match?LoadOriginalWave(match):0;
    if((name=="Play"&&!engine::IsLive(object))||!mem::Readable(slot,4)||mem::ReadOr<uint32_t>(slot)!=old) return {};
    if(replacement&&engine::IsLive(replacement)) {
        engine::At<uint32_t>(slot,0)=static_cast<uint32_t>(replacement);
        ++g_reflectedSwaps;if(exactText)++g_exactTextSwaps;
        LOG("announcer30: reflected %s -> %s (%s)",oldName.c_str(),match,name.c_str());
        return {slot,old,static_cast<uint32_t>(replacement)};
    }
    // SetSound only sets a pointer, not an actual playback. Never speak or mute on assignment.
    if(name=="SetSound")return {};
    if(volumeSlot){
        const auto vol=mem::ReadOr<float>(volumeSlot,-1.f);bool spoken=false;
        if(legacytts::g_enabled&&std::isfinite(vol)&&vol>0.001f&&vol<=8.f){
            struct Guard{Guard(){g_loading=true;}~Guard(){g_loading=false;}} guard;
            spoken=legacytts::SpeakFor(old,oldName,vol);
        }
        if(auto mute=ChangeVolume(volumeSlot,0.f);mute.slot){if(!spoken)LogMuted(bank,old,path,oldName);return mute;}
        if(spoken)legacytts::Stop();
    }
    if(g_missingVolume++<10)LOG("announcer30: reflected fallback could not mute %s (%s)",path.c_str(),name.c_str());
    return {};
}
// Verified in CL-2870186: both PlaySound2D (0x16bdaf0) and AudioComponent
// PlayInternal (0x15deb00) construct an active sound on the stack and call this
// device entry with one pointer (thiscall, ret 4). Its first field is SoundBase*;
// the device copies the active sound for playback. Exchange that field before
// copying, then restore the caller's stack. No changes to assets or sound nodes.
using AddActiveSoundFn=void(__fastcall*)(uintptr_t,void*,uintptr_t);
inline AddActiveSoundFn g_addActiveSound=nullptr;
inline void __fastcall AddActiveSoundHook(uintptr_t device,void* edx,uintptr_t active) {
    Swap soundSwap{},volumeSwap{};
    if(GetCurrentThreadId()==g_audioGameThread&&!g_loading&&!endzone::ReturnLoading()&&active&&mem::Readable(active,4))NativePitch54(mem::ReadOr<uint32_t>(active));
    // The UE object system and asset loading are game-thread only. Preserve the verified
    // native call convention, and do not touch unrelated sounds or unrecognized threads.
    if(GetCurrentThreadId()==g_audioGameThread&&g_enabled&&!g_loading&&!endzone::ReturnLoading()&&active&&mem::Readable(active,4)) {
        const auto old=mem::ReadOr<uint32_t>(active);
        if(old&&engine::IsLive(old)) {
            const std::string name=engine::Name(old);
            if(voice30::CandidateName(name)||IsPreview(name)) {
                std::string path;
                {std::lock_guard<std::recursive_mutex> lock(engine::Lock());path=ue::PathName(old);}
                const auto bank=voice30::BankOf(path);
                if(bank!=voice30::Bank::Other&&engine::IsA(old,"SoundBase")) {
                    constexpr int kActiveVolume=0x48; // verified CL-2870186 FActiveSound volume multiplier
                    const auto volSlot=active+kActiveVolume;
                    bool exactText=false;
                    const bool existing=KnownOriginal(bank,old,name);
                    const auto* match=existing?nullptr:MatchVoice(bank,old,name,exactText);
                    if(match){
                        const auto sound=LoadOriginalWave(match);
                        if(sound&&engine::IsLive(old)&&mem::Readable(active,4)&&mem::ReadOr<uint32_t>(active)==old){
                            engine::At<uint32_t>(active,0)=static_cast<uint32_t>(sound);
                            soundSwap={active,old,static_cast<uint32_t>(sound)};
                            if(bank==voice30::Bank::Ray)++g_nativeSwaps;else ++g_originalCueSwaps;
                            if(exactText)++g_exactTextSwaps;
                            LOG("announcer30: %s -> authentic SoundWave %s (%s)",name.c_str(),match,exactText?"exact game subtitle":bank==voice30::Bank::Announcer?"original cue":Replacement(name,false)?"same-event":"contextual");
                        }else if(g_failedVoice.insert(path).second)LOG("announcer30: original wave unavailable %s -> %s",path.c_str(),match);
                    }
                    const bool original=existing||soundSwap.slot;
                    bool spoken=false;
                    const auto volume=mem::ReadOr<float>(volSlot,-1.f);
                    if(!original&&legacytts::g_enabled&&std::isfinite(volume)&&volume>0.001f&&volume<=8.0f&&mem::ReadOr<uint32_t>(active)==old){
                        struct Guard{Guard(){g_loading=true;}~Guard(){g_loading=false;}} guard;
                        spoken=legacytts::SpeakFor(old,name,volume);
                    }
                    switch(voice30::Choose(bank,original,spoken)){
                        case voice30::Route::Original:
                            legacytts::Stop(); // no synthetic dialogue overlapping genuine audio
                            if(std::isfinite(volume)&&volume>0.001f&&volume<=8.f)volumeSwap=ChangeVolume(volSlot,(std::min)(volume*2.5f,8.f));
                            break;
                        case voice30::Route::Synthetic:
                        case voice30::Route::Mute:
                            // Zero, not 60 dB attenuation: avoid audible female leakage from amplified cues.
                            // Native sound is still submitted; subtitle display depends on the original engine.
                            if(mem::ReadOr<uint32_t>(active)==old)volumeSwap=ChangeVolume(volSlot,0.f);
                            if(volumeSwap.slot){if(!spoken)LogMuted(bank,old,path,name);}
                            else{if(spoken)legacytts::Stop();if(g_missingVolume++<10)LOG("announcer30: cannot mute invalid volume for %s",path.c_str());}
                            break;
                        default:break;
                    }
                }
            }
        }
    }
    g_addActiveSound(device,edx,active);
    volumeSwap.Restore();
    soundSwap.Restore();
}
inline bool InstallNativeAudio() {
    // This prologue is relocation-free and comprises three whole instructions.
    constexpr uint8_t expected[]={0x83,0xEC,0x10,0x56,0x8B,0xF1};
    g_audioGameThread=GetCurrentThreadId();
    g_nativeAudioInstalled=hook::Install(engine::Va(0x015953F0),expected,sizeof(expected),
        reinterpret_cast<void*>(&AddActiveSoundHook),reinterpret_cast<void**>(&g_addActiveSound));
    LOG("announcer52: native audio device hook %s; original recordings first, TTS %s",g_nativeAudioInstalled?"installed":"FAILED (reflected fallback)",legacytts::g_enabled?"on":"off");
    return g_nativeAudioInstalled;
}
inline void Command(const std::string& arg) {
    if(arg=="originals") {g_enabled=true;legacytts::Command("tts off");LOG("announcer30: genuine recordings only, unmatched dialogue muted");return;}
    if(legacytts::Command(arg))return;
    if(arg=="status") {
        LOG("announcer30: enabled=%d contextual=%d native=%d TTS enabled=%d Ray substitutions=%u original cue reroutes=%u exact text matches=%u reflected=%u TTS=%u muted=%u unmatched Ray=%u unmatched old cues=%u failed loads=%u volume failures=%u original subtitle index=%u",
            int(g_enabled),int(g_contextual),int(g_nativeAudioInstalled),int(legacytts::g_enabled),g_nativeSwaps,g_originalCueSwaps,g_exactTextSwaps,g_reflectedSwaps,legacytts::SpokenCount(),g_mutedVoice,unsigned(g_unmappedVoice.size()),unsigned(g_unverifiedOriginalCue.size()),unsigned(g_failedVoice.size()),g_missingVolume,legacytts::OriginalTextCount());
        return;
    }
    if(arg=="strict"||arg=="broad") {
        g_contextual=arg=="broad";
        LOG("legacy announcer: contextual substitutes %s",g_contextual?"ON":"OFF");
        return;
    }
    if(arg=="on"||arg=="off") {
        g_enabled=arg=="on";
        if(!g_enabled)legacytts::Stop();
        LOG("legacy announcer: automatic matching %s",g_enabled?"ON":"OFF");
        return;
    }
    if(arg=="list") {
        for(const auto* asset:kPreviewAssets) LOG("legacy announcer: %s",asset);
        return;
    }
    const std::string name=arg.empty()?"annc_M_ATL_StartMission_01":arg;
    if(!IsPreview(name)) {LOG("legacy announcer: unknown asset; use announcer list");return;}
    const auto sound=LoadSound(name);
    const auto world=engine::World();
    const auto statics=engine::FindObject("/Script/Engine.Default__GameplayStatics","GameplayStatics");
    const auto fn=engine::FindFunction("/Script/Engine.GameplayStatics.PlaySound2D");
    if(!sound||!world||!statics||!fn){LOG("legacy announcer: preview could not load or no world");return;}
    // Existing OT6.5 PlaySound2D parameter layout (also used by weapons.cpp).
    struct {uintptr_t context,sound;float volume,pitch,startTime;uintptr_t concurrency;}
        p{world,sound,1.0f,1.0f,0.0f,0};
    engine::ProcessEvent(statics,fn,&p);
    LOG("legacy announcer: preview requested for %s",name.c_str());
}
}
