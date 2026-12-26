#ifdef NDEBUG
#undef NDEBUG
#endif
#include "FileBrowserFilter.h"
#include <cassert>
#include <iostream>
int main() {
    using namespace rc::fileui;
    const std::vector<Entry> files={{"z.TXT",false},{"Photos",true},{"report.txt",false},{"Project",true}};
    auto all=filter(files,"",Kind::all);
    assert(all.size()==4 && all[0].name=="Photos" && all[1].name=="Project" && all[2].name=="report.txt");
    const auto txt=filter(files,"TXT",Kind::files);
    assert(txt.size()==2 && txt[0].name=="report.txt" && txt[1].name=="z.TXT");
    const auto folders=filter(files,"p",Kind::folders);
    assert(folders.size()==2 && filter(files,"missing",Kind::all).empty());
    assert(insideShare(shareRoot));
    assert(insideShare("c:/REMOTEcontrollershare/photos"));
    assert(!insideShare("C:\\RemoteControllerShare-old"));
    assert(!insideShare("C:\\RemoteControllerShare\\..\\Users"));
    assert(!insideShare("C:\\RemoteControllerShare\\folder. "));
    assert(!insideShare("C:\\RemoteControllerShare\\file:stream"));
    std::cout<<"File browser tests passed\n";
}
