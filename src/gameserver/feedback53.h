#pragma once
#include "engine.h"
#include "montage53.h"
#include "legacy_voice.h"
#include "mission.h"
#include "director_safety.h"
#include "memory.h"
#include "ue.h"
#include "log.h"
#include <windows.h>
#include <cmath>
namespace feedback53 {
inline uintptr_t Load(const wchar_t* path,const char* type){auto a=engine::Load(path);return engine::IsLive(a)&&engine::IsA(a,type)?a:0;}
inline bool Sound(uintptr_t context,uintptr_t sound,float volume,float pitch){
    auto fn=engine::FindFunction("/Script/Engine.GameplayStatics.PlaySound2D"),lib=engine::FindObject("/Script/Engine.Default__GameplayStatics","GameplayStatics");
    if(!engine::IsLive(context)||!engine::IsLive(sound)||!lib||otsafety::Params(fn)!=24)return false;
    struct Args{uint32_t context,sound;float volume,pitch,start;uint32_t concurrency;} p{static_cast<uint32_t>(context),static_cast<uint32_t>(sound),volume,pitch,0,0};
    engine::ProcessEvent(lib,fn,&p);return true;
}
inline void Fall(uintptr_t pawn){
    if(!engine::IsLive(pawn)||pawn!=engine::PawnOf(engine::LocalPlayerController())||endzone::Transitioning())return;
    auto pc=engine::LocalPlayerController();auto bank=loadout::HeroVoiceBank53(pc);int gender=loadout::HeroGender53(pc);
    const wchar_t* cue=nullptr;
    if(bank=="Soldier")cue=gender==2?L"/Game/Sounds/Fort_Human_VO/Soldier/Female/soldier_f_TookDamageLarge_Cue.soldier_f_TookDamageLarge_Cue":L"/Game/Sounds/Fort_Human_VO/Male_01/male_01_TookDamageLarge_Cue.male_01_TookDamageLarge_Cue";
    if(bank=="Constructor")cue=gender==2?L"/Game/Sounds/Fort_Human_VO/Constructor/Female/cons_f_TookDamageLarge_Cue.cons_f_TookDamageLarge_Cue":L"/Game/Sounds/Fort_Human_VO/Constructor/Male/cons_m_TookDamageLarge_Cue.cons_m_TookDamageLarge_Cue";
    if(bank=="Ninja")cue=gender==2?L"/Game/Sounds/Fort_Human_VO/Ninja/Female/ninja_f_TookDamageLarge_Cue.ninja_f_TookDamageLarge_Cue":L"/Game/Sounds/Fort_Human_VO/Ninja/Male/ninja_m_TookDamageLarge_Cue.ninja_m_TookDamageLarge_Cue";
    if(bank=="Outlander")cue=gender==2?L"/Game/Sounds/Fort_Human_VO/Outlander/Female/outlander_f_TookDamageLarge_Cue.outlander_f_TookDamageLarge_Cue":L"/Game/Sounds/Fort_Human_VO/Outlander/Male/outlander_m_TookDamageLarge_Cue.outlander_m_TookDamageLarge_Cue";
    auto voice=cue?Load(cue,"SoundBase"):0;
    bool played=voice&&Sound(pawn,voice,1.f,legacyvoice::CuePitchAvailable54(voice,pc)?1.f:loadout::HeroVoicePitch(pc)/100.f);
    auto montage=Load(L"/Game/Animation/Game/MainPlayer/Montages/General/AdditiveHitReacts.AdditiveHitReacts","AnimMontage");
    auto cls=mem::ReadOr<uint32_t>(pawn+ue::obj::Class);auto meshF=otsafety::FieldOf(cls,"Mesh","ObjectProperty",4);auto mesh=meshF?mem::ReadOr<uint32_t>(pawn+meshF.off):0;
    auto skeletal=otsafety::FieldOf(mem::ReadOr<uint32_t>(mesh+ue::obj::Class),"SkeletalMesh","ObjectProperty",4);auto skinned=skeletal?mem::ReadOr<uint32_t>(mesh+skeletal.off):0;
    auto skeleton=[](uintptr_t a){if(!engine::IsLive(a))return uintptr_t(0);auto f=otsafety::FieldOf(mem::ReadOr<uint32_t>(a+ue::obj::Class),"Skeleton","ObjectProperty",4);return f?uintptr_t(mem::ReadOr<uint32_t>(a+f.off)):0;};
    auto fn=engine::FindFunctionOn(cls,"PlayAnimMontage");auto anim=otsafety::FieldOf(fn,"AnimMontage","ObjectProperty",4),rate=otsafety::FieldOf(fn,"InPlayRate","FloatProperty",4),ret=otsafety::FieldOf(fn,"ReturnValue","FloatProperty",4);
    float duration=0;const auto sk=skeleton(skinned);
    if(sk&&sk==skeleton(montage)&&otsafety::Params(fn)&&anim&&rate&&ret&&engine::IsLive(pawn)){
        alignas(8) unsigned char args[512]{};otsafety::Put(args,anim,static_cast<uint32_t>(montage));otsafety::Put(args,rate,1.f);engine::ProcessEvent(pawn,fn,args);std::memcpy(&duration,args+ret.off,4);
    }
    if(duration<=0.f&&engine::IsLive(pawn))duration=montage53::Play(pawn,montage);
    LOG("feedback53: fall voice=%d hit montage duration=%.2f",played,duration);
}
inline void Music(uintptr_t world,uintptr_t pawn,bool allowed,ULONGLONG now){
    static uintptr_t oldWorld=0;static ULONGLONG next=0;static unsigned index=0;
    if(world!=oldWorld){oldWorld=world;next=now+35000;index=static_cast<unsigned>(now%4);}
    if(!allowed||!world||now<next||!engine::IsLive(pawn))return;
    next=now+120000;
    static const wchar_t* tracks[]={
        L"/Game/Sounds/Fort_Music/Onboarding/fortnite_onboarding_cave_music.fortnite_onboarding_cave_music",
        L"/Game/Sounds/Fort_Music/CombatMusic/fort_action_high_layer.fort_action_high_layer",
        L"/Game/Sounds/Fort_Music/Daytime/fortnite_daytime_music_positive_one.fortnite_daytime_music_positive_one",
        L"/Game/Sounds/Fort_Music/Daytime/fortnite_daytime_music_positive_two.fortnite_daytime_music_positive_two"};
    static const wchar_t* nightTracks[]={
        L"/Game/Sounds/Fort_Music/Stingers/spooky_synths_18.spooky_synths_18",
        L"/Game/Sounds/Fort_Music/Stingers/spooky_synths_19.spooky_synths_19",
        L"/Game/Sounds/Fort_Music/Stingers/spooky_synths_20.spooky_synths_20",
        L"/Game/Sounds/Fort_Music/Music_Elements/music_darkbell_bend_01.music_darkbell_bend_01",
        L"/Game/Sounds/Fort_Music/Music_Elements/music_darkbell_bend_02.music_darkbell_bend_02"};
    float hour=0;int phase=0;const bool night=director::ClockRead(hour,phase)&&phase==3;
    const auto slot=index++;auto sound=Load(night?nightTracks[slot%5]:tracks[slot%4],"SoundWave");if(!sound)return;
    auto duration=otsafety::FieldOf(mem::ReadOr<uint32_t>(sound+ue::obj::Class),"Duration","FloatProperty",4);
    float seconds=duration?mem::ReadOr<float>(sound+duration.off):0.f;
    if(!std::isfinite(seconds)||seconds<=0.f||seconds>600.f)return;
    if(Sound(pawn,sound,.35f,1.f)){next=now+static_cast<ULONGLONG>(seconds*1000.f)+90000;LOG("music53: mission track %s %.1fs",engine::Name(sound).c_str(),seconds);}
}
}
