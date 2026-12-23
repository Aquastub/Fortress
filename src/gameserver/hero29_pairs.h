#pragma once
#include <set>
#include <string>
#include <utility>
#include <istream>
namespace ot29 {
using Pair = std::pair<std::string,std::string>; // exact cooked body, exact cooked head
using Pairs = std::set<Pair>;
inline bool AssetName(const std::string& s){
    if(s.empty()||s.size()>128)return false;
    for(unsigned char c:s)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'))return false;
    return true;
}
inline Pairs ReadPairs(std::istream& stream){
    Pairs pairs;std::string line;
    while(std::getline(stream,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        const auto sep=line.find('|');if(sep==std::string::npos)continue;
        auto body=line.substr(0,sep),head=line.substr(sep+1);
        if(AssetName(body)&&AssetName(head))pairs.emplace(body,head);
    }return pairs;
}
inline bool Excluded(const Pairs& local,const Pairs& observed,const Pair& p){return local.count(p)||observed.count(p);}
// Absence of reflection/metadata is not evidence that a specific pair is broken.
enum class Socket {Unknown, Present, Absent};
inline bool MissingAuthoredSocket(Socket intended,Socket master){return intended==Socket::Absent&&master==Socket::Absent;}
}
