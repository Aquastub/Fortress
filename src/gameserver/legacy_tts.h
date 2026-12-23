#pragma once
#include <cstdint>
#include <string>
namespace legacytts {
// Speech is optional and never requires a cloud service. The real original recordings take priority.
// Calls are made only on the game's main thread, never the loader/audio worker threads.
extern bool g_enabled;
bool SpeakFor(uintptr_t sound,const std::string& asset,float inputVolume);
void Stop();
void Tick(uintptr_t world,bool inLobby);
void CaptureNotification(uintptr_t function,void* params);
struct Presentation52 {uintptr_t nameSlot=0,portraitSlot=0;unsigned char previousName[12]{};uint32_t previousPortrait=0;void Restore()const;};
Presentation52 AnnouncerPresentation52(uintptr_t function,void* params,uintptr_t object=0);
bool NotificationCall(const std::string& path);
bool Command(const std::string& arg); // true if handled; called on the game thread
unsigned SpokenCount();
unsigned MissingCount();
// Returns an original-wave name only for a complete normalized game subtitle match.
const char* FindExactOriginal(uintptr_t sound,const std::string& asset);
unsigned OriginalTextCount();
void LogUnmatched(uintptr_t sound,const std::string& asset);
}
