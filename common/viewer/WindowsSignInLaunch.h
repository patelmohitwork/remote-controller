#pragma once
// Visible, user-selected launcher only. Never starts sharing or grants a session.
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>
#include <iterator>

namespace rc::signin {
inline bool paths(std::wstring& exe, std::wstring& link) {
    wchar_t module[32768]{};
    const DWORD n=GetModuleFileNameW(nullptr,module,static_cast<DWORD>(std::size(module)));
    if(!n||n>=std::size(module))return false;
    wchar_t folder[MAX_PATH]{};
    if(FAILED(SHGetFolderPathW(nullptr,CSIDL_STARTUP,nullptr,SHGFP_TYPE_CURRENT,folder)))return false;
    exe.assign(module,n);link=std::wstring(folder)+L"\\Remote Expert Host.lnk";
    return true;
}
inline bool enabled() {
    std::wstring exe,link;
    if(!paths(exe,link))return false;
    const auto attributes=GetFileAttributesW(link.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
}
inline bool setEnabled(bool enable,bool trusted=false) {
    std::wstring exe,link;
    if(!paths(exe,link))return false;
    if(!enable){
        if(DeleteFileW(link.c_str()))return true;
        return GetLastError()==ERROR_FILE_NOT_FOUND;
    }
    // The argument selects only a locally pre-authorized profile stored in Credential Manager.
    // It does not enable remote control by itself and contains no credentials.
    const HRESULT co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(co) && co!=RPC_E_CHANGED_MODE)return false;
    IShellLinkW* shortcut=nullptr;
    HRESULT hr=CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_IShellLinkW,
                               reinterpret_cast<void**>(&shortcut));
    if(SUCCEEDED(hr)){
        const auto parent=exe.substr(0,exe.find_last_of(L"\\/"));
        hr=shortcut->SetPath(exe.c_str());
        if(SUCCEEDED(hr))hr=shortcut->SetWorkingDirectory(parent.c_str());
        if(SUCCEEDED(hr))hr=shortcut->SetArguments(trusted?L"--trusted-signin":L"");
        if(SUCCEEDED(hr))hr=shortcut->SetDescription(L"Open the visible Remote Expert Host using your chosen sign-in settings.");
        if(SUCCEEDED(hr))hr=shortcut->SetShowCmd(SW_SHOWNORMAL);
        IPersistFile* persist=nullptr;
        if(SUCCEEDED(hr))hr=shortcut->QueryInterface(IID_IPersistFile,reinterpret_cast<void**>(&persist));
        if(SUCCEEDED(hr)){hr=persist->Save(link.c_str(),TRUE);persist->Release();}
        shortcut->Release();
    }
    if(SUCCEEDED(co))CoUninitialize();
    return SUCCEEDED(hr);
}
}
