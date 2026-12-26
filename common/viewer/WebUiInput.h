#pragma once
#include <string>
#include <vector>
namespace rcweb {
inline bool split(const std::wstring& s,std::vector<std::string>& out){
    if(s.size()>4096)return false;
    out.clear();out.emplace_back();
    auto hex=[](wchar_t c)->int{if(c>=L'0'&&c<=L'9')return c-L'0';if(c>=L'A'&&c<=L'F')return c-L'A'+10;if(c>=L'a'&&c<=L'f')return c-L'a'+10;return -1;};
    for(size_t i=0;i<s.size();++i){
        wchar_t c=s[i];
        if(c==L'|'){if(out.size()>=8)return false;out.emplace_back();continue;}
        if(c==L'%'){
            if(i+2>=s.size())return false;
            int a=hex(s[++i]),b=hex(s[++i]);if(a<0||b<0)return false;c=static_cast<wchar_t>((a<<4)|b);
        }else if(c>127)return false;
        if(!c || c==L'\r' || c==L'\n')return false;
        out.back()+=static_cast<char>(c);
    }
    return !out.empty()&&!out.front().empty();
}
inline int index(const std::string& str,int cap){
    if(str.empty()||str.size()>6||cap<=0)return -1;
    int n=0;for(char c:str){if(c<'0'||c>'9')return -1;n=n*10+c-'0';if(n>=cap)return -1;}return n;
}
}
