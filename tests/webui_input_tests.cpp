#ifdef NDEBUG
#undef NDEBUG
#endif
#include "WebUiInput.h"
#include <cassert>
int main(){
    std::vector<std::string> fields;
    assert(rcweb::split(L"start|5000|50|pass%7Cword|0",fields));
    assert(fields.size()==5&&fields[3]=="pass|word");
    assert(rcweb::split(L"connect|address|5000||auto",fields)&&fields[3].empty());
    assert(!rcweb::split(L"start|%00",fields));
    assert(!rcweb::split(L"start|%0A",fields));
    assert(!rcweb::split(L"start|%G1",fields));
    assert(!rcweb::split(L"start|%",fields));
    assert(!rcweb::split(std::wstring(4097,L'a'),fields));
    assert(!rcweb::split(L"|||||||||",fields));
    assert(!rcweb::split(L"|start",fields));
    assert(rcweb::index("0",1)==0);
    assert(rcweb::index("1",1)<0);
    assert(rcweb::index("-1",3)<0);
    assert(rcweb::index("1x",3)<0);
    assert(rcweb::index("999999",3)<0);
}
