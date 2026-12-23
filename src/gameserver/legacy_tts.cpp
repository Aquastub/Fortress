#include "legacy_tts.h"
#include "legacy_tts_data.h"
#include "legacy_voice_data.h"
#include "engine.h"
#include "memory.h"
#include "ue.h"
#include "log.h"
#include <windows.h>
#include <sapi.h>
#include <mmsystem.h>
#include <thread>
#include <condition_variable>
#include <atomic>
#include <mutex>
#pragma comment(lib,"winmm.lib")
#pragma comment(lib,"sapi.lib")
#pragma comment(lib,"ole32.lib")
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <vector>
#include <cwctype>
#include <cctype>

namespace legacytts {
bool g_enabled=true; // Original recordings first; offline male speech for unmatched cues.
namespace {
// All engine memory offsets below describe reflected metadata for the exact x86 client,
// not modern UE5 layouts. Require reflected types, dimensions and bounds before reading.
struct Field {uintptr_t property=0; int offset=-1,size=0;};
Field Property(uintptr_t owner,const char* name,const char* type) {
    if(!owner) return {};
    auto p=engine::FindPropertyOn(owner,name);
    if(!p||!engine::IsA(p,type)||mem::ReadOr<int32_t>(p+0x20)!=1) return {};
    int offset=mem::ReadOr<int32_t>(p+0x3c,-1),size=mem::ReadOr<int32_t>(p+0x24),total=mem::ReadOr<int32_t>(owner+0x28);
    if(offset<0||size<=0||total<=0||offset>total-size) return {};
    return {p,offset,size};
}
uintptr_t Class(uintptr_t obj) {return mem::ReadOr<uint32_t>(obj+ue::obj::Class);}
std::string Path(uintptr_t obj) {
    std::lock_guard<std::recursive_mutex> lock(engine::Lock());return ue::PathName(obj);
}
bool RayPath(const std::string& p) {
    return voice30::BankOf(p)==voice30::Bank::Ray;
}
bool RayWave(uintptr_t obj) {return obj&&engine::IsLive(obj)&&engine::IsA(obj,"SoundWave")&&RayPath(Path(obj));}
std::wstring ReadString(uintptr_t at) {
    auto data=mem::ReadOr<uint32_t>(at);int num=mem::ReadOr<int32_t>(at+4),max=mem::ReadOr<int32_t>(at+8);
    if(!data||num<2||num>4097||max<num||max>65536||!mem::Readable(data,size_t(num)*2)) return {};
    std::vector<uint16_t> buf(size_t(num),0);
    if(!mem::Copy(buf.data(),data,size_t(num)*2)||buf.back()!=0) return {};
    std::wstring out;out.reserve(size_t(num-1));
    for(int i=0;i<num-1;++i) {if(!buf[i])return {};out.push_back(wchar_t(buf[i]));}
    return out;
}
std::wstring Clean(const std::wstring& in) {
    // Strip presentation markup and control codes; preserve ordinary dialogue and punctuation.
    std::wstring out;bool tag=false,space=false;
    for(wchar_t ch:in) {
        if(ch==L'<'){tag=true;continue;} if(tag){if(ch==L'>')tag=false;continue;}
        if(ch==L'\r'||ch==L'\n'||ch==L'\t'||ch==L' '){space=!out.empty();continue;}
        if(ch<32||ch==127)continue;
        if(space){out+=L' ';space=false;}out+=ch;
    }
    if(out.size()<2||out.size()>1600||tag)return {};
    // Not all subtitle arrays contain dialogue: reject unresolved template placeholders and lone UI keys.
    if(out.find(L"{")!=std::wstring::npos||out.find(L"}")!=std::wstring::npos||out==L"None"||out==L"TODO")return {};
    if(std::none_of(out.begin(),out.end(),[](wchar_t c){return !!std::iswalpha(c);}))return {};
    return out;
}
std::wstring ConvertText(uintptr_t at,int size) {
    // UKismetTextLibrary::Conv_TextToString(const FText&) returns an engine-owned FString.
    // Copy only the borrowed const input bytes and free only the returned FString allocation.
    const auto fn=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_TextToString");
    const auto lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
    if(!fn||!lib||size<8||size>32)return {};
    const auto in=Property(fn,"InText","TextProperty"),out=Property(fn,"ReturnValue","StrProperty");
    int bytes=mem::ReadOr<int32_t>(fn+0x28);
    if(!in.property||!out.property||in.size!=size||out.size!=12||bytes<1||bytes>128||
       (in.offset<out.offset+out.size&&out.offset<in.offset+in.size)||!mem::Readable(at,size))return {};
    alignas(8) unsigned char p[128]={};
    if(!mem::Copy(p+in.offset,at,size))return {};
    // FText has a shared text-data pointer. Do not pass an uninitialized/null text into the native conversion.
    const auto shared=mem::ReadOr<uint32_t>(at);
    if(!shared||!mem::Readable(shared,4))return {};
    engine::ProcessEvent(lib,fn,p);
    uint32_t returned=0;std::memcpy(&returned,p+out.offset,4);
    // The returned allocation may have just grown the UE heap; refresh readable regions first.
    if(returned&&!mem::Readable(returned,2))mem::Snapshot();
    auto str=ReadString(reinterpret_cast<uintptr_t>(p+out.offset));
    if(returned)engine::Free(reinterpret_cast<void*>(uintptr_t(returned)));
    return Clean(str);
}
std::wstring WaveText(uintptr_t wave) {
    if(!wave||!engine::IsLive(wave)||!engine::IsA(wave,"SoundWave"))return {};
    const auto cls=Class(wave);auto arr=Property(cls,"Subtitles","ArrayProperty");
    if(!arr.property||arr.size!=12)return {};
    // UArrayProperty::Inner and UStructProperty::Struct are both +0x44 in this x86 reflection layout.
    auto inner=mem::ReadOr<uint32_t>(arr.property+0x44);
    if(!inner||!engine::IsLive(inner)||!engine::IsA(inner,"StructProperty"))return {};
    auto st=mem::ReadOr<uint32_t>(inner+0x44);
    if(!st||!engine::IsLive(st)||engine::Name(st)!="SubtitleCue")return {};
    auto text=Property(st,"Text","TextProperty");int stride=mem::ReadOr<int32_t>(inner+0x24);
    if(!text.property||stride<text.offset+text.size||stride>128)return {};
    auto a=wave+arr.offset;auto data=mem::ReadOr<uint32_t>(a);int n=mem::ReadOr<int32_t>(a+4),max=mem::ReadOr<int32_t>(a+8);
    if(!data||n<1||n>64||max<n||max>4096||!mem::Readable(data,size_t(n)*stride))return {};
    std::wstring out;
    for(int i=0;i<n;++i){auto s=ConvertText(data+i*stride+text.offset,text.size);if(s.empty())continue;
        if(!out.empty())out+=L' ';out+=s;if(out.size()>1600)return {};}
    return Clean(out);
}
uintptr_t ReadObject(uintptr_t obj,const char* name) {
    auto f=Property(Class(obj),name,"ObjectProperty");if(!f.property||f.size!=4)return 0;
    auto val=mem::ReadOr<uint32_t>(obj+f.offset);return val&&engine::IsLive(val)?val:0;
}
void CollectWaves(uintptr_t node,std::set<uintptr_t>& seen,std::vector<uintptr_t>& waves,int depth=0) {
    if(!node||depth>12||seen.size()>96||!engine::IsLive(node)||!seen.insert(node).second)return;
    if(RayWave(node)){waves.push_back(node);return;}
    if(!engine::IsA(node,"SoundNode"))return;
    if(auto w=ReadObject(node,"SoundWave");RayWave(w))waves.push_back(w);
    // A wave-player may expose its hard pointer only after asset loading. Fall back to the known
    // exact package aliases below rather than guessing the layout of a soft pointer.
    auto f=Property(Class(node),"ChildNodes","ArrayProperty");if(!f.property||f.size!=12)return;
    auto inner=mem::ReadOr<uint32_t>(f.property+0x44);
    if(!inner||!engine::IsLive(inner)||!engine::IsA(inner,"ObjectProperty")||mem::ReadOr<int32_t>(inner+0x24)!=4)return;
    auto a=node+f.offset;auto data=mem::ReadOr<uint32_t>(a);int n=mem::ReadOr<int32_t>(a+4),max=mem::ReadOr<int32_t>(a+8);
    if(!data||n<1||n>64||max<n||max>4096||!mem::Readable(data,size_t(n)*4))return;
    for(int i=0;i<n;++i)CollectWaves(mem::ReadOr<uint32_t>(data+i*4),seen,waves,depth+1);
}
std::wstring RayAssetPath(const std::string& name) {
    std::wstring w(name.begin(),name.end());return L"/Game/Sounds/Fort_Human_VO/RaY/"+w+L"."+w;
}
uintptr_t LoadRayWave(const std::string& name) {
    if(!KnownRayWave(name))return 0;
    auto w=engine::Load(RayAssetPath(name));
    if(w&&!mem::Readable(w,0x1c))mem::Snapshot();
    return RayWave(w)&&voice30::Equal(engine::Name(w),name)?w:0;
}
// Cache strings, not pointers into streamed game assets. The cache is bounded by the indexed voice bank.
std::map<std::string,std::wstring> subtitleCache;
std::map<std::string,std::wstring> notificationText;
std::set<std::string> missing,loggedSource;
unsigned spoken=0;
bool resolving=false;
struct ResolveGuard {ResolveGuard(){resolving=true;}~ResolveGuard(){resolving=false;}};
struct TextResult {std::wstring text;const char* source="";};
TextResult Resolve(uintptr_t sound,const std::string& asset,bool allowAuthored=true) {
    if(resolving)return {};ResolveGuard guard;
    if(auto it=subtitleCache.find(asset);it!=subtitleCache.end()&&!it->second.empty())return {it->second,"game subtitle"};
    std::wstring text;
    if(RayWave(sound))text=WaveText(sound);
    if(text.empty()&&sound&&engine::IsLive(sound)&&engine::IsA(sound,"SoundCue")) {
        auto first=ReadObject(sound,"FirstNode");std::set<uintptr_t> seen;std::vector<uintptr_t> waves;
        CollectWaves(first,seen,waves);
        // A single real child gives exact text. Random/sequence variants cannot be selected in advance:
        // prefer named same-event alias variants and never concatenate unrelated nodes.
        if(waves.size()==1)text=WaveText(waves[0]);
    }
    if(text.empty()) {
        auto candidates=Candidates(asset);
        for(const auto& name:candidates){
            // Avoid repeatedly loading every variant of a cue whose primary wave lacks subtitles.
            if(auto cached=subtitleCache.find(name);cached!=subtitleCache.end()){text=cached->second;}
            else {auto w=LoadRayWave(name);if(w){text=WaveText(w);subtitleCache[name]=text;}}
            if(!text.empty())break;
        }
    }
    if(!text.empty()){subtitleCache[asset]=text;return {text,"game subtitle"};}
    if(auto i=notificationText.find(asset);i!=notificationText.end()&&!i->second.empty())return {i->second,"game notification text"};
    if(allowAuthored)if(auto p=AuthoredText(asset))return {p,"authored event paraphrase"};
    return {};
}
// Learn original wording from the installed game's SoundWave subtitle data when present.
// Do not match authored paraphrases, short acknowledgements, or a substring of a line.
std::map<std::wstring,const char*> originalText;
size_t originalScanIndex=0;
ULONGLONG originalScanNext=0;
std::set<std::string> unmatchedLogged;
std::wstring NormalizeOriginalText(const std::wstring& text){
    std::wstring out;bool gap=false;
    for(auto c:text){if(std::iswalnum(c)){if(gap&&!out.empty())out+=L' ';out+=wchar_t(std::towlower(c));gap=false;}else gap=true;}
    if(out.size()<12||std::count(out.begin(),out.end(),L' ')<2)return {};
    return out;
}
void IndexOneOriginal(){
    if(originalScanIndex>=sizeof(legacyvoice::kOriginalWaves)/sizeof(legacyvoice::kOriginalWaves[0]))return;
    auto now=GetTickCount64();if(now<originalScanNext)return;originalScanNext=now+350;
    ResolveGuard guard;
    const char* name=legacyvoice::kOriginalWaves[originalScanIndex++];
    std::wstring w(name,name+std::strlen(name));
    auto wave=engine::Load(L"/Game/Sounds/Fort_Human_VO/Announcer/"+w+L"."+w);
    if(wave&&!mem::Readable(wave,0x1c))mem::Snapshot();
    if(wave&&engine::IsLive(wave)&&engine::IsA(wave,"SoundWave")&&voice30::BankOf(Path(wave))==voice30::Bank::Announcer){
        auto text=NormalizeOriginalText(WaveText(wave));
        if(!text.empty())originalText.emplace(std::move(text),name);
    }
    if(originalScanIndex==sizeof(legacyvoice::kOriginalWaves)/sizeof(legacyvoice::kOriginalWaves[0]))
        LOG("announcer30: original subtitle index complete, %u unique usable texts from %u recordings",unsigned(originalText.size()),unsigned(originalScanIndex));
}
// Stock offline desktop SAPI voice, not a clone of the original actor. No network or Python.
// Initialization occurs on first use on the game thread (never from DllMain).
ISpVoice* voice=nullptr;
bool tried=false;
unsigned ttsVolume=100;
uintptr_t lastWorld=0;
ULONGLONG auditNext=0;
size_t auditIndex=0;
bool auditing=false;
unsigned auditFound=0,auditMissing=0;
ISpObjectToken* MaleEnglishToken() {
    ISpObjectTokenCategory* category=nullptr;
    if(FAILED(CoCreateInstance(__uuidof(SpObjectTokenCategory),nullptr,CLSCTX_INPROC_SERVER,__uuidof(ISpObjectTokenCategory),reinterpret_cast<void**>(&category))))return nullptr;
    ISpObjectToken* token=nullptr;
    if(SUCCEEDED(category->SetId(L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices",FALSE))) {
        // A required male and English filter: never fall back silently to the default female voice.
        for(const wchar_t* required:{L"Gender=Male;Language=409",L"Gender=Male;Language=809",L"Gender=Male;Language=c09",L"Gender=Male;Language=1009"}) {
            IEnumSpObjectTokens* enumerator=nullptr;
            if(SUCCEEDED(category->EnumTokens(required,L"VendorPreferred",&enumerator))&&enumerator){
                ULONG fetched=0;HRESULT hr=enumerator->Next(1,&token,&fetched);enumerator->Release();
                if(SUCCEEDED(hr)&&fetched==1&&token)break;
                if(token){token->Release();token=nullptr;}
            }
        }
    }
    category->Release();return token;
}
struct LoudSpeech {
    std::mutex lock;std::condition_variable cv;std::wstring pending;unsigned level=100;
    std::atomic<unsigned long> generation{0};std::atomic<bool> ready{false};
};
LoudSpeech& Loud(){static auto* state=new LoudSpeech;return *state;}
void LoudWorker(){
    auto& state=Loud();const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);if(FAILED(com))return;
    ISpVoice* v=nullptr;ISpObjectToken* token=MaleEnglishToken();
    if(!token||FAILED(CoCreateInstance(__uuidof(SpVoice),nullptr,CLSCTX_INPROC_SERVER,__uuidof(ISpVoice),reinterpret_cast<void**>(&v)))||!v||FAILED(v->SetVoice(token))){if(token)token->Release();if(v)v->Release();CoUninitialize();return;}
    token->Release();v->SetRate(1);v->SetVolume(100);state.ready=true;
    for(;;){std::wstring text;unsigned long gen;unsigned volume;
        {std::unique_lock<std::mutex> l(state.lock);state.cv.wait(l,[&]{return !state.pending.empty();});text.swap(state.pending);gen=state.generation.load();volume=state.level;}
        WAVEFORMATEX fmt{};fmt.wFormatTag=WAVE_FORMAT_PCM;fmt.nChannels=1;fmt.nSamplesPerSec=22050;fmt.wBitsPerSample=16;fmt.nBlockAlign=2;fmt.nAvgBytesPerSec=44100;
        IStream* raw=nullptr;ISpStream* stream=nullptr;std::vector<int16_t> pcm;
        HRESULT hr=CreateStreamOnHGlobal(nullptr,TRUE,&raw);
        if(SUCCEEDED(hr))hr=CoCreateInstance(__uuidof(SpStream),nullptr,CLSCTX_INPROC_SERVER,__uuidof(ISpStream),reinterpret_cast<void**>(&stream));
        if(SUCCEEDED(hr))hr=stream->SetBaseStream(raw,SPDFID_WaveFormatEx,&fmt);
        if(SUCCEEDED(hr))hr=v->SetOutput(stream,FALSE);
        if(SUCCEEDED(hr))hr=v->Speak(text.c_str(),SPF_IS_NOT_XML,nullptr);
        if(SUCCEEDED(hr)&&gen==state.generation.load()){
            STATSTG stat{};LARGE_INTEGER zero{};if(SUCCEEDED(raw->Stat(&stat,STATFLAG_NONAME))&&stat.cbSize.HighPart==0&&stat.cbSize.LowPart>=2&&stat.cbSize.LowPart<=44100*120&&SUCCEEDED(raw->Seek(zero,STREAM_SEEK_SET,nullptr))){
                pcm.resize(stat.cbSize.LowPart/2);ULONG n=0;if(FAILED(raw->Read(pcm.data(),ULONG(pcm.size()*2),&n)))pcm.clear();else pcm.resize(n/2);
            }
        }
        // Detach the stream before freeing it. Keep the rendering voice separate from the game-thread fallback.
        v->SetOutput(nullptr,TRUE);if(stream)stream->Release();if(raw)raw->Release();
        if(gen!=state.generation.load())continue;
        if(pcm.empty()){LOG("legacy announcer TTS: amplified PCM render unavailable (%08X)",unsigned(hr));state.ready=false;v->Release();CoUninitialize();return;}
        // Boost quiet samples using measured RMS and peak, with a soft limiter; never alter game audio or clip.
        double sum=0;int peak=1;for(auto x:pcm){const int a=std::abs(int(x));peak=(std::max)(peak,a);sum+=double(x)*x;}
        const double rms=std::sqrt(sum/pcm.size());const double gain=(std::max)(1.0,(std::min)(6.0,7200.0/(std::max)(1.0,rms)));
        const double scale=double(volume)/100.0;
        for(auto& x:pcm)x=static_cast<int16_t>(std::tanh(double(x)*gain/28000.0)*31000.0*scale);
        HWAVEOUT out=nullptr;WAVEHDR header{};header.lpData=reinterpret_cast<LPSTR>(pcm.data());header.dwBufferLength=DWORD(pcm.size()*2);
        if(waveOutOpen(&out,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL)==MMSYSERR_NOERROR){
            if(waveOutPrepareHeader(out,&header,sizeof(header))==MMSYSERR_NOERROR){
                if(waveOutWrite(out,&header,sizeof(header))==MMSYSERR_NOERROR){while(!(header.dwFlags&WHDR_DONE)&&gen==state.generation.load())Sleep(10);if(!(header.dwFlags&WHDR_DONE))waveOutReset(out);}
                waveOutUnprepareHeader(out,&header,sizeof(header));
            }waveOutClose(out);
        }else {state.ready=false;LOG("legacy announcer TTS: PCM output device unavailable");v->Release();CoUninitialize();return;}
    }
}
void StartLoud(){static bool started=false;if(!started){started=true;std::thread(LoudWorker).detach();}}
void CancelLoud(){auto& s=Loud();std::lock_guard<std::mutex> l(s.lock);++s.generation;s.pending.clear();}
bool QueueLoud(const std::wstring& text){auto& s=Loud();if(!s.ready)return false;{std::lock_guard<std::mutex> l(s.lock);++s.generation;s.pending=text;s.level=ttsVolume;}s.cv.notify_one();return true;}
bool Init() {
    if(voice)return true;if(tried)return false;tried=true;StartLoud();
    const HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(com)&&com!=RPC_E_CHANGED_MODE){LOG("legacy announcer TTS: COM initialization failed %08X",unsigned(com));return false;}
    // Process-lifetime voice and COM apartment; no unsafe teardown under the DLL loader lock.
    ISpVoice* v=nullptr;
    auto hr=CoCreateInstance(__uuidof(SpVoice),nullptr,CLSCTX_INPROC_SERVER,__uuidof(ISpVoice),reinterpret_cast<void**>(&v));
    if(FAILED(hr)||!v){LOG("legacy announcer TTS: desktop SAPI unavailable %08X",unsigned(hr));return false;}
    auto token=MaleEnglishToken();
    if(!token){v->Release();LOG("legacy announcer TTS: no English male desktop SAPI voice; no synthetic voice will be submitted");return false;}
    hr=v->SetVoice(token);
    if(SUCCEEDED(hr)){
        LPWSTR name=nullptr;if(SUCCEEDED(token->GetStringValue(nullptr,&name))&&name){LOG("legacy announcer TTS: offline male voice %ls",name);CoTaskMemFree(name);}
        voice=v;voice->SetRate(1);voice->SetVolume(USHORT(ttsVolume));
    }else{v->Release();LOG("legacy announcer TTS: voice selection failed %08X",unsigned(hr));}
    token->Release();return voice!=nullptr;
}
}
const char* FindExactOriginal(uintptr_t sound,const std::string& asset){
    if(resolving||originalText.empty())return nullptr;
    if(RayWave(sound)){
        ResolveGuard guard;
        auto it=originalText.find(NormalizeOriginalText(WaveText(sound)));return it==originalText.end()?nullptr:it->second;
    }
    if(!sound||!engine::IsLive(sound)||!engine::IsA(sound,"SoundCue"))return nullptr;
    ResolveGuard guard;
    std::set<uintptr_t> seen;std::vector<uintptr_t> waves;
    CollectWaves(ReadObject(sound,"FirstNode"),seen,waves);
    // Resolve only when the cue has an unambiguous original counterpart. Multi-wave/random
    // cues must have the same complete wording, not just one matching possible branch.
    std::wstring common;
    auto agree=[&](uintptr_t wave){
        auto text=NormalizeOriginalText(WaveText(wave));
        if(text.empty()||(!common.empty()&&common!=text))return false;
        common=std::move(text);return true;
    };
    // A loaded graph must agree with the indexed aliases; neither can contradict the other.
    for(auto w:waves)if(!agree(w))return nullptr;
    const auto candidates=Candidates(asset);
    for(const auto& n:candidates){
        auto cached=subtitleCache.find(n);
        if(cached==subtitleCache.end()){auto w=LoadRayWave(n);if(!w)return nullptr;cached=subtitleCache.emplace(n,WaveText(w)).first;}
        auto text=NormalizeOriginalText(cached->second);
        if(text.empty()||(!common.empty()&&common!=text))return nullptr;
        common=std::move(text);
    }
    if(common.empty())return nullptr;
    const auto it=originalText.find(common);return it==originalText.end()?nullptr:it->second;
}
unsigned OriginalTextCount(){return unsigned(originalText.size());}
void LogUnmatched(uintptr_t sound,const std::string& asset){
    if(resolving||!unmatchedLogged.insert(asset).second)return;
    // Diagnostics should not load more assets from inside an audio submission.
    ResolveGuard guard;
    if(auto i=subtitleCache.find(asset);i!=subtitleCache.end()&&!i->second.empty()) {LOG("announcer30: unmatched text %s (cached subtitle): %ls",asset.c_str(),i->second.c_str());return;}
    if(auto i=notificationText.find(asset);i!=notificationText.end()&&!i->second.empty()) {LOG("announcer30: unmatched text %s (game notification): %ls",asset.c_str(),i->second.c_str());return;}
    if(RayWave(sound)){auto t=WaveText(sound);if(!t.empty()){LOG("announcer30: unmatched text %s (wave subtitle): %ls",asset.c_str(),t.c_str());return;}}
    if(auto t=AuthoredText(asset))LOG("announcer30: unmatched text %s (authored event paraphrase): %ls",asset.c_str(),t);
}
void Stop(){CancelLoud();if(voice)voice->Speak(L"",SPF_ASYNC|SPF_PURGEBEFORESPEAK|SPF_IS_NOT_XML,nullptr);}
unsigned SpokenCount(){return spoken;}
unsigned MissingCount(){return unsigned(missing.size());}
bool SpeakFor(uintptr_t sound,const std::string& asset,float inputVolume) {
    if(!g_enabled||resolving||!std::isfinite(inputVolume)||inputVolume<=0.001f||!Init())return false;
    auto r=Resolve(sound,asset);
    if(r.text.empty()){
        if(missing.insert(asset).second)LOG("legacy announcer TTS: no verified subtitle or safe event text for %s; no speech submitted",asset.c_str());return false;
    }
    // New game announcements supersede stale speech, and volume respects the original per-play multiplier.
    // SAPI is outside UE's mixer; master/dialogue slider and precise duration cannot be guaranteed.
    voice->SetVolume(USHORT(ttsVolume));
    HRESULT hr=S_OK;
    if(QueueLoud(r.text)){voice->Speak(L"",SPF_ASYNC|SPF_PURGEBEFORESPEAK|SPF_IS_NOT_XML,nullptr);}
    else hr=voice->Speak(r.text.c_str(),SPF_ASYNC|SPF_PURGEBEFORESPEAK|SPF_IS_NOT_XML,nullptr);
    if(FAILED(hr)){LOG("legacy announcer TTS: speech submission failed %s (%08X)",asset.c_str(),unsigned(hr));return false;}
    ++spoken;
    if(loggedSource.insert(asset).second)LOG("legacy announcer TTS: %s (%s): %ls",asset.c_str(),r.source,r.text.c_str());
    else LOG("legacy announcer TTS: %s (%s)",asset.c_str(),r.source);
    return true;
}
bool NotificationCall(const std::string& path) {
    if(path=="/Script/UMG.TextBlock.SetText"||path=="/Script/UMG.Image.SetBrushFromTexture")return true;
    // Only native Fortnite functions that might expose both an explicit notification sound and text.
    if(path.rfind("/Script/FortniteGame.",0)!=0)return false;
    auto name=path.substr(path.rfind('.')+1);
    return name=="StartMissionNotification"||name=="StartTutorialNotification"||name=="StartNotification";
}
void CaptureNotification(uintptr_t fn,void* params) {
    if(resolving||!fn||!params)return; // Also capture exact text in original-only mode.
    const auto soundField=Property(fn,"OptionalNotificationSound","ObjectProperty"),textField=Property(fn,"NotificationText","TextProperty");
    if(!soundField.property||soundField.size!=4||!textField.property)return;
    auto sound=mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(params)+soundField.offset);
    if(!sound||!engine::IsLive(sound)||!engine::IsA(sound,"SoundBase")||!RayPath(Path(sound)))return;
    ResolveGuard guard;
    auto text=ConvertText(reinterpret_cast<uintptr_t>(params)+textField.offset,textField.size);
    if(!text.empty())notificationText[engine::Name(sound)]=text;
}
void Presentation52::Restore()const {
    if(nameSlot&&mem::Readable(nameSlot,12))std::memcpy(reinterpret_cast<void*>(nameSlot),previousName,12);
    if(portraitSlot&&mem::Readable(portraitSlot,4))engine::At<uint32_t>(portraitSlot,0)=previousPortrait;
}
static bool TalkingHead53(uintptr_t object){
    for(int i=0;i<12&&engine::IsLive(object);++i){if(engine::IsA(object,"TalkingHeadWidget_C"))return true;auto parent=mem::ReadOr<uint32_t>(object+ue::obj::Outer);if(parent==object)break;object=parent;}return false;
}
Presentation52 AnnouncerPresentation52(uintptr_t fn,void* params,uintptr_t object){
    Presentation52 result;
    if(resolving||!engine::IsLive(fn)||!params)return result;
    const auto functionPath=Path(fn);
    const bool widgetText=functionPath=="/Script/UMG.TextBlock.SetText",widgetImage=functionPath=="/Script/UMG.Image.SetBrushFromTexture";
    if((widgetText||widgetImage)&&!TalkingHead53(object))return result;
    const auto base=reinterpret_cast<uintptr_t>(params);auto soundField=Property(fn,"OptionalNotificationSound","ObjectProperty");
    auto sound=soundField.size==4?mem::ReadOr<uint32_t>(base+soundField.offset):0;
    bool ray=engine::IsLive(sound)&&engine::IsA(sound,"SoundBase")&&RayPath(Path(sound));
    Field speaker{};
    if(widgetText){auto f=Property(fn,"InText","TextProperty");if(f.size==12){ResolveGuard guard;auto text=ConvertText(base+f.offset,f.size);if(text==L"Ray"||text==L"RaY"||text==L"RAY"){ray=true;speaker=f;}}}
    if(widgetImage){auto f=Property(fn,"Texture","ObjectProperty");if(f.size==4){auto old=mem::ReadOr<uint32_t>(base+f.offset);if(engine::IsLive(old)&&engine::IsA(old,"Texture2D")){auto n=engine::Name(old);std::transform(n.begin(),n.end(),n.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});if(n.rfind("ray",0)==0||n.rfind("t_ray",0)==0){ResolveGuard guard;auto replacement=engine::Load(L"/Game/UI/Icons/Classes/Icon-Commando/Icon-Class-Commando-Headshot-M.Icon-Class-Commando-Headshot-M");if(engine::IsLive(replacement)&&engine::IsA(replacement,"Texture2D")){result.portraitSlot=base+f.offset;result.previousPortrait=old;engine::At<uint32_t>(result.portraitSlot,0)=static_cast<uint32_t>(replacement);LOG("announcer53: talking-head Ray texture replaced");}}}}return result;}
    for(auto key:{"SpeakerName","CharacterName","TalkingHeadName","NotificationSpeakerName"}){
        auto f=Property(fn,key,"TextProperty");if(f.size!=12)continue;
        ResolveGuard guard;auto s=ConvertText(base+f.offset,f.size);
        if(s==L"Ray"||s==L"RaY"||s==L"RAY"){ray=true;speaker=f;break;}
        if(ray&&s.empty())speaker=f;
    }
    if(!ray)return result;
    ResolveGuard guard;
    // Use the already patched question-mark portrait, not GenericPlayerIcon.
    if(speaker.size==12){
        alignas(8) static unsigned char storage[128]{};
        static int textOffset=-1;
        if(textOffset<0){
            auto f=engine::FindFunction("/Script/Engine.KismetTextLibrary.Conv_StringToText"),lib=engine::FindObject("/Script/Engine.Default__KismetTextLibrary","KismetTextLibrary");
            auto in=Property(f,"InString","StrProperty"),out=Property(f,"ReturnValue","TextProperty");const int n=mem::ReadOr<int32_t>(f+0x28);
            if(lib&&in.size==12&&out.size==12&&n>0&&n<=128&&(in.offset+12<=out.offset||out.offset+12<=in.offset)){
                static wchar_t label[]=L"Announcer";struct S{uint32_t ptr;int32_t num,max;} str{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(label)),10,10};
                std::memcpy(storage+in.offset,&str,12);engine::ProcessEvent(lib,f,storage);if(mem::ReadOr<uint32_t>(reinterpret_cast<uintptr_t>(storage)+out.offset))textOffset=out.offset;
            }
        }
        if(textOffset>=0&&mem::Copy(result.previousName,base+speaker.offset,12)){result.nameSlot=base+speaker.offset;std::memcpy(reinterpret_cast<void*>(result.nameSlot),storage+textOffset,12);}
    }
    for(auto key:{"SpeakerPortrait","CharacterPortrait","TalkingHeadImage","SpeakerImage","Portrait","CharacterImage"}){
        auto f=Property(fn,key,"ObjectProperty");if(f.size!=4)continue;auto old=mem::ReadOr<uint32_t>(base+f.offset);
        if(!engine::IsLive(old)||!engine::IsA(old,"Texture2D"))continue;
        auto replacement=engine::Load(L"/Game/UI/Icons/Classes/Icon-Commando/Icon-Class-Commando-Headshot-M.Icon-Class-Commando-Headshot-M");
        if(!engine::IsLive(replacement)||!engine::IsA(replacement,"Texture2D"))continue;
        result.portraitSlot=base+f.offset;result.previousPortrait=old;engine::At<uint32_t>(result.portraitSlot,0)=static_cast<uint32_t>(replacement);break;
    }
    static std::set<std::string> seen;auto path=Path(fn);if(seen.insert(path).second)LOG("announcer52: Ray notification %s name=%d portrait=%d",path.c_str(),!!result.nameSlot,!!result.portraitSlot);
    return result;
}
void Tick(uintptr_t world,bool inLobby) {
    if(world!=lastWorld){if(lastWorld)Stop();lastWorld=world;notificationText.clear();if(auditing&&!inLobby){auditing=false;LOG("legacy announcer audit: stopped on zone travel");}}
    static ULONGLONG stableAt=0;
    if(!inLobby||!world||resolving){stableAt=0;return;}
    const auto nowStable=GetTickCount64();if(!stableAt)stableAt=nowStable+5000;
    if(nowStable<stableAt)return;
    if(!auditing) {IndexOneOriginal();return;}
    auto now=GetTickCount64();if(now<auditNext)return;auditNext=now+120;
    if(auditIndex>=sizeof(kRayWaves)/sizeof(kRayWaves[0])){
        LOG("legacy announcer audit: complete %u with subtitle text, %u missing, %u total",auditFound,auditMissing,auditFound+auditMissing);auditing=false;return;
    }
    const std::string name=kRayWaves[auditIndex++];
    ResolveGuard guard;auto wave=LoadRayWave(name);auto text=wave?WaveText(wave):std::wstring{};
    if(!text.empty()){++auditFound;subtitleCache[name]=text;LOG("legacy announcer audit: %s = %ls",name.c_str(),text.c_str());}
    else{++auditMissing;LOG("legacy announcer audit: %s = [no subtitle]",name.c_str());}
}
bool Command(const std::string& arg) {
    if(arg=="tts on"||arg=="tts off"){
        g_enabled=arg=="tts on";if(!g_enabled)Stop();else if(!voice)tried=false;
        LOG("legacy announcer TTS: %s",g_enabled?"ON":"OFF");return true;
    }
    if(arg=="tts status") {LOG("legacy announcer TTS: enabled=%d initialized=%d spoken=%u missing=%u",int(g_enabled),int(voice!=nullptr),spoken,unsigned(missing.size()));return true;}
    if(arg=="tts test") {if(Init()){voice->SetVolume(USHORT(ttsVolume));auto hr=QueueLoud(L"Fortress Game. Announcer online.")?S_OK:voice->Speak(L"Fortress Game. Announcer online.",SPF_ASYNC|SPF_PURGEBEFORESPEAK|SPF_IS_NOT_XML,nullptr);LOG("legacy announcer TTS: test %08X",unsigned(hr));}return true;}
    if(arg=="audit"){
        auto mode=engine::GameMode();if(!mode||!engine::IsA(mode,"FortGameModeFrontEnd")){LOG("legacy announcer audit: start in Homebase lobby only");return true;}
        auditIndex=0;auditFound=0;auditMissing=0;auditNext=0;auditing=true;LOG("legacy announcer audit: scanning all %u RaY sound waves without playing them",unsigned(sizeof(kRayWaves)/sizeof(kRayWaves[0])));return true;
    }
    if(arg=="audit stop"){auditing=false;LOG("legacy announcer audit: stopped");return true;}
    if(arg.rfind("tts volume ",0)==0){try{auto n=std::stoi(arg.substr(11));if(n<1||n>100)throw 0;ttsVolume=unsigned(n);if(voice)voice->SetVolume(USHORT(n));LOG("legacy announcer TTS: volume %u",ttsVolume);}catch(...){LOG("legacy announcer TTS: volume must be 1-100");}return true;}
    return false;
}
}
