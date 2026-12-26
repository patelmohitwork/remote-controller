#pragma once
// The HTML document is compiled into the executable. No local server, remote
// page, file navigation, generic host object or external script is exposed.
#ifdef RC_WEBVIEW_UI
#include <windows.h>
#include <WebView2.h>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <cwchar>
#include "WebUiHtml.h"
#include "WebUiIds.h"
#include "WebUiInput.h"

namespace rcweb {
constexpr UINT failureMessage=WM_APP+92;
inline std::wstring wide(const std::string& s) {
    if(s.empty())return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(!n)return {};
    std::wstring out(n,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),n);
    return out;
}
inline std::string utf8(const std::wstring& s) {
    if(s.empty())return {};
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);
    if(!n)return {};
    std::string result(n,'\0');
    WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),result.data(),n,nullptr,nullptr);
    return result;
}
inline std::string quote(const std::string& s) {
    std::string out="\"";
    constexpr char hex[]="0123456789abcdef";
    for(unsigned char c:s){
        if(c=='"' || c=='\\'){out+='\\';out+=static_cast<char>(c);}
        else if(c<32){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}
        else out+=static_cast<char>(c);
    }
    return out+"\"";
}
inline std::string quote(const std::wstring& s){return quote(utf8(s));}
inline std::wstring text(HWND h) {
    if(!h)return {};
    int n=GetWindowTextLengthW(h);
    if(n<0 || n>16384)return {};
    std::wstring result(static_cast<size_t>(n)+1,L'\0');
    result.resize(GetWindowTextW(h,result.data(),n+1));
    return result;
}
inline std::string ansiText(const std::string& s) {
    if(s.empty())return {};
    const int n=MultiByteToWideChar(CP_ACP,0,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(!n)return {};
    std::wstring w(n,L'\0');MultiByteToWideChar(CP_ACP,0,s.data(),static_cast<int>(s.size()),w.data(),n);
    return utf8(w);
}
inline std::string boolean(bool v){return v?"true":"false";}
inline bool elevatedOrUnknown(){
    HANDLE token=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return true;
    TOKEN_ELEVATION elevation{};DWORD length=0;
    const bool ok=GetTokenInformation(token,TokenElevation,&elevation,sizeof(elevation),&length);
    CloseHandle(token);return !ok||elevation.TokenIsElevated!=0;
}
// Each field is encoded exactly once by encodeURIComponent. Reject invalid,
// overlong, NUL or non-UTF8 text; the native action independently validates it.
inline bool setText(HWND control,const std::string& utf,int maxBytes) {
    auto w=wide(utf);if(!utf.empty()&&w.empty())return false;
    // Existing protocol encodes native input as ANSI. Reject any value it
    // cannot represent exactly rather than truncating or changing a password.
    BOOL substituted=FALSE;
    UINT cp=GetACP();
    DWORD flags=cp==CP_UTF8?WC_ERR_INVALID_CHARS:WC_NO_BEST_FIT_CHARS;
    int n=w.empty()?0:WideCharToMultiByte(CP_ACP,flags,w.data(),static_cast<int>(w.size()),nullptr,0,nullptr,cp==CP_UTF8?nullptr:&substituted);
    if((!w.empty()&&!n) || n>maxBytes || substituted)return false;
    return SetWindowTextW(control,w.c_str())!=FALSE;
}
template<class I, class... Args>
class Callback final:public I {
    std::atomic<ULONG> refs{1};
    std::function<HRESULT(Args...)> fn;
public:
    explicit Callback(std::function<HRESULT(Args...)> f):fn(std::move(f)){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override{
        if(!out)return E_POINTER;*out=nullptr;
        if(IsEqualIID(iid,__uuidof(IUnknown))||IsEqualIID(iid,interfaceId<I>())){
            *out=static_cast<I*>(this);AddRef();return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef()override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release()override{ULONG n=--refs;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE Invoke(Args... args)override{try{return fn(args...);}catch(...){return E_FAIL;}}
};
class Panel:public std::enable_shared_from_this<Panel> {
    HWND hwnd;
    const wchar_t* html;
    std::function<void(const std::vector<std::string>&)> message;
    ICoreWebView2Controller* controller=nullptr;
    ICoreWebView2* view=nullptr;
    ICoreWebView2Environment* env=nullptr;
    std::vector<HWND> nativeChildren;
    bool closed=false, ready=false;
    static std::wstring take(LPWSTR p){std::wstring s=p?p:L"";if(p)CoTaskMemFree(p);return s;}
    bool sourceValid(){if(!view)return false;LPWSTR p=nullptr;return SUCCEEDED(view->get_Source(&p))&&take(p)==L"about:blank";}
    void fail(){if(!closed&&IsWindow(hwnd))PostMessage(hwnd,failureMessage,0,0);}
    void show(){
        if(ready||!controller)return;
        ready=true;
        for(HWND h:nativeChildren)if(IsWindow(h))ShowWindow(h,SW_HIDE);
        resize();controller->put_IsVisible(TRUE);controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
    template<class I,class... Args,class F,class Add>
    bool bind(F f,Add add){
        auto* cb=new Callback<I,Args...>(std::function<HRESULT(Args...)>(std::move(f)));
        EventRegistrationToken token{};
        HRESULT hr=add(cb,&token);cb->Release();return SUCCEEDED(hr);
    }
    void setup(){
        if(closed||!controller)return;
        if(FAILED(controller->get_CoreWebView2(&view))||!view){fail();return;}
        ICoreWebView2Settings* settings=nullptr;
        if(FAILED(view->get_Settings(&settings))||!settings){fail();return;}
        HRESULT hr=settings->put_AreHostObjectsAllowed(FALSE);
        hr|=settings->put_IsWebMessageEnabled(TRUE);
        hr|=settings->put_AreDevToolsEnabled(FALSE);
        hr|=settings->put_AreDefaultContextMenusEnabled(FALSE);
        hr|=settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        hr|=settings->put_IsStatusBarEnabled(FALSE);
        hr|=settings->put_IsZoomControlEnabled(FALSE);
        ICoreWebView2Settings4* settings4=nullptr;
        if(SUCCEEDED(settings->QueryInterface(interfaceId<ICoreWebView2Settings4>(),reinterpret_cast<void**>(&settings4)))&&settings4){
            hr|=settings4->put_IsPasswordAutosaveEnabled(FALSE);
            hr|=settings4->put_IsGeneralAutofillEnabled(FALSE);
            settings4->Release();
        }else{settings->Release();fail();return;}
        settings->Release();
        if(FAILED(hr)){fail();return;}
        const auto weak=weak_from_this();
        using W=ICoreWebView2*;
        bool ok=bind<ICoreWebView2NavigationStartingEventHandler,W,ICoreWebView2NavigationStartingEventArgs*>(
            [weak](W,auto* args)->HRESULT{auto self=weak.lock();if(!self||!args)return E_FAIL;LPWSTR p=nullptr;
                const bool allow=!self->ready&&SUCCEEDED(args->get_Uri(&p))&&take(p)==L"about:blank";
                return args->put_Cancel(allow?FALSE:TRUE);},
            [this](auto* cb,auto* token){return view->add_NavigationStarting(cb,token);});
        ok=ok&&bind<ICoreWebView2NavigationStartingEventHandler,W,ICoreWebView2NavigationStartingEventArgs*>(
            [](W,auto* args)->HRESULT{return args?args->put_Cancel(TRUE):E_FAIL;},
            [this](auto* cb,auto* token){return view->add_FrameNavigationStarting(cb,token);});
        ok=ok&&bind<ICoreWebView2NewWindowRequestedEventHandler,W,ICoreWebView2NewWindowRequestedEventArgs*>(
            [](W,auto* args)->HRESULT{return args?args->put_Handled(TRUE):E_FAIL;},
            [this](auto* cb,auto* token){return view->add_NewWindowRequested(cb,token);});
        ok=ok&&bind<ICoreWebView2PermissionRequestedEventHandler,W,ICoreWebView2PermissionRequestedEventArgs*>(
            [](W,auto* args)->HRESULT{return args?args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY):E_FAIL;},
            [this](auto* cb,auto* token){return view->add_PermissionRequested(cb,token);});
        ok=ok&&bind<ICoreWebView2WebMessageReceivedEventHandler,W,ICoreWebView2WebMessageReceivedEventArgs*>(
            [weak](W,auto* args)->HRESULT{
                auto self=weak.lock();if(!self||self->closed||!args||!self->sourceValid())return S_OK;
                LPWSTR p=nullptr;if(FAILED(args->get_Source(&p))||take(p)!=L"about:blank")return S_OK;
                p=nullptr;if(FAILED(args->TryGetWebMessageAsString(&p)))return S_OK;
                std::wstring raw=take(p);
                std::vector<std::string> fields;
                bool valid=split(raw,fields);
                if(valid)for(const auto& f:fields)if(!f.empty()&&wide(f).empty()){valid=false;break;}
                if(valid){
                    if(fields.size()==1&&fields[0]=="ready")self->show();
                    if(self->ready)self->message(fields);
                }
                for(auto& f:fields)if(!f.empty())SecureZeroMemory(f.data(),f.size());
                if(!raw.empty())SecureZeroMemory(raw.data(),raw.size()*sizeof(wchar_t));
                return S_OK;
            },[this](auto* cb,auto* token){return view->add_WebMessageReceived(cb,token);});
        ok=ok&&bind<ICoreWebView2ProcessFailedEventHandler,W,ICoreWebView2ProcessFailedEventArgs*>(
            [weak](W,auto*)->HRESULT{if(auto self=weak.lock())self->fail();return S_OK;},
            [this](auto* cb,auto* token){return view->add_ProcessFailed(cb,token);});
        ok=ok&&bind<ICoreWebView2NavigationCompletedEventHandler,W,ICoreWebView2NavigationCompletedEventArgs*>(
            [weak](W,auto* args)->HRESULT{BOOL success=FALSE;if(args)args->get_IsSuccess(&success);if(!success)if(auto self=weak.lock())self->fail();return S_OK;},
            [this](auto* cb,auto* token){return view->add_NavigationCompleted(cb,token);});
        // Navigation and CSP limit the document to local embedded bytes; block
        // resource requests outside about:blank and inlined data URLs too.
        ok=ok&&SUCCEEDED(view->AddWebResourceRequestedFilter(L"*",COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL));
        ok=ok&&bind<ICoreWebView2WebResourceRequestedEventHandler,W,ICoreWebView2WebResourceRequestedEventArgs*>(
            [weak](W,auto* args)->HRESULT{
                auto self=weak.lock();if(!self||!args)return E_FAIL;
                ICoreWebView2WebResourceRequest* request=nullptr;
                if(FAILED(args->get_Request(&request))||!request)return E_FAIL;
                LPWSTR p=nullptr;HRESULT got=request->get_Uri(&p);request->Release();
                std::wstring uri=take(p);
                if(SUCCEEDED(got)&&(uri==L"about:blank"||uri.rfind(L"data:",0)==0))return S_OK;
                ICoreWebView2WebResourceResponse* response=nullptr;
                if(FAILED(self->env->CreateWebResourceResponse(nullptr,403,L"Blocked",L"Content-Type: text/plain",&response))||!response)return E_FAIL;
                HRESULT result=args->put_Response(response);response->Release();return result;
            },[this](auto* cb,auto* token){return view->add_WebResourceRequested(cb,token);});
        if(!ok){fail();return;}
        controller->put_IsVisible(FALSE);resize();
        if(FAILED(view->NavigateToString(html)))fail();
    }
public:
    Panel(HWND window,const wchar_t* document,std::function<void(const std::vector<std::string>&)> handler):
        hwnd(window),html(document),message(std::move(handler)){
        for(HWND h=GetWindow(hwnd,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT))nativeChildren.push_back(h);
    }
    ~Panel(){close();}
    bool start(){
        if(elevatedOrUnknown())return false;
        wchar_t filename[32768]{};DWORD n=GetModuleFileNameW(nullptr,filename,32768);
        if(!n||n>=32768)return false;
        std::wstring path(filename,n);const auto slash=path.find_last_of(L"\\/");if(slash==std::wstring::npos)return false;
        path.resize(slash+1);path+=L"WebView2Loader.dll";
        const auto dll=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(!dll)return false;
        using Create=HRESULT (STDAPICALLTYPE*)(PCWSTR,PCWSTR,ICoreWebView2EnvironmentOptions*,ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
        auto create=reinterpret_cast<Create>(GetProcAddress(dll,"CreateCoreWebView2EnvironmentWithOptions"));
        if(!create)return false;
        wchar_t local[32768]{};DWORD count=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
        if(!count||count>=32768)return false;
        std::wstring profile(local,count);profile+=L"\\RemoteExpert";CreateDirectoryW(profile.c_str(),nullptr);profile+=L"\\WebUI";
        auto weak=weak_from_this();
        auto* envCb=new Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,HRESULT,ICoreWebView2Environment*>(
            [weak](HRESULT status,ICoreWebView2Environment* environment)->HRESULT{
                auto self=weak.lock();if(!self||self->closed)return S_OK;
                if(FAILED(status)||!environment){self->fail();return S_OK;}
                self->env=environment;environment->AddRef();
                auto* controllerCb=new Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,HRESULT,ICoreWebView2Controller*>(
                    [weak](HRESULT status,ICoreWebView2Controller* controller)->HRESULT{
                        auto self=weak.lock();if(!self||self->closed){if(controller)controller->Close();return S_OK;}
                        if(FAILED(status)||!controller){self->fail();return S_OK;}
                        self->controller=controller;controller->AddRef();self->setup();return S_OK;
                    });
                const HRESULT result=environment->CreateCoreWebView2Controller(self->hwnd,controllerCb);
                controllerCb->Release();if(FAILED(result))self->fail();return S_OK;
            });
        const HRESULT result=create(nullptr,profile.c_str(),nullptr,envCb);envCb->Release();return SUCCEEDED(result);
    }
    void resize(){if(controller&&!closed){RECT r{};GetClientRect(hwnd,&r);controller->put_Bounds(r);}}
    bool active()const{return ready&&!closed;}
    bool send(const std::string& json){return active()&&sourceValid()&&SUCCEEDED(view->PostWebMessageAsJson(wide(json).c_str()));}
    void close(bool restore=false){
        if(closed)return;closed=true;
        if(controller){controller->Close();controller->Release();controller=nullptr;}
        if(view){view->Release();view=nullptr;}if(env){env->Release();env=nullptr;}
        if(restore&&ready)for(HWND child:nativeChildren)if(IsWindow(child))ShowWindow(child,SW_SHOW);
    }
};
}
#endif
