#pragma once
#include <string>
#include <string_view>
namespace voice30 {
inline char Lower(char c){return c>='A'&&c<='Z'?char(c+('a'-'A')):c;}
inline bool Equal(std::string_view a,std::string_view b){if(a.size()!=b.size())return false;for(size_t i=0;i<a.size();++i)if(Lower(a[i])!=Lower(b[i]))return false;return true;}
inline bool Starts(std::string_view a,std::string_view prefix){return a.size()>=prefix.size()&&Equal(a.substr(0,prefix.size()),prefix);}
enum class Bank { Other, Ray, Announcer };
inline Bank BankOf(std::string_view path){
    if(Starts(path,"/Game/Sounds/Fort_Human_VO/Ray/"))return Bank::Ray;
    if(Starts(path,"/Game/Sounds/Fort_Human_VO/Announcer/"))return Bank::Announcer;
    return Bank::Other;
}
inline bool CandidateName(std::string_view name){return Starts(name,"Ray_")||Starts(name,"annc_M_")||Starts(name,"M_ATL_")||Starts(name,"nc_M_");}
// Keep the native sound submission and metadata intact. Only its playback volume is changed.
// A real recording already known to be authentic must not be silenced. All unknown voice
// content in the two target banks fails closed, not into female audio or default SAPI speech.
enum class Route { Pass, Original, Synthetic, Mute };
inline Route Choose(Bank bank,bool hasOriginal,bool ttsAccepted){
    if(bank==Bank::Other)return Route::Pass;
    if(hasOriginal)return Route::Original;
    if(ttsAccepted)return Route::Synthetic;
    return Route::Mute;
}
}
