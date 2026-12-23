#include "debugstore.h"
#include "backend.h"
#include "director_safety.h"
#include "engine.h"
#include "log.h"
#include "memory.h"
#include "hook.h"
#include <windows.h>
#include <array>
#include <mutex>
#include <vector>
#include <algorithm>
#include <cctype>
namespace debugstore {
namespace {
struct Result {std::array<unsigned char,16> callback{};uintptr_t world=0;bool ok=false;};
struct State {std::mutex lock;std::vector<Result> results;bool pending=false;};
State& S(){static auto* state=new State;return *state;}
bool Enabled(){wchar_t val[8]{};return GetEnvironmentVariableW(L"OT65_DEBUG_VBUCKS",val,8)==1&&val[0]==L'1'&&backend::LocalAddress();}
std::string ReadString(uintptr_t p){auto data=mem::ReadOr<uint32_t>(p);int n=mem::ReadOr<int32_t>(p+4);if(!data||n<2||n>65||!mem::Readable(data,n*2))return {};std::string s;for(int i=0;i<n-1;++i){auto c=mem::ReadOr<uint16_t>(data+i*2);if(c>127)return {};s+=static_cast<char>(c);}return s;}
bool HexAccount(const std::string& a){return a.size()==32&&std::all_of(a.begin(),a.end(),[](unsigned char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});}
void Complete(Result r,bool release=false){auto& state=S();std::lock_guard<std::mutex> l(state.lock);state.results.push_back(r);if(release)state.pending=false;}
}
namespace {
using PurchaseFn=void(__thiscall*)(uintptr_t,uintptr_t,uintptr_t);
PurchaseFn g_purchaseOriginal=nullptr;
bool Submit(uintptr_t offer,uintptr_t cb){
    if(!Enabled())return false;
    Result result;result.world=engine::World();
    if(!mem::Copy(result.callback.data(),cb,16)){LOG("debugstore: invalid native callback");return true;}
    auto id=ReadString(offer);for(auto& c:id)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if(id=="A094F1D14BAE8DA77114DAAE76AFCA83"||id=="559F2BA95F874EC987D0EBFD2CC9C70A"||id=="IOS_VBUCKS_MEDIUM"||id=="10200"||id=="GOOGLE_VBUCKS_MEDIUM"||id=="MTX03K0000000000"||id=="CEE19AA0-5238-4656-9E52-C8BD0765EB53"||id=="C-VIRTUALCURRENCY0-MTX2800") id="A094F1D14BAE8DA77114DAAE76AFCA83";
    if(id=="E2BD4F70498AF13ADAA071B04F885292"||id=="EDE05B3C97E9475A8D9BE91DA65750F0"||id=="IOS_VBUCKS_SMALL"||id=="10100"||id=="GOOGLE_VBUCKS_SMALL"||id=="MTX01K0000000000"||id=="6CAED040-72DC-499A-9337-A165F1EC0A26"||id=="C-VIRTUALCURRENCY0-MTX1000") id="E2BD4F70498AF13ADAA071B04F885292";
    if(id=="425FDD804D9D61AC2530CE8F31398BCD"||id=="3B4C5DF9EFA5415B941CF74262865E4E"||id=="IOS_VBUCKS_LARGE"||id=="10300"||id=="GOOGLE_VBUCKS_LARGE"||id=="MTX08K0000000000"||id=="D299E00D-811E-4B57-85C1-EC06CBC40074"||id=="C-VIRTUALCURRENCY0-MTX7500") id="425FDD804D9D61AC2530CE8F31398BCD";
    if(id=="50DC69A74BC4B8D10AF8D5B17A4BF8D4"||id=="4DAADB392F1C4EE2B5A3AF443E614D2A"||id=="IOS_VBUCKS_JUMBO"||id=="10400"||id=="GOOGLE_VBUCKS_JUMBO"||id=="MTX14K0000000000"||id=="D15248C0-ACF6-48B7-9632-C9638CBA4B37"||id=="C-VIRTUALCURRENCY0-MTX13500") id="50DC69A74BC4B8D10AF8D5B17A4BF8D4";
    if(id!="A094F1D14BAE8DA77114DAAE76AFCA83"&&id!="E2BD4F70498AF13ADAA071B04F885292"&&id!="425FDD804D9D61AC2530CE8F31398BCD"&&id!="50DC69A74BC4B8D10AF8D5B17A4BF8D4"){LOG("debugstore: unknown local offer blocked (%s)",id.c_str());Complete(result);return true;}
    auto account=backend::AccountId(engine::LocalPlayerController());
    if(!HexAccount(account))account="active"; // backend resolves only an unambiguous authenticated local account
    {auto& state=S();std::lock_guard<std::mutex> l(state.lock);if(state.pending){state.results.push_back(result);return true;}state.pending=true;}
    LOG("debugstore: local purchase intercepted before SSO (offer %s)",id.c_str());
    backend::Post(L"/fortnite/api/game/v2/ot65/debug-vbucks/"+std::wstring(account.begin(),account.end()),"{\"offerId\":\""+id+"\"}",[result](int status,const std::string&){auto r=result;r.ok=status==200;LOG("debugstore: local grant status %d",status);Complete(r,true);});return true;
}
void __fastcall NativePurchase(uintptr_t object,void*,uintptr_t offer,uintptr_t cb){
    if(!Submit(offer,cb)&&g_purchaseOriginal)g_purchaseOriginal(object,offer,cb);
}
}
void Install(){
    // Native implementation behind the exec thunk at A4B510; Blueprint VM calls do not necessarily traverse ProcessEvent.
    static const uint8_t bytes[]={0x83,0xEC,0x30,0x53,0x55,0x56,0x57};
    bool ok=hook::Install(engine::Va(0x7E0980),bytes,sizeof(bytes),reinterpret_cast<void*>(&NativePurchase),reinterpret_cast<void**>(&g_purchaseOriginal));
    LOG("debugstore: native purchase hook %s",ok?"installed":"NOT installed");
}
bool Handle(uintptr_t fn,void* params){
    if(g_purchaseOriginal||!Enabled())return false; // the installed native entry handles the Blueprint VM call
    // Original OT6.5 native UFunction registration: FString OfferId + FScriptDelegate Callback.
    auto offer=otsafety::FieldOf(fn,"OfferId","StrProperty",12),cb=otsafety::FieldOf(fn,"Callback","DelegateProperty",16);
    if(!params||!offer||!cb){LOG("debugstore: unsupported local purchase signature; blocked payment path");return true;}
    auto p=reinterpret_cast<uintptr_t>(params);return Submit(p+offer.off,p+cb.off);
}
void Tick(){std::vector<Result> list;{auto& state=S();std::lock_guard<std::mutex> l(state.lock);list.swap(state.results);}for(auto& r:list){if(engine::World()!=r.world)continue;
    auto weakGet=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t)>(engine::Va(0x00DA4190));auto p=reinterpret_cast<uintptr_t>(r.callback.data());auto target=weakGet(p);if(!engine::IsLive(target))continue;
    auto find=reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t,int32_t,int32_t)>(engine::Va(0x00DA3560));auto fn=find(target,mem::ReadOr<int32_t>(p+8),mem::ReadOr<int32_t>(p+12));int n=otsafety::Params(fn);if(!fn||!n||n>32){LOG("debugstore: callback layout unavailable");continue;}
    alignas(8) unsigned char buf[32]{};auto b=reflected::Boolean(fn,"bSuccess",n);if(b)reflected::Set(b,reinterpret_cast<uintptr_t>(buf),r.ok);else if(n==1)buf[0]=r.ok?1:0;else continue;
    engine::ProcessEvent(target,fn,buf);LOG("debugstore: purchase callback dispatched success=%d",r.ok);
}}
}
