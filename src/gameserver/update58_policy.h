#pragma once
#include <string>
#include <cwctype>
namespace ot58 {
inline const wchar_t* Heading(){return L"A Hero Has Fallen";}
inline std::wstring DeathMessage(const std::wstring& hero){return hero+L" has fallen and is permanently lost.\nTheir sacrifice will not be forgotten.";}
inline bool ExactDeathBody(const std::string& body,const std::string& id){
    if(id.empty()||id.size()>64||id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-")!=std::string::npos||body.compare(0,id.size()+1,id+":")!=0)return false;
    const auto hex=body.substr(id.size()+1);return !hex.empty()&&hex.size()<=1024&&hex.size()%2==0&&hex.find_first_not_of("0123456789abcdef")==std::string::npos;
}
inline int HeadingRank(const std::string& name,const std::wstring& existing){
    if(name.find("button")!=std::string::npos)return 0;
    std::wstring normalized;for(auto c:existing)if(std::iswalnum(c))normalized+=static_cast<wchar_t>(std::towlower(c));
    if(normalized==L"uhohtherewasaproblem")return 3;
    if(name.find("message")!=std::string::npos||name.find("description")!=std::string::npos||name.find("body")!=std::string::npos)return 0;
    if(name.find("title")!=std::string::npos||name.find("header")!=std::string::npos||name.find("heading")!=std::string::npos)return 2;
    return 0;
}
}
