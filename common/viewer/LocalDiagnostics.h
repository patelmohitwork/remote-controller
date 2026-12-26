#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
namespace rc::diagnostics {
inline void openConnectionLog(HWND hwnd){
    wchar_t file[32768]{};
    const DWORD n=GetFullPathNameW(L"remote_expert_connection.log",static_cast<DWORD>(std::size(file)),file,nullptr);
    if(!n||n>=std::size(file)||GetFileAttributesW(file)==INVALID_FILE_ATTRIBUTES){
        MessageBoxW(hwnd,L"No connection log yet. Connect once to generate diagnostics.",L"Remote Expert",MB_OK|MB_ICONINFORMATION);return;
    }
    wchar_t dir[MAX_PATH]{};
    const UINT len=GetSystemDirectoryW(dir,MAX_PATH);
    if(!len||len>=MAX_PATH)return;
    const std::wstring editor=std::wstring(dir)+L"\\notepad.exe";
    const std::wstring param=L"\""+std::wstring(file)+L"\"";
    if(reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd,L"open",editor.c_str(),param.c_str(),nullptr,SW_SHOWNORMAL))<=32)
        MessageBoxW(hwnd,L"Could not open the local connection log.",L"Remote Expert",MB_OK|MB_ICONWARNING);
}
}
