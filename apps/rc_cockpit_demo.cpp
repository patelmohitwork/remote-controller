#include "CockpitDemo.h"

int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR,int) {
    return rcui::runCockpitDemo() ? 0 : 1;
}
