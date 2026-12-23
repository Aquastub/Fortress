#pragma once
#include "engine.h"
#include "memory.h"
#include "log.h"
#include "reflected_bool.h"
#include "survival34_policy.h"
#include "taker35_policy.h"
#include <cstring>
#include <cmath>
#include <string>
#include <cwchar>
#include <map>
namespace otsafety {
// Reflected calls only: reject incompatible parameter layouts rather than guessing offsets.
struct Field {int off=-1,size=0;uintptr_t prop=0;explicit operator bool() const{return off>=0&&size>0&&prop;}};
inline Field FieldOf(uintptr_t owner,const char* name,const char* type,int maxSize=0) {
    const auto p=engine::FindPropertyOn(owner,name);
    if(!p||!engine::IsA(p,type)||mem::ReadOr<int32_t>(p+0x20)!=1) return {};
    int off=mem::ReadOr<int32_t>(p+0x3c,-1),size=mem::ReadOr<int32_t>(p+0x24),total=mem::ReadOr<int32_t>(owner+0x28);
    if(off<0||size<=0||total<=0||off>total-size||(maxSize&&size!=maxSize))return {};
    return {off,size,p};
}
inline int Params(uintptr_t fn){int n=mem::ReadOr<int32_t>(fn+0x28);return n>0&&n<=512?n:0;}
template<class T> inline bool Put(unsigned char* buf,Field f,const T& v){if(!f||f.size!=sizeof(T))return false;std::memcpy(buf+f.off,&v,sizeof(T));return true;}
inline bool Flag(unsigned char* buf,uintptr_t fn,const char* name,int bytes,bool v){auto f=reflected::Boolean(fn,name,bytes);return f&&reflected::Set(f,reinterpret_cast<uintptr_t>(buf),v);}
// Visibility trace verifies a walkable solid surface close to the navmesh point. No mesh/actor destruction.
// This also rejects navmesh polygons underneath terrain or inside rocks. Incompatible reflection
// falls back to the existing projection/collision checks, logged explicitly (no hard-coded hit layout).
inline bool GroundSupport(float* point,bool strict=false,uintptr_t ignoredActor=0,float minNormal=0.55f) {
    static const auto fn=[](){auto f=engine::FindFunction("/Script/Engine.KismetSystemLibrary.LineTraceSingle_NEW");return f?f:engine::FindFunction("/Script/Engine.KismetSystemLibrary.LineTraceSingle");}();
    static auto lib=engine::FindObject("/Script/Engine.Default__KismetSystemLibrary","KismetSystemLibrary");
    static const auto ctx=FieldOf(fn,"WorldContextObject","ObjectProperty",4), start=FieldOf(fn,"Start","StructProperty",12),end=FieldOf(fn,"End","StructProperty",12),chan=FieldOf(fn,"TraceChannel","ByteProperty",1),hit=FieldOf(fn,"OutHit","StructProperty"),ignore=FieldOf(fn,"ActorsToIgnore","ArrayProperty",12),debug=FieldOf(fn,"DrawDebugType","ByteProperty",1);
    static const int bytes=Params(fn);static const auto result=reflected::Boolean(fn,"ReturnValue",bytes);
    // CL-2870186 UStructProperty constructor at D885B0 writes the referenced struct at +0x50.
    static const auto st=hit?mem::ReadOr<uint32_t>(hit.prop+0x50):0;
    static const auto impact=FieldOf(st,"ImpactPoint","StructProperty",12),normal=FieldOf(st,"ImpactNormal","StructProperty",12);
    if(!fn||!lib||!bytes||!ctx||!start||!end||!chan||!hit||!ignore||!debug||!result||!impact||!normal||impact.off+12>hit.size||normal.off+12>hit.size){static bool logged=false;if(!logged){logged=true;LOG("director: ground trace unavailable (fn=%d lib=%d params=%d context=%d start=%d end=%d channel=%d hit=%d ignore=%d debug=%d return=%d impact=%d normal=%d); using navmesh guards",fn!=0,lib!=0,bytes,!!ctx,!!start,!!end,!!chan,!!hit,!!ignore,!!debug,!!result,!!impact,!!normal);}return !strict;}
    alignas(8) unsigned char buf[512]{};
    uint32_t worldContext=static_cast<uint32_t>(engine::IsLive(ignoredActor)?ignoredActor:engine::GameMode());
    float a[3]={point[0],point[1],point[2]+550.0f},b[3]={point[0],point[1],point[2]-200.0f};
    Put(buf,ctx,worldContext);Put(buf,start,a);Put(buf,end,b);
    // TraceTypeQuery1 maps to Visibility in standard UE4 collision settings. No complex/debug drawing.
    Put(buf,chan,uint8_t(0));Put(buf,debug,uint8_t(0));
    static const auto complex=reflected::Boolean(fn,"bTraceComplex",bytes),self=reflected::Boolean(fn,"bIgnoreSelf",bytes);
    if(!reflected::Set(complex,reinterpret_cast<uintptr_t>(buf),false)||!reflected::Set(self,reinterpret_cast<uintptr_t>(buf),true)){static bool logged=false;if(!logged){logged=true;LOG("director: trace boolean layout unavailable; retaining navmesh guards");}return !strict;}
    engine::ProcessEvent(lib,fn,buf);
    if(!reflected::Get(result,reinterpret_cast<uintptr_t>(buf)))return false;
    float surface[3],n[3];std::memcpy(surface,buf+hit.off+impact.off,12);std::memcpy(n,buf+hit.off+normal.off,12);
    if(!std::isfinite(surface[0])||!std::isfinite(surface[1])||!std::isfinite(surface[2])||!std::isfinite(n[2])||n[2]<minNormal||n[2]>1.01f||std::abs(surface[2]-point[2])>100.0f)return false;
    static bool logged=false;if(!logged){logged=true;LOG("director: original ground trace returned a walkable surface");}
    point[2]=surface[2];return true;
}
inline float SpawnCapsuleDimension(uintptr_t cls,float fallback,bool radius){
    if(!engine::IsChildOf(cls,"FortAIPawn"))return fallback;
    static std::map<std::pair<uintptr_t,bool>,std::pair<uintptr_t,float>> cache;
    auto cdo=mem::ReadOr<uint32_t>(cls+0xA8);if(!engine::IsLive(cdo))return fallback;
    auto key=std::make_pair(cls,radius);auto known=cache.find(key);if(known!=cache.end()&&known->second.first==cdo)return known->second.second;
    auto field=FieldOf(cls,"CapsuleComponent","ObjectProperty",4);if(!field)return fallback;
    auto capsule=mem::ReadOr<uint32_t>(cdo+field.off);if(!engine::IsA(capsule,"CapsuleComponent"))return fallback;
    auto fn=engine::FindFunction(radius?"/Script/Engine.CapsuleComponent.GetScaledCapsuleRadius":"/Script/Engine.CapsuleComponent.GetScaledCapsuleHalfHeight");
    auto result=FieldOf(fn,"ReturnValue","FloatProperty",4);if(!Params(fn)||!result)return fallback;
    alignas(8) unsigned char p[512]{};engine::ProcessEvent(capsule,fn,p);float v=0;std::memcpy(&v,p+result.off,4);
    if(std::isfinite(v)&&v>=20.f&&v<=400.f){cache[key]={cdo,v};return v;}return fallback;
}
inline float SpawnHalfHeight(uintptr_t cls,float fallback){return SpawnCapsuleDimension(cls,fallback,false);}
inline float SpawnRadius(uintptr_t cls,float fallback){return SpawnCapsuleDimension(cls,fallback,true);}
inline void ClearTakerMark(uintptr_t pawn,uintptr_t instigator=0) {
    auto asc=mem::ReadOr<uint32_t>(pawn+0x770);
    if(!engine::IsA(asc,"AbilitySystemComponent"))return;
    static const auto fn=engine::FindFunction("/Script/GameplayAbilities.AbilitySystemComponent.RemoveActiveGameplayEffectBySourceEffect");
    static const auto effect=[](uintptr_t f){auto x=FieldOf(f,"GameplayEffect","ClassProperty",4);return x?x:FieldOf(f,"GameplayEffectClass","ClassProperty",4);}(fn);
    static const auto source=[](uintptr_t f){auto x=FieldOf(f,"InstigatorAbilitySystemComponent","ObjectProperty",4);return x?x:FieldOf(f,"InstigatorFilterComponent","ObjectProperty",4);}(fn);
    static const auto stacks=FieldOf(fn,"StacksToRemove","IntProperty",4);
    if(!fn||!Params(fn)||!effect||!source||!stacks){static bool logged=false;if(!logged){logged=true;LOG("director: Taker mark removal function layout unavailable");}return;}
    static uintptr_t mark=0;
    static ULONGLONG retry=0;
    if(!mark||!engine::IsLive(mark)){const auto now=GetTickCount64();if(now<retry)return;retry=now+30000;mark=engine::Load(L"/Game/Abilities/NPC/Taker/GE_TakerMarkForDeath.GE_TakerMarkForDeath_C");}
    if(!engine::IsChildOf(mark,"GameplayEffect"))return;
    const auto countFn=engine::FindFunction("/Script/GameplayAbilities.AbilitySystemComponent.GetGameplayEffectCount");
    const auto countClass=[](uintptr_t f){auto x=FieldOf(f,"SourceGameplayEffect","ClassProperty",4);return x?x:FieldOf(f,"GameplayEffectClass","ClassProperty",4);}(countFn),countSource=FieldOf(countFn,"OptionalInstigatorFilterComponent","ObjectProperty",4),countReturn=FieldOf(countFn,"ReturnValue","IntProperty",4);
    auto count=[&](){if(!Params(countFn)||!countClass||!countSource||!countReturn)return -1;alignas(8) unsigned char q[512]{};Put(q,countClass,static_cast<uint32_t>(mark));Put(q,countSource,static_cast<uint32_t>(instigator));auto ongoing=reflected::Boolean(countFn,"bEnforceOnGoingCheck",Params(countFn));if(ongoing)reflected::Set(ongoing,reinterpret_cast<uintptr_t>(q),false);engine::ProcessEvent(asc,countFn,q);int n=0;std::memcpy(&n,q+countReturn.off,4);return n;};
    const int before=count();if(before<=0){if(before<0){static bool logged=false;if(!logged){logged=true;LOG("director: mark count layout unavailable; avoiding repeated blind effect removal");}}return;}
    alignas(8) unsigned char p[512]{};Put(p,effect,static_cast<uint32_t>(mark));Put(p,source,static_cast<uint32_t>(instigator));Put(p,stacks,int32_t(-1));
    engine::ProcessEvent(asc,fn,p);
    if(before>0) LOG("director: stale Taker mark on %s before=%d after=%d",engine::Name(pawn).c_str(),before,count());
    else {static bool logged=false;if(!logged){logged=true;LOG("director: stale Taker mark cleanup submitted; count unavailable");}}
}
// Create the one constant FText through the engine. Keep its owning return value for the process
// lifetime; borrowed copies are used as notification inputs. No per-alarm FText allocation.
template<int Kind=0> inline bool MissionNotice(const void* str,uintptr_t pc) {
    alignas(8) static unsigned char storage[512]{};
    static int textOff=-1,textSize=0;
    if(textOff<0){
        auto fn=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_StringToText"),lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
        auto in=FieldOf(fn,"InString","StrProperty",12),out=FieldOf(fn,"ReturnValue","TextProperty");
        if(!fn||!lib||!Params(fn)||!in||!out||out.size<8||out.size>32||(in.off<out.off+out.size&&out.off<in.off+in.size))return false;
        std::memcpy(storage+in.off,str,12);engine::ProcessEvent(lib,fn,storage);
        uint32_t data=0;std::memcpy(&data,storage+out.off,4);if(!data)return false;
        textOff=out.off;textSize=out.size;
    }
    auto lib=engine::FindObject("/Script/FortniteGame.Default__FortMissionLibrary","FortMissionLibrary");
    if(!lib||!pc)return false;
    // Use the original player-targeted tutorial notification route, documented in FortMission.cpp.
    auto fn=engine::FindFunction("/Script/FortniteGame.FortMissionLibrary.StartTutorialNotification");
    auto player=FieldOf(fn,"Player","ObjectProperty",4);if(!player)player=FieldOf(fn,"PlayerController","ObjectProperty",4);
    auto text=FieldOf(fn,"NotificationText","TextProperty");int n=Params(fn);
    if(!fn||!n||!player||!text||text.size!=textSize)return false;
    alignas(8) unsigned char p[512]{};Put(p,player,static_cast<uint32_t>(pc));std::memcpy(p+text.off,storage+textOff,textSize);
    auto display=FieldOf(fn,"DisplayTime","FloatProperty",4);if(display)Put(p,display,6.0f);
    auto context=FieldOf(fn,"WorldContextObject","ObjectProperty",4);if(context)Put(p,context,static_cast<uint32_t>(pc));
    engine::ProcessEvent(lib,fn,p);return true;
}
template<int Kind> inline void ShowNotice(const wchar_t* msg) {
    struct FString32 {uint32_t data;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(msg)),static_cast<int32_t>(std::wcslen(msg)+1),static_cast<int32_t>(std::wcslen(msg)+1)};
    auto fn=engine::FindFunction("/Script/Engine.KismetSystemLibrary.PrintString"),lib=engine::FindObject("/Script/Engine.Default__KismetSystemLibrary","KismetSystemLibrary");
    auto ctx=FieldOf(fn,"WorldContextObject","ObjectProperty",4),text=FieldOf(fn,"InString","StrProperty",12),color=FieldOf(fn,"TextColor","StructProperty",16),duration=FieldOf(fn,"Duration","FloatProperty",4);
    int n=Params(fn);bool submitted=false;
    const bool nativeNotice=MissionNotice<Kind>(&str,engine::LocalPlayerController());
    if(fn&&lib&&n&&ctx&&text&&color&&duration){alignas(8) unsigned char p[512]{};float rgba[4]={1.0f,0.2f,0.05f,1.0f};Put(p,ctx,static_cast<uint32_t>(engine::GameMode()));Put(p,text,str);Put(p,color,rgba);Put(p,duration,6.0f);if(Flag(p,fn,"bPrintToScreen",n,true)&&Flag(p,fn,"bPrintToLog",n,false)){engine::ProcessEvent(lib,fn,p);submitted=true;}}
    // ClientMessage is a separate HUD/chat fallback for shipping builds that compile out PrintString.
    auto client=engine::FindFunction("/Script/Engine.PlayerController.ClientMessage");auto s=FieldOf(client,"S","StrProperty",12);if(!s)s=FieldOf(client,"Message","StrProperty",12);
    if(client&&Params(client)&&s){alignas(8) unsigned char p[512]{};Put(p,s,str);auto life=FieldOf(client,"MsgLifeTime","FloatProperty",4);Put(p,life,6.0f);if(auto pc=engine::LocalPlayerController())engine::ProcessEvent(pc,client,p);}
    LOG("director: notice %d (native notice %s, screen request %s)",Kind,nativeNotice?"submitted":"unavailable",submitted?"submitted":"unavailable");
}
// Original FortPlayerController.SendTextNotification: FText at +0, float at +0xC.
// This native text notification does not depend on a tutorial notification actor.
template<int Kind> inline bool FixedNotice(uintptr_t pc,bool prepareOnly=false){
    if(!engine::IsLive(pc)||!engine::IsA(pc,"FortPlayerController"))return false;
    auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(pc+0xC),"SendTextNotification");
    auto text=FieldOf(fn,"NotificationText","TextProperty",12),duration=FieldOf(fn,"DisplayTime","FloatProperty",4);
    if(Params(fn)!=16||!text||text.off!=0||!duration||duration.off!=12){
        static bool logged=false;if(!logged){logged=true;LOG("night: SendTextNotification layout unavailable; retrying");}
        return false;
    }
    alignas(8) static unsigned char storage[512]{};
    static int textOff=-1;
    if(textOff<0){
        static const wchar_t* msg=Kind==0?L"The alarm has attracted a horde!":Kind==1?L"Night has fallen. The horde grows stronger and can spot you from farther away.":Kind==2?otsurvival34::StormNotice:Kind==4?L"A new day has dawned. Stay vigilant!":ot35::MarkNotice;
        const auto count=static_cast<int32_t>(std::wcslen(msg)+1);
        struct FString32{uint32_t data;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(msg)),count,count};
        auto conv=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_StringToText"),lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
        auto in=FieldOf(conv,"InString","StrProperty",12),out=FieldOf(conv,"ReturnValue","TextProperty",12);
        if(!lib||!Params(conv)||!in||!out||(in.off<out.off+out.size&&out.off<in.off+in.size))return false;
        Put(storage,in,str);engine::ProcessEvent(lib,conv,storage);
        if(!mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(storage)+out.off))return false;
        textOff=out.off; // owning FText kept alive for the process; borrowed copy below
    }
    if(prepareOnly)return true;
    alignas(8) unsigned char args[16]{};std::memcpy(args+text.off,storage+textOff,12);Put(args,duration,8.0f);
    engine::ProcessEvent(pc,fn,args);
    LOG("director: notice %d submitted to %s (8 seconds)",Kind,engine::Name(pc).c_str());
    return true;
}
inline bool FallenNotice52(uintptr_t pc,const std::wstring& name){
    if(!engine::IsLive(pc)||name.empty()||name.size()>128)return false;
    auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(pc+0xC),"SendTextNotification");
    auto text=FieldOf(fn,"NotificationText","TextProperty",12),duration=FieldOf(fn,"DisplayTime","FloatProperty",4);
    if(Params(fn)!=16||!text||text.off!=0||!duration||duration.off!=12)return false;
    auto conv=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_StringToText"),lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
    auto in=FieldOf(conv,"InString","StrProperty",12),out=FieldOf(conv,"ReturnValue","TextProperty",12);
    if(!lib||!Params(conv)||!in||!out||(in.off<out.off+out.size&&out.off<in.off+in.size))return false;
    static unsigned count=0;if(count>=128)return false;
    auto message=name+L" has fallen. Their sacrifice will not be forgotten.";
    struct FString32{uint32_t data;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(message.c_str())),static_cast<int32_t>(message.size()+1),static_cast<int32_t>(message.size()+1)};
    alignas(8) unsigned char storage[512]{};Put(storage,in,str);engine::ProcessEvent(lib,conv,storage);
    if(!mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(storage)+out.off))return false;
    // Keep owning FText alive as with FixedNotice; bounded to 128 events per process.
    ++count;alignas(8) unsigned char args[16]{};std::memcpy(args,storage+out.off,12);Put(args,duration,10.f);engine::ProcessEvent(pc,fn,args);return true;
}
inline bool NightNotice(uintptr_t pc){return FixedNotice<1>(pc);}
inline void AlarmNotice(){
    auto pc=engine::LocalPlayerController();if(FixedNotice<0>(pc)||!engine::IsLive(pc))return;
    // One light-weight chat fallback, not three unrelated Blueprint notification calls.
    auto fn=engine::FindFunctionOn(mem::ReadOr<uint32_t>(pc+0xC),"ClientMessage");
    auto text=FieldOf(fn,"S","StrProperty",12);if(!text)text=FieldOf(fn,"Message","StrProperty",12);
    if(!Params(fn)||!text)return;
    static const wchar_t msg[]=L"The alarm has attracted a horde!";
    struct FString32{uint32_t data;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(msg)),static_cast<int32_t>(sizeof(msg)/sizeof(wchar_t)),static_cast<int32_t>(sizeof(msg)/sizeof(wchar_t))};
    alignas(8) unsigned char args[512]{};Put(args,text,str);Put(args,FieldOf(fn,"MsgLifeTime","FloatProperty",4),6.0f);engine::ProcessEvent(pc,fn,args);
}

}
