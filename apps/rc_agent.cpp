/*
 * Remote Controller - Agent Application
 * Captures screen, encodes to JPEG, sends encrypted frames
 * Receives and executes control commands
 */

#include "rc_common.h"
#include "SessionPairing.h"
#include "SessionConsent.h"
static_assert(GetPacketPayloadLimit(MSG_CONNECT_ACCEPT) == rc::consent::encodeAccept(false,false).size(), "Session grant must fit packet limit");
#include "DownloadResumeState.h"
#include "H264.h"
#include "HostH264Encoder.h"
#include "VideoNegotiation.h"
#include "AdaptiveStream.h"
#include "FramePacing.h"
#include "DesktopDuplication.h"
#include "CapturePending.h"
#include "ProcessMemory.h"
#include "MonitorGeometry.h"
#include "ConnectionInput.h"
#include "HostAdminPolicy.h"
#include "SessionDisconnect.h"
#include "ProtectedDesktopPolicy.h"
#include "ServiceIpc.h"
#include "ServiceControl.h"
#include "LocalDiagnostics.h"
#include "LocalAdapterAddresses.h"
#include "NativeTheme.h"
#include "HostNativeTheme.h"
#include "HostFontBytes.h"
#include "ChatUi.h"
#include "D2DHost.h"
#include "DeferredStartupRead.h"
#include "WindowsSignInLaunch.h"
#include "TrustedCredentialStore.h"
#include "WebPanel.h"
#ifdef RC_QT_UI
#include "QtAgentBridge.h"
#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QMetaObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>
#include <cwctype>
#endif
#include <commctrl.h>
#include <cwchar>
#include <objbase.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <thread>
#include <utility>

// stb_image_write for JPEG encoding
#include "JpegCodec.h"

// ============================================================================
// CONFIGURATION
// ============================================================================

struct AgentConfig {
    uint16_t port = RC_DEFAULT_PORT;
    float captureScale = 0.5f;
    std::string monitorDevice; // empty requests the primary monitor only
    int jpegQuality = 75;
    int targetFPS = 60;
    bool preferHardwareVideo = true;
    std::string sessionPassword; // Required alongside the enrolled device credential for trusted connections.
    bool trustedOnly=false; // Automatic startup accepts enrolled devices only.
    std::string deviceId;
    std::string allowedAdminViewerIP;  // Legacy UI fallback
    std::vector<std::string> allowedAdminViewerIPs; // immutable snapshot while sharing
};

AgentConfig g_config;
// Set before any worker starts. Unknown token status is handled at startup.
static bool g_isElevated = false;

static bool QueryElevation(bool& elevated) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION status{};
    DWORD bytes = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &status, sizeof(status), &bytes);
    CloseHandle(token);
    if (!ok) return false;
    elevated = status.TokenIsElevated != 0;
    return true;
}

static bool QueryInputDesktopName(std::wstring& outName) {
    outName.clear();
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) return false;
    wchar_t name[64]{};
    DWORD bytes = 0;
    const BOOL ok = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &bytes);
    CloseDesktop(desktop);
    if (!ok) return false;
    outName = name;
    return true;
}
static bool InteractiveDesktopActive() {
    std::wstring name;
    return QueryInputDesktopName(name) && _wcsicmp(name.c_str(), L"Default") == 0;
}
static std::string g_workerExpectedDesktop;
static bool g_workerMode = false;
static bool ActiveDesktopMatchesCurrentMode() {
    std::wstring name;
    if (!QueryInputDesktopName(name)) return false;
    if (g_workerMode) {
        const std::wstring expected(g_workerExpectedDesktop.begin(), g_workerExpectedDesktop.end());
        return _wcsicmp(name.c_str(), expected.c_str()) == 0;
    }
    return _wcsicmp(name.c_str(), L"Default") == 0;
}
static std::atomic<uint64_t> g_sessionEndEpoch{0};
static std::atomic<bool> g_sessionNotifyRegistered{false};
static bool IsSessionEndEvent(WPARAM event) {
    return event == WTS_SESSION_LOCK ||
           event == WTS_SESSION_LOGOFF ||
           event == WTS_CONSOLE_DISCONNECT ||
           event == WTS_REMOTE_DISCONNECT;
}
static void RegisterSessionMonitor(HWND hwnd) {
    g_sessionNotifyRegistered = WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (!g_sessionNotifyRegistered) {
        NetworkHelper::LogConnectionEvent("Host: WTSRegisterSessionNotification unavailable (error " +
            std::to_string(GetLastError()) + "); restricted sessions will end on secure desktop transitions.");
    }
}
static void UnregisterSessionMonitor(HWND hwnd) {
    if (g_sessionNotifyRegistered.exchange(false)) {
        WTSUnRegisterSessionNotification(hwnd);
    }
}
static bool TrustedNetwork(const std::string& ip){
    if(rc::isPrivateViewerAddress(ip))return true;
    IN_ADDR address{};if(InetPtonA(AF_INET,ip.c_str(),&address)!=1)return false;
    return (ntohl(address.S_un.S_addr)&0xFFC00000u)==0x64400000u; // Tailscale/CGNAT range; not identity.
}
static HWND g_hAgentWnd = nullptr;
static HWND g_hAgentStatusLabel = nullptr;
static HWND g_hAgentChatWnd = nullptr;
static HWND g_hAgentChatList = nullptr;
#ifdef RC_QT_UI
static std::function<void(const std::string&)> g_qtStatusSink;
static std::function<void(const std::string&)> g_qtChatSink;
static std::function<void()> g_qtWorkerDoneSink;
#endif
static HWND g_d2dHostStatusWnd = nullptr;
static void PostHostStatus(const std::string& text) {
    if (g_hAgentStatusLabel) SetWindowTextA(g_hAgentStatusLabel, text.c_str());
    if (g_d2dHostStatusWnd) {
        auto* copy = new std::string(text);
        if (!PostMessageA(g_d2dHostStatusWnd, WM_APP + 20, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
    }
#ifdef RC_QT_UI
    if (g_qtStatusSink) g_qtStatusSink(text);
#endif
}
void ShowAgentChatWindow();

struct HostMonitor {
    HMONITOR handle=nullptr;
    std::string device;
    rc::video::MonitorRect rect{};
    bool primary=false;
};
static bool ReadMonitor(HMONITOR h, HostMonitor& out) {
    MONITORINFOEXA info{};
    info.cbSize=sizeof(info);
    if(!GetMonitorInfoA(h,reinterpret_cast<MONITORINFO*>(&info))) return false;
    const auto& r=info.rcMonitor;
    out={h,info.szDevice,{r.left,r.top,r.right-r.left,r.bottom-r.top},
        (info.dwFlags&MONITORINFOF_PRIMARY)!=0};
    return out.rect.valid();
}
static BOOL CALLBACK CollectMonitor(HMONITOR monitor,HDC,LPRECT,LPARAM param) {
    auto* list=reinterpret_cast<std::vector<HostMonitor>*>(param);
    HostMonitor entry;
    if(ReadMonitor(monitor,entry)) list->push_back(entry);
    return TRUE;
}
static std::vector<HostMonitor> ReadHostMonitors(){
    std::vector<HostMonitor> list;
    if(!EnumDisplayMonitors(nullptr,nullptr,CollectMonitor,reinterpret_cast<LPARAM>(&list))) list.clear();
    std::stable_sort(list.begin(),list.end(),[](const HostMonitor&a,const HostMonitor&b){return a.primary>b.primary;});
    return list;
}
static bool MonitorStillSelected(const HostMonitor& saved) {
    // Fail closed on a changed screen topology. Never switch to another monitor silently.
    HostMonitor current;
    const POINT center{saved.rect.x+saved.rect.w/2,saved.rect.y+saved.rect.h/2};
    const HMONITOR currentHandle=MonitorFromPoint(center,MONITOR_DEFAULTTONULL);
    return currentHandle==saved.handle && ReadMonitor(currentHandle,current) &&
        current.device==saved.device && current.rect==saved.rect;
}

// ============================================================================
// SCREEN CAPTURE
// ============================================================================

class ScreenCapture {
private:
    HostMonitor selected{};
    int fullWidth = 0;
    int fullHeight = 0;
    int targetWidth = 0;
    int targetHeight = 0;
    float scale = 0.5f;
    HDC captureDC=nullptr;
    HBITMAP dib=nullptr;
    HGDIOBJ oldBitmap=nullptr;
    void* dibPixels=nullptr;
    bool useCompatibilityCapture=false;
    rc::video::DesktopDuplication dxgi;
    bool dxgiTried=false,dxgiActive=false,dxgiWasActive=false,dxgiNeedsRetry=false,forceGdi_=false;
    int dxgiFailedRecoveries=0;
    ULONGLONG dxgiRetryAt=0;
    rc::video::CapturePending dxgiPending;
    std::vector<uint8_t> compatibilityPixels;
    bool CaptureCompatibility(HDC screen) {
        const HDC mem=CreateCompatibleDC(screen);
        if(!mem) return false;
        const HBITMAP bitmap=CreateCompatibleBitmap(screen,targetWidth,targetHeight);
        if(!bitmap){DeleteDC(mem);return false;}
        const HGDIOBJ old=SelectObject(mem,bitmap);
        bool success=false;
        if(old && old!=HGDI_ERROR){
            SetStretchBltMode(mem,COLORONCOLOR);
            BOOL copied=StretchBlt(mem,0,0,targetWidth,targetHeight,screen,selected.rect.x,selected.rect.y,
                                  fullWidth,fullHeight,SRCCOPY|CAPTUREBLT);
            if(!copied) copied=StretchBlt(mem,0,0,targetWidth,targetHeight,screen,selected.rect.x,selected.rect.y,
                                         fullWidth,fullHeight,SRCCOPY);
            SelectObject(mem,old);
            if(copied){
                BITMAPINFO bi{};
                bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=targetWidth;
                bi.bmiHeader.biHeight=-targetHeight;bi.bmiHeader.biPlanes=1;
                bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
                compatibilityPixels.resize(size_t(targetWidth)*targetHeight*4);
                success=GetDIBits(mem,bitmap,0,targetHeight,compatibilityPixels.data(),&bi,DIB_RGB_COLORS)==targetHeight;
            }
        }
        DeleteDC(mem);DeleteObject(bitmap);
        return success;
    }
    bool EnsureCaptureDib(HDC screen) {
        if(captureDC && dibPixels) return true;
        captureDC=CreateCompatibleDC(screen);
        if(!captureDC)return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth=targetWidth;
        bi.bmiHeader.biHeight=-targetHeight;
        bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
        dib=CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&dibPixels,nullptr,0);
        if(!dib || !dibPixels) {Cleanup();return false;}
        oldBitmap=SelectObject(captureDC,dib);
        if(!oldBitmap || oldBitmap==HGDI_ERROR) {oldBitmap=nullptr;Cleanup();return false;}
        SetStretchBltMode(captureDC,COLORONCOLOR);
        return true;
    }
    std::vector<uint8_t> prevPixelBuffer;
    std::vector<uint8_t> rgbBuffer;

public:
    bool Initialize(float captureScale,const std::string& monitorDevice={}) {
        Cleanup();
        scale = std::clamp(captureScale,0.25f,1.0f);
        const auto list=ReadHostMonitors();
        const auto it=std::find_if(list.begin(),list.end(),[&](const HostMonitor& m){
            return monitorDevice.empty()?m.primary:m.device==monitorDevice;
        });
        if(it==list.end())return false;
        selected=*it;
        fullWidth=selected.rect.w;
        fullHeight=selected.rect.h;
        targetWidth=std::max(1,int(fullWidth*scale));
        targetHeight=std::max(1,int(fullHeight*scale));
        // Limit allocation and protocol dimensions even with a large virtual display.
        if(targetWidth>8192 || targetHeight>8192 ||
           std::uint64_t(targetWidth)*targetHeight>32000000ULL) return false;
        ReleaseCpuBuffers();

        Console::PrintSuccess("Screen capture initialized: " + 
                             std::to_string(fullWidth) + "x" + std::to_string(fullHeight) +
                             " -> " + std::to_string(targetWidth) + "x" + std::to_string(targetHeight));
        return true;
    }

    void Cleanup() {
        if(captureDC && oldBitmap) SelectObject(captureDC,oldBitmap);
        if(captureDC) DeleteDC(captureDC);
        if(dib) DeleteObject(dib);
        captureDC=nullptr; dib=nullptr; oldBitmap=nullptr; dibPixels=nullptr;
    }

    ~ScreenCapture() { Cleanup();dxgi.reset(); }

    // JPEG write callback - writes to vector
    static void JpegWriteCallback(void* context, void* data, int size) {
        std::vector<uint8_t>* buffer = (std::vector<uint8_t>*)context;
        uint8_t* bytes = (uint8_t*)data;
        buffer->insert(buffer->end(), bytes, bytes + size);
    }

    void ReleaseCpuBuffers(){
        std::vector<uint8_t>().swap(prevPixelBuffer);
        std::vector<uint8_t>().swap(rgbBuffer);
        std::vector<uint8_t>().swap(compatibilityPixels);
    }
    void ResetFrameHistory() { prevPixelBuffer.clear();dxgiPending.reset(); }
    void BeginSession(bool forceGdi = false) {
        Cleanup();dxgi.reset();
        dxgiTried=forceGdi;dxgiActive=dxgiWasActive=dxgiNeedsRetry=false;forceGdi_=forceGdi;
        dxgiFailedRecoveries=0;dxgiRetryAt=0;
        dxgiPending.reset();useCompatibilityCapture=false;ReleaseCpuBuffers();
    }
    void EndSession(){
        Cleanup();dxgi.reset();
        dxgiActive=dxgiWasActive=dxgiNeedsRetry=false;
        dxgiFailedRecoveries=0;dxgiRetryAt=0;
        dxgiPending.reset();ReleaseCpuBuffers();
    }
    void OnDesktopPaused(){
        Cleanup();dxgi.reset();dxgiActive=false;dxgiNeedsRetry=false;dxgiPending.reset();
    }
    void OnDesktopResumed(){
        ResetFrameHistory();
        if(!forceGdi_ && rc::session::shouldRetryDxgiAfterResume(dxgiWasActive,dxgiFailedRecoveries)){
            dxgiTried=false;dxgiNeedsRetry=false;dxgiRetryAt=0;
        }
    }
    const char* CaptureBackend()const{return dxgiActive?"DXGI":useCompatibilityCapture?"GDI-compatible":"GDI";}
    const HostMonitor& SelectedMonitor()const{return selected;}
    bool StillSelected()const{return MonitorStillSelected(selected);}

    // Combined capture and encode with low-spec frame difference optimization
    bool CaptureAndEncode(std::vector<uint8_t>& jpegBuffer, int quality, bool* outChanged = nullptr, rc::video::HostH264Encoder* encoder = nullptr,
                          int fps = 30, bool* h264 = nullptr, int bitratePercent = 100,
                          bool* rateSkipped = nullptr, uint64_t* captureUs = nullptr, bool* outDesktopProtected = nullptr) {
        if (outChanged) *outChanged = true;
        if (h264) *h264 = false;
        if(rateSkipped)*rateSkipped=false;
        if(captureUs)*captureUs=0;
        if(outDesktopProtected)*outDesktopProtected=false;
        const auto captureStart=std::chrono::steady_clock::now();
        if(!ActiveDesktopMatchesCurrentMode()){if(outDesktopProtected)*outDesktopProtected=true;return false;}
        if(!StillSelected()){
            if(!ActiveDesktopMatchesCurrentMode()&&outDesktopProtected)*outDesktopProtected=true;
            return false;
        }

        const uint8_t* pixels=nullptr;
        if(!forceGdi_ && dxgiNeedsRetry && GetTickCount64()>=dxgiRetryAt){
            dxgiNeedsRetry=false;dxgiTried=false;
        }
        if(!dxgiTried){
            if(!ActiveDesktopMatchesCurrentMode()){if(outDesktopProtected)*outDesktopProtected=true;return false;}
            dxgiTried=true;
            RECT bounds{selected.rect.x,selected.rect.y,selected.rect.x+selected.rect.w,selected.rect.y+selected.rect.h};
            dxgiActive=dxgi.start(selected.handle,bounds,targetWidth,targetHeight);
            if(dxgiActive){
                dxgiWasActive=true;dxgiFailedRecoveries=0;
                NetworkHelper::LogConnectionEvent("Host: DXGI Desktop Duplication capture active for selected output.");
            }else{
                const HRESULT hr=dxgi.lastError();
                dxgi.reset();
                if(!ActiveDesktopMatchesCurrentMode()){
                    // Desktop switched during initialization; allow clean retry on resume.
                    dxgiTried=false;
                    if(outDesktopProtected)*outDesktopProtected=true;
                    return false;
                }
                if(dxgiWasActive){
                    ++dxgiFailedRecoveries;
                    if(rc::session::shouldRetryDxgiAfterResume(dxgiWasActive,dxgiFailedRecoveries)){
                        dxgiNeedsRetry=true;dxgiRetryAt=GetTickCount64()+500;
                    }
                }
                NetworkHelper::LogConnectionEvent("Host: DXGI capture unavailable; GDI fallback. HRESULT="+std::to_string(static_cast<uint32_t>(hr)));
            }
        }
        if(dxgiActive){
            if(!ActiveDesktopMatchesCurrentMode()){if(outDesktopProtected)*outDesktopProtected=true;return false;}
            const auto result=dxgi.capture();
            if(result==rc::video::DesktopDuplication::Result::failed){
                const HRESULT hr=dxgi.lastError();
                NetworkHelper::LogConnectionEvent("Host: DXGI capture lost; HRESULT="+std::to_string(static_cast<uint32_t>(hr)));
                dxgi.reset();dxgiActive=false;dxgiPending.reset();
                if(!ActiveDesktopMatchesCurrentMode()){if(outDesktopProtected)*outDesktopProtected=true;return false;}
                if(hr==DXGI_ERROR_ACCESS_LOST && rc::session::shouldRetryDxgiAfterResume(dxgiWasActive,dxgiFailedRecoveries)){
                    dxgiNeedsRetry=true;dxgiRetryAt=GetTickCount64()+250;
                }
                if(!StillSelected())return false;
            }else{
                if(result==rc::video::DesktopDuplication::Result::updated){dxgiPending.updated();dxgiFailedRecoveries=0;}
                if(!dxgiPending.shouldEncode(!dxgi.pixels().empty())){
                    if(captureUs)*captureUs=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-captureStart).count());
                    if(outChanged)*outChanged=false;return true;
                }
                pixels=dxgi.pixels().data();
            }
        }
        if(!pixels){
        if(!ActiveDesktopMatchesCurrentMode()){if(outDesktopProtected)*outDesktopProtected=true;return false;}
        // Capture only from the desktop this process was launched on.
        HDC hdcScreen = GetDC(nullptr);
        bool createdDC = false;
        if (!hdcScreen) {
            hdcScreen = CreateDCA("DISPLAY", nullptr, nullptr, nullptr);
            createdDC = true;
        }
        if (!hdcScreen) {
            if(!ActiveDesktopMatchesCurrentMode()&&outDesktopProtected)*outDesktopProtected=true;
            return false;
        }

        BOOL ok=FALSE;
        if(!useCompatibilityCapture && EnsureCaptureDib(hdcScreen)){
            auto captureFrame=[&](DWORD rop){
                if(targetWidth==fullWidth && targetHeight==fullHeight)
                    return BitBlt(captureDC,0,0,targetWidth,targetHeight,hdcScreen,selected.rect.x,selected.rect.y,rop);
                return StretchBlt(captureDC,0,0,targetWidth,targetHeight,hdcScreen,selected.rect.x,selected.rect.y,fullWidth,fullHeight,rop);
            };
            ok=captureFrame(SRCCOPY|CAPTUREBLT);
            if(!ok)ok=captureFrame(SRCCOPY);
            if(ok)ok=GdiFlush();
        }
        if(!ok && !ActiveDesktopMatchesCurrentMode()){
            if(createdDC)DeleteDC(hdcScreen);else ReleaseDC(nullptr,hdcScreen);
            if(outDesktopProtected)*outDesktopProtected=true;
            return false;
        }
        if(!ok && !useCompatibilityCapture && rc::session::shouldMarkCompatibilityCapture(ActiveDesktopMatchesCurrentMode())){
            Cleanup();useCompatibilityCapture=true;
            NetworkHelper::LogConnectionEvent("Host: reusable screen capture failed; trying compatibility capture.");
        }
        if(useCompatibilityCapture) ok=CaptureCompatibility(hdcScreen);
        if(createdDC)DeleteDC(hdcScreen);else ReleaseDC(nullptr,hdcScreen);
        if(!ok){
            if(!ActiveDesktopMatchesCurrentMode()&&outDesktopProtected)*outDesktopProtected=true;
            return false;
        }
        pixels=useCompatibilityCapture?compatibilityPixels.data():static_cast<const uint8_t*>(dibPixels);
        }
        if(captureUs)*captureUs=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-captureStart).count());
        const size_t pixelCount=size_t(targetWidth)*targetHeight;
        const size_t bytes=pixelCount*4;
        // GDI has no presentation event. Preserve exact comparison there; DXGI
        // relies on the pending presentation instead of duplicating 4 bytes/pixel.
        if(!dxgiActive && prevPixelBuffer.size()==bytes && memcmp(prevPixelBuffer.data(),pixels,bytes)==0) {
            if(outChanged)*outChanged=false;
            return true;
        }
        bool success=false;
        if(encoder && h264 && encoder->encode(pixels,targetWidth,targetHeight,targetWidth*4,
                                              fps,jpegBuffer,bitratePercent,std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count())) {
            *h264=true;
            // A rate-control skip is a successful encode operation without a packet.
            // Keep the previous sent pixels so even a now-static change is retried.
            if(jpegBuffer.empty()) {
                if(rateSkipped)*rateSkipped=true;
                if(outChanged)*outChanged=false;
                return true;
            }
            success=true;
            // JPEG conversion storage is unnecessary on the H.264 path.
            if(rgbBuffer.capacity())std::vector<uint8_t>().swap(rgbBuffer);
        } else {
            rgbBuffer.resize(pixelCount*3);
            for(size_t i=0;i<pixelCount;++i) {
                rgbBuffer[i*3]=pixels[i*4+2];
                rgbBuffer[i*3+1]=pixels[i*4+1];
                rgbBuffer[i*3+2]=pixels[i*4];
            }
            jpegBuffer.clear();
            success=rc_jpeg_write(JpegWriteCallback,&jpegBuffer,targetWidth,targetHeight,3,rgbBuffer.data(),quality)!=0;
        }
        if(success) {
            if(dxgiActive)dxgiPending.delivered();
            else{
                prevPixelBuffer.resize(bytes);
                memcpy(prevPixelBuffer.data(),pixels,bytes);
            }
        }
        return success;
    }

    // Legacy function for compatibility
    bool EncodeToJPEG(std::vector<uint8_t>& jpegBuffer, int quality) {
        return CaptureAndEncode(jpegBuffer, quality);
    }

    int GetWidth() const { return targetWidth; }
    int GetHeight() const { return targetHeight; }
    int GetFullWidth() const { return fullWidth; }
    int GetFullHeight() const { return fullHeight; }
    float GetScale() const { return scale; }
};

// ============================================================================
// INPUT SIMULATION
// ============================================================================

class InputSimulator {
private:
    std::mutex mutex_;
    bool keyStates[256] = {false};
    bool leftMouseDown = false;
    bool rightMouseDown = false;
    HostMonitor selected{};
    int frameWidth=0,frameHeight=0;

public:
    void Initialize(const ScreenCapture& capture) {
        std::lock_guard<std::mutex> lock(mutex_);
        selected=capture.SelectedMonitor();
        frameWidth=capture.GetWidth();
        frameHeight=capture.GetHeight();
        memset(keyStates, 0, sizeof(keyStates));
        leftMouseDown = false;
        rightMouseDown = false;
    }

    void HandleMouse(const ControlPacket& pkt) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(!MonitorStillSelected(selected) || frameWidth<1 || frameHeight<1)return;
        if(pkt.x<0 || pkt.x>=frameWidth || pkt.y<0 || pkt.y>=frameHeight)return;
        const int fullX=rc::video::mapAxis(pkt.x,frameWidth,selected.rect.x,selected.rect.w);
        const int fullY=rc::video::mapAxis(pkt.y,frameHeight,selected.rect.y,selected.rect.h);
        if(!SetCursorPos(fullX,fullY))return;
        POINT placed{};
        if(!GetCursorPos(&placed) || placed.x!=fullX || placed.y!=fullY)return;

        if (pkt.mouseType == 1) return;  // Just move

        INPUT input{};
        input.type = INPUT_MOUSE;

        switch (pkt.mouseType) {
        case 2:  // Left down
            input.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
            leftMouseDown = true;
            break;
        case 3:  // Left up
            input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            leftMouseDown = false;
            break;
        case 4:  // Right down
            input.mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
            rightMouseDown = true;
            break;
        case 5:  // Right up
            input.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
            rightMouseDown = false;
            break;
        case 6:  // Scroll
            input.mi.dwFlags = MOUSEEVENTF_WHEEL;
            input.mi.mouseData = pkt.scrollDelta * WHEEL_DELTA;
            break;
        default:
            return;
        }

        SendInput(1, &input, sizeof(INPUT));
    }

    void HandleKeyboard(const ControlPacket& pkt) {
        std::lock_guard<std::mutex> lock(mutex_);
        uint16_t vk = pkt.vk;
        if (vk >= 256) vk &= 0xFF;

        bool down = pkt.keyDown != 0;
        if(down && !MonitorStillSelected(selected))return;

        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = vk;
        input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;

        SendInput(1, &input, sizeof(INPUT));
        keyStates[vk] = down;
    }

    void ReleaseAllInputs() {
        std::lock_guard<std::mutex> lock(mutex_);
        bool anyHeld = leftMouseDown || rightMouseDown;
        for (int vk = 0; !anyHeld && vk < 256; vk++) {
            if (keyStates[vk]) anyHeld = true;
        }
        if (!anyHeld) return;
        Console::PrintInfo("Releasing all held inputs...");

        // Release all keys
        for (int vk = 0; vk < 256; vk++) {
            if (keyStates[vk]) {
                INPUT input{};
                input.type = INPUT_KEYBOARD;
                input.ki.wVk = (WORD)vk;
                input.ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(1, &input, sizeof(INPUT));
                keyStates[vk] = false;
            }
        }

        // Release mouse buttons
        if (leftMouseDown) {
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = MOUSEEVENTF_LEFTUP;
            SendInput(1, &input, sizeof(INPUT));
            leftMouseDown = false;
        }
        if (rightMouseDown) {
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dwFlags = MOUSEEVENTF_RIGHTUP;
            SendInput(1, &input, sizeof(INPUT));
            rightMouseDown = false;
        }
    }
};

// ============================================================================
// AGENT SERVER
// ============================================================================

class AgentServer {
private:
    struct ActiveFileTransfer {
        std::string fileName;
        std::string filePath;
        std::string temporaryPath;
        uint64_t expectedSize = 0;
        uint64_t receivedSize = 0;
        uint32_t expectedChunkIndex = 0;
        uint32_t chunkSize = 0;
        uint8_t expectedSHA256[32] = {};
        std::ofstream stream;
    };

    SOCKET listenSocket = INVALID_SOCKET;
    std::atomic<SOCKET> clientSocket{INVALID_SOCKET};
    SecureChannel crypto{false};
    ScreenCapture capture;
    InputSimulator input;
    std::atomic<bool> running{false};
    std::atomic<bool> connected{false};
    std::atomic<bool> protectedDesktopEnded{false};
    std::atomic<bool> desktopPaused{false};
    std::atomic<uint64_t> sessionStartEpoch{0};
    std::mutex statusMutex;
    std::string activeStatusText;
    std::mutex endReasonMutex;
    std::string endReason;
    void ResetEndReason() {
        protectedDesktopEnded=false;
        desktopPaused=false;
        std::lock_guard<std::mutex> lock(endReasonMutex);
        endReason.clear();
    }
    void RecordEndReason(const std::string& reason) {
        std::lock_guard<std::mutex> lock(endReasonMutex);
        if(endReason.empty()) { endReason=reason; NetworkHelper::LogConnectionEvent("Host: "+reason); }
    }
    std::string EndReason() {
        std::lock_guard<std::mutex> lock(endReasonMutex);
        return endReason.empty()?"Session ended.":endReason;
    }
    bool IsRestrictedSession() const {
        return g_isElevated || trustedSession.load() || enrollTrusted.load();
    }
    rc::session::ProtectedDesktopAction CheckDesktopPolicy() const {
        return rc::session::evaluateProtectedDesktop({
            InteractiveDesktopActive(),
            g_sessionEndEpoch.load() != sessionStartEpoch.load(),
            g_sessionNotifyRegistered.load(),
            IsRestrictedSession()
        });
    }
    const char* DesktopTerminateReason() const {
        return g_sessionEndEpoch.load() != sessionStartEpoch.load()
            ? "Windows session locked or ended. Local unlock is required before reconnecting."
            : "Windows lock/UAC protected the desktop. Local Windows authorization is required before reconnecting.";
    }
    void SendSessionState(uint8_t state) {
        if (protectedDesktopEnded) return;
        EnterCriticalSection(&cs);
        const SOCKET s = clientSocket.load();
        if (connected && !protectedDesktopEnded && s != INVALID_SOCKET) {
            NetworkHelper::SendPacket(s, MSG_SESSION_STATE, &state, sizeof(state), &crypto, sequence.fetch_add(1));
        }
        LeaveCriticalSection(&cs);
    }
    void SetActiveStatusText(const std::string& text) {
        std::lock_guard<std::mutex> lock(statusMutex);
        activeStatusText = text;
    }
    std::string GetActiveStatusText() {
        std::lock_guard<std::mutex> lock(statusMutex);
        return activeStatusText.empty() ? "Connected: " + connectedViewerIP : activeStatusText;
    }
    void EnterProtectedPause() {
        input.ReleaseAllInputs();
        if (!desktopPaused.exchange(true)) {
            NetworkHelper::LogConnectionEvent("Host: protected desktop active (UAC/system prompt); session paused without accessing secure desktop.");
            PostHostStatus("Paused: Windows UAC prompt on this PC. Complete it locally to resume.");
            SendSessionState(rc::session::sessionStatePaused);
        }
    }
    void EndForProtectedDesktop(const char* reasonText = nullptr){
        if(protectedDesktopEnded.exchange(true))return;
        desktopPaused=false;
        RecordEndReason(reasonText ? reasonText : "Windows lock/UAC protected the desktop. Local Windows authorization is required before reconnecting.");
        // Best-effort authenticated one-byte reason. Never wait for another send or
        // continue capturing/control on a protected desktop. Older viewers still
        // treat MSG_DISCONNECT as a normal close.
        if(TryEnterCriticalSection(&cs)){
            const SOCKET s = clientSocket.load();
            if(connected && s!=INVALID_SOCKET){
                const uint8_t reason=rc::session::protectedDesktopReason;
                NetworkHelper::SendPacket(s,MSG_DISCONNECT,&reason,sizeof(reason),&crypto,sequence.fetch_add(1));
            }
            connected=false;
            if(s!=INVALID_SOCKET) shutdown(s, SD_BOTH);
            LeaveCriticalSection(&cs);
        } else {
            connected=false;
            const SOCKET s = clientSocket.load();
            if(s!=INVALID_SOCKET) shutdown(s, SD_BOTH);
        }
    }
    uint32_t frameId = 0;
    bool sessionH264 = false;
    rc::consent::SessionAccess sessionAccess;
    bool pairedControlApproved=false, pairedFilesApproved=false;
    std::atomic<bool> trustedSession{false},enrollTrusted{false};
    rc::trust::Id trustedHostId{};
    int sessionFPS=60,sessionQuality=75;
    std::atomic<uint32_t> sequence{0};
    uint32_t receiveSequence = 0;
    HANDLE captureThread = nullptr;
    HANDLE controlThread = nullptr;
    CRITICAL_SECTION cs;
    std::string connectedViewerIP;
    std::string connectedViewerName;
    std::map<uint32_t, ActiveFileTransfer> fileTransfers;
    std::thread downloadThread;
    std::atomic<bool> downloadActive{false}, downloadCancelled{false};
    rc::transfer::DownloadResumeTicket stoppedDownload; // Worker-owned; reset only after join.

    std::string GetReceiveFolder() {
        CreateDirectoryA("received_files", nullptr);
        return "received_files";
    }

    std::string GetRemoteRoot() {
        const std::string root = "C:\\RemoteControllerShare";
        CreateDirectoryA(root.c_str(), nullptr);
        return root;
    }

    bool ResolveRemotePath(const char* requested, std::string& resolved) {
        if (!requested || !*requested) return false;

        char rootBuffer[MAX_PATH] = {};
        char pathBuffer[MAX_PATH] = {};
        std::string root = GetRemoteRoot();
        const DWORD rootLen=GetFullPathNameA(root.c_str(),MAX_PATH,rootBuffer,nullptr);
        const DWORD pathLen=GetFullPathNameA(requested,MAX_PATH,pathBuffer,nullptr);
        if (!rootLen || rootLen>=MAX_PATH || !pathLen || pathLen>=MAX_PATH) return false;

        std::string canonicalRoot = rootBuffer;
        std::string canonicalPath = pathBuffer;
        while (canonicalRoot.size() > 3 && canonicalRoot.back() == '\\') canonicalRoot.pop_back();
        if (canonicalPath.size() < canonicalRoot.size()) return false;
        for (size_t i = 0; i < canonicalRoot.size(); ++i) {
            if (std::tolower((unsigned char)canonicalPath[i]) !=
                std::tolower((unsigned char)canonicalRoot[i])) return false;
        }
        if (canonicalPath.size() > canonicalRoot.size() && canonicalPath[canonicalRoot.size()] != '\\') return false;

        // Reject reparse points beneath the shared root rather than traversing junctions.
        if (canonicalPath.find(':',2)!=std::string::npos) return false;
        const DWORD rootAttr=GetFileAttributesA(canonicalRoot.c_str());
        if(rootAttr==INVALID_FILE_ATTRIBUTES || !(rootAttr&FILE_ATTRIBUTE_DIRECTORY) || (rootAttr&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        for(size_t index=canonicalRoot.size()+1;index<=canonicalPath.size();) {
            size_t next=canonicalPath.find('\\',index);
            if(next==std::string::npos) next=canonicalPath.size();
            DWORD attr=GetFileAttributesA(canonicalPath.substr(0,next).c_str());
            if(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
            if(next==canonicalPath.size()) break;
            index=next+1;
        }
        resolved = canonicalPath;
        return true;
    }

    std::string BuildUniqueFilePath(const std::string& baseName, uint32_t transferId) {
        std::string folder = GetReceiveFolder();
        std::string safeName = SanitizeFileName(baseName);
        if (safeName.empty()) safeName = "file.bin";

        std::string path = folder + "\\" + safeName;
        if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            size_t dot = safeName.find_last_of('.');
            std::string stem = (dot == std::string::npos) ? safeName : safeName.substr(0, dot);
            std::string ext = (dot == std::string::npos) ? "" : safeName.substr(dot);
            path = folder + "\\" + stem + "_" + std::to_string(transferId) + ext;
        }
        return path;
    }

    void CleanupFileTransfers() {
        for (std::map<uint32_t, ActiveFileTransfer>::iterator it = fileTransfers.begin(); it != fileTransfers.end(); ++it) {
            if (it->second.stream.is_open()) it->second.stream.close();
            if (!it->second.temporaryPath.empty()) DeleteFileA(it->second.temporaryPath.c_str());
        }
        fileTransfers.clear();
    }

    bool HandleFileTransferBegin(const FileTransferBegin& begin) {
        if (begin.transferId == 0 || fileTransfers.size() >= 4 || fileTransfers.count(begin.transferId) ||
            !rc::transfer::validOffer(begin.fileSize, begin.chunkSize, rc::transfer::chunkCount(begin.fileSize, begin.chunkSize)) ||
            memchr(begin.fileName, '\0', sizeof(begin.fileName)) == nullptr) {
            return false;
        }

        ActiveFileTransfer& transfer = fileTransfers[begin.transferId];

        if (transfer.stream.is_open()) {
            transfer.stream.close();
        }

        transfer.fileName = begin.fileName;
        transfer.expectedSize = begin.fileSize;
        transfer.receivedSize = 0;
        transfer.expectedChunkIndex = 0;
        transfer.chunkSize = begin.chunkSize;
        memcpy(transfer.expectedSHA256, begin.sha256, sizeof(transfer.expectedSHA256));
        transfer.filePath = BuildUniqueFilePath(transfer.fileName, begin.transferId);
        char stage[MAX_PATH]{};
        if (!GetTempFileNameA(GetReceiveFolder().c_str(), "rex", 0, stage)) {
            fileTransfers.erase(begin.transferId);
            return false;
        }
        transfer.temporaryPath = stage;
        transfer.stream.open(transfer.temporaryPath.c_str(), std::ios::binary | std::ios::out | std::ios::trunc);

        if (!transfer.stream.is_open()) {
            Console::PrintError("Failed to open file for writing: " + transfer.filePath);
            DeleteFileA(transfer.temporaryPath.c_str());
            fileTransfers.erase(begin.transferId);
            return false;
        }

        Console::PrintInfo("Receiving file: " + transfer.fileName + " -> " + transfer.filePath);
        return true;
    }

    bool HandleFileTransferChunk(const FileTransferChunkHeader& chunkHeader, const uint8_t* chunkData, size_t chunkSize) {
        std::map<uint32_t, ActiveFileTransfer>::iterator it = fileTransfers.find(chunkHeader.transferId);
        if (it == fileTransfers.end()) {
            return false;
        }

        ActiveFileTransfer& transfer = it->second;
        if (!transfer.stream.is_open()) {
            return false;
        }

        if (!chunkData || chunkSize > RC_MAX_FILE_CHUNK_SIZE ||
            !rc::transfer::validChunk(transfer.expectedSize, transfer.receivedSize, transfer.chunkSize,
                transfer.expectedChunkIndex, chunkHeader.chunkIndex, static_cast<uint32_t>(chunkSize))) {
            transfer.stream.close();
            DeleteFileA(transfer.temporaryPath.c_str());
            fileTransfers.erase(it);
            return false;
        }

        transfer.stream.write((const char*)chunkData, (std::streamsize)chunkSize);
        if (!transfer.stream.good()) {
            Console::PrintError("Failed while writing file chunk: " + transfer.fileName);
            transfer.stream.close();
            DeleteFileA(transfer.temporaryPath.c_str());
            fileTransfers.erase(it);
            return false;
        }

        transfer.receivedSize += (uint64_t)chunkSize;
        transfer.expectedChunkIndex++;
        return true;
    }

    void SendFileOperationResult(uint8_t operation, bool success, DWORD error, const std::string& name) {
        FileOperationResult result{};
        result.operation = operation;
        result.success = success ? 1 : 0;
        result.errorCode = success ? ERROR_SUCCESS : error;
        snprintf(result.path, sizeof(result.path), "%s", name.c_str());
        EnterCriticalSection(&cs);
        NetworkHelper::SendPacket(clientSocket, MSG_FILE_OPERATION_RESULT, &result,
                                  sizeof(result), &crypto, sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
    }

    void SendCommitAck(uint32_t id, bool success, DWORD error, const std::string& name) {
        FileTransferCommitAck result{};
        result.transferId=id;
        result.success=success?1:0;
        result.errorCode=success?ERROR_SUCCESS:error;
        snprintf(result.fileName,sizeof(result.fileName),"%s",name.c_str());
        EnterCriticalSection(&cs);
        NetworkHelper::SendPacket(clientSocket,MSG_FILE_TRANSFER_COMMIT_ACK,&result,sizeof(result),&crypto,sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
    }

    void HandleFileTransferEnd(const FileTransferEnd& end) {
        auto it = fileTransfers.find(end.transferId);
        if (it == fileTransfers.end()) {
            SendCommitAck(end.transferId,false,ERROR_NOT_FOUND,"");
            return;
        }
        auto& transfer = it->second;
        if (transfer.stream.is_open()) transfer.stream.close();
        uint8_t actualSHA256[32] = {};
        const bool valid = !transfer.stream.fail() && end.status == 0 &&
            transfer.receivedSize == transfer.expectedSize &&
            ComputeFileSHA256(transfer.temporaryPath, actualSHA256) &&
            memcmp(actualSHA256, transfer.expectedSHA256, sizeof(actualSHA256)) == 0;
        const std::string name = SanitizeFileName(GetBaseFileName(transfer.filePath));
        const bool committed=valid && MoveFileA(transfer.temporaryPath.c_str(),transfer.filePath.c_str());
        DWORD failure=valid?GetLastError():ERROR_INVALID_DATA;
        if (!committed) {
            const bool deleted=DeleteFileA(transfer.temporaryPath.c_str()) == TRUE;
            if (end.status==1) failure=deleted ? ERROR_CANCELLED : GetLastError();
            Console::PrintError("File transfer rejected: incomplete, invalid or destination exists");
        } else {
            Console::PrintSuccess("File received: " + name + " (" + std::to_string((unsigned long long)transfer.receivedSize) + " bytes)");
        }
        fileTransfers.erase(it);
        SendCommitAck(end.transferId,committed,failure,name);
    }

public:
    bool IdleForHostSettings() const {return !connected.load()&&clientSocket.load()==INVALID_SOCKET;}
    void NotifySessionLocked(const char* reason = "Windows session locked or ended. Local unlock is required before reconnecting.") {
        if (connected.load()) EndForProtectedDesktop(reason);
    }
    AgentServer() {
        InitializeCriticalSection(&cs);
    }

    ~AgentServer() {
        Stop();
        DeleteCriticalSection(&cs);
    }

    bool Start(const AgentConfig& config) {
        // Keep the elevated IP restriction independent from normal sharing.
        if (g_isElevated) {
            if (!config.allowedAdminViewerIPs.empty()) {
                if (!rc::validViewerAddresses(config.allowedAdminViewerIPs) || config.sessionPassword.size()<12) return false;
            } else if (!rc::isPrivateViewerAddress(config.allowedAdminViewerIP)) return false;
        }
        g_config = config;

        if (!NetworkHelper::InitWinsock()) {
            Console::PrintError("Failed to initialize Winsock");
            return false;
        }

        listenSocket = NetworkHelper::CreateTCPSocket();
        if (listenSocket == INVALID_SOCKET) {
            Console::PrintError("Failed to create socket");
            return false;
        }

        // Do not share the listener with another process.
        int opt = 1;
        if (setsockopt(listenSocket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&opt), sizeof(opt)) == SOCKET_ERROR) {
            return false;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(config.port);

        if (bind(listenSocket, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
            Console::PrintError("Failed to bind to port " + std::to_string(config.port));
            return false;
        }

        if (listen(listenSocket, 1) == SOCKET_ERROR) {
            Console::PrintError("Failed to listen");
            return false;
        }

        if (!capture.Initialize(config.captureScale,config.monitorDevice)) {
            Console::PrintError("Failed to initialize screen capture");
            return false;
        }

        input.Initialize(capture);

        running = true;
        sequence.store(0);

        Console::PrintSuccess("Agent server started on port " + std::to_string(config.port));
        Console::PrintInfo("Device ID: " + config.deviceId);
        Console::PrintInfo("Local IP: " + NetworkHelper::GetLocalIP());
        Console::PrintInfo(config.sessionPassword.empty() ? "Local approval required." : "Password and local approval required.");

        return true;
    }

    void RequestStop(const char* reason = "Host shutdown requested.") {
        running = false;
        DisconnectClient(reason);
    }

    void Stop() {
        RequestStop();

        if (captureThread) {
            WaitForSingleObject(captureThread, INFINITE);
            CloseHandle(captureThread);
            captureThread = nullptr;
        }

        if (controlThread) {
            WaitForSingleObject(controlThread, INFINITE);
            CloseHandle(controlThread);
            controlThread = nullptr;
        }

        if (clientSocket != INVALID_SOCKET) {
            closesocket(clientSocket);
            clientSocket = INVALID_SOCKET;
        }

        if (listenSocket != INVALID_SOCKET) {
            closesocket(listenSocket);
            listenSocket = INVALID_SOCKET;
        }

        input.ReleaseAllInputs();
        CleanupFileTransfers();
        capture.Cleanup();
        crypto.Cleanup();

        NetworkHelper::CleanupWinsock();
    }

    void DisconnectClient(const std::string& reason) {
        if (connected) RecordEndReason(reason);
        connected = false;
        EnterCriticalSection(&cs);
        const SOCKET socket = clientSocket;
        if (socket != INVALID_SOCKET) shutdown(socket, SD_BOTH);
        LeaveCriticalSection(&cs);
    }

    void CloseClientAfterWorkers() {
        sessionAccess.reset();
        pairedControlApproved=pairedFilesApproved=false;trustedSession=enrollTrusted=false;
        EnterCriticalSection(&cs);
        const SOCKET socket = clientSocket.exchange(INVALID_SOCKET);
        if (socket != INVALID_SOCKET) closesocket(socket);
        LeaveCriticalSection(&cs);
    }

    void SendChatMessage(const std::string& text) {
        if (clientSocket != INVALID_SOCKET && connected && !trustedSession && !enrollTrusted) {
            EnterCriticalSection(&cs);
            NetworkHelper::SendPacket(clientSocket, MSG_CHAT_TEXT, (const void*)text.data(), text.size(), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
        }
    }

    void HandleSpecialKey(uint8_t keyCmd) {
        if (keyCmd == 2) LockWorkStation();
        else if (keyCmd == 3) ShellExecuteA(nullptr, "open", "taskmgr.exe", nullptr, nullptr, SW_SHOW);
    }

    void HandleFileListRequest(const FileListRequest& req) {
        if(!memchr(req.path,0,sizeof(req.path))) {SendFileOperationResult(MSG_FILE_LIST_REQ,false,ERROR_INVALID_NAME,"");return;}
        FileListResponseHeader resp{};
        std::string reqPath;
        if (!ResolveRemotePath(req.path, reqPath)) {
            FileOperationResult result{};
            result.operation = MSG_FILE_LIST_REQ;
            result.success = 0;
            result.errorCode = ERROR_ACCESS_DENIED;
            snprintf(result.path, sizeof(result.path), "%s", req.path);
            EnterCriticalSection(&cs);
            NetworkHelper::SendPacket(clientSocket, MSG_FILE_OPERATION_RESULT, &result, sizeof(result), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
            return;
        }
        snprintf(resp.path, sizeof(resp.path), "%s", reqPath.c_str());

        std::vector<FileItem> items;
        std::string searchPath = reqPath;
        if (searchPath.back() != '\\' && searchPath.back() != '/') searchPath += "\\";
        searchPath += "*";

        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA(searchPath.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
                FileItem item{};
                snprintf(item.name, sizeof(item.name), "%s", fd.cFileName);
                item.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
                item.size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                item.lastModified = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
                if (items.size() >= 4096 || sizeof(FileListResponseHeader) +
                    (items.size() + 1) * sizeof(FileItem) > RC_MAX_FILE_LIST_SIZE) break;
                items.push_back(item);
            } while (FindNextFileA(hFind, &fd));
            FindClose(hFind);
        }

        resp.itemCount = (uint32_t)items.size();

        std::vector<uint8_t> payload(sizeof(FileListResponseHeader) + items.size() * sizeof(FileItem));
        memcpy(payload.data(), &resp, sizeof(resp));
        if (!items.empty()) {
            memcpy(payload.data() + sizeof(resp), items.data(), items.size() * sizeof(FileItem));
        }

        EnterCriticalSection(&cs);
        NetworkHelper::SendPacket(clientSocket, MSG_FILE_LIST_RESP, payload.data(), payload.size(), &crypto, sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
    }

    void HandleFileDeleteRequest(const FileDeleteRequest& req) {
        if(!memchr(req.path,0,sizeof(req.path))) {SendFileOperationResult(MSG_FILE_DELETE_REQ,false,ERROR_INVALID_NAME,"");return;}
        FileOperationResult result{};
        result.operation = MSG_FILE_DELETE_REQ;
        snprintf(result.path, sizeof(result.path), "%s", req.path);
        std::string resolvedPath;
        DWORD attr = ResolveRemotePath(req.path, resolvedPath) ? GetFileAttributesA(resolvedPath.c_str()) : INVALID_FILE_ATTRIBUTES;
        bool success = false;
        if (attr != INVALID_FILE_ATTRIBUTES) {
            if (attr & FILE_ATTRIBUTE_DIRECTORY) {
                success = RemoveDirectoryA(resolvedPath.c_str()) == TRUE;
            } else {
                success = DeleteFileA(resolvedPath.c_str()) == TRUE;
            }
        }
        result.success = success ? 1 : 0;
        result.errorCode = success ? ERROR_SUCCESS : (resolvedPath.empty() ? ERROR_ACCESS_DENIED : GetLastError());
        EnterCriticalSection(&cs);
        NetworkHelper::SendPacket(clientSocket, MSG_FILE_OPERATION_RESULT, &result, sizeof(result), &crypto, sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
    }

    void HandleFileMkdirRequest(const FileMkdirRequest& req) {
        if(!memchr(req.path,0,sizeof(req.path))) {SendFileOperationResult(MSG_FILE_MKDIR_REQ,false,ERROR_INVALID_NAME,"");return;}
        FileOperationResult result{};
        result.operation = MSG_FILE_MKDIR_REQ;
        snprintf(result.path, sizeof(result.path), "%s", req.path);
        std::string resolvedPath;
        bool success = ResolveRemotePath(req.path, resolvedPath) && CreateDirectoryA(resolvedPath.c_str(), nullptr) == TRUE;
        result.success = success ? 1 : 0;
        result.errorCode = success ? ERROR_SUCCESS : (resolvedPath.empty() ? ERROR_ACCESS_DENIED : GetLastError());
        EnterCriticalSection(&cs);
        NetworkHelper::SendPacket(clientSocket, MSG_FILE_OPERATION_RESULT, &result, sizeof(result), &crypto, sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
    }

    void HandleFileDownloadRequest(const FileDownloadResumeRequest& request, bool resume) {
        const auto& req = request.file;
        const uint8_t operation = resume ? MSG_FILE_DOWNLOAD_RESUME : MSG_FILE_DOWNLOAD_REQ;
        const auto* terminator = static_cast<const char*>(memchr(req.path, '\0', sizeof(req.path)));
        if (!terminator) {
            downloadActive = false;
            SendFileOperationResult(operation, false, ERROR_INVALID_NAME, "");
            return;
        }
        const std::string requested(req.path, static_cast<size_t>(terminator - req.path));
        const auto previous = std::exchange(stoppedDownload, rc::transfer::DownloadResumeTicket{});
        const auto fail = [&](DWORD code) {
            downloadActive = false;
            SendFileOperationResult(operation, false, code, GetBaseFileName(requested));
        };
        std::string path;
        if (downloadCancelled) { fail(ERROR_CANCELLED); return; }
        if (!ResolveRemotePath(requested.c_str(), path)) { fail(ERROR_ACCESS_DENIED); return; }

        DWORD attributes = GetFileAttributesA(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) { fail(GetLastError()); return; }
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) { fail(ERROR_DIRECTORY); return; }

        std::ifstream file(path.c_str(), std::ios::binary | std::ios::ate);
        if (!file.is_open()) { fail(ERROR_OPEN_FAILED); return; }
        const std::streamoff size = file.tellg();
        if (size < 0) { fail(ERROR_READ_FAULT); return; }
        if (static_cast<uint64_t>(size) > RC_MAX_PACKET_SIZE * 1024ULL) {
            fail(ERROR_FILE_TOO_LARGE);
            return;
        }
        const uint64_t offset = resume ? request.offset : 0;
        if (resume && (!previous.matches(path, request.fileSize, offset, request.sha256, GetTickCount64()) ||
            request.fileSize != static_cast<uint64_t>(size))) {
            fail(ERROR_INVALID_DATA);
            return;
        }
        file.seekg(0, std::ios::beg);
        if (!file) { fail(ERROR_READ_FAULT); return; }
        uint8_t digest[32] = {};
        // Hash the already-open file, not a second open by path. Poll the
        // cancellation flag while the established hash library consumes bytes.
        if (resume) {
            rc::transfer::CancelAwareBuffer prefixBuffer(file.rdbuf(), downloadCancelled, offset);
            std::istream prefixInput(&prefixBuffer);
            std::array<uint8_t, 32> prefixDigest{};
            if (!SecureChannel::Sha256Stream(prefixInput, prefixDigest) || downloadCancelled ||
                prefixBuffer.bytesRead() != offset || memcmp(prefixDigest.data(), request.prefixSha256, prefixDigest.size()) != 0) {
                fail(downloadCancelled ? ERROR_CANCELLED : ERROR_INVALID_DATA);
                return;
            }
            file.seekg(0, std::ios::beg);
            if (!file) { fail(ERROR_READ_FAULT); return; }
        }
        rc::transfer::CancelAwareBuffer bufferForHash(file.rdbuf(), downloadCancelled);
        std::istream digestInput(&bufferForHash);
        std::array<uint8_t, 32> fullDigest{};
        if (!SecureChannel::Sha256Stream(digestInput, fullDigest) || downloadCancelled) {
            fail(downloadCancelled ? ERROR_CANCELLED : ERROR_READ_FAULT);
            return;
        }
        if (bufferForHash.bytesRead() != static_cast<uint64_t>(size) ||
            (resume && memcmp(fullDigest.data(), request.sha256, fullDigest.size()) != 0)) {
            fail(ERROR_INVALID_DATA);
            return;
        }
        memcpy(digest, fullDigest.data(), sizeof(digest));
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!file) { fail(ERROR_READ_FAULT); return; }

        std::string fileName = SanitizeFileName(GetBaseFileName(path));
        const uint32_t chunkSize = rc::transfer::downloadChunkBytes;
        const uint32_t transferId = (uint32_t)GetTickCount();
        FileTransferBegin begin{};
        begin.transferId = transferId ? transferId : 1;
        begin.fileSize = (uint64_t)size;
        begin.chunkSize = chunkSize;
        memcpy(begin.sha256, digest, sizeof(begin.sha256));
        snprintf(begin.fileName, sizeof(begin.fileName), "%s", fileName.c_str());

        EnterCriticalSection(&cs);
        bool ok = NetworkHelper::SendPacket(clientSocket, MSG_FILE_TRANSFER_BEGIN, &begin, sizeof(begin), &crypto, sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
        if (!ok) { DisconnectClient("File download BEGIN failed: "+NetworkHelper::LastFailure()); return; }

        std::vector<uint8_t> buffer(chunkSize);
        uint32_t chunkIndex = static_cast<uint32_t>(offset / chunkSize);
        uint64_t sent = offset;
        while (sent < static_cast<uint64_t>(size) && connected && !downloadCancelled) {
            file.read((char*)buffer.data(), static_cast<std::streamsize>(
                std::min<uint64_t>(buffer.size(), static_cast<uint64_t>(size) - sent)));
            std::streamsize count = file.gcount();
            if (count <= 0) break;

            std::vector<uint8_t> payload(sizeof(FileTransferChunkHeader) + (size_t)count);
            FileTransferChunkHeader header{};
            header.transferId = begin.transferId;
            header.chunkIndex = chunkIndex++;
            header.chunkSize = (uint32_t)count;
            memcpy(payload.data(), &header, sizeof(header));
            memcpy(payload.data() + sizeof(header), buffer.data(), (size_t)count);

            EnterCriticalSection(&cs);
            if (downloadCancelled || !connected) { LeaveCriticalSection(&cs); break; }
            ok = NetworkHelper::SendPacket(clientSocket, MSG_FILE_TRANSFER_CHUNK, payload.data(), payload.size(), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
            if (!ok) { DisconnectClient("File download CHUNK failed: "+NetworkHelper::LastFailure()); return; }
            sent += static_cast<uint64_t>(count);
        }

        if (!connected) return;
        FileTransferEnd end{};
        end.transferId = begin.transferId;
        end.status = downloadCancelled ? rc::transfer::downloadStoppedStatus
            : sent == static_cast<uint64_t>(size) ? 0 : 1;
        if (end.status == rc::transfer::downloadStoppedStatus) {
            stoppedDownload = {path, static_cast<uint64_t>(size), sent, GetTickCount64(), fullDigest};
        }
        downloadActive = false;
        EnterCriticalSection(&cs);
        ok = NetworkHelper::SendPacket(clientSocket, MSG_FILE_TRANSFER_END, &end, sizeof(end), &crypto, sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
        if (!ok) DisconnectClient("File download END failed: "+NetworkHelper::LastFailure());
    }

    void StartFileDownload(FileDownloadResumeRequest request, bool resume) {
        const uint8_t operation = resume ? MSG_FILE_DOWNLOAD_RESUME : MSG_FILE_DOWNLOAD_REQ;
        if (downloadActive) {
            SendFileOperationResult(operation, false, ERROR_BUSY, "");
            return;
        }
        if (downloadThread.joinable()) downloadThread.join();
        downloadCancelled = false;
        downloadActive = true;
        try {
            downloadThread = std::thread([this, request, resume] {
                try {
                    HandleFileDownloadRequest(request, resume);
                } catch (...) {
                    // An exception after BEGIN has no trustworthy completion.
                    // Disconnect rather than leave the viewer waiting indefinitely.
                    DisconnectClient("File download worker raised an exception.");
                }
                downloadActive = false;
            });
        } catch (...) {
            downloadActive = false;
            SendFileOperationResult(operation, false, ERROR_NOT_ENOUGH_MEMORY, "");
        }
    }

    bool PerformHandshake() {
        Console::PrintInfo("Starting secure handshake...");

        sequence.store(0);
        receiveSequence = 0;
        // Initialize crypto
        if (!crypto.Initialize()) {
            Console::PrintError("Failed to initialize encryption");
            return false;
        }

        // Wait for handshake init from viewer
        PacketHeader header;
        std::vector<uint8_t> payload;
        
        if (!NetworkHelper::RecvPacket(clientSocket, header, payload, nullptr)) {
            Console::PrintError("Failed to receive handshake init");
            return false;
        }

        HandshakeInit init{};
        if (header.type != MSG_HANDSHAKE_INIT || payload.size() != sizeof(init)) {
            Console::PrintError("Unexpected message type");
            return false;
        }

        memcpy(&init, payload.data(), sizeof(init));
        if (!rc::pairing::supportedVersion(init.version, sizeof(init.version)) || init.unattendedMode!=0 ||
            std::any_of(std::begin(init.deviceId),std::end(init.deviceId),[](char c){return c!=0;}))
            return false; // Older viewers cannot verify the fingerprint. No downgrade.

        // Send our public key
        const auto& pubKey = crypto.GetPublicKey();
        ECDHKeyExchange keyEx;
        memset(&keyEx, 0, sizeof(keyEx));
        if (pubKey.size() != sizeof(keyEx.publicKey)) return false;
        memcpy(keyEx.publicKey, pubKey.data(), sizeof(keyEx.publicKey));

        if (!NetworkHelper::SendPacket(clientSocket, MSG_HANDSHAKE_PUBKEY, &keyEx, sizeof(keyEx))) {
            Console::PrintError("Failed to send public key");
            return false;
        }

        // Receive viewer's public key
        if (!NetworkHelper::RecvPacket(clientSocket, header, payload, nullptr)) {
            Console::PrintError("Failed to receive viewer public key");
            return false;
        }

        if (header.type != MSG_HANDSHAKE_PUBKEY || payload.size() != sizeof(ECDHKeyExchange)) {
            Console::PrintError("Invalid key exchange message");
            return false;
        }

        ECDHKeyExchange* viewerKey = (ECDHKeyExchange*)payload.data();
        // Derive shared secret
        if (!crypto.DeriveSharedSecret(viewerKey->publicKey, sizeof(viewerKey->publicKey))) {
            Console::PrintError("Failed to derive shared secret");
            return false;
        }

        rc::pairing::Digest fingerprint{};
        if (!rc::pairing::fingerprint(reinterpret_cast<const uint8_t*>(&init), sizeof(init),
                                      keyEx.publicKey, sizeof(keyEx.publicKey),
                                      viewerKey->publicKey, sizeof(viewerKey->publicKey), fingerprint)) return false;

        // Send handshake OK
        if (!NetworkHelper::SendPacket(clientSocket, MSG_HANDSHAKE_OK, nullptr, 0)) {
            Console::PrintError("Failed to send handshake OK");
            return false;
        }

        // Both sides must compare the code before the viewer is permitted to send credentials.
        if (!running || (g_isElevated && !InteractiveDesktopActive())) return false;
        if (!rc::pairing::setTimeouts(clientSocket, 10000, 120000)) return false;
        pairedControlApproved=false;
        pairedFilesApproved=false;
        trustedSession=enrollTrusted=false;
        trustedHostId={};
#ifdef RC_QT_UI
        const bool trustEligible=false; // Enrollment management is in the native dashboard only.
#else
        const bool trustEligible=rc::trust::eligible(g_isElevated,TrustedNetwork(connectedViewerIP),InteractiveDesktopActive(),g_config.sessionPassword);
#endif
        if(trustEligible)rc::trust::store::hostIdentity(trustedHostId);
        if(!NetworkHelper::SendPacket(clientSocket,rc::trust::hostIdentityMessage,trustedHostId.data(),trustedHostId.size(),&crypto,sequence.fetch_add(1)))return false;
        if(!NetworkHelper::RecvPacket(clientSocket,header,payload,&crypto,&receiveSequence)||header.type!=rc::trust::requestMessage)return false;
        if(!payload.empty()){
            // Only a previously approved credential, authenticated against this exact fresh ECDH transcript,
            // can be considered for an unattended normal session. Password still verified later.
            rc::trust::Id id{};rc::trust::Credential credential;rc::trust::Key expected{},response{};
            if(payload.size()==rc::trust::recordSize)memcpy(id.data(),payload.data(),id.size());
            const bool allowed=trustEligible && rc::trust::nonzero(trustedHostId)&&rc::trust::nonzero(id)&&
                payload.size()==rc::trust::recordSize&&rc::trust::store::load(rc::trust::store::hostPrefix,id,credential)&&credential.id==id&&
                rc::trust::proof(credential,trustedHostId,fingerprint,true,expected)&&rc::trust::equal(expected.data(),payload.data()+id.size(),expected.size())&&
                rc::trust::proof(credential,trustedHostId,fingerprint,false,response)&&running;
            if(!allowed){NetworkHelper::SendPacket(clientSocket,MSG_CONNECT_REJECT,nullptr,0,&crypto,sequence.fetch_add(1));return false;}
            if(!NetworkHelper::SendPacket(clientSocket,rc::pairing::hostProofMessage,response.data(),response.size(),&crypto,sequence.fetch_add(1)))return false;
            pairedControlApproved=true;trustedSession=true;sessionAccess.markPaired();
            NetworkHelper::LogConnectionEvent("Host: previously enrolled viewer authenticated; password still required.");return true;
        }
        if(g_config.trustedOnly){NetworkHelper::SendPacket(clientSocket,MSG_CONNECT_REJECT,nullptr,0,&crypto,sequence.fetch_add(1));return false;}
        bool localOk=false;
        if (!g_isElevated) {
            // Combine the explicit, fingerprint-bound local permission choice
            // with verification. Password verification still happens later.
            const auto fingerprintText=rc::pairing::display(fingerprint);
            const std::wstring code(fingerprintText.begin(),fingerprintText.end());
            const std::wstring main=L"Verify this session before sharing\n"+code;
            const std::wstring detail=L"Compare every character with the viewer over a trusted separate channel. Only approve a viewer you trust. Any configured password must still match.\n\n"
                L"Screen + files: screen/control, uploads to received_files and file tools including deletion inside C:\\RemoteControllerShare.\n"
                L"Screen only: screen/control; no built-in file tools.\n"
                L"Reject: no access. Ordinary choices last for this session only.";
            const std::wstring enrollmentDetail=detail+L"\n\nTrust viewer: explicitly enroll this verified device for future screen/control sessions using the configured password. No automatic file tools, clipboard or chat. Remove trust from the host title-bar menu. Only enroll a device you own or administer.";
            const TASKDIALOG_BUTTON choices[]={{100,L"Share screen + files"},{101,L"Share screen only"},{102,L"Trust this viewer once"},{IDCANCEL,L"Reject"}};
            const TASKDIALOG_BUTTON ordinaryChoices[]={{100,L"Share screen + files"},{101,L"Share screen only"},{IDCANCEL,L"Reject"}};
            const bool mayEnroll=trustEligible && rc::trust::nonzero(trustedHostId);
            TASKDIALOGCONFIG dialog{};
            dialog.cbSize=sizeof(dialog);
            dialog.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION;
            dialog.pfCallback=[](HWND window,UINT event,WPARAM,LPARAM,LONG_PTR)->HRESULT {
                if(event==TDN_CREATED) {
                    SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
                    SetForegroundWindow(window);
                }
                return S_OK;
            };
            dialog.pszWindowTitle=L"Remote Expert | Verify & allow";
            dialog.pszMainInstruction=main.c_str();
            dialog.pszContent=mayEnroll?enrollmentDetail.c_str():detail.c_str();
            dialog.cButtons=mayEnroll?4:3;dialog.pButtons=mayEnroll?choices:ordinaryChoices;dialog.nDefaultButton=IDCANCEL;
            int answer=IDCANCEL;
            const HRESULT shown=TaskDialogIndirect(&dialog,&answer,nullptr,nullptr);
            const auto choice=rc::consent::localSessionChoice(SUCCEEDED(shown),answer);
            enrollTrusted=SUCCEEDED(shown)&&answer==102&&mayEnroll&&running&&InteractiveDesktopActive();
            localOk=(choice!=rc::consent::LocalSessionChoice::reject || enrollTrusted) && running;
            pairedControlApproved=localOk;
            pairedFilesApproved=localOk && !enrollTrusted && choice==rc::consent::LocalSessionChoice::screenAndFiles;
            if(FAILED(shown)) NetworkHelper::LogConnectionEvent("Host: could not display permission dialog; access rejected.");
        } else {
            const std::string pairingText = "Compare this fingerprint with the viewer, in person or over a trusted separate channel.\n\n" +
                rc::pairing::display(fingerprint) +
                "\n\nOnly click Yes when every character matches and you intend to share this PC. Administrator approval is still required.";
            const int confirmed = MessageBoxA(nullptr, pairingText.c_str(), "Verify this session",
                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND | MB_TOPMOST);
            localOk=confirmed==IDYES && running && InteractiveDesktopActive();
        }
        if (!localOk) {
            NetworkHelper::SendPacket(clientSocket, MSG_CONNECT_REJECT, nullptr, 0, &crypto, sequence.fetch_add(1));
            return false;
        }
        if (!NetworkHelper::RecvPacket(clientSocket, header, payload, &crypto, &receiveSequence) ||
            header.type != rc::pairing::viewerProofMessage || !rc::pairing::matches(fingerprint, payload)) return false;
        if (!NetworkHelper::SendPacket(clientSocket, rc::pairing::hostProofMessage, fingerprint.data(),
                                       fingerprint.size(), &crypto, sequence.fetch_add(1))) return false;
        if (!rc::pairing::setTimeouts(clientSocket, 10000, 120000)) return false;
        sessionAccess.markPaired();
        Console::PrintSuccess("Secure handshake completed!");
        return true;
    }

    bool HandleConnectionRequest() {
        if(!capture.StillSelected())return false;
        PacketHeader header;
        std::vector<uint8_t> payload;

        if (!NetworkHelper::RecvPacket(clientSocket, header, payload, &crypto, &receiveSequence)) {
            return false;
        }

        if (header.type != MSG_CONNECT_REQUEST || payload.size() != sizeof(ConnectRequest)) {
            return false;
        }

        ConnectRequest* req = (ConnectRequest*)payload.data();
        const auto* nameEnd = static_cast<const char*>(memchr(req->viewerName, '\0', sizeof(req->viewerName)));
        const auto* passEnd = static_cast<const char*>(memchr(req->password, '\0', sizeof(req->password)));
        if (!nameEnd || !passEnd) {SecureZeroMemory(req->password,sizeof(req->password));return false;}
        connectedViewerName.assign(req->viewerName, static_cast<std::size_t>(nameEnd - req->viewerName));
        sessionH264 = rc::video::useH264(rc::video::available, rc::video::validSize(capture.GetWidth(), capture.GetHeight()),
                                        rc::video::offeredH264(req->viewerName));

        sessionFPS=std::min(std::clamp(g_config.targetFPS,1,60),int(std::clamp<uint32_t>(req->requestedFPS,1,60)));
        sessionQuality=std::min(std::clamp(g_config.jpegQuality,10,100),int(std::clamp<uint8_t>(req->quality,10,100)));
        Console::SetColor(Console::BRIGHT_YELLOW);
        std::cout << "\n   +===================================================+\n";
        std::cout << "   |           INCOMING CONNECTION REQUEST             |\n";
        std::cout << "   +===================================================+\n";
        std::cout << "   |  From: " << std::setw(42) << std::left << connectedViewerName << " |\n";
        std::cout << "   |  IP:   " << std::setw(42) << std::left << connectedViewerIP << " |\n";
        std::cout << "   +===================================================+\n";
        Console::ResetColor();

        const bool passwordAccepted = rc::consent::matchesConfiguredPassword(
            g_config.sessionPassword, std::string_view(req->password, static_cast<size_t>(passEnd-req->password)));
        SecureZeroMemory(req->password,sizeof(req->password));

        bool localApproval = false;
        bool filesApproved = false;
        if (passwordAccepted && running && (!(g_isElevated||trustedSession||enrollTrusted) || InteractiveDesktopActive())) {
            if (!g_isElevated) {
                localApproval=pairedControlApproved;
                filesApproved=pairedFilesApproved;
            } else {
                // Elevated access always requires separate explicit local approval.
                std::string displayName=connectedViewerName;
                for(char& c:displayName) {
                    const unsigned byte=static_cast<unsigned char>(c);
                    if(byte<32 || byte>126)c='?';
                }
                const std::string msgText="ADMINISTRATOR ACCESS: The viewer can control elevated windows on this PC. "
                    "Only approve if you verified the viewer IP and trust the person connecting.\n\nViewer: "+
                    displayName+"\nIP: "+connectedViewerIP+"\n\nDo you want to allow remote control?";
                const int result=MessageBoxA(nullptr,msgText.c_str(),"Administrator Connection Approval",
                    MB_YESNO|MB_ICONQUESTION|MB_TOPMOST|MB_SETFOREGROUND|MB_DEFBUTTON2);
                localApproval=result==IDYES && running && InteractiveDesktopActive();
            }
        } else if (!passwordAccepted) {
            Console::PrintWarning("Connection rejected: Password mismatch.");
        }

        if (sessionAccess.authorizeControl(passwordAccepted, localApproval) && running && capture.StillSelected() &&
            g_sessionEndEpoch.load() == sessionStartEpoch.load()) {
            sessionAccess.authorizeFiles(g_isElevated, filesApproved);
            rc::trust::Credential grant;
            const bool didEnroll=enrollTrusted && rc::trust::eligible(g_isElevated,TrustedNetwork(connectedViewerIP),InteractiveDesktopActive(),g_config.sessionPassword)&&rc::trust::store::enroll(grant);
            const auto revokeGrant=[&]{if(didEnroll)rc::trust::store::remove(std::wstring(rc::trust::store::hostPrefix)+rc::trust::hex(grant.id));};
            if(enrollTrusted&&!didEnroll){
                NetworkHelper::LogConnectionEvent("Host: enrollment not saved; check Credential Manager or revoke unused viewers.");
                NetworkHelper::SendPacket(clientSocket,MSG_CONNECT_REJECT,nullptr,0,&crypto,sequence.fetch_add(1));return false;
            }
            const auto acceptPayload = rc::consent::encodeAccept(sessionH264, sessionAccess.filesAllowed());
            if (!running||!NetworkHelper::SendPacket(clientSocket, MSG_CONNECT_ACCEPT, acceptPayload.data(),
                                           acceptPayload.size(), &crypto, sequence.fetch_add(1))) {
                revokeGrant();return false;
            }
            auto grantBytes=rc::trust::encodeRecord(grant.id,grant.key);
            const bool grantSent=NetworkHelper::SendPacket(clientSocket,rc::trust::grantMessage,didEnroll?grantBytes.data():nullptr,didEnroll?grantBytes.size():0,&crypto,sequence.fetch_add(1));
            rc::trust::wipe(grantBytes.data(),grantBytes.size());
            if(!grantSent){revokeGrant();return false;}
            if(didEnroll)NetworkHelper::LogConnectionEvent("Host: user-approved device enrolled.");
            {
                std::string statusStr = "Connected: " + connectedViewerIP + ((trustedSession||enrollTrusted)?" | Trusted screen/control":sessionAccess.filesAllowed()?" | Files allowed":" | Files off");
                SetActiveStatusText(statusStr);
                PostHostStatus(statusStr);
            }
            return true;
        } else {
            NetworkHelper::SendPacket(clientSocket, MSG_CONNECT_REJECT, nullptr, 0, &crypto, sequence.fetch_add(1));
            return false;
        }
    }

    static DWORD WINAPI CaptureThreadProc(LPVOID param) {
        AgentServer* self = (AgentServer*)param;
        self->CaptureLoop();
        return 0;
    }

    void CaptureLoop() {
        // Request millisecond timer resolution for stable deadline-based pacing.
        HMODULE hWinmm = LoadLibraryA("winmm.dll");
        typedef UINT(WINAPI* PFN_tBP)(UINT);
        typedef UINT(WINAPI* PFN_tEP)(UINT);
        PFN_tBP fnTBP = hWinmm ? (PFN_tBP)GetProcAddress(hWinmm, "timeBeginPeriod") : nullptr;
        PFN_tEP fnTEP = hWinmm ? (PFN_tEP)GetProcAddress(hWinmm, "timeEndPeriod") : nullptr;
        if (fnTBP) fnTBP(1);

        capture.BeginSession();
        NetworkHelper::LogConnectionEvent("Host: frame capture worker started.");
        bool firstFrame=true;
        rc::video::FramePacer pacer;
        rc::video::AdaptiveStream adaptive(sessionFPS,sessionQuality);
        std::vector<uint8_t> jpegBuffer, packet;
        rc::video::HostH264Encoder encoder(g_config.preferHardwareVideo);
        std::string lastEncoderNotice;
        bool useH264 = sessionH264;
        int consecutiveErrors = 0;
        const int MAX_ERRORS = 40; // Retry transient GDI failures for up to approximately four seconds.
        DWORD lastClipCheck = 0;
        std::string lastAgentClip = "";
        auto statsStart=rc::video::FramePacer::Clock::now();
        uint64_t attempts=0, unchanged=0, skipped=0, sentFrames=0, payloadBytes=0, captureTotal=0, encodeTotal=0, sendTotal=0;
        auto reportStats=[&] {
            const auto now=rc::video::FramePacer::Clock::now();
            const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-statsStart).count();
            if(elapsed<5000)return;
            NetworkHelper::LogConnectionEvent(std::string("Host stream: backend=")+capture.CaptureBackend()+" codec="+(useH264?"H264":"JPEG")+
                " encoder="+(useH264?encoder.engine():std::string("JPEG"))+" targetFPS="+std::to_string(std::min(adaptive.fps(),encoder.maxFps()))+" sentFPS="+std::to_string(sentFrames*1000.0/elapsed)+
                " payloadMbps="+std::to_string(payloadBytes*0.008/elapsed)+" captureMs="+
                std::to_string(attempts?captureTotal/(1000.0*attempts):0.0)+" captureEncodeMs="+
                std::to_string(attempts?encodeTotal/(1000.0*attempts):0.0)+" sendMs="+
                std::to_string(sentFrames?sendTotal/(1000.0*sentFrames):0.0)+" unchanged="+
                std::to_string(unchanged)+" rateSkipped="+std::to_string(skipped)+" attempts="+std::to_string(attempts)+" bitratePercent="+
                std::to_string(adaptive.bitratePercent())+rc::diagnostics::memoryStats());
            statsStart=now; attempts=unchanged=skipped=sentFrames=payloadBytes=captureTotal=encodeTotal=sendTotal=0;
        };

        Console::PrintInfo("Starting adaptive frame capture; target " + std::to_string(sessionFPS) + " FPS");

        bool localCapturePaused = false;
        auto lastPausePing = rc::video::FramePacer::Clock::now();

        while (running && connected) {
            const auto startTime=rc::video::FramePacer::Clock::now();
            const int currentFPS=std::min(adaptive.fps(),encoder.maxFps());
            const auto pace=[&]{std::this_thread::sleep_until(pacer.next(startTime,rc::video::FramePacer::Clock::now(),currentFPS));};

            // Pause safely on UAC/system secure desktop transitions (without touching
            // that desktop), and terminate immediately on lock/logoff/disconnect.
            const auto policy = CheckDesktopPolicy();
            if (policy == rc::session::ProtectedDesktopAction::terminate) {
                EndForProtectedDesktop(DesktopTerminateReason());
                break;
            }
            if (policy == rc::session::ProtectedDesktopAction::pause) {
                if (!localCapturePaused) {
                    localCapturePaused = true;
                    capture.OnDesktopPaused();
                    EnterProtectedPause();
                    lastPausePing = startTime;
                } else if (startTime - lastPausePing >= std::chrono::seconds(5)) {
                    lastPausePing = startTime;
                    EnterCriticalSection(&cs);
                    if (protectedDesktopEnded || !connected) { LeaveCriticalSection(&cs); break; }
                    const bool pingSent = NetworkHelper::SendPacket(clientSocket, MSG_PING, nullptr, 0, &crypto, sequence.fetch_add(1));
                    LeaveCriticalSection(&cs);
                    if (!pingSent) {
                        RecordEndReason("Keepalive send failed during pause: " + NetworkHelper::LastFailure());
                        break;
                    }
                }
                pacer.reset();
                Sleep(100);
                continue;
            }
            if (localCapturePaused) {
                bool monitorReady = capture.StillSelected();
                bool returnedToNonActive = false;
                for (int retry = 0; !monitorReady && retry < 30 && running && connected && !protectedDesktopEnded; ++retry) {
                    Sleep(100);
                    const auto settlePolicy = CheckDesktopPolicy();
                    if (settlePolicy != rc::session::ProtectedDesktopAction::active) {
                        returnedToNonActive = true;
                        break;
                    }
                    monitorReady = capture.StillSelected();
                }
                if (returnedToNonActive) continue;
                if (!running || !connected || protectedDesktopEnded) break;
                if (!monitorReady) {
                    RecordEndReason("Selected monitor changed; verify and select it again.");
                    break;
                }
                localCapturePaused = false;
                capture.OnDesktopResumed();
                if (useH264) encoder.reset();
                consecutiveErrors = 0;
                pacer.reset();
                NetworkHelper::LogConnectionEvent("Host: interactive desktop restored; session resumed.");
                SendSessionState(rc::session::sessionStateActive);
                desktopPaused = false;
                PostHostStatus(GetActiveStatusText());
            }

            if(!capture.StillSelected()) {
                if (CheckDesktopPolicy() != rc::session::ProtectedDesktopAction::active) { pacer.reset(); Sleep(50); continue; }
                RecordEndReason("Selected monitor changed; verify and select it again.");
                break;
            }

            // Check local clipboard for changes in standard mode only.
            if (!IsRestrictedSession() && GetTickCount() - lastClipCheck > 500) {
                lastClipCheck = GetTickCount();
                std::string currentClip = ClipboardHelper::GetText();
                if (!currentClip.empty() && currentClip != lastAgentClip && currentClip.size() < 1000000) {
                    lastAgentClip = currentClip;
                    EnterCriticalSection(&cs);
                    NetworkHelper::SendPacket(clientSocket, MSG_CLIPBOARD_TEXT, (const void*)currentClip.data(), currentClip.size(), &crypto, sequence.fetch_add(1));
                    LeaveCriticalSection(&cs);
                }
            }

            // Combined capture and encode with screen diff detection
            bool changed = true;
            bool h264 = false, rateSkipped=false, desktopProtected=false;
            uint64_t captureUs=0;
            const auto encodeStart=rc::video::FramePacer::Clock::now();
            if (!capture.CaptureAndEncode(jpegBuffer, adaptive.quality(), &changed,
                                         useH264 ? &encoder : nullptr, sessionFPS, &h264, adaptive.bitratePercent(), &rateSkipped, &captureUs, &desktopProtected)) {
                if (desktopProtected || CheckDesktopPolicy() != rc::session::ProtectedDesktopAction::active) {
                    pacer.reset();
                    Sleep(50);
                    continue;
                }
                consecutiveErrors++;
                if (consecutiveErrors >= MAX_ERRORS) {
                    RecordEndReason("Screen capture repeatedly failed. Try lower scaling or JPEG compatibility.");
                    break;
                }
                pacer.reset();
                Sleep(100);  // Brief pause before retry
                continue;
            }
            consecutiveErrors = 0;  // Reset on success
            if(useH264&&encoder.notice()!=lastEncoderNotice&&!encoder.notice().empty()){
                lastEncoderNotice=encoder.notice();NetworkHelper::LogConnectionEvent("Host: "+lastEncoderNotice);
            }
            const auto encodeUs=std::chrono::duration_cast<std::chrono::microseconds>(
                rc::video::FramePacer::Clock::now()-encodeStart).count();
            ++attempts;captureTotal+=captureUs;encodeTotal+=static_cast<uint64_t>(encodeUs);
            // Recheck monitor bounds after capture, before the frame leaves this host.
            if(!capture.StillSelected()) {
                if (CheckDesktopPolicy() != rc::session::ProtectedDesktopAction::active) { pacer.reset(); Sleep(50); continue; }
                RecordEndReason("Selected monitor changed during capture.");
                break;
            }

            if (!changed) {
                // An unchanged screen or rate-control skip produces no packet.
                if(rateSkipped){++skipped;adaptive.observeUs(GetTickCount64(),static_cast<uint64_t>(encodeUs),0);}
                else{++unchanged;adaptive.observeIdle(GetTickCount64(),captureUs);}
                reportStats();pace();
                continue;
            }

            if (useH264 && !h264) {
                Console::PrintWarning("H.264 encoding unavailable; sending JPEG for this session.");
                useH264 = false;
                encoder.reset();
            }

            // Prepare frame header
            FrameHeader fh{};
            fh.frameId = frameId++;
            fh.dataSize = (uint32_t)jpegBuffer.size();
            fh.width = (uint16_t)capture.GetWidth();
            fh.height = (uint16_t)capture.GetHeight();
            fh.quality = (uint8_t)adaptive.quality();
            fh.scale = capture.GetScale();

            // Combine header and data
            packet.resize(sizeof(FrameHeader)+jpegBuffer.size());
            memcpy(packet.data(), &fh, sizeof(FrameHeader));
            memcpy(packet.data() + sizeof(FrameHeader), jpegBuffer.data(), jpegBuffer.size());

            // Measure wall time including waiting for the encrypted send mutex.
            const auto sendStart=rc::video::FramePacer::Clock::now();
            EnterCriticalSection(&cs);
            if(protectedDesktopEnded){LeaveCriticalSection(&cs);break;}
            bool sent = NetworkHelper::SendPacket(clientSocket, h264 ? MSG_FRAME_H264 : MSG_FRAME_DATA,
                                                  packet.data(), packet.size(), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);

            if (!sent) {
                RecordEndReason("Video send failed: "+NetworkHelper::LastFailure());
                break;
            }
            if(firstFrame){
                firstFrame=false;
                NetworkHelper::LogConnectionEvent(h264?"Host: first H.264 frame sent.":"Host: first JPEG frame sent.");
            }
            consecutiveErrors = 0;
            const auto sendUs=std::chrono::duration_cast<std::chrono::microseconds>(
                rc::video::FramePacer::Clock::now()-sendStart).count();
            ++sentFrames;payloadBytes+=jpegBuffer.size();sendTotal+=static_cast<uint64_t>(sendUs);
            // Timestamp-driven rate control uses the actual capture intervals. Changing
            // the capture cadence does not reinitialize the encoder or force a redundant IDR.
            adaptive.observeUs(GetTickCount64(),static_cast<uint64_t>(encodeUs),static_cast<uint64_t>(sendUs));
            reportStats();

            pace();
        }

        capture.EndSession();
        if (fnTEP) fnTEP(1);
        if (hWinmm) FreeLibrary(hWinmm);
        connected = false;
        shutdown(clientSocket, SD_BOTH);
        Console::PrintInfo("Capture loop ended");
    }

    static DWORD WINAPI ControlThreadProc(LPVOID param) {
        AgentServer* self = (AgentServer*)param;
        self->ControlLoop();
        return 0;
    }

    void ControlLoop() {
        Console::PrintInfo("Control receiver started");
        while (running && connected) {
            PacketHeader header{};
            std::vector<uint8_t> payload;
            bool idle = false;
            if (!NetworkHelper::RecvPacket(clientSocket, header, payload, &crypto, &receiveSequence, &idle)) {
                if (idle) {
                    const auto idlePolicy = CheckDesktopPolicy();
                    if (idlePolicy == rc::session::ProtectedDesktopAction::terminate) {
                        EndForProtectedDesktop(DesktopTerminateReason());
                        break;
                    }
                    if (idlePolicy == rc::session::ProtectedDesktopAction::pause) {
                        EnterProtectedPause();
                    }
                    continue;
                }
                if(connected && running) RecordEndReason("Control receive failed: "+NetworkHelper::LastFailure());
                break;
            }

            if(protectedDesktopEnded)break;
            const auto policy = CheckDesktopPolicy();
            if (policy == rc::session::ProtectedDesktopAction::terminate) {
                EndForProtectedDesktop(DesktopTerminateReason());
                break;
            }
            if (IsRestrictedSession()) {
                // No file/clipboard/chat or system-key protocol actions with an admin or trusted token.
                if (header.type != MSG_CONTROL_MOUSE && header.type != MSG_CONTROL_KEYBOARD &&
                    header.type != MSG_DISCONNECT && header.type != MSG_PING) continue;
            }
            const bool desktopAction =
                header.type == MSG_CONTROL_MOUSE ||
                header.type == MSG_CONTROL_KEYBOARD ||
                header.type == MSG_SPECIAL_KEY ||
                header.type == MSG_CLIPBOARD_TEXT;
            if (desktopAction) {
                if (policy == rc::session::ProtectedDesktopAction::pause) {
                    EnterProtectedPause();
                    continue;
                }
                if (desktopPaused.load()) {
                    continue;
                }
            }
            if (rc::consent::fileMessage(header.type) && !sessionAccess.filesAllowed()) {
                // Never touch either file root when the host did not opt in.
                if (header.type == MSG_FILE_TRANSFER_REQ && payload.size() == sizeof(FileTransferRequest)) {
                    FileTransferRequest request{};
                    memcpy(&request, payload.data(), sizeof(request));
                    FileTransferResponse response{};
                    response.transferId = request.transferId;
                    EnterCriticalSection(&cs);
                    const bool sent = NetworkHelper::SendPacket(clientSocket, MSG_FILE_TRANSFER_ACK, &response,
                        sizeof(response), &crypto, sequence.fetch_add(1));
                    LeaveCriticalSection(&cs);
                    if (!sent) break;
                } else if (header.type == MSG_FILE_LIST_REQ || header.type == MSG_FILE_DELETE_REQ ||
                           header.type == MSG_FILE_MKDIR_REQ || header.type == MSG_FILE_DOWNLOAD_REQ ||
                           header.type == MSG_FILE_DOWNLOAD_RESUME) {
                    SendFileOperationResult(header.type, false, ERROR_ACCESS_DENIED, "");
                } else {
                    // Out-of-state chunks/commit/unknown file traffic cannot be
                    // meaningful without consent. End the session fail-closed.
                    break;
                }
                continue;
            }
            if (header.type == MSG_CONTROL_MOUSE && payload.size() == sizeof(ControlPacket)) {
                ControlPacket* pkt = (ControlPacket*)payload.data();
                input.HandleMouse(*pkt);
            }
            else if (header.type == MSG_CONTROL_KEYBOARD && payload.size() == sizeof(ControlPacket)) {
                ControlPacket* pkt = (ControlPacket*)payload.data();
                input.HandleKeyboard(*pkt);
            }
            else if (header.type == MSG_CLIPBOARD_TEXT && !payload.empty()) {
                std::string clipText((char*)payload.data(), payload.size());
                ClipboardHelper::SetText(clipText);
                Console::PrintInfo("Updated clipboard from Viewer");
            }
            else if (header.type == MSG_PING) {
                EnterCriticalSection(&cs);
                NetworkHelper::SendPacket(clientSocket, MSG_PONG, nullptr, 0, &crypto, sequence.fetch_add(1));
                LeaveCriticalSection(&cs);
            }
            else if (header.type == MSG_FILE_TRANSFER_REQ && payload.size() == sizeof(FileTransferRequest)) {
                const FileTransferRequest* req = (const FileTransferRequest*)payload.data();
                FileTransferResponse resp{};
                resp.transferId = req->transferId;
                resp.accepted = 1;
                resp.resumeOffset = 0;

                FileTransferBegin begin{};
                begin.transferId = req->transferId;
                begin.fileSize = req->fileSize;
                begin.chunkSize = req->chunkSize;
                memcpy(begin.sha256, req->sha256, sizeof(begin.sha256));
                memcpy(begin.fileName, req->fileName, sizeof(begin.fileName));
                resp.accepted = rc::transfer::validOffer(req->fileSize,req->chunkSize,req->totalChunks) && HandleFileTransferBegin(begin) ? 1 : 0;

                EnterCriticalSection(&cs);
                NetworkHelper::SendPacket(clientSocket, MSG_FILE_TRANSFER_ACK, &resp, sizeof(resp), &crypto, sequence.fetch_add(1));
                LeaveCriticalSection(&cs);
            }
            else if (header.type == MSG_FILE_TRANSFER_BEGIN && payload.size() == sizeof(FileTransferBegin)) {
                const FileTransferBegin* begin = (const FileTransferBegin*)payload.data();
                HandleFileTransferBegin(*begin);
            }
            else if (header.type == MSG_FILE_TRANSFER_CHUNK && payload.size() >= sizeof(FileTransferChunkHeader)) {
                const FileTransferChunkHeader* chunkHeader = (const FileTransferChunkHeader*)payload.data();
                const uint8_t* chunkData = payload.data() + sizeof(FileTransferChunkHeader);
                size_t chunkSize = payload.size() - sizeof(FileTransferChunkHeader);

                if (chunkHeader->chunkSize == chunkSize) {
                    bool accepted = HandleFileTransferChunk(*chunkHeader, chunkData, chunkSize);
                    FileTransferChunkAck ack{};
                    ack.transferId = chunkHeader->transferId;
                    ack.chunkIndex = chunkHeader->chunkIndex;
                    ack.status = accepted ? 1 : 0;

                    EnterCriticalSection(&cs);
                    NetworkHelper::SendPacket(clientSocket, MSG_FILE_TRANSFER_CHUNK_ACK, &ack, sizeof(ack), &crypto, sequence.fetch_add(1));
                    LeaveCriticalSection(&cs);
                }
            }
            else if (header.type == MSG_FILE_TRANSFER_END && payload.size() == sizeof(FileTransferEnd)) {
                const FileTransferEnd* end = (const FileTransferEnd*)payload.data();
                HandleFileTransferEnd(*end);
            }
            else if (header.type == MSG_CHAT_TEXT && !payload.empty()) {
                std::string* pChatMsg = new std::string((char*)payload.data(), payload.size());
#ifdef RC_QT_UI
                if (g_qtChatSink) {
                    const std::string copy = *pChatMsg;
                    delete pChatMsg;
                    g_qtChatSink(copy);
                } else
#endif
                if (g_hAgentWnd) {
                    PostMessageA(g_hAgentWnd, WM_APP + 10, 0, (LPARAM)pChatMsg);
                } else {
                    delete pChatMsg;
                }
            }
            else if (header.type == MSG_SPECIAL_KEY && payload.size() == sizeof(SpecialKeyPacket)) {
                SpecialKeyPacket* pkt = (SpecialKeyPacket*)payload.data();
                if (pkt->keyCmd == 2) {
                    EndForProtectedDesktop("Remote lock requested. Local unlock is required before reconnecting.");
                    LockWorkStation();
                    break;
                }
                HandleSpecialKey(pkt->keyCmd);
            }
            else if (header.type == MSG_FILE_LIST_REQ && payload.size() == sizeof(FileListRequest)) {
                FileListRequest* req = (FileListRequest*)payload.data();
                HandleFileListRequest(*req);
            }
            else if (header.type == MSG_FILE_DELETE_REQ && payload.size() == sizeof(FileDeleteRequest)) {
                FileDeleteRequest* req = (FileDeleteRequest*)payload.data();
                HandleFileDeleteRequest(*req);
            }
            else if (header.type == MSG_FILE_MKDIR_REQ && payload.size() == sizeof(FileMkdirRequest)) {
                FileMkdirRequest* req = (FileMkdirRequest*)payload.data();
                HandleFileMkdirRequest(*req);
            }
            else if (header.type == MSG_FILE_DOWNLOAD_REQ && payload.size() == sizeof(FileDownloadRequest)) {
                FileDownloadResumeRequest request{};
                memcpy(&request.file, payload.data(), sizeof(request.file));
                StartFileDownload(request, false);
            }
            else if (header.type == MSG_FILE_DOWNLOAD_RESUME && payload.size() == sizeof(FileDownloadResumeRequest)) {
                FileDownloadResumeRequest request{};
                memcpy(&request, payload.data(), sizeof(request));
                StartFileDownload(request, true);
            }
            else if (header.type == MSG_FILE_DOWNLOAD_CANCEL && payload.empty()) {
                if (downloadActive) downloadCancelled = true;
            }
            else if (header.type == MSG_DISCONNECT) {
                RecordEndReason("Viewer disconnected normally.");
                break;
            }
        }

        connected = false;
        input.ReleaseAllInputs();
        downloadCancelled = true;
        shutdown(clientSocket, SD_BOTH);
        if (downloadThread.joinable()) downloadThread.join();
        stoppedDownload = {};
        CleanupFileTransfers();
        Console::PrintInfo("Control loop ended");
    }

    void WaitForConnections() {
        while (running) {
            Console::SetColor(Console::BRIGHT_GREEN);
            std::cout << "\n   ---------------------------------------------------\n";
            std::cout << "   Waiting for incoming connections...\n";
            std::cout << "   Press Ctrl+C to stop the server\n";
            std::cout << "   ---------------------------------------------------\n\n";
            Console::ResetColor();

            fd_set readable{};
            FD_SET(listenSocket, &readable);
            timeval wait{0, 250000};
            const int ready = select(0, &readable, nullptr, nullptr, &wait);
            if (ready == SOCKET_ERROR) break;
            if (ready == 0 || !running) continue;

            sockaddr_in clientAddr{};
            int addrLen = sizeof(clientAddr);
            clientSocket = accept(listenSocket, (sockaddr*)&clientAddr, &addrLen);

            if (clientSocket == INVALID_SOCKET) {
                if (running) Console::PrintError("Accept failed");
                continue;
            }

            const char* ip = inet_ntoa(clientAddr.sin_addr);
            connectedViewerIP = ip ? ip : "0.0.0.0";

            Console::PrintSuccess("Viewer connected from: " + connectedViewerIP);

            ResetEndReason();
            sessionStartEpoch = g_sessionEndEpoch.load();
            sessionAccess.reset();
            pairedControlApproved=pairedFilesApproved=false;trustedSession=enrollTrusted=false;
            // An elevated host requires a saved, exact private or tailnet address.
            // Address membership never substitutes for authentication or local approval.
            if (!running || !rc::isLocalSessionPeer(connectedViewerIP) || (g_isElevated && (g_config.allowedAdminViewerIPs.empty()
                ? g_config.allowedAdminViewerIP != connectedViewerIP
                : !rc::viewerAddressListed(g_config.allowedAdminViewerIPs,connectedViewerIP)))) {
                RecordEndReason("Connection rejected: peer must use a private LAN or Tailscale address and meet the host access policy.");
                if(running) PostHostStatus(EndReason());
                CloseClientAfterWorkers();
                continue;
            }

            NetworkHelper::SetSocketNoDelay(clientSocket);
            NetworkHelper::SetSocketKeepalive(clientSocket);
            NetworkHelper::SetSocketBuffers(clientSocket);
            NetworkHelper::SetSocketTimeout(clientSocket, 10000, 10000);

            // Perform secure handshake
            if (!PerformHandshake()) {
                RecordEndReason("Pairing failed or was declined. "+NetworkHelper::LastFailure());
                if(running) PostHostStatus(EndReason());
                CloseClientAfterWorkers();
                crypto.Cleanup();
                continue;
            }

            // Handle connection request
            if (!HandleConnectionRequest()) {
                RecordEndReason("Connection approval failed or was declined. "+NetworkHelper::LastFailure());
                if(running) PostHostStatus(EndReason());
                CloseClientAfterWorkers();
                crypto.Cleanup();
                continue;
            }

            if (!running) {
                CloseClientAfterWorkers();
                crypto.Cleanup();
                break;
            }
            if (!rc::pairing::setTimeouts(clientSocket, 10000, 30000)) {
                CloseClientAfterWorkers();
                crypto.Cleanup();
                continue;
            }
            connected = true;
            NetworkHelper::LogConnectionEvent("Host: approval accepted; starting session workers.");

            // Start capture and control threads
            captureThread = CreateThread(nullptr, 0, CaptureThreadProc, this, 0, nullptr);
            controlThread = CreateThread(nullptr, 0, ControlThreadProc, this, 0, nullptr);

            if (!captureThread || !controlThread) {
                connected = false;
                shutdown(clientSocket, SD_BOTH);
                RecordEndReason("Could not start both session workers.");
            }
            if (captureThread) { WaitForSingleObject(captureThread, INFINITE); CloseHandle(captureThread); }
            if (controlThread) { WaitForSingleObject(controlThread, INFINITE); CloseHandle(controlThread); }
            captureThread = nullptr;
            controlThread = nullptr;

            CloseClientAfterWorkers();
            crypto.Cleanup();

            Console::PrintInfo("Session ended. Ready for new connections.");
            if (running) {
                const auto summary="Ready. Previous: "+EndReason();
                PostHostStatus(summary);
            }
        }
    }
};

// ============================================================================
// CONFIGURATION MENU
// ============================================================================

// ============================================================================
// GRAPHICAL GUI AGENT CONTROL DASHBOARD
// ============================================================================

#define IDC_AGENT_PORT        2001
#define IDC_AGENT_SCALE       2002
#define IDC_AGENT_BTN_START   2006
#define IDC_AGENT_BTN_DISC    2007
#define IDC_AGENT_PASS        2008
#define IDC_AGENT_BTN_CHAT    2009
#define IDC_AGENT_IP_LIST     2010
#define IDC_AGENT_IP_REFRESH  2011
#define IDC_AGENT_IP_COPY     2012
#define IDC_AGENT_RECEIVED    2013
#define IDC_AGENT_MONITOR     2014
static HBRUSH g_hostBackground=nullptr;
static HFONT g_hostTitle=nullptr,g_hostFont=nullptr,g_hostLabelFont=nullptr,g_hostSmallFont=nullptr,g_hostMonoFont=nullptr,g_hostButtonFont=nullptr;
static HBRUSH g_hostCardBrush=nullptr,g_hostBadgeBrush=nullptr;
static RECT g_nativeHostBounds{};
static double g_hostScale=1.0;
static std::vector<HANDLE> g_hostPrivateFonts;
static bool LoadHostFonts(){
    using namespace rc::hostfonts;
    const struct Font {const unsigned char* bytes;DWORD size;} fonts[]={
        {body,sizeof(body)},{label,sizeof(label)},{button,sizeof(button)},{title,sizeof(title)},{mono,sizeof(mono)}
    };
    for(const auto& f:fonts){
        DWORD count=0;
        HANDLE handle=AddFontMemResourceEx(const_cast<unsigned char*>(f.bytes),f.size,nullptr,&count);
        if(handle)g_hostPrivateFonts.push_back(handle);
        if(!handle||!count){
            for(auto h:g_hostPrivateFonts)RemoveFontMemResourceEx(h);
            g_hostPrivateFonts.clear();return false;
        }
    }
    return true;
}
static HWND g_hostStatusBadge=nullptr;
static constexpr UINT_PTR kHostNativeTimer=79;
static std::wstring g_badgeText=L"Ready";
static RECT HostBox(int x,int y,int w,int h){return rc::hosttheme::bounds(x,y,w,h,g_hostScale);}
static int HostPx(int n){return rc::hostlayout::px(n,g_hostScale);}
static HFONT HostFont(const wchar_t* family,int height,int weight=FW_NORMAL){
    return CreateFontW(-HostPx(height),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,family);
}
static HWND HostChild(HWND parent,const wchar_t* cls,const wchar_t* label,
                      DWORD style,int x,int y,int w,int h,int id,HFONT font,DWORD ex=0){
    const RECT r=HostBox(x,y,w,h);
    HWND child=CreateWindowExW(ex,cls,label,WS_CHILD|WS_VISIBLE|style,r.left,r.top,r.right-r.left,r.bottom-r.top,
        parent,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),nullptr,nullptr);
    SendMessage(child,WM_SETFONT,reinterpret_cast<WPARAM>(font?font:GetStockObject(DEFAULT_GUI_FONT)),TRUE);
    return child;
}
static RECT NativeHostWindowBounds(){
    RECT work{};SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    constexpr DWORD flags=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_CLIPCHILDREN;
    RECT frame{0,0,0,0};AdjustWindowRectEx(&frame,flags,FALSE,0);
    g_hostScale=rc::hostlayout::fit(work.right-work.left,work.bottom-work.top,frame.right-frame.left,frame.bottom-frame.top);
    RECT outer{0,0,HostPx(rc::hostlayout::contentWidth),HostPx(rc::hostlayout::contentHeight)};
    AdjustWindowRectEx(&outer,flags,FALSE,0);
    const int w=outer.right-outer.left,h=outer.bottom-outer.top;
    return {work.left+(work.right-work.left-w)/2,work.top+(work.bottom-work.top-h)/2,
        work.left+(work.right-work.left-w)/2+w,work.top+(work.bottom-work.top-h)/2+h};
}
static HWND g_hAgentAddressList = nullptr;
static HWND g_hAgentCopyIP = nullptr;
static std::vector<rc::host_ui::LocalAddress> g_localAddresses;

static void RefreshHostAddresses() {
    std::wstring previous;
    const auto selected = SendMessageW(g_hAgentAddressList, LB_GETCURSEL, 0, 0);
    if (selected >= 0 && static_cast<size_t>(selected) < g_localAddresses.size())
        previous = g_localAddresses[static_cast<size_t>(selected)].ipv4;
    g_localAddresses = rc::host_ui::localAddresses();
    SendMessageW(g_hAgentAddressList, LB_RESETCONTENT, 0, 0);
    if (g_localAddresses.empty()) {
        SendMessageW(g_hAgentAddressList, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(L"No active IPv4 addresses found. Connect and refresh."));
    } else {
        size_t index = 0;
        for (size_t i = 0; i < g_localAddresses.size(); ++i) {
            const auto& row = g_localAddresses[i];
            const auto label = row.adapter + L"  |  " + row.ipv4;
            SendMessageW(g_hAgentAddressList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (row.ipv4 == previous) index = i;
        }
        SendMessageW(g_hAgentAddressList, LB_SETCURSEL, index, 0);
    }
    EnableWindow(g_hAgentCopyIP, !g_localAddresses.empty());
}

static bool CopyHostAddress(HWND hwnd) {
    const auto selected = SendMessageW(g_hAgentAddressList, LB_GETCURSEL, 0, 0);
    if (selected < 0 || static_cast<size_t>(selected) >= g_localAddresses.size()) return false;
    const auto& ip = g_localAddresses[static_cast<size_t>(selected)].ipv4;
    const auto bytes = (ip.size() + 1) * sizeof(wchar_t);
    const auto data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!data) return false;
    auto* out = GlobalLock(data);
    if (!out) { GlobalFree(data); return false; }
    memcpy(out, ip.c_str(), bytes);
    GlobalUnlock(data);
    if (!OpenClipboard(hwnd)) { GlobalFree(data); return false; }
    const bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
    CloseClipboard();
    if (!ok) GlobalFree(data);
    return ok;
}


#define IDC_AGENT_CHAT_LIST   2101
#define IDC_AGENT_CHAT_INPUT  2102
#define IDC_AGENT_CHAT_SEND   2103

static HWND g_hAgentPortEdit = nullptr;
static HWND g_hAgentMonitorCombo=nullptr;
static std::vector<HostMonitor> g_monitors;
static void RefreshMonitorChoices() {
    g_monitors=ReadHostMonitors();
    if(!g_hAgentMonitorCombo)return;
    SendMessage(g_hAgentMonitorCombo,CB_RESETCONTENT,0,0);
    for(const auto& m:g_monitors) {
        const std::string label=std::string(m.primary?"Primary - ":"Display - ")+m.device+
            " ("+std::to_string(m.rect.w)+" x "+std::to_string(m.rect.h)+")";
        SendMessageA(g_hAgentMonitorCombo,CB_ADDSTRING,0,(LPARAM)label.c_str());
    }
    if(!g_monitors.empty() && g_monitors.front().primary) SendMessage(g_hAgentMonitorCombo,CB_SETCURSEL,0,0);
}
static HWND g_hAgentScaleCombo = nullptr;
static HWND g_hAgentPassEdit = nullptr;
static HWND g_hAgentBtnStart = nullptr;
static HWND g_hAgentBtnDisc = nullptr;
static HWND g_hAgentBtnChat = nullptr;
static HWND g_hAgentChatInput = nullptr;
static HWND g_hAgentChatSendBtn = nullptr;
static rc::chatui::FontPack g_agentChatFonts;
static constexpr int kAgentChatHeaderH = 54;
static constexpr int kAgentChatComposerH = 58;
static AgentServer* g_pGuiAgentServer = nullptr;
static HANDLE g_hAgentThread = nullptr;
static bool g_agentRunning = false;
static bool g_closeAfterStop = false;
static constexpr UINT kAgentWorkerDone = WM_APP + 11;
static HWND g_hViewerIPEdit = nullptr;

static void LayoutAgentChat(HWND hwnd) {
    RECT r{}; GetClientRect(hwnd, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (g_hAgentChatList) {
        MoveWindow(g_hAgentChatList, 0, kAgentChatHeaderH, std::max(1, w),
                   std::max(1, h - kAgentChatHeaderH - kAgentChatComposerH), TRUE);
    }
    const int sendW = 68, sendH = 36, padL = 12, padR = 12, gap = 8;
    const int inputW = std::max(40, w - padL - padR - sendW - gap);
    const int compTop = h - kAgentChatComposerH;
    if (g_hAgentChatInput) {
        MoveWindow(g_hAgentChatInput, padL + 10, compTop + 19, std::max(20, inputW - 20), 20, TRUE);
    }
    if (g_hAgentChatSendBtn) {
        MoveWindow(g_hAgentChatSendBtn, w - padR - sendW, compTop + 11, sendW, sendH, TRUE);
    }
}

static LRESULT CALLBACK AgentChatProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_agentChatFonts.Init();
        HFONT bodyFont = g_agentChatFonts.body ? g_agentChatFonts.body : (HFONT)GetStockObject(DEFAULT_GUI_FONT);

        g_hAgentChatList = rc::chatui::CreateBubbleView(hwnd, &g_agentChatFonts, IDC_AGENT_CHAT_LIST);
        if (g_hAgentChatList) ShowWindow(g_hAgentChatList, SW_SHOW);

        g_hAgentChatInput = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10, hwnd, (HMENU)IDC_AGENT_CHAT_INPUT, nullptr, nullptr);
        if (g_hAgentChatInput) {
            SendMessageW(g_hAgentChatInput, WM_SETFONT, (WPARAM)bodyFont, TRUE);
            SendMessageW(g_hAgentChatInput, EM_SETLIMITTEXT, 511, 0);
            SendMessageW(g_hAgentChatInput, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Type a message..."));
            rc::chatui::HookEnterToSend(g_hAgentChatInput, IDC_AGENT_CHAT_SEND);
        }

        g_hAgentChatSendBtn = CreateWindowW(L"BUTTON", L"Send",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 10, 10, hwnd, (HMENU)IDC_AGENT_CHAT_SEND, nullptr, nullptr);
        if (g_hAgentChatSendBtn) SendMessageW(g_hAgentChatSendBtn, WM_SETFONT, (WPARAM)bodyFont, TRUE);

        rc::chatui::AddMessage(g_hAgentChatList, rc::chatui::MsgKind::System, "System",
                               "Encrypted chat ready. Messages are end-to-end encrypted.");
        LayoutAgentChat(hwnd);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r{}; GetClientRect(hwnd, &r);
        const int w = r.right - r.left, h = r.bottom - r.top;
        using namespace rc::chatui;
        FillRectColor(dc, r, col::surface);
        // Header chrome
        RECT badge{ 14, 13, 42, 41 };
        FillRoundRect(dc, badge, 6, col::accentSoft, col::accentSoft, 0);
        DrawIcon(dc, Icon::chat, 21, 20, 14, col::accent);
        DrawTextBox(dc, { 52, 9, w - 14, 29 }, L"Session chat", g_agentChatFonts.heading, col::ink,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        FillCircle(dc, 56, 36, 3, col::live);
        DrawTextBox(dc, { 64, 27, w - 14, 44 }, L"Encrypted session", g_agentChatFonts.caption, col::muted,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        FillRectColor(dc, { 0, kAgentChatHeaderH - 1, w, kAgentChatHeaderH }, col::divider);
        // Composer chrome
        const int compTop = h - kAgentChatComposerH;
        FillRectColor(dc, { 0, compTop, w, compTop + 1 }, col::divider);
        const int sendW = 68, padL = 12, padR = 12, gap = 8;
        const int inputW = std::max(40, w - padL - padR - sendW - gap);
        RECT inputBox{ padL, compTop + 11, padL + inputW, compTop + 47 };
        const bool focused = (GetFocus() == g_hAgentChatInput);
        FillRoundRect(dc, inputBox, 8, col::surface, focused ? col::accent : col::border, 1);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (item && item->CtlID == IDC_AGENT_CHAT_SEND &&
            rc::chatui::DrawSendButton(item, &g_agentChatFonts, true)) return TRUE;
        break;
    }
    case WM_CTLCOLOREDIT:
        SetBkColor(reinterpret_cast<HDC>(wParam), rc::chatui::col::surface);
        SetTextColor(reinterpret_cast<HDC>(wParam), rc::chatui::col::ink);
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize.x = 320;
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize.y = 400;
        return 0;
    case WM_SIZE:
        LayoutAgentChat(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_AGENT_CHAT_SEND && HIWORD(wParam) == BN_CLICKED) {
            char textBuf[512] = {0};
            GetWindowTextA(g_hAgentChatInput, textBuf, sizeof(textBuf));
            if (strlen(textBuf) > 0) {
                std::string msgStr = textBuf;
                SetWindowTextA(g_hAgentChatInput, "");
                rc::chatui::AddMessage(g_hAgentChatList, rc::chatui::MsgKind::Outgoing, "You", msgStr);

                if (g_pGuiAgentServer) {
                    g_pGuiAgentServer->SendChatMessage(msgStr);
                }
            }
            SetFocus(g_hAgentChatInput);
            return 0;
        }
        if (lParam == reinterpret_cast<LPARAM>(g_hAgentChatInput) &&
            (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_CLOSE:
        g_hAgentChatWnd = nullptr;
        g_hAgentChatList = nullptr;
        g_hAgentChatInput = nullptr;
        g_hAgentChatSendBtn = nullptr;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void ShowAgentChatWindow() {
    if (g_hAgentChatWnd) {
        SetForegroundWindow(g_hAgentChatWnd);
        return;
    }
    HINSTANCE hInstance = GetModuleHandle(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc = AgentChatProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "RCAgentChatClass";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;

    RegisterClassA(&wc);

    g_hAgentChatWnd = CreateWindowA(
        wc.lpszClassName,
        "Session chat - Remote Expert",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 380, 560,
        g_hAgentWnd, nullptr, hInstance, nullptr
    );

    if (g_hAgentChatWnd) {
        ShowWindow(g_hAgentChatWnd, SW_SHOW);
        UpdateWindow(g_hAgentChatWnd);
    }
}

static DWORD WINAPI AgentWorkerThreadProc(LPVOID param) {
    static_cast<AgentServer*>(param)->WaitForConnections();
#ifdef RC_QT_UI
    if (g_qtWorkerDoneSink) g_qtWorkerDoneSink();
    else
#endif
    if (g_hAgentWnd) PostMessageA(g_hAgentWnd, kAgentWorkerDone, 0, 0);
    return 0;
}

#ifdef RC_WEBVIEW_UI
static std::shared_ptr<rcweb::Panel> g_hostWeb;
static std::string g_hostWebLast;
static uint64_t g_hostWebStart=0;
static constexpr UINT_PTR kHostWebTimer=77;
static void HostWebState(bool initialize=false){
    if(!g_hostWeb||!g_hostWeb->active())return;
    std::string json="{\"type\":\"host\",\"initialize\":"+rcweb::boolean(initialize);
    const auto status=rcweb::text(g_hAgentStatusLabel);
    json+=",\"status\":"+rcweb::quote(status)+",\"running\":"+rcweb::boolean(g_agentRunning);
    json+=",\"stopping\":"+rcweb::boolean(g_agentRunning&&!IsWindowEnabled(g_hAgentBtnStart));
    json+=",\"connected\":"+rcweb::boolean(g_agentRunning&&status.rfind(L"Connected:",0)==0);
    json+=",\"disconnect\":"+rcweb::boolean(g_agentRunning&&IsWindowEnabled(g_hAgentBtnDisc));
    json+=",\"copyText\":"+rcweb::quote(rcweb::text(g_hAgentCopyIP));
    json+=",\"port\":"+rcweb::quote(rcweb::text(g_hAgentPortEdit));
    const int scaleIndex=static_cast<int>(SendMessage(g_hAgentScaleCombo,CB_GETCURSEL,0,0));
    json+=",\"quality\":"+std::to_string(scaleIndex>=0&&scaleIndex<=3?(scaleIndex+1)*25:50);
    int selected=static_cast<int>(SendMessage(g_hAgentAddressList,LB_GETCURSEL,0,0));
    if(selected<0||static_cast<size_t>(selected)>=g_localAddresses.size())selected=-1;
    json+=",\"selectedAddress\":"+std::to_string(selected)+",\"addresses\":[";
    bool first=true;for(const auto& a:g_localAddresses){
        if(!first)json+=',';first=false;
        json+="{\"name\":"+rcweb::quote(a.adapter)+",\"ip\":"+rcweb::quote(a.ipv4)+"}";
    }
    json+="],\"monitors\":[";
    first=true;for(const auto& m:g_monitors){
        if(!first)json+=',';first=false;
        json+=rcweb::quote(rcweb::ansiText(std::string(m.primary?"Primary - ":"Display - ")+m.device+" ("+std::to_string(m.rect.w)+" x "+std::to_string(m.rect.h)+")"));
    }
    json+="],\"selectedMonitor\":"+std::to_string(static_cast<int>(SendMessage(g_hAgentMonitorCombo,CB_GETCURSEL,0,0)))+"}";
    if(initialize||json!=g_hostWebLast){if(g_hostWeb->send(json))g_hostWebLast=json;}
}
static void HostWebMessage(HWND hwnd,const std::vector<std::string>& fields){
    if(fields.empty()||g_isElevated)return;
    const auto& action=fields[0];
    auto command=[&](int id){HWND button=GetDlgItem(hwnd,id);if(button&&IsWindowEnabled(button))
        PostMessage(hwnd,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),reinterpret_cast<LPARAM>(button));};
    if(action=="ready"&&fields.size()==1){
        RECT screen{};SystemParametersInfoW(SPI_GETWORKAREA,0,&screen,0);
        const int w=std::min(630L,screen.right-screen.left), h=std::min(830L,screen.bottom-screen.top);
        SetWindowPos(hwnd,nullptr,screen.left+(screen.right-screen.left-w)/2,screen.top+(screen.bottom-screen.top-h)/2,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        HostWebState(true);return;
    }
    if(action=="start"&&fields.size()==5&&!g_agentRunning){
        const auto port=rc::parsePort(fields[1]);
        const int scale=fields[2]=="25"?0:fields[2]=="50"?1:fields[2]=="75"?2:fields[2]=="100"?3:-1;
        const int monitor=rcweb::index(fields[4],static_cast<int>(g_monitors.size()));
        if(!port||scale<0||monitor<0||!MonitorStillSelected(g_monitors[monitor])||
            !rcweb::setText(g_hAgentPassEdit,fields[3],63)){
            SetWindowTextW(g_hAgentStatusLabel,L"Check port, password (up to 63 native bytes) and display selection.");g_hostWebLast.clear();HostWebState();return;
        }
        SetWindowTextA(g_hAgentPortEdit,fields[1].c_str());
        SendMessage(g_hAgentScaleCombo,CB_SETCURSEL,scale,0);
        SendMessage(g_hAgentMonitorCombo,CB_SETCURSEL,monitor,0);
        command(IDC_AGENT_BTN_START);return;
    }
    if(action=="stop"&&fields.size()==1&&g_agentRunning){command(IDC_AGENT_BTN_START);return;}
    if(action=="disconnect"&&fields.size()==1&&g_agentRunning){command(IDC_AGENT_BTN_DISC);return;}
    if(action=="chat"&&fields.size()==1){command(IDC_AGENT_BTN_CHAT);return;}
    if(action=="refresh"&&fields.size()==1){command(IDC_AGENT_IP_REFRESH);return;}
    if(action=="received"&&fields.size()==1){command(IDC_AGENT_RECEIVED);return;}
    if((action=="select-address"||action=="copy")&&fields.size()==2){
        const int i=rcweb::index(fields[1],static_cast<int>(g_localAddresses.size()));if(i<0)return;
        SendMessageW(g_hAgentAddressList,LB_SETCURSEL,i,0);
        if(action=="copy")command(IDC_AGENT_IP_COPY);else SetWindowTextW(g_hAgentCopyIP,L"Copy IP");
        HostWebState();return;
    }
}
#endif

static LRESULT CALLBACK GuiAgentProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
#ifdef RC_WEBVIEW_UI
    case WM_SIZE: if(g_hostWeb)g_hostWeb->resize();break;
    case WM_TIMER:
        if(wParam==kHostNativeTimer){
            wchar_t status[512]{};GetWindowTextW(g_hAgentStatusLabel,status,512);
            std::wstring next=!g_agentRunning?L"Ready":!IsWindowEnabled(g_hAgentBtnStart)?L"Stopping":std::wstring(status).rfind(L"Connected:",0)==0?L"Connected":L"Sharing";
            if(next!=g_badgeText){g_badgeText=next;SetWindowTextW(g_hostStatusBadge,next.c_str());InvalidateRect(g_hostStatusBadge,nullptr,TRUE);}
            return 0;
        }
        if(wParam==kHostWebTimer&&g_hostWeb){
            if(!g_hostWeb->active()&&GetTickCount64()-g_hostWebStart>15000)PostMessage(hwnd,rcweb::failureMessage,0,0);
            else HostWebState();
            return 0;
        }
        break;
    case rcweb::failureMessage: {
        if(g_hostWeb){g_hostWeb->close(true);g_hostWeb.reset();}
        NetworkHelper::LogConnectionEvent("Host HTML interface unavailable; native controls restored.");
        const RECT bounds=g_nativeHostBounds;
        SetWindowPos(hwnd,nullptr,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,SWP_NOZORDER|SWP_NOACTIVATE);
        KillTimer(hwnd,kHostWebTimer);
        return 0;
    }
#endif

#ifndef RC_WEBVIEW_UI
    case WM_TIMER:
        if(wParam==kHostNativeTimer){
            wchar_t status[512]{};GetWindowTextW(g_hAgentStatusLabel,status,512);
            std::wstring next=!g_agentRunning?L"Ready":!IsWindowEnabled(g_hAgentBtnStart)?L"Stopping":std::wstring(status).rfind(L"Connected:",0)==0?L"Connected":L"Sharing";
            if(next!=g_badgeText){g_badgeText=next;SetWindowTextW(g_hostStatusBadge,next.c_str());InvalidateRect(g_hostStatusBadge,nullptr,TRUE);}return 0;
        }
        break;
#endif
    case WM_CREATE: {
        RegisterSessionMonitor(hwnd);
        using namespace rc::hosttheme;
        g_hostBackground=CreateSolidBrush(bg);g_hostCardBrush=CreateSolidBrush(white);g_hostBadgeBrush=CreateSolidBrush(subtle);
        const bool privateFonts=LoadHostFonts();
        g_hostTitle=HostFont(privateFonts?L"Red Hat Display":L"Segoe UI",24,privateFonts?FW_BOLD:FW_SEMIBOLD);
        g_hostFont=HostFont(privateFonts?L"Instrument Sans":L"Segoe UI",14);
        g_hostLabelFont=HostFont(privateFonts?L"Instrument Sans Medium":L"Segoe UI",13,privateFonts?FW_NORMAL:FW_MEDIUM);
        g_hostSmallFont=HostFont(privateFonts?L"Instrument Sans":L"Segoe UI",12);
        g_hostMonoFont=HostFont(privateFonts?L"Source Code Pro Medium":L"Consolas",13);
        g_hostButtonFont=HostFont(privateFonts?L"Instrument Sans SemiBold":L"Segoe UI",14,privateFonts?FW_NORMAL:FW_SEMIBOLD);
        auto label=[&](const wchar_t* title,int x,int y,int w,int h,HFONT f=nullptr,DWORD style=0){
            return HostChild(hwnd,L"STATIC",title,style,x,y,w,h,0,f?f:g_hostLabelFont);
        };
        auto button=[&](const wchar_t* title,int x,int y,int w,int h,int id,bool disabled=false){
            return HostChild(hwnd,L"BUTTON",title,WS_TABSTOP|BS_OWNERDRAW|(disabled?WS_DISABLED:0),x,y,w,h,id,g_hostButtonFont);
        };
        label(g_isElevated?L"Remote Expert | Admin host":L"Remote Expert | Host",44,34,445,36,g_hostTitle);
        g_hostStatusBadge=label(L"Ready",491,39,82,24,g_hostSmallFont,SS_CENTER|SS_CENTERIMAGE);
        g_hAgentStatusLabel=label(L"Ready to share. Choose a display and start.",44,76,532,35,g_hostFont);
        label(L"Port",44,121,168,20);
        label(L"Screen quality",225,121,351,20);
        g_hAgentPortEdit=HostChild(hwnd,L"EDIT",L"5000",WS_TABSTOP|ES_NUMBER|ES_AUTOHSCROLL,
            54,151,148,23,IDC_AGENT_PORT,g_hostMonoFont);
        SendMessage(g_hAgentPortEdit,EM_SETLIMITTEXT,5,0);
        g_hAgentScaleCombo=HostChild(hwnd,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,
            225,144,351,150,IDC_AGENT_SCALE,g_hostFont);
        for(const wchar_t* q:{L"Low (25%)",L"Medium (50%)",L"High (75%)",L"Native (100%)"})
            SendMessageW(g_hAgentScaleCombo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(q));
        SendMessage(g_hAgentScaleCombo,CB_SETCURSEL,1,0);
        SendMessage(g_hAgentScaleCombo,CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),HostPx(28));
        if(g_isElevated){
            label(L"Verified viewer private IPv4 (required)",44,193,532,20);
            g_hViewerIPEdit=HostChild(hwnd,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,54,223,512,23,0,g_hostFont);
            SendMessage(g_hViewerIPEdit,EM_SETLIMITTEXT,31,0);
            SendMessageW(g_hViewerIPEdit,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"192.168.1.20"));
            label(L"Administrator sharing requires verification and separate local approval.",44,257,532,24,g_hostSmallFont);
        }else{
            label(L"Password (optional)",44,193,532,20);
            g_hAgentPassEdit=HostChild(hwnd,L"EDIT",L"",WS_TABSTOP|ES_PASSWORD|ES_AUTOHSCROLL,54,223,512,23,IDC_AGENT_PASS,g_hostFont);
            SendMessage(g_hAgentPassEdit,EM_SETLIMITTEXT,63,0);
            SendMessageW(g_hAgentPassEdit,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Optional session password"));
            label(L"Verify and choose session access once per connection.",44,257,532,23,g_hostSmallFont);
        }
        g_hAgentBtnStart=button(L"Start sharing",44,298,532,46,IDC_AGENT_BTN_START);
        g_hAgentBtnChat=button(g_isElevated?L"Control only":L"Chat",44,354,261,38,IDC_AGENT_BTN_CHAT,g_isElevated);
        g_hAgentBtnDisc=button(L"Disconnect viewer",315,354,261,38,IDC_AGENT_BTN_DISC,true);
        label(L"This PC's addresses",44,426,285,22);
        label(L"Select an interface to copy",333,426,243,22,g_hostSmallFont,SS_RIGHT);
        g_hAgentAddressList=HostChild(hwnd,L"LISTBOX",L"",WS_TABSTOP|WS_VSCROLL|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|
            LBS_OWNERDRAWFIXED|LBS_HASSTRINGS,45,454,530,151,IDC_AGENT_IP_LIST,g_hostFont);
        SendMessage(g_hAgentAddressList,LB_SETITEMHEIGHT,0,HostPx(37));
        g_hAgentCopyIP=button(L"Copy IP",44,617,171,36,IDC_AGENT_IP_COPY);
        button(L"Refresh",225,617,171,36,IDC_AGENT_IP_REFRESH);
        if(!g_isElevated)button(L"Received files",406,617,170,36,IDC_AGENT_RECEIVED);
        else button(L"Files unavailable",406,617,170,36,IDC_AGENT_RECEIVED,true);
        label(L"Use Wi-Fi/Ethernet on the same LAN, or Tailscale on the same tailnet. Enter the port separately.",
            44,662,532,40,g_hostSmallFont);
        label(L"Monitor to share",44,721,532,20);
        g_hAgentMonitorCombo=HostChild(hwnd,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,
            44,743,532,150,IDC_AGENT_MONITOR,g_hostFont);
        SendMessage(g_hAgentMonitorCombo,CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),HostPx(28));
        RefreshMonitorChoices();RefreshHostAddresses();
        SetTimer(hwnd,kHostNativeTimer,300,nullptr);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto* item=reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if(item&&item->CtlID==IDC_AGENT_IP_LIST){item->itemHeight=HostPx(37);return TRUE;}
        break;
    }
    case WM_DRAWITEM: {
        using namespace rc::hosttheme;
        const auto* item=reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if(!item)break;
        if(item->CtlID==IDC_AGENT_IP_LIST&&item->CtlType==ODT_LISTBOX){
            RECT r=item->rcItem;
            const bool selected=(item->itemState&ODS_SELECTED)!=0;
            fill(item->hDC,r,selected?light:white);
            if(item->itemID==static_cast<UINT>(-1))return TRUE;
            if(item->itemID>=g_localAddresses.size()){
                auto old=SelectObject(item->hDC,g_hostSmallFont?g_hostSmallFont:GetStockObject(DEFAULT_GUI_FONT));
                text(item->hDC,{r.left+HostPx(12),r.top,r.right-HostPx(8),r.bottom},L"No active IPv4 addresses found. Refresh after connecting.",muted);
                SelectObject(item->hDC,old);return TRUE;
            }
            const auto& row=g_localAddresses[item->itemID];
            auto adapter=row.adapter;
            std::wstring lower=adapter;
            for(auto& c:lower)c=static_cast<wchar_t>(towlower(c));
            Icon kind=lower.find(L"tailscale")!=std::wstring::npos?Icon::vpn:
                lower.find(L"wi-fi")!=std::wstring::npos||lower.find(L"wifi")!=std::wstring::npos?Icon::wifi:Icon::network;
            icon(item->hDC,kind,r.left+HostPx(12),(r.top+r.bottom-HostPx(14))/2,HostPx(14),selected?accent:muted);
            const LONG split=r.right-HostPx(133);
            auto old=SelectObject(item->hDC,g_hostFont?g_hostFont:GetStockObject(DEFAULT_GUI_FONT));
            text(item->hDC,{r.left+HostPx(34),r.top,split,r.bottom},adapter,selected?RGB(75,103,107):ink);
            if(g_hostMonoFont)SelectObject(item->hDC,g_hostMonoFont);
            text(item->hDC,{split,r.top,r.right-HostPx(12),r.bottom},row.ipv4,selected?RGB(75,103,107):muted,DT_RIGHT);
            SelectObject(item->hDC,old);
            fill(item->hDC,{r.left,r.bottom-1,r.right,r.bottom},RGB(235,238,239));
            if(item->itemState&ODS_FOCUS){RECT focus=r;InflateRect(&focus,-2,-2);DrawFocusRect(item->hDC,&focus);}
            return TRUE;
        }
        Icon glyph=Icon::none;
        switch(item->CtlID){
        case IDC_AGENT_BTN_START:glyph=Icon::screen;break;case IDC_AGENT_BTN_CHAT:glyph=Icon::chat;break;
        case IDC_AGENT_BTN_DISC:glyph=Icon::disconnect;break;case IDC_AGENT_IP_COPY:glyph=Icon::copy;break;
        case IDC_AGENT_IP_REFRESH:glyph=Icon::refresh;break;case IDC_AGENT_RECEIVED:glyph=Icon::folder;break;
        }
        if(button(item,g_hostScale,item->CtlID==IDC_AGENT_BTN_START&&!g_agentRunning,
            item->CtlID==IDC_AGENT_BTN_START&&g_agentRunning,glyph))return TRUE;
        break;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc=reinterpret_cast<HDC>(wParam);
        HWND control=reinterpret_cast<HWND>(lParam);
        if(control==g_hostStatusBadge){SetBkColor(dc,rc::hosttheme::subtle);SetTextColor(dc,rc::hosttheme::muted);return reinterpret_cast<LRESULT>(g_hostBadgeBrush?g_hostBadgeBrush:GetSysColorBrush(COLOR_WINDOW));}
        SetBkColor(dc,rc::hosttheme::white);
        SetTextColor(dc,control==g_hAgentStatusLabel?rc::hosttheme::muted:rc::hosttheme::ink);
        return reinterpret_cast<LRESULT>(g_hostCardBrush?g_hostCardBrush:GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_CTLCOLOREDIT:
        SetBkColor(reinterpret_cast<HDC>(wParam),rc::hosttheme::white);
        SetTextColor(reinterpret_cast<HDC>(wParam),rc::hosttheme::ink);
        return reinterpret_cast<LRESULT>(g_hostCardBrush?g_hostCardBrush:GetSysColorBrush(COLOR_WINDOW));
    case WM_ERASEBKGND: {
        using namespace rc::hosttheme;
        HDC dc=reinterpret_cast<HDC>(wParam);RECT all{};GetClientRect(hwnd,&all);
        fill(dc,all,bg);
        rcui::panel(dc,HostBox(20,12,580,790),white,line);
        rcui::panel(dc,HostBox(44,144,168,36),white,line);
        rcui::panel(dc,HostBox(44,216,532,35),white,line);
        rcui::panel(dc,HostBox(44,453,532,153),white,line);
        rcui::panel(dc,HostBox(472,34,104,34),subtle,line);
        icon(dc,Icon::check,HostPx(480),HostPx(45),HostPx(12),accent);
        fill(dc,HostBox(44,415,532,1),RGB(235,238,239));
        fill(dc,HostBox(44,709,532,1),RGB(235,238,239));
        return 1;
    }

    case WM_DISPLAYCHANGE:
        if(!g_agentRunning) RefreshMonitorChoices();
        return 0;

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if(id==IDC_AGENT_RECEIVED && !g_isElevated) {
            CreateDirectoryA("received_files",nullptr);
            if(reinterpret_cast<INT_PTR>(ShellExecuteA(hwnd,"open","received_files",nullptr,nullptr,SW_SHOWNORMAL))<=32)
                MessageBoxA(hwnd,"Unable to open the received files folder.","Remote Expert",MB_OK|MB_ICONWARNING);
            return 0;
        }
        if (id == IDC_AGENT_IP_REFRESH) {
            if(!g_agentRunning)RefreshMonitorChoices();
            RefreshHostAddresses();
            SetWindowTextW(g_hAgentCopyIP, L"Copy IP");
            return 0;
        }
        if (id == IDC_AGENT_IP_LIST && HIWORD(wParam) == LBN_SELCHANGE) {
            SetWindowTextW(g_hAgentCopyIP, L"Copy IP");
            return 0;
        }
        if (id == IDC_AGENT_IP_COPY || (id == IDC_AGENT_IP_LIST && HIWORD(wParam) == LBN_DBLCLK)) {
            if (CopyHostAddress(hwnd)) SetWindowTextW(g_hAgentCopyIP, L"Copied");
            else MessageBoxW(hwnd, L"Select an address and try again.", L"Copy IP", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if (id == IDC_AGENT_BTN_START && HIWORD(wParam) == BN_CLICKED &&
            reinterpret_cast<HWND>(lParam) == g_hAgentBtnStart) {
            if (!g_agentRunning) {
                char portBuf[32] = {0};
                GetWindowTextA(g_hAgentPortEdit, portBuf, sizeof(portBuf));
                const auto port = rc::parsePort(portBuf);
                if (!port) { MessageBoxA(hwnd, "Enter a port from 1 to 65535.", "Remote Expert Host", MB_OK|MB_ICONWARNING); return 0; }
                g_config.port = *port;

                if (g_isElevated) {
                    char address[32]{};
                    GetWindowTextA(g_hViewerIPEdit, address, sizeof(address));
                    const auto viewer = rc::trimEndpoint(address);
                    if (!rc::isPrivateViewerAddress(viewer)) {
                        MessageBoxA(hwnd, "Enter the viewer PC's private IPv4 address (for example, 192.168.1.20).",
                                    "Administrator Host", MB_OK | MB_ICONWARNING);
                        return 0;
                    }
                    g_config.allowedAdminViewerIP = std::string(viewer);
                } else {
                    char passBuf[64]{};
                    GetWindowTextA(g_hAgentPassEdit, passBuf, sizeof(passBuf));
                    g_config.sessionPassword = passBuf;
                    SecureZeroMemory(passBuf, sizeof(passBuf));
                }

                int scaleIndex = (int)SendMessage(g_hAgentScaleCombo, CB_GETCURSEL, 0, 0);
                switch (scaleIndex) {
                    case 0: g_config.captureScale = 0.25f; break;
                    case 1: g_config.captureScale = 0.50f; break;
                    case 2: g_config.captureScale = 0.75f; break;
                    case 3: g_config.captureScale = 1.00f; break;
                    default: g_config.captureScale = 0.50f; break;
                }

                const LRESULT monitorIndex=SendMessage(g_hAgentMonitorCombo,CB_GETCURSEL,0,0);
                if(monitorIndex<0 || static_cast<size_t>(monitorIndex)>=g_monitors.size() ||
                   !MonitorStillSelected(g_monitors[static_cast<size_t>(monitorIndex)])) {
                    RefreshMonitorChoices();
                    SetWindowTextA(g_hAgentStatusLabel,"Please select an available display first.");
                    MessageBoxA(hwnd,"Please select an available display first.","Remote Expert Host",MB_OK|MB_ICONWARNING);
                    return 0;
                }
                g_config.monitorDevice=g_monitors[static_cast<size_t>(monitorIndex)].device;

                g_config.deviceId = DeviceID::Generate();

                g_pGuiAgentServer = new AgentServer();
                if (g_pGuiAgentServer->Start(g_config)) {
                    g_hAgentThread = CreateThread(nullptr, 0, AgentWorkerThreadProc, g_pGuiAgentServer, 0, nullptr);
                    if (!g_hAgentThread) {
                        delete g_pGuiAgentServer;
                        g_pGuiAgentServer = nullptr;
                        SetWindowTextA(g_hAgentStatusLabel,"Could not start the host listener.");
                        MessageBoxA(hwnd, "Could not start the host listener.", "Remote Expert Host", MB_OK|MB_ICONERROR);
                        return 0;
                    }
                    g_agentRunning = true;
                    if (g_isElevated) EnableWindow(g_hViewerIPEdit, FALSE);
                    const std::string address = "Ready on port " + std::to_string(g_config.port) + ". Choose an address below.";
                    EnableWindow(g_hAgentPortEdit, FALSE);
                    EnableWindow(g_hAgentScaleCombo, FALSE);
                    EnableWindow(g_hAgentMonitorCombo, FALSE);
                    EnableWindow(g_hAgentPassEdit, FALSE);
                    SetWindowTextA(g_hAgentStatusLabel, address.c_str());
                    SetWindowTextA(g_hAgentBtnStart, "Stop sharing");
                    EnableWindow(g_hAgentBtnDisc, TRUE);
                } else {
                    delete g_pGuiAgentServer;
                    g_pGuiAgentServer = nullptr;
                    SetWindowTextA(g_hAgentStatusLabel,"Could not start sharing. Check port and monitor.");
                    MessageBoxA(hwnd, "Failed to bind port. Check if another instance is running.", "Agent Error", MB_ICONERROR);
                }
            } else {
                g_pGuiAgentServer->RequestStop("Host Stop sharing button clicked.");
                EnableWindow(g_hAgentBtnStart, FALSE);
                EnableWindow(g_hAgentBtnDisc, FALSE);
                SetWindowTextA(g_hAgentStatusLabel, "Stopping... Dismiss any pending approval prompt.");
            }
            return 0;
        }

        if (id == IDC_AGENT_BTN_DISC && HIWORD(wParam) == BN_CLICKED &&
            reinterpret_cast<HWND>(lParam) == g_hAgentBtnDisc) {
            if (g_pGuiAgentServer) {
                g_pGuiAgentServer->DisconnectClient("Host Disconnect viewer button clicked.");
            }
            return 0;
        }

        if (id == IDC_AGENT_BTN_CHAT && !g_isElevated) {
            ShowAgentChatWindow();
            return 0;
        }
        break;
    }

    case WM_APP + 10: {
        std::string* pMsg = (std::string*)lParam;
        if (pMsg) {
            if (!g_hAgentChatWnd) {
                ShowAgentChatWindow();
            }
            if (g_hAgentChatList) {
                rc::chatui::AddMessage(g_hAgentChatList, rc::chatui::MsgKind::Incoming, "Viewer", *pMsg);
            }
            delete pMsg;
        }
        return 0;
    }

    case kAgentWorkerDone:
        if (g_hAgentThread) {
            WaitForSingleObject(g_hAgentThread, INFINITE);
            CloseHandle(g_hAgentThread);
            g_hAgentThread = nullptr;
        }
        delete g_pGuiAgentServer;
        g_pGuiAgentServer = nullptr;
        g_agentRunning = false;
        if (g_closeAfterStop) {
            DestroyWindow(hwnd);
        } else {
            SetWindowTextA(g_hAgentStatusLabel, "Status: Stopped");
            SetWindowTextA(g_hAgentBtnStart, "Start sharing");
            EnableWindow(g_hAgentBtnStart, TRUE);
            EnableWindow(g_hAgentBtnDisc, FALSE);
            if (g_isElevated) EnableWindow(g_hViewerIPEdit, TRUE);
            EnableWindow(g_hAgentPortEdit, TRUE);
            EnableWindow(g_hAgentScaleCombo, TRUE);
            RefreshMonitorChoices();
            EnableWindow(g_hAgentMonitorCombo, TRUE);
            EnableWindow(g_hAgentPassEdit, TRUE);
        }
        return 0;

    case WM_CLOSE:
        if (g_pGuiAgentServer) {
            g_closeAfterStop = true;
            g_pGuiAgentServer->RequestStop("Host window closed.");
            EnableWindow(g_hAgentBtnStart, FALSE);
            EnableWindow(g_hAgentBtnDisc, FALSE);
            SetWindowTextA(g_hAgentStatusLabel, "Stopping... Dismiss any pending approval prompt.");
        } else {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_WTSSESSION_CHANGE:
        if (IsSessionEndEvent(wParam)) {
            g_sessionEndEpoch.fetch_add(1);
            if (g_pGuiAgentServer) g_pGuiAgentServer->NotifySessionLocked("Windows session locked or ended. Local unlock is required before reconnecting.");
        }
        return 0;
    case WM_ENDSESSION:
        if (wParam != 0) {
            g_sessionEndEpoch.fetch_add(1);
            if (g_pGuiAgentServer) g_pGuiAgentServer->NotifySessionLocked("Windows is signing out or shutting down.");
        }
        break;
    case WM_DESTROY:
        UnregisterSessionMonitor(hwnd);
#ifdef RC_WEBVIEW_UI
        KillTimer(hwnd,kHostWebTimer);
        if(g_hostWeb){g_hostWeb->close();g_hostWeb.reset();}
        g_hostWebLast.clear();
#endif
        KillTimer(hwnd,kHostNativeTimer);
        for(auto font:{g_hostTitle,g_hostFont,g_hostLabelFont,g_hostSmallFont,g_hostMonoFont,g_hostButtonFont})if(font)DeleteObject(font);
        g_hostTitle=g_hostFont=g_hostLabelFont=g_hostSmallFont=g_hostMonoFont=g_hostButtonFont=nullptr;
        for(auto h:g_hostPrivateFonts)RemoveFontMemResourceEx(h);g_hostPrivateFonts.clear();
        if(g_hostBackground){DeleteObject(g_hostBackground);g_hostBackground=nullptr;}
        if(g_hostCardBrush){DeleteObject(g_hostCardBrush);g_hostCardBrush=nullptr;}
        if(g_hostBadgeBrush){DeleteObject(g_hostBadgeBrush);g_hostBadgeBrush=nullptr;}
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void ShowGuiAgentDashboard() {
    HINSTANCE hInstance = GetModuleHandle(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc = GuiAgentProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "RCAgentDashboardClass";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    RegisterClassA(&wc);

    const RECT outer=NativeHostWindowBounds();g_nativeHostBounds=outer;
    const int winW=outer.right-outer.left,winH=outer.bottom-outer.top;
    const int posX=outer.left,posY=outer.top;

    HWND hwnd = CreateWindowA(
        wc.lpszClassName,
        g_isElevated ? "Remote Expert Administrator Host" : "Remote Expert Host",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
        posX, posY, winW, winH,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!hwnd) return;
    g_hAgentWnd = hwnd;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
#ifdef RC_WEBVIEW_UI
    const HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(SUCCEEDED(com)&&!g_isElevated){
        g_hostWeb=std::make_shared<rcweb::Panel>(hwnd,rcweb::hostHtml(),[hwnd](const auto& fields){HostWebMessage(hwnd,fields);});
        g_hostWebStart=GetTickCount64();
        if(g_hostWeb->start())SetTimer(hwnd,kHostWebTimer,200,nullptr);else {g_hostWeb.reset();NetworkHelper::LogConnectionEvent("Host HTML interface could not start; using native controls.");}
    }
#endif
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
#ifdef RC_WEBVIEW_UI
    if(SUCCEEDED(com))CoUninitialize();
#endif
}

// ============================================================================
// MAIN ENTRY POINT
// ============================================================================

#ifdef RC_QT_UI
static int RunQtHostDashboard() {
    int argc = 1;
    char arg0[] = "rc_agent";
    char* argv[] = { arg0, nullptr };
    QGuiApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("Remote Expert Host"));

    const QStringList fontPaths = {
        QStringLiteral(":/assets/fonts/InstrumentSans-Regular.ttf"),
        QStringLiteral(":/assets/fonts/InstrumentSans-Medium.ttf"),
        QStringLiteral(":/assets/fonts/InstrumentSans-SemiBold.ttf"),
        QStringLiteral(":/assets/fonts/RedHatDisplay-SemiBold.ttf"),
        QStringLiteral(":/assets/fonts/RedHatDisplay-Bold.ttf"),
        QStringLiteral(":/assets/fonts/SourceCodePro-VF.ttf"),
        QStringLiteral(":/assets/fonts/MaterialSymbolsOutlined.ttf")
    };
    for (const auto& fp : fontPaths) {
        QFontDatabase::addApplicationFont(fp);
    }

    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qml"));
    engine.loadFromModule("App", "HostWindow");
    if (engine.rootObjects().isEmpty()) {
        MessageBoxA(nullptr, "Could not load the Remote Expert QML interface.", "Remote Expert Host", MB_OK | MB_ICONERROR);
        return 1;
    }

    auto* hostWin = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (!hostWin) return 1;

    hostWin->setProperty("liveMode", true);
    hostWin->setProperty("isAdminMode", g_isElevated);
    hostWin->setProperty("chatEnabled", !g_isElevated);
    hostWin->setProperty("filesEnabled", !g_isElevated);
    hostWin->setProperty("qualitiesModel", QStringList{
        QStringLiteral("Low (25%)"),
        QStringLiteral("Medium (50%)"),
        QStringLiteral("High (75%)"),
        QStringLiteral("Native (100%)")
    });
    hostWin->setProperty("qualityIndex", 1);
    hostWin->setProperty("statusText", g_isElevated
        ? QStringLiteral("Administrator mode: enter the verified viewer private IPv4.")
        : QStringLiteral("Ready to share. Choose a display and start."));
    hostWin->setProperty("badgeText", QStringLiteral("Ready"));

    QString lastStatusText;
    bool stopping = false;
    QQuickWindow* chatWin = nullptr;
    rc::qtui::AgentBridge bridge(&app);

    auto refreshAddresses = [&]() {
        g_localAddresses = rc::host_ui::localAddresses();
        QVariantList list;
        for (const auto& row : g_localAddresses) {
            std::wstring lower = row.adapter;
            for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
            QString icon = QStringLiteral("lan");
            if (lower.find(L"tailscale") != std::wstring::npos) icon = QStringLiteral("vpn_lock");
            else if (lower.find(L"wi-fi") != std::wstring::npos || lower.find(L"wifi") != std::wstring::npos) icon = QStringLiteral("wifi");
            QVariantMap item;
            item.insert(QStringLiteral("name"), QString::fromStdWString(row.adapter));
            item.insert(QStringLiteral("ip"), QString::fromStdWString(row.ipv4));
            item.insert(QStringLiteral("icon"), icon);
            list.push_back(item);
        }
        hostWin->setProperty("addressesModel", list);
    };

    auto refreshMonitors = [&]() {
        g_monitors = ReadHostMonitors();
        QStringList list;
        int primaryIdx = 0;
        for (size_t i = 0; i < g_monitors.size(); ++i) {
            const auto& m = g_monitors[i];
            if (m.primary) primaryIdx = static_cast<int>(i);
            const std::string label = std::string(m.primary ? "Primary - " : "Display - ") +
                m.device + " (" + std::to_string(m.rect.w) + " x " + std::to_string(m.rect.h) + ")";
            list.push_back(QString::fromLocal8Bit(label.c_str()));
        }
        hostWin->setProperty("monitorsModel", list);
        hostWin->setProperty("monitorIndex", primaryIdx);
    };

    auto syncBadge = [&](const QString& status) {
        lastStatusText = status;
        const bool isConn = g_agentRunning && status.startsWith(QStringLiteral("Connected:"));
        hostWin->setProperty("statusText", status);
        hostWin->setProperty("isSharing", g_agentRunning);
        hostWin->setProperty("isStopping", stopping);
        hostWin->setProperty("isConnected", isConn);
        hostWin->setProperty("canDisconnect", g_agentRunning && !stopping);
        hostWin->setProperty("badgeText", !g_agentRunning ? QStringLiteral("Ready")
            : stopping ? QStringLiteral("Stopping")
            : isConn ? QStringLiteral("Connected")
            : QStringLiteral("Sharing"));
    };

    auto ensureChatWindow = [&]() -> QQuickWindow* {
        if (chatWin) {
            chatWin->show();
            chatWin->raise();
            chatWin->requestActivate();
            return chatWin;
        }
        const int before = engine.rootObjects().size();
        engine.loadFromModule("App", "ChatWindow");
        if (engine.rootObjects().size() <= before) return nullptr;
        chatWin = qobject_cast<QQuickWindow*>(engine.rootObjects().last());
        if (!chatWin) return nullptr;
        chatWin->setProperty("liveMode", true);
        chatWin->setProperty("peerName", QStringLiteral("Viewer"));
        QMetaObject::invokeMethod(chatWin, "addSystemMessage",
                                  Q_ARG(QVariant, QVariant(QStringLiteral("Encrypted chat ready. Messages are end-to-end encrypted."))));
        QObject::connect(chatWin, SIGNAL(sendMessageRequested(QString)), &bridge, SLOT(sendChat(QString)));
        QObject::connect(chatWin, &QObject::destroyed, &app, [&]() { chatWin = nullptr; });
        chatWin->show();
        chatWin->raise();
        chatWin->requestActivate();
        return chatWin;
    };

    g_qtStatusSink = [&](const std::string& text) {
        const QString qs = QString::fromLocal8Bit(text.c_str());
        QMetaObject::invokeMethod(&app, [&, qs]() { syncBadge(qs); }, Qt::QueuedConnection);
    };

    g_qtChatSink = [&](const std::string& text) {
        const QString qs = QString::fromUtf8(text.c_str(), static_cast<int>(text.size()));
        QMetaObject::invokeMethod(&app, [&, qs]() {
            if (QQuickWindow* cw = ensureChatWindow()) {
                QMetaObject::invokeMethod(cw, "receiveIncomingMessage",
                                          Q_ARG(QVariant, QVariant(QStringLiteral("Viewer"))),
                                          Q_ARG(QVariant, QVariant(qs)));
            }
        }, Qt::QueuedConnection);
    };

    g_qtWorkerDoneSink = [&]() {
        QMetaObject::invokeMethod(&app, [&]() {
            if (g_hAgentThread) {
                WaitForSingleObject(g_hAgentThread, INFINITE);
                CloseHandle(g_hAgentThread);
                g_hAgentThread = nullptr;
            }
            delete g_pGuiAgentServer;
            g_pGuiAgentServer = nullptr;
            g_agentRunning = false;
            stopping = false;
            if (g_closeAfterStop) {
                app.quit();
            } else {
                refreshMonitors();
                syncBadge(QStringLiteral("Status: Stopped"));
            }
        }, Qt::QueuedConnection);
    };

    bridge.onStartStop = [&](const QString& portStr, const QString& passOrIp, int qualityIdx, int monitorIdx) {
        if (!g_agentRunning) {
            const auto port = rc::parsePort(portStr.toStdString());
            if (!port) {
                MessageBoxA(reinterpret_cast<HWND>(hostWin->winId()), "Enter a port from 1 to 65535.", "Remote Expert Host", MB_OK | MB_ICONWARNING);
                return;
            }
            g_config.port = *port;
            if (g_isElevated) {
                const auto viewer = rc::trimEndpoint(passOrIp.toStdString());
                if (!rc::isPrivateViewerAddress(viewer)) {
                    MessageBoxA(reinterpret_cast<HWND>(hostWin->winId()),
                                "Enter the viewer PC's private IPv4 address (for example, 192.168.1.20).",
                                "Administrator Host", MB_OK | MB_ICONWARNING);
                    return;
                }
                g_config.allowedAdminViewerIP = std::string(viewer);
            } else {
                g_config.sessionPassword = passOrIp.toLocal8Bit().toStdString();
            }
            switch (qualityIdx) {
            case 0: g_config.captureScale = 0.25f; break;
            case 1: g_config.captureScale = 0.50f; break;
            case 2: g_config.captureScale = 0.75f; break;
            case 3: g_config.captureScale = 1.00f; break;
            default: g_config.captureScale = 0.50f; break;
            }
            if (monitorIdx < 0 || static_cast<size_t>(monitorIdx) >= g_monitors.size() ||
                !MonitorStillSelected(g_monitors[static_cast<size_t>(monitorIdx)])) {
                refreshMonitors();
                syncBadge(QStringLiteral("Please select an available display first."));
                return;
            }
            g_config.monitorDevice = g_monitors[static_cast<size_t>(monitorIdx)].device;
            g_config.deviceId = DeviceID::Generate();

            g_pGuiAgentServer = new AgentServer();
            if (g_pGuiAgentServer->Start(g_config)) {
                g_hAgentThread = CreateThread(nullptr, 0, AgentWorkerThreadProc, g_pGuiAgentServer, 0, nullptr);
                if (!g_hAgentThread) {
                    delete g_pGuiAgentServer;
                    g_pGuiAgentServer = nullptr;
                    syncBadge(QStringLiteral("Could not start the host listener."));
                    return;
                }
                g_agentRunning = true;
                stopping = false;
                syncBadge(QStringLiteral("Ready on port %1. Choose an address below.").arg(g_config.port));
            } else {
                delete g_pGuiAgentServer;
                g_pGuiAgentServer = nullptr;
                syncBadge(QStringLiteral("Could not start sharing. Check port and monitor."));
                MessageBoxA(reinterpret_cast<HWND>(hostWin->winId()),
                            "Failed to bind port. Check if another instance is running.", "Agent Error", MB_ICONERROR);
            }
        } else {
            stopping = true;
            syncBadge(QStringLiteral("Stopping... Dismiss any pending approval prompt."));
            if (g_pGuiAgentServer) g_pGuiAgentServer->RequestStop("Host Stop sharing button clicked.");
        }
    };

    bridge.onDisconnect = [&]() {
        if (g_pGuiAgentServer) g_pGuiAgentServer->DisconnectClient("Host Disconnect viewer button clicked.");
    };
    bridge.onRefresh = [&]() {
        if (!g_agentRunning) refreshMonitors();
        refreshAddresses();
    };
    bridge.onCopyIp = [&](const QString& ip) {
        if (QClipboard* cb = QGuiApplication::clipboard()) cb->setText(ip);
    };
    bridge.onOpenFiles = [&]() {
        if (g_isElevated) return;
        CreateDirectoryA("received_files", nullptr);
        if (reinterpret_cast<INT_PTR>(ShellExecuteA(reinterpret_cast<HWND>(hostWin->winId()), "open", "received_files", nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
            MessageBoxA(reinterpret_cast<HWND>(hostWin->winId()), "Unable to open the received files folder.", "Remote Expert", MB_OK | MB_ICONWARNING);
        }
    };
    bridge.onOpenChat = [&]() {
        if (!g_isElevated) ensureChatWindow();
    };
    bridge.onSendChat = [&](const QString& text) {
        if (g_pGuiAgentServer) g_pGuiAgentServer->SendChatMessage(text.toUtf8().toStdString());
    };

    QObject::connect(hostWin, SIGNAL(startStopRequested(QString,QString,int,int)), &bridge, SLOT(startStop(QString,QString,int,int)));
    QObject::connect(hostWin, SIGNAL(disconnectViewerRequested()), &bridge, SLOT(disconnectViewer()));
    QObject::connect(hostWin, SIGNAL(refreshRequested()), &bridge, SLOT(refresh()));
    QObject::connect(hostWin, SIGNAL(copyIpRequested(QString)), &bridge, SLOT(copyIp(QString)));
    QObject::connect(hostWin, SIGNAL(receivedFilesRequested()), &bridge, SLOT(openReceivedFiles()));
    QObject::connect(hostWin, SIGNAL(chatRequested()), &bridge, SLOT(openChat()));

    QObject::connect(hostWin, &QWindow::visibleChanged, &app, [&](bool visible) {
        if (!visible) {
            if (g_pGuiAgentServer) {
                g_closeAfterStop = true;
                stopping = true;
                g_pGuiAgentServer->RequestStop("Host window closed.");
            } else {
                app.quit();
            }
        }
    });

    refreshMonitors();
    refreshAddresses();
    const int rcCode = app.exec();
    g_qtStatusSink = nullptr;
    g_qtChatSink = nullptr;
    g_qtWorkerDoneSink = nullptr;
    return rcCode;
}
#endif

static rc::d2d::HostUi g_d2dHost;
static rc::d2d::ChatWindowUi g_d2dChat;

using AdapterRows=std::vector<rc::host_ui::LocalAddress>;
static std::shared_ptr<rc::startup::DeferredRead<AdapterRows>> g_startupAddresses;
static constexpr UINT_PTR kStartupAdapterTimer=1901;
static void ApplyD2DHostAddresses(AdapterRows rows) {
    g_localAddresses = std::move(rows);
    std::wstring prevIp;
    if (g_d2dHost.selectedAddr >= 0 && g_d2dHost.selectedAddr < static_cast<int>(g_d2dHost.addresses.size()))
        prevIp = g_d2dHost.addresses[g_d2dHost.selectedAddr].ip;
    g_d2dHost.addresses.clear();
    int sel = 0;
    for (size_t i = 0; i < g_localAddresses.size(); ++i) {
        const auto& row = g_localAddresses[i];
        std::wstring lower = row.adapter;
        for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
        const wchar_t* glyph = lower.find(L"tailscale") != std::wstring::npos ? rc::iconfonts::glyph::vpnLock
                             : (lower.find(L"wi-fi") != std::wstring::npos || lower.find(L"wifi") != std::wstring::npos)
                                   ? rc::iconfonts::glyph::wifi
                                   : rc::iconfonts::glyph::lan;
        g_d2dHost.addresses.push_back({ row.adapter, row.ipv4, glyph });
        if (!prevIp.empty() && row.ipv4 == prevIp) sel = static_cast<int>(i);
    }
    g_d2dHost.selectedAddr = g_d2dHost.addresses.empty() ? -1 : sel;
}

static void SyncD2DHostAddresses() {
    if(g_startupAddresses||!g_d2dHost.hwnd)return;
    g_d2dHost.addressesLoading=true;
    rc::startup::trace.mark("Local adapter lookup queued");
    g_startupAddresses=rc::startup::readAsync<AdapterRows>([]{return rc::host_ui::localAddresses();});
    if(!SetTimer(g_d2dHost.hwnd,kStartupAdapterTimer,75,nullptr)){
        g_startupAddresses.reset();g_d2dHost.addressesLoading=false;
    }
    InvalidateRect(g_d2dHost.hwnd,nullptr,FALSE);
}

static void SyncD2DHostMonitors() {
    g_monitors = ReadHostMonitors();
    g_d2dHost.monitors.clear();
    int sel = 0;
    for (size_t i = 0; i < g_monitors.size(); ++i) {
        const auto& m = g_monitors[i];
        if (m.primary) sel = static_cast<int>(i);
        std::string label = std::string(m.primary ? "Primary - " : "Display - ") +
            m.device + " (" + std::to_string(m.rect.w) + " x " + std::to_string(m.rect.h) + ")";
        g_d2dHost.monitors.push_back(rc::d2d::Utf8ToWide(label));
    }
    g_d2dHost.monitorIdx = sel;
}

static void SyncD2DHostBadge(const std::wstring& status) {
    g_d2dHost.statusText = status;
    g_d2dHost.isSharing = g_agentRunning;
    const bool isPaused = status.rfind(L"Paused:", 0) == 0;
    g_d2dHost.isConnected = g_agentRunning && (status.rfind(L"Connected:", 0) == 0 || isPaused);
    g_d2dHost.badgeText = !g_agentRunning ? L"Ready"
        : g_d2dHost.isStopping ? L"Stopping"
        : isPaused ? L"Paused"
        : g_d2dHost.isConnected ? L"Connected"
        : L"Sharing";
    if (g_d2dHost.hwnd) {
        g_d2dHost.LayoutEdits();
        InvalidateRect(g_d2dHost.hwnd, nullptr, FALSE);
    }
}

static LRESULT CALLBACK D2DAgentChatProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g_d2dChat.hwnd = hwnd;
        g_d2dChat.peerName = L"Viewer";
        g_d2dChat.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                                         0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        if (g_d2dChat.edit) {
            SendMessageW(g_d2dChat.edit, EM_SETLIMITTEXT, 511, 0);
            SendMessageW(g_d2dChat.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Type a message..."));
            rc::d2d::HookEnter(g_d2dChat.edit, rc::d2d::ChatWindowUi::kCmdSend);
        }
        g_d2dChat.list.items.clear();
        g_d2dChat.list.Add(rc::d2d::MsgKind::System, "System", "Encrypted chat ready. Messages are end-to-end encrypted.");
        g_d2dChat.onSend = [](const std::string& utf8) {
            if (g_pGuiAgentServer) g_pGuiAgentServer->SendChatMessage(utf8);
        };
        g_d2dChat.Layout();
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(hwnd, &ps);
        g_d2dChat.Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        g_d2dChat.Layout();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        const float s = rc::d2d::WindowScale(hwnd);
        reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = { static_cast<LONG>(320 * s), static_cast<LONG>(420 * s) };
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!g_d2dChat.trackingLeave) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_d2dChat.trackingLeave = true;
        }
        const float s = rc::d2d::WindowScale(hwnd);
        const bool hov = rc::d2d::Hit(g_d2dChat.sendRect, GET_X_LPARAM(lParam) / s, GET_Y_LPARAM(lParam) / s);
        if (hov != g_d2dChat.hoverSend) { g_d2dChat.hoverSend = hov; InvalidateRect(hwnd, nullptr, FALSE); }
        if (hov) SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
        return 0;
    }
    case WM_MOUSELEAVE:
        g_d2dChat.trackingLeave = false;
        if (g_d2dChat.hoverSend || g_d2dChat.pressSend) {
            g_d2dChat.hoverSend = g_d2dChat.pressSend = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const float s = rc::d2d::WindowScale(hwnd);
        if (rc::d2d::Hit(g_d2dChat.sendRect, GET_X_LPARAM(lParam) / s, GET_Y_LPARAM(lParam) / s)) {
            g_d2dChat.pressSend = true;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_d2dChat.pressSend) {
            g_d2dChat.pressSend = false;
            ReleaseCapture();
            const float s = rc::d2d::WindowScale(hwnd);
            if (rc::d2d::Hit(g_d2dChat.sendRect, GET_X_LPARAM(lParam) / s, GET_Y_LPARAM(lParam) / s)) {
                g_d2dChat.SendCurrent();
            } else {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_MOUSEWHEEL: {
        const float viewH = g_d2dChat.listArea.bottom - g_d2dChat.listArea.top;
        g_d2dChat.list.Wheel(static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)), viewH);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetBkColor(reinterpret_cast<HDC>(wParam), RGB(255, 255, 255));
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(24, 28, 29));
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    case WM_COMMAND:
        if (LOWORD(wParam) == rc::d2d::ChatWindowUi::kCmdSend) { g_d2dChat.SendCurrent(); return 0; }
        if (reinterpret_cast<HWND>(lParam) == g_d2dChat.edit &&
            (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_CLOSE:
        g_d2dChat.Cleanup();
        g_d2dChat.hwnd = nullptr;
        g_d2dChat.edit = nullptr;
        g_hAgentChatWnd = nullptr;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowD2DAgentChat() {
    if (g_hAgentChatWnd) { SetForegroundWindow(g_hAgentChatWnd); return; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = D2DAgentChatProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"RCD2DAgentChat";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);
        reg = true;
    }
    const float s = rc::d2d::WindowScale(g_hAgentWnd);
    constexpr DWORD chatStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT outer{ 0, 0, static_cast<LONG>(380 * s), static_cast<LONG>(560 * s) };
    AdjustWindowRectEx(&outer, chatStyle, FALSE, 0);
    g_hAgentChatWnd = CreateWindowExW(0, L"RCD2DAgentChat", L"Session chat - Remote Expert",
                                      chatStyle,
                                      CW_USEDEFAULT, CW_USEDEFAULT,
                                      outer.right - outer.left, outer.bottom - outer.top,
                                      g_hAgentWnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_hAgentChatWnd) {
        ShowWindow(g_hAgentChatWnd, SW_SHOW);
        UpdateWindow(g_hAgentChatWnd);
    }
}

static constexpr wchar_t kAdminIpKey[]=L"Software\\RemoteExpert";
static constexpr wchar_t kAdminIpValue[]=L"AllowedViewerIPv4";
struct AdminIpRecord {
    uint32_t version=1,count=0;
    char ip[rc::maxViewerAddresses][16]{};
};
static std::vector<std::string> ReadAdminIps() {
    AdminIpRecord r{}; DWORD size=sizeof(r);
    if(RegGetValueW(HKEY_CURRENT_USER,kAdminIpKey,kAdminIpValue,RRF_RT_REG_BINARY,nullptr,&r,&size)!=ERROR_SUCCESS ||
       size!=sizeof(r)||r.version!=1||r.count>rc::maxViewerAddresses) return {};
    std::vector<std::string> ips;
    for(uint32_t i=0;i<r.count;++i) {
        const auto* end=static_cast<const char*>(memchr(r.ip[i],0,sizeof(r.ip[i])));
        if(!end)return {};
        ips.emplace_back(r.ip[i],size_t(end-r.ip[i]));
    }
    return rc::validViewerAddresses(ips)?ips:std::vector<std::string>{};
}
static bool SaveAdminIps(const std::vector<std::string>& ips) {
    if(!rc::validViewerAddresses(ips))return false;
    AdminIpRecord r{};r.count=static_cast<uint32_t>(ips.size());
    for(size_t i=0;i<ips.size();++i)memcpy(r.ip[i],ips[i].data(),ips[i].size());
    HKEY key=nullptr;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,kAdminIpKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)return false;
    const LONG result=RegSetValueExW(key,kAdminIpValue,0,REG_BINARY,reinterpret_cast<const BYTE*>(&r),sizeof(r));
    RegCloseKey(key);return result==ERROR_SUCCESS;
}
static void SyncAdminIps() {
    g_d2dHost.trustedIps.clear();
    for(const auto& ip:ReadAdminIps())g_d2dHost.trustedIps.emplace_back(ip.begin(),ip.end());
    g_d2dHost.editingTrust=-1;
    g_d2dHost.trustScroll=std::clamp(g_d2dHost.trustScroll,0,std::max(0,int(g_d2dHost.trustedIps.size())-2));
    if(g_d2dHost.editTrust)SetWindowTextW(g_d2dHost.editTrust,L"");
    InvalidateRect(g_d2dHost.hwnd,nullptr,FALSE);
}
static void ChangeAdminIps(HWND hwnd,int command,int index) {
    // Settings may be changed only while sharing is stopped.
    if(!g_isElevated||g_agentRunning||g_d2dHost.isSharing)return;
    std::vector<std::string> ips;
    for(const auto& ip:g_d2dHost.trustedIps)ips.emplace_back(ip.begin(),ip.end());
    if(command==1) {
        if(index<0||size_t(index)>=ips.size())return;
        g_d2dHost.editingTrust=index;
        SetWindowTextW(g_d2dHost.editTrust,g_d2dHost.trustedIps[index].c_str());
        SetFocus(g_d2dHost.editTrust);SendMessageW(g_d2dHost.editTrust,EM_SETSEL,0,-1);
        InvalidateRect(hwnd,nullptr,FALSE);return;
    }
    if(command==2) {
        if(index<0||size_t(index)>=ips.size())return;
        if(MessageBoxW(hwnd,L"Remove this address from the administrator allowlist?",L"Remove saved IP",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
        ips.erase(ips.begin()+index);
    }else {
        wchar_t buf[32]{};GetWindowTextW(g_d2dHost.editTrust,buf,32);
        std::string ip;for(auto ch:std::wstring(buf))ip.push_back(ch<128?char(ch):'?');
        ip=std::string(rc::trimEndpoint(ip));
        if(!rc::isAllowedViewerAddress(ip)){
            MessageBoxW(hwnd,L"Enter a single LAN or Tailscale IPv4 address. Public IPs, ranges and hostnames are not permitted.",L"Invalid viewer IP",MB_OK|MB_ICONWARNING);return;
        }
        const int editing=g_d2dHost.editingTrust;
        if(editing>=0&&size_t(editing)<ips.size())ips[editing]=ip;
        else ips.push_back(ip);
        if(!rc::validViewerAddresses(ips)){
            MessageBoxW(hwnd,L"Address already saved, or list limit of 32 reached.",L"Viewer IP list",MB_OK|MB_ICONWARNING);return;
        }
    }
    if(!SaveAdminIps(ips)){MessageBoxW(hwnd,L"Could not save addresses. No change applied.",L"Remote Expert",MB_OK|MB_ICONWARNING);return;}
    SyncAdminIps();
    if(command==0){g_d2dHost.trustScroll=std::max(0,int(g_d2dHost.trustedIps.size())-2);InvalidateRect(hwnd,nullptr,FALSE);}
}
static constexpr UINT kSignInLaunchMenu=0xE100,kTrustedSignInMenu=0xE120,kRevokeTrustMenu=0xE130,kSoftwareVideoMenu=0xE140,kOpenAdminMenu=0xE150,kOpenLogMenu=0xE170,kOpenUnattendedMenu=0xE180;
static constexpr UINT kLaunchTrustedProfile=WM_APP+35;
static constexpr UINT kOpenUnattendedMsg=WM_APP+36;
static constexpr UINT_PTR kServiceStatusTimer=905;
static bool g_trustedSignInRequested=false,g_launchingTrustedProfile=false,g_unattendedSetupRequested=false;
#pragma pack(push,1)
struct TrustedStartupProfile {
    uint32_t version=1;
    uint16_t port=0;
    uint8_t quality=0;
    char monitor[32]{},password[64]{};
    int32_t x=0,y=0,w=0,h=0;
    ~TrustedStartupProfile(){SecureZeroMemory(password,sizeof(password));}
};
#pragma pack(pop)
static_assert(sizeof(TrustedStartupProfile)==119,"Credential profile layout");
static bool ReadTrustedStartup(TrustedStartupProfile& p){
    if(!rc::trust::store::read(rc::trust::store::startupName,&p,sizeof(p)))return false;
    const auto* pe=static_cast<const char*>(memchr(p.password,0,sizeof(p.password)));
    const auto* me=static_cast<const char*>(memchr(p.monitor,0,sizeof(p.monitor)));
    return p.version==1 && p.port && p.quality<4 && me && me!=p.monitor && pe && pe-p.password>=12;
}
static bool SaveTrustedStartup(){
    if(g_isElevated||!g_agentRunning||!g_pGuiAgentServer||!g_pGuiAgentServer->IdleForHostSettings()||!InteractiveDesktopActive()||g_config.sessionPassword.size()<12||g_config.sessionPassword.size()>63||!rc::trust::store::hasViewers())return false;
    if(g_d2dHost.monitorIdx<0||size_t(g_d2dHost.monitorIdx)>=g_monitors.size())return false;
    const auto& monitor=g_monitors[size_t(g_d2dHost.monitorIdx)];if(!MonitorStillSelected(monitor)||monitor.device.size()>=32)return false;
    TrustedStartupProfile p{};p.port=g_config.port;p.quality=static_cast<uint8_t>(g_d2dHost.qualityIdx);
    memcpy(p.monitor,monitor.device.data(),monitor.device.size());memcpy(p.password,g_config.sessionPassword.data(),g_config.sessionPassword.size());
    p.x=monitor.rect.x;p.y=monitor.rect.y;p.w=monitor.rect.w;p.h=monitor.rect.h;
    if(!rc::trust::store::write(rc::trust::store::startupName,&p,sizeof(p)))return false;
    if(!rc::signin::setEnabled(true,true)){rc::trust::store::remove(rc::trust::store::startupName);return false;}return true;
}
static void ApplyTrustedStartup(HWND hwnd){
    TrustedStartupProfile p{};
    if(g_isElevated||!InteractiveDesktopActive()||!ReadTrustedStartup(p)||!rc::trust::store::hasViewers()){
        SyncD2DHostBadge(L"Trusted startup not ready. Start sharing manually.");return;
    }
    const auto it=std::find_if(g_monitors.begin(),g_monitors.end(),[&](const HostMonitor&m){return m.device==p.monitor&&m.rect.x==p.x&&m.rect.y==p.y&&m.rect.w==p.w&&m.rect.h==p.h&&MonitorStillSelected(m);});
    if(it==g_monitors.end()){SyncD2DHostBadge(L"Selected display changed. Review and start manually.");return;}
    wchar_t pass[128]{};if(MultiByteToWideChar(CP_ACP,MB_ERR_INVALID_CHARS,p.password,-1,pass,128)<=0)return;
    g_d2dHost.qualityIdx=p.quality;g_d2dHost.monitorIdx=int(std::distance(g_monitors.begin(),it));
    SetWindowTextW(g_d2dHost.editPort,std::to_wstring(p.port).c_str());
    g_launchingTrustedProfile=true;
    g_d2dHost.cb.onStartStop(std::to_wstring(p.port),pass,p.quality,g_d2dHost.monitorIdx);
    g_launchingTrustedProfile=false;SecureZeroMemory(pass,sizeof(pass));
    if(g_agentRunning&&!g_d2dHost.isConnected)SyncD2DHostBadge(L"Trusted viewers only. Stop sharing at any time.");
}
static void OpenAdminHost(HWND hwnd){
    if(g_isElevated||g_agentRunning)return;
    wchar_t exe[32768]{};DWORD n=GetModuleFileNameW(nullptr,exe,static_cast<DWORD>(std::size(exe)));
    if(!n||n>=std::size(exe)){MessageBoxW(hwnd,L"Unable to locate the host executable.",L"Remote Expert",MB_OK|MB_ICONWARNING);return;}
    if(MessageBoxW(hwnd,L"Open the same Remote Expert host as administrator? Windows will request local UAC consent. Elevated sessions require a saved viewer IP, password and approval each time. Unattended normal sharing is not enabled in administrator mode.",L"Administrator mode",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
    SHELLEXECUTEINFOW launch{};launch.cbSize=sizeof(launch);launch.hwnd=hwnd;launch.lpVerb=L"runas";launch.lpFile=exe;launch.nShow=SW_SHOWNORMAL;
    if(ShellExecuteExW(&launch))PostMessageW(hwnd,WM_CLOSE,0,0);
    else MessageBoxW(hwnd,L"Administrator mode wasn't opened. Windows may have declined elevation.",L"Remote Expert",MB_OK|MB_ICONINFORMATION);
}
static void ShowTrustedGuide(HWND hwnd){
    if(g_isElevated)return;
    DWORD count=0;const bool read=rc::trust::store::enumerate(rc::trust::store::hostPrefix,count);
    std::wstring info=read?L"Enrolled devices: "+std::to_wstring(count):L"Could not read the saved trust list.";
    info+=L"\n\nStart normal sharing with a session password of at least 12 characters. On the first connection, compare the viewer's fingerprint and choose Trust this viewer once. Future connections from that verified device still require the password, but need no local click while Windows is signed in. File tools, clipboard sync, chat and admin access are unavailable for automatically trusted sessions. A protected UAC prompt pauses the session until completed locally; Windows lock or sign-out ends the session.";
    TASKDIALOG_BUTTON buttons[]={{100,L"Trusted sharing at sign-in"},{101,L"Revoke all trusted viewers"},{IDCANCEL,L"Close"}};
    TASKDIALOGCONFIG d{};d.cbSize=sizeof(d);d.hwndParent=hwnd;d.dwFlags=TDF_ALLOW_DIALOG_CANCELLATION;
    d.pszWindowTitle=L"Trusted devices";d.pszMainInstruction=L"One-time device enrollment";d.pszContent=info.c_str();d.pButtons=buttons;d.cButtons=3;d.nDefaultButton=IDCANCEL;
    int choice=IDCANCEL;if(SUCCEEDED(TaskDialogIndirect(&d,&choice,nullptr,nullptr))){
        if(choice==100)PostMessageW(hwnd,WM_SYSCOMMAND,kTrustedSignInMenu,0);
        if(choice==101)PostMessageW(hwnd,WM_SYSCOMMAND,kRevokeTrustMenu,0);
    }
}

static void SyncUnattendedStatus(HWND hwnd) {
    rc::svc::ServiceRuntimeStatus st{};
    rc::svc::queryServiceRuntimeStatus(st);
    const bool changed = (g_d2dHost.unattendedInstalled != st.installed) ||
                         (g_d2dHost.unattendedRunning != st.running) ||
                         (g_d2dHost.unattendedConfigured != st.configured) ||
                         (g_d2dHost.unattendedRequireTrusted != st.requireTrusted) ||
                         (g_d2dHost.unattendedPort != static_cast<int>(st.port)) ||
                         (g_d2dHost.unattendedEnrolledCount != static_cast<int>(st.enrolledCount));
    g_d2dHost.unattendedInstalled = st.installed;
    g_d2dHost.unattendedRunning = st.running;
    g_d2dHost.unattendedConfigured = st.configured;
    g_d2dHost.unattendedRequireTrusted = st.requireTrusted;
    g_d2dHost.unattendedPort = static_cast<int>(st.port);
    g_d2dHost.unattendedEnrolledCount = static_cast<int>(st.enrolledCount);
    if (changed && hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

namespace unattended_ui {
struct EnrollState {
    std::atomic<bool> active{false};
    std::atomic<bool> cancel{false};
    std::mutex mutex;
    std::wstring status;
    std::wstring code;
    HWND target = nullptr;
    HANDLE pipe = INVALID_HANDLE_VALUE;
};

static std::shared_ptr<EnrollState> g_enroll;
static constexpr UINT kMsgEnrollCode = WM_APP + 51;
static constexpr UINT kMsgEnrollDone = WM_APP + 52;

static std::wstring ReadText(HWND ctrl) {
    if (!ctrl) return {};
    const int len = GetWindowTextLengthW(ctrl);
    std::wstring s(len > 0 ? len + 1 : 1, L'\0');
    if (len > 0) GetWindowTextW(ctrl, s.data(), len + 1);
    s.resize(wcslen(s.c_str()));
    return s;
}

static std::string ToUtf8Ascii(const std::wstring& ws) {
    int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

static void SetBanner(HWND hwnd, const std::wstring& text, bool highlight = false) {
    g_d2dHost.svcBannerText = text;
    g_d2dHost.svcBannerHighlight = highlight;
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

static void CancelActiveEnroll() {
    if (!g_enroll) return;
    g_enroll->cancel = true;
    g_enroll->target = nullptr;
    g_enroll->active = false;
    g_d2dHost.svcEnrolling = false;
    std::lock_guard<std::mutex> lock(g_enroll->mutex);
    if (g_enroll->pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_enroll->pipe);
        g_enroll->pipe = INVALID_HANDLE_VALUE;
    }
}

static void PopulateFields() {
    rc::svc::UnattendedConfig cfg{};
    g_d2dHost.svcHasConfig = rc::svc::loadProtectedServiceConfig(cfg);
    if (g_d2dHost.svcHasConfig) {
        if (g_d2dHost.editSvcPort) SetWindowTextW(g_d2dHost.editSvcPort, std::to_wstring(cfg.port).c_str());
        int scIdx = 1;
        if (cfg.captureScale <= 0.30f) scIdx = 0;
        else if (cfg.captureScale <= 0.60f) scIdx = 1;
        else if (cfg.captureScale <= 0.85f) scIdx = 2;
        else scIdx = 3;
        g_d2dHost.svcQualityIdx = scIdx;
        g_d2dHost.svcFpsIdx = (cfg.targetFPS <= 15) ? 0 : (cfg.targetFPS <= 30) ? 1 : 2;
        std::wstring ips;
        for (size_t i = 0; i < cfg.allowedViewerIPs.size(); ++i) {
            if (i) ips += L", ";
            ips += rc::d2d::Utf8ToWide(cfg.allowedViewerIPs[i]);
        }
        if (g_d2dHost.editSvcAllowIps) SetWindowTextW(g_d2dHost.editSvcAllowIps, ips.c_str());
        if (g_d2dHost.editSvcPass) {
            SendMessageW(g_d2dHost.editSvcPass, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(L"Leave blank to keep saved password"));
        }
        g_d2dHost.svcRequireEnroll = (cfg.requireTrustedViewer != 0);
    } else {
        std::wstring curPort = ReadText(g_d2dHost.editPort);
        if (g_d2dHost.editSvcPort) SetWindowTextW(g_d2dHost.editSvcPort, curPort.empty() ? L"5000" : curPort.c_str());
        g_d2dHost.svcQualityIdx = std::clamp(g_d2dHost.qualityIdx, 0, 3);
        g_d2dHost.svcFpsIdx = 1;
        if (g_d2dHost.editSvcPass) {
            std::wstring curPass = ReadText(g_d2dHost.editPass);
            if (!curPass.empty()) {
                SetWindowTextW(g_d2dHost.editSvcPass, curPass.c_str());
                SecureZeroMemory(curPass.data(), curPass.size() * sizeof(wchar_t));
            }
            SendMessageW(g_d2dHost.editSvcPass, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(L"Required: 12-63 characters"));
        }
        g_d2dHost.svcRequireEnroll = false;
    }
    g_d2dHost.svcFirewall = true;
}

static void HandleSaveAndStart(HWND hwnd) {
    const std::string portS = ToUtf8Ascii(ReadText(g_d2dHost.editSvcPort));
    const auto port = rc::parsePort(portS);
    if (!port) {
        MessageBoxW(hwnd, L"Enter a valid port from 1 to 65535.", L"Unattended Service", MB_OK | MB_ICONWARNING);
        return;
    }
    if (g_agentRunning && g_config.port == *port) {
        MessageBoxW(hwnd, L"Stop Live sharing first so the unattended service can use this port.",
                    L"Unattended Service", MB_OK | MB_ICONINFORMATION);
        return;
    }

    rc::svc::UnattendedConfig cfg{};
    const bool hadExisting = rc::svc::loadProtectedServiceConfig(cfg);
    if (!rc::trust::nonzero(cfg.hostId)) {
        if (!remote_controller::crypto::SecureChannel::RandomBytes(cfg.hostId.data(), cfg.hostId.size()) ||
            !rc::trust::nonzero(cfg.hostId)) {
            MessageBoxW(hwnd, L"Could not generate a service identity.", L"Unattended Service", MB_OK | MB_ICONERROR);
            return;
        }
    }
    cfg.port = *port;
    const int scIdx = g_d2dHost.svcQualityIdx;
    cfg.captureScale = (scIdx == 0) ? 0.25f : (scIdx == 2) ? 0.75f : (scIdx == 3) ? 1.00f : 0.50f;
    const int fpsIdx = g_d2dHost.svcFpsIdx;
    cfg.targetFPS = (fpsIdx == 0) ? 15 : (fpsIdx == 2) ? 60 : 30;
    cfg.preferHardware = g_config.preferHardwareVideo ? 1 : 0;
    cfg.requireTrustedViewer = g_d2dHost.svcRequireEnroll ? 1 : 0;

    std::wstring passW = ReadText(g_d2dHost.editSvcPass);
    if (!passW.empty()) {
        std::string pass = ToUtf8Ascii(passW);
        SecureZeroMemory(passW.data(), passW.size() * sizeof(wchar_t));
        if (pass.size() < rc::svc::kMinServicePasswordLen || pass.size() > rc::svc::kMaxServicePasswordLen) {
            if (!pass.empty()) SecureZeroMemory(pass.data(), pass.size());
            MessageBoxW(hwnd, L"Unattended password must be 12 to 63 bytes.", L"Unattended Service", MB_OK | MB_ICONWARNING);
            return;
        }
        cfg.password = std::move(pass);
    } else if (!hadExisting) {
        MessageBoxW(hwnd, L"Enter an unattended password (12 to 63 characters).", L"Unattended Service", MB_OK | MB_ICONWARNING);
        return;
    }

    const std::string ipLine = ToUtf8Ascii(ReadText(g_d2dHost.editSvcAllowIps));
    cfg.allowedViewerIPs.clear();
    if (!ipLine.empty()) {
        std::stringstream ss(ipLine);
        std::string item;
        while (std::getline(ss, item, ',')) {
            const std::string trimmed(rc::trimEndpoint(item));
            if (!trimmed.empty()) cfg.allowedViewerIPs.push_back(trimmed);
        }
        if (!rc::validViewerAddresses(cfg.allowedViewerIPs)) {
            MessageBoxW(hwnd, L"Allowed IPs must be unique private LAN or Tailscale (100.64.0.0/10) IPv4 addresses separated by commas.",
                        L"Unattended Service", MB_OK | MB_ICONWARNING);
            return;
        }
    }

    if (!rc::svc::saveProtectedServiceConfig(cfg)) {
        MessageBoxW(hwnd, L"Could not save encrypted service configuration under %ProgramData%\\RemoteExpert\\.",
                    L"Unattended Service", MB_OK | MB_ICONERROR);
        return;
    }
    g_d2dHost.svcHasConfig = true;
    if (g_d2dHost.editSvcPass) {
        SetWindowTextW(g_d2dHost.editSvcPass, L"");
        SendMessageW(g_d2dHost.editSvcPass, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"Leave blank to keep saved password"));
    }

    std::wstring fwNote;
    if (g_d2dHost.svcFirewall) {
        std::string fwErr;
        if (!rc::svc::allowPrivateFirewallPort(cfg.port, fwErr)) {
            fwNote = L" Firewall note: " + rc::d2d::Utf8ToWide(fwErr);
        }
    }

    const std::wstring svcExe = rc::svc::siblingExePath(L"rc_service.exe");
    std::string svcErr;
    if (!rc::svc::installOrUpdateAndStartService(svcExe, svcErr)) {
        SyncUnattendedStatus(hwnd);
        SetBanner(hwnd, L"Config saved, but service did not start. Check error message.", false);
        MessageBoxW(hwnd, (L"Config saved, but service did not start:\n" + rc::d2d::Utf8ToWide(svcErr) + fwNote).c_str(),
                    L"Unattended Service", MB_OK | MB_ICONERROR);
        return;
    }

    SyncUnattendedStatus(hwnd);
    const std::wstring okBanner = L"Running on port " + std::to_wstring(cfg.port) +
        (cfg.requireTrustedViewer
             ? L". Click Enroll Viewer once to pair your viewer PC."
             : L". Handles UAC prompts, lock/sign-in screens & elevated apps automatically.") +
        fwNote;
    SetBanner(hwnd, okBanner, true);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void HandleStart(HWND hwnd) {
    std::string err;
    if (!rc::svc::startInstalledService(err)) {
        MessageBoxW(hwnd, rc::d2d::Utf8ToWide(err).c_str(), L"Unattended Service", MB_OK | MB_ICONWARNING);
    } else {
        SetBanner(hwnd, L"Unattended service started. Handles UAC prompts & lock screens automatically.", true);
    }
    SyncUnattendedStatus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void HandleStop(HWND hwnd) {
    CancelActiveEnroll();
    std::string err;
    if (!rc::svc::stopInstalledService(err)) {
        MessageBoxW(hwnd, rc::d2d::Utf8ToWide(err).c_str(), L"Unattended Service", MB_OK | MB_ICONWARNING);
    } else {
        SetBanner(hwnd, L"Service stopped. Click Start or Save & Start Service to turn it back on.", false);
    }
    SyncUnattendedStatus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void StartEnroll(HWND hwnd) {
    if (g_enroll && g_enroll->active.load()) return;
    auto state = std::make_shared<EnrollState>();
    state->active = true;
    state->target = hwnd;
    g_enroll = state;
    g_d2dHost.svcEnrolling = true;
    SetBanner(hwnd, L"Waiting up to 3 min: click Connect on your viewer PC now...", true);

    std::thread([state] {
        HANDLE pipe = CreateFileW(rc::svc::kControlPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->status = L"Service is not running. Click Save & Start Service first.";
            state->active = false;
            if (!state->cancel.load() && state->target) PostMessageW(state->target, kMsgEnrollDone, 0, 0);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->cancel.load()) { CloseHandle(pipe); return; }
            state->pipe = pipe;
        }
        auto finish = [&](const std::wstring& msg) {
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->status = msg;
                if (state->pipe != INVALID_HANDLE_VALUE) { CloseHandle(state->pipe); state->pipe = INVALID_HANDLE_VALUE; }
            }
            state->active = false;
            if (!state->cancel.load() && state->target) PostMessageW(state->target, kMsgEnrollDone, 0, 0);
        };
        if (!rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_BEGIN_ENROLL, nullptr, 0)) {
            finish(L"Could not start enrollment window.");
            return;
        }
        rc::svc::IpcHeader hdr{};
        std::vector<uint8_t> payload;
        if (!rc::svc::recvIpc(pipe, hdr, payload)) {
            finish(L"Enrollment cancelled or ended before viewer connected.");
            return;
        }
        if (hdr.type == rc::svc::IPC_CTRL_RESPONSE) {
            finish(rc::d2d::Utf8ToWide(std::string(reinterpret_cast<const char*>(payload.data()), payload.size())));
            return;
        }
        if (hdr.type != rc::svc::IPC_CTRL_ENROLL_CODE || state->cancel.load()) {
            finish(L"Enrollment aborted.");
            return;
        }
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->code = rc::d2d::Utf8ToWide(std::string(reinterpret_cast<const char*>(payload.data()), payload.size()));
        }
        if (!state->cancel.load() && state->target) PostMessageW(state->target, kMsgEnrollCode, 0, 0);
    }).detach();
}

static void HandleEnrollCode(HWND hwnd) {
    if (!g_enroll || g_enroll->cancel.load()) return;
    std::wstring code;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    {
        std::lock_guard<std::mutex> lock(g_enroll->mutex);
        code = g_enroll->code;
        pipe = g_enroll->pipe;
    }
    const std::wstring msg = L"Compare this fingerprint with your viewer PC:\n\n" + code +
                             L"\n\nApprove and enroll this viewer for zero-prompt unattended access?";
    const int ans = MessageBoxW(hwnd, msg.c_str(), L"Enroll Viewer", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST);
    const uint8_t reply = (ans == IDYES) ? 'Y' : 'N';
    std::wstring result = (ans == IDYES) ? L"Viewer enrolled." : L"Enrollment rejected.";
    if (pipe != INVALID_HANDLE_VALUE) {
        rc::svc::sendIpc(pipe, rc::svc::IPC_CTRL_ENROLL_REPLY, &reply, 1);
        rc::svc::IpcHeader hdr{};
        std::vector<uint8_t> payload;
        if (rc::svc::recvIpc(pipe, hdr, payload) && hdr.type == rc::svc::IPC_CTRL_RESPONSE) {
            result = rc::d2d::Utf8ToWide(std::string(reinterpret_cast<const char*>(payload.data()), payload.size()));
        }
        std::lock_guard<std::mutex> lock(g_enroll->mutex);
        if (g_enroll->pipe != INVALID_HANDLE_VALUE) { CloseHandle(g_enroll->pipe); g_enroll->pipe = INVALID_HANDLE_VALUE; }
    }
    g_enroll->active = false;
    g_d2dHost.svcEnrolling = false;
    SetBanner(hwnd, result, ans == IDYES);
    SyncUnattendedStatus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void HandleRevoke(HWND hwnd) {
    if (MessageBoxW(hwnd, L"Revoke all enrolled unattended viewers?", L"Revoke Viewers", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    rc::svc::UnattendedConfig cfg{};
    if (rc::svc::loadProtectedServiceConfig(cfg)) {
        cfg.trustedViewers.clear();
        if (rc::svc::saveProtectedServiceConfig(cfg)) {
            rc::svc::notifyRunningServiceReload();
            SetBanner(hwnd, L"All enrolled unattended viewers revoked.", false);
        }
    }
    SyncUnattendedStatus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void HandleOpenLog(HWND hwnd) {
    std::wstring dir;
    if (rc::svc::serviceDataDir(dir)) {
        const std::wstring log = dir + L"\\service.log";
        ShellExecuteW(hwnd, L"open", L"notepad.exe", (L"\"" + log + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    }
}

static void HandleUninstall(HWND hwnd) {
    if (MessageBoxW(hwnd, L"Stop and uninstall the Remote Expert Unattended Service?", L"Uninstall Service", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    CancelActiveEnroll();
    std::string err;
    if (!rc::svc::uninstallInstalledService(err)) {
        MessageBoxW(hwnd, rc::d2d::Utf8ToWide(err).c_str(), L"Unattended Service", MB_OK | MB_ICONWARNING);
    } else {
        SetBanner(hwnd, L"Unattended service uninstalled.", false);
    }
    SyncUnattendedStatus(hwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}
} // namespace unattended_ui

static void ShowUnattendedDialog(HWND owner) {
    if (!g_isElevated) {
        if (g_agentRunning) {
            MessageBoxW(owner, L"Stop manual sharing first before opening Unattended Service setup.",
                        L"Unattended Service", MB_OK | MB_ICONINFORMATION);
            return;
        }
        if (MessageBoxW(owner,
                        L"Open Unattended Service & UAC setup as Administrator?\n\n"
                        L"Windows will show one local UAC prompt. Inside the same window, you can install and start "
                        L"the AnyDesk/RustDesk-style service in one click so UAC prompts, lock/sign-in screens, "
                        L"and elevated apps all work seamlessly.",
                        L"Unattended Service", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON1) != IDYES) return;
        wchar_t exe[32768]{};
        const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        if (!n || n >= std::size(exe)) return;
        SHELLEXECUTEINFOW launch{};
        launch.cbSize = sizeof(launch);
        launch.hwnd = owner;
        launch.lpVerb = L"runas";
        launch.lpFile = exe;
        launch.lpParameters = L"--unattended-setup";
        launch.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&launch)) PostMessageW(owner, WM_CLOSE, 0, 0);
        else MessageBoxW(owner, L"Elevation was declined. Unattended setup was not opened.",
                         L"Unattended Service", MB_OK | MB_ICONINFORMATION);
        return;
    }
    g_d2dHost.unattendedTab = true;
    g_d2dHost.LayoutEdits();
    SyncUnattendedStatus(owner);
    InvalidateRect(owner, nullptr, FALSE);
}
static LRESULT CALLBACK D2DHostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        RegisterSessionMonitor(hwnd);
        g_d2dHost.hwnd = hwnd;
        g_d2dHost.isAdmin = g_isElevated;
        if(!g_isElevated) {
            if(HMENU menu=GetSystemMenu(hwnd,FALSE)) {
                InsertMenuW(menu,0,MF_BYPOSITION|MF_STRING,kSignInLaunchMenu,L"Open host at Windows sign-in");
                InsertMenuW(menu,1,MF_BYPOSITION|MF_STRING,kTrustedSignInMenu,L"Start trusted sharing at sign-in");
                InsertMenuW(menu,2,MF_BYPOSITION|MF_STRING,kRevokeTrustMenu,L"Revoke all trusted viewers");
                InsertMenuW(menu,3,MF_BYPOSITION|MF_SEPARATOR,0,nullptr);
            }
        }
        if(HMENU menu=GetSystemMenu(hwnd,FALSE)){
            InsertMenuW(menu,0,MF_BYPOSITION|MF_STRING,kOpenLogMenu,L"Open connection log");
            InsertMenuW(menu,0,MF_BYPOSITION|MF_STRING,kOpenUnattendedMenu,L"Unattended service setup (UAC & lock screen)");
            if(!g_isElevated)InsertMenuW(menu,0,MF_BYPOSITION|MF_STRING,kOpenAdminMenu,L"Open administrator mode");
            InsertMenuW(menu,0,MF_BYPOSITION|MF_STRING,kSoftwareVideoMenu,L"Force CPU H.264 encoder");
        }
        g_d2dHost.editPort = CreateWindowExW(0, L"EDIT", L"5000", WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                                             0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        if (g_d2dHost.editPort) SendMessageW(g_d2dHost.editPort, EM_SETLIMITTEXT, 5, 0);
        g_d2dHost.editPass = CreateWindowExW(0, L"EDIT", L"",
                                             WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP | ES_PASSWORD,
                                             0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        if (g_d2dHost.editPass) {
            SendMessageW(g_d2dHost.editPass, EM_SETLIMITTEXT, 63, 0);
            SendMessageW(g_d2dHost.editPass, EM_SETCUEBANNER, TRUE,
                         reinterpret_cast<LPARAM>(g_isElevated ? L"At least 12 characters" : L"Leave blank to approve each connection manually"));
        }
        if(g_isElevated){
            g_d2dHost.editTrust=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|ES_AUTOHSCROLL|WS_TABSTOP,0,0,10,10,hwnd,nullptr,nullptr,nullptr);
            SendMessageW(g_d2dHost.editTrust,EM_SETLIMITTEXT,15,0);
            SendMessageW(g_d2dHost.editTrust,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Viewer IP (LAN / Tailscale)"));
            g_d2dHost.editSvcPort = CreateWindowExW(0, L"EDIT", L"5000", WS_CHILD | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
            if (g_d2dHost.editSvcPort) SendMessageW(g_d2dHost.editSvcPort, EM_SETLIMITTEXT, 5, 0);
            g_d2dHost.editSvcPass = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP | ES_PASSWORD, 0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
            if (g_d2dHost.editSvcPass) SendMessageW(g_d2dHost.editSvcPass, EM_SETLIMITTEXT, 63, 0);
            g_d2dHost.editSvcAllowIps = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
            if (g_d2dHost.editSvcAllowIps) {
                SendMessageW(g_d2dHost.editSvcAllowIps, EM_SETCUEBANNER, TRUE,
                             reinterpret_cast<LPARAM>(L"Blank = any private LAN / Tailscale IPv4"));
            }
            unattended_ui::PopulateFields();
            g_d2dHost.unattendedTab = g_unattendedSetupRequested;
            g_d2dHost.cb.onTrustChange=[hwnd](int command,int index){ChangeAdminIps(hwnd,command,index);};
            g_d2dHost.cb.onTabChanged = [hwnd](bool unattended) {
                if (unattended) SyncUnattendedStatus(hwnd);
            };
            g_d2dHost.cb.onSvcSaveStart = [hwnd]() { unattended_ui::HandleSaveAndStart(hwnd); };
            g_d2dHost.cb.onSvcStart = [hwnd]() { unattended_ui::HandleStart(hwnd); };
            g_d2dHost.cb.onSvcStop = [hwnd]() { unattended_ui::HandleStop(hwnd); };
            g_d2dHost.cb.onSvcEnroll = [hwnd]() { unattended_ui::StartEnroll(hwnd); };
            g_d2dHost.cb.onSvcRevoke = [hwnd]() { unattended_ui::HandleRevoke(hwnd); };
            g_d2dHost.cb.onSvcOpenLog = [hwnd]() { unattended_ui::HandleOpenLog(hwnd); };
            g_d2dHost.cb.onSvcUninstall = [hwnd]() { unattended_ui::HandleUninstall(hwnd); };
            SyncAdminIps();
        }
        g_d2dHost.cb.onAdminMode=[hwnd](){OpenAdminHost(hwnd);};
        g_d2dHost.cb.onUnattended=[hwnd](){ShowUnattendedDialog(hwnd);};
        g_d2dHost.cb.onTrustedGuide=[hwnd](){ShowTrustedGuide(hwnd);};
        g_d2dHost.cb.onStartStop = [hwnd](const std::wstring& portWs, const std::wstring& passWs, int qIdx, int mIdx) {
            if (!g_agentRunning) {
                g_config.trustedOnly=g_launchingTrustedProfile;
                std::string portS;
                portS.reserve(portWs.size());
                for (wchar_t ch : portWs) portS.push_back((ch >= 0 && ch < 128) ? static_cast<char>(ch) : '?');
                const auto port = rc::parsePort(portS);
                if (!port) {
                    MessageBoxW(hwnd, L"Enter a port from 1 to 65535.", L"Remote Expert Host", MB_OK | MB_ICONWARNING);
                    return;
                }
                g_config.port = *port;
                int n = WideCharToMultiByte(CP_ACP, 0, passWs.c_str(), -1, nullptr, 0, nullptr, nullptr);
                std::string passS(n > 0 ? n : 0, '\0');
                if (n > 1) WideCharToMultiByte(CP_ACP, 0, passWs.c_str(), -1, passS.data(), n, nullptr, nullptr);
                if(!passS.empty())passS.pop_back();
                if(passS.size()>63||(g_isElevated&&passS.size()<12)){
                    if(!passS.empty())SecureZeroMemory(passS.data(),passS.size());
                    MessageBoxW(hwnd,g_isElevated?L"Use a password of 12 to 63 encoded bytes.":L"Use a password of at most 63 encoded bytes.",L"Remote Expert",MB_OK|MB_ICONWARNING);return;
                }
                if(g_isElevated){
                    g_config.allowedAdminViewerIPs.clear();
                    for(const auto& ip:g_d2dHost.trustedIps)g_config.allowedAdminViewerIPs.emplace_back(ip.begin(),ip.end());
                    if(g_config.allowedAdminViewerIPs.empty()||!rc::validViewerAddresses(g_config.allowedAdminViewerIPs)){
                        SecureZeroMemory(passS.data(),passS.size());
                        MessageBoxW(hwnd,L"Save at least one permitted viewer IP below before sharing.",L"Administrator Host",MB_OK|MB_ICONWARNING);return;
                    }
                    g_config.allowedAdminViewerIP.clear();
                }
                g_config.sessionPassword=passS;
                if (!passS.empty()) SecureZeroMemory(passS.data(), passS.size());
                switch (qIdx) {
                case 0: g_config.captureScale = 0.25f; break;
                case 1: g_config.captureScale = 0.50f; break;
                case 2: g_config.captureScale = 0.75f; break;
                case 3: g_config.captureScale = 1.00f; break;
                default: g_config.captureScale = 0.50f; break;
                }
                if (mIdx < 0 || static_cast<size_t>(mIdx) >= g_monitors.size() ||
                    !MonitorStillSelected(g_monitors[static_cast<size_t>(mIdx)])) {
                    SyncD2DHostMonitors();
                    SyncD2DHostBadge(L"Please select an available display first.");
                    return;
                }
                g_config.monitorDevice = g_monitors[static_cast<size_t>(mIdx)].device;
                g_config.deviceId = DeviceID::Generate();
                g_pGuiAgentServer = new AgentServer();
                if (g_pGuiAgentServer->Start(g_config)) {
                    g_hAgentThread = CreateThread(nullptr, 0, AgentWorkerThreadProc, g_pGuiAgentServer, 0, nullptr);
                    if (!g_hAgentThread) {
                        delete g_pGuiAgentServer; g_pGuiAgentServer = nullptr;
                        SyncD2DHostBadge(L"Could not start the host listener.");
                        return;
                    }
                    g_agentRunning = true;
                    g_d2dHost.isStopping = false;
                    SyncD2DHostBadge(L"Ready on port " + std::to_wstring(g_config.port) + L". Choose an address below.");
                } else {
                    delete g_pGuiAgentServer; g_pGuiAgentServer = nullptr;
                    rc::svc::ServiceRuntimeStatus svcSt{};
                    rc::svc::queryServiceRuntimeStatus(svcSt);
                    if (svcSt.running && (svcSt.port == 0 || svcSt.port == g_config.port)) {
                        SyncD2DHostBadge(L"Port used by Unattended Service (handles UAC/lock).");
                        const std::wstring msg = L"Port " + std::to_wstring(g_config.port) +
                            L" is already used by the Remote Expert Unattended Service (which handles UAC prompts and lock screens automatically).\n\n" +
                            (g_isElevated
                                 ? L"Switch to the 'Unattended service' tab to manage or stop it, or choose a different port."
                                 : L"Click 'Unattended: ON' to manage or stop it, or choose a different port.");
                        MessageBoxW(hwnd, msg.c_str(), L"Unattended Service Active", MB_OK | MB_ICONINFORMATION);
                    } else {
                        SyncD2DHostBadge(L"Could not start sharing. Check port and monitor.");
                        MessageBoxW(hwnd, L"Failed to bind port. Check if another instance is running.", L"Agent Error", MB_ICONERROR);
                    }
                }
            } else {
                g_d2dHost.isStopping = true;
                SyncD2DHostBadge(L"Stopping... Dismiss any pending approval prompt.");
                if (g_pGuiAgentServer) g_pGuiAgentServer->RequestStop("Host Stop sharing button clicked.");
            }
        };
        g_d2dHost.cb.onDisconnect = []() {
            if (g_pGuiAgentServer) g_pGuiAgentServer->DisconnectClient("Host Disconnect viewer button clicked.");
        };
        g_d2dHost.cb.onRefresh = []() {
            if (!g_agentRunning) SyncD2DHostMonitors();
            SyncD2DHostAddresses();
            InvalidateRect(g_d2dHost.hwnd, nullptr, FALSE);
        };
        g_d2dHost.cb.onCopyIp = [hwnd](const std::wstring& ip) {
            const size_t bytes = (ip.size() + 1) * sizeof(wchar_t);
            if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                if (void* p = GlobalLock(h)) {
                    memcpy(p, ip.c_str(), bytes);
                    GlobalUnlock(h);
                    if (OpenClipboard(hwnd)) {
                        if (!(EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, h))) GlobalFree(h);
                        CloseClipboard();
                    } else GlobalFree(h);
                } else GlobalFree(h);
            }
        };
        g_d2dHost.cb.onOpenFiles = [hwnd]() {
            if (g_isElevated) return;
            CreateDirectoryA("received_files", nullptr);
            if (reinterpret_cast<INT_PTR>(ShellExecuteA(hwnd, "open", "received_files", nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                MessageBoxW(hwnd, L"Unable to open the received files folder.", L"Remote Expert", MB_OK | MB_ICONWARNING);
        };
        g_d2dHost.cb.onOpenChat = []() { if (!g_isElevated) ShowD2DAgentChat(); };

        rc::startup::trace.mark("Monitor enumeration begin");
        SyncD2DHostMonitors();
        rc::startup::trace.mark("Monitor enumeration ready");
        SyncD2DHostAddresses();
        SyncUnattendedStatus(hwnd);
        SetTimer(hwnd, kServiceStatusTimer, 5000, nullptr);
        SyncD2DHostBadge(g_isElevated
            ? L"Admin mode | Password, saved IP and local approval required."
            : g_d2dHost.unattendedRunning
                ? L"Unattended service ON (handles UAC & lock screen)."
                : L"Ready to share. Choose a display and start.");
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(hwnd, &ps);
        g_d2dHost.Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        g_d2dHost.LayoutEdits();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if(wParam==kStartupAdapterTimer){
            if(g_startupAddresses&&g_startupAddresses->done.load(std::memory_order_acquire)){
                if(!g_startupAddresses->failed)ApplyD2DHostAddresses(std::move(g_startupAddresses->value));
                g_startupAddresses.reset();KillTimer(hwnd,kStartupAdapterTimer);
                g_d2dHost.addressesLoading=false;
                rc::startup::trace.mark("Local adapter lookup complete");rc::startup::trace.flush();
                InvalidateRect(hwnd,nullptr,FALSE);
            }return 0;
        }
        if (wParam == kServiceStatusTimer) {
            SyncUnattendedStatus(hwnd);
            return 0;
        }
        if (wParam == rc::d2d::HostUi::kCopiedTimer) {
            KillTimer(hwnd, wParam);
            g_d2dHost.copied = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_DISPLAYCHANGE:
        if (!g_agentRunning) { SyncD2DHostMonitors(); InvalidateRect(hwnd, nullptr, FALSE); }
        return 0;
    case WM_MOUSEMOVE: {
        if (!g_d2dHost.trackingLeave) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_d2dHost.trackingLeave = true;
        }
        const float s = rc::d2d::WindowScale(hwnd);
        const float x = GET_X_LPARAM(lParam) / s, y = GET_Y_LPARAM(lParam) / s;
        const int nh = g_d2dHost.HitButton(x, y);
        const int na = g_d2dHost.HitAddress(x, y);
        const bool inSvc = g_isElevated && g_d2dHost.unattendedTab;
        const bool hp = !inSvc && !g_d2dHost.isSharing && rc::d2d::Hit(g_d2dHost.portBox, x, y);
        const bool hpw = !inSvc && !g_d2dHost.isSharing && rc::d2d::Hit(g_d2dHost.passBox, x, y);
        const bool htr = g_isElevated && !inSvc && !g_d2dHost.isSharing && rc::d2d::Hit(g_d2dHost.trustInput, x, y);
        const bool hsp = inSvc && rc::d2d::Hit(g_d2dHost.svcPortBox, x, y);
        const bool hspw = inSvc && rc::d2d::Hit(g_d2dHost.svcPassBox, x, y);
        const bool hsi = inSvc && rc::d2d::Hit(g_d2dHost.svcAllowIpsBox, x, y);
        if (nh != g_d2dHost.hoverId || na != g_d2dHost.hoverAddr || hp != g_d2dHost.hoverPort || hpw != g_d2dHost.hoverPass ||
            htr != g_d2dHost.hoverTrust || hsp != g_d2dHost.hoverSvcPort || hspw != g_d2dHost.hoverSvcPass || hsi != g_d2dHost.hoverSvcIps) {
            g_d2dHost.hoverId = nh; g_d2dHost.hoverAddr = na;
            g_d2dHost.hoverPort = hp; g_d2dHost.hoverPass = hpw; g_d2dHost.hoverTrust = htr;
            g_d2dHost.hoverSvcPort = hsp; g_d2dHost.hoverSvcPass = hspw; g_d2dHost.hoverSvcIps = hsi;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (nh || na >= 0) SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
        return 0;
    }
    case WM_MOUSELEAVE:
        g_d2dHost.trackingLeave = false;
        g_d2dHost.hoverId = 0; g_d2dHost.hoverAddr = -1;
        g_d2dHost.hoverPort = g_d2dHost.hoverPass = g_d2dHost.hoverTrust = false;
        g_d2dHost.hoverSvcPort = g_d2dHost.hoverSvcPass = g_d2dHost.hoverSvcIps = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        const float s = rc::d2d::WindowScale(hwnd);
        const float x = GET_X_LPARAM(lParam) / s, y = GET_Y_LPARAM(lParam) / s;
        const int hit = g_d2dHost.HitButton(x, y);
        if (hit) { g_d2dHost.pressId = hit; SetCapture(hwnd); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        const int ai = g_d2dHost.HitAddress(x, y);
        if (ai >= 0) {
            g_d2dHost.selectedAddr = ai; g_d2dHost.copied = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (g_isElevated && g_d2dHost.unattendedTab) {
            if (rc::d2d::Hit(g_d2dHost.svcPortBox, x, y)) SetFocus(g_d2dHost.editSvcPort);
            else if (rc::d2d::Hit(g_d2dHost.svcPassBox, x, y)) SetFocus(g_d2dHost.editSvcPass);
            else if (rc::d2d::Hit(g_d2dHost.svcAllowIpsBox, x, y)) SetFocus(g_d2dHost.editSvcAllowIps);
        } else {
            if (!g_d2dHost.isSharing && rc::d2d::Hit(g_d2dHost.portBox, x, y)) SetFocus(g_d2dHost.editPort);
            else if (!g_d2dHost.isSharing && rc::d2d::Hit(g_d2dHost.passBox, x, y)) SetFocus(g_d2dHost.editPass);
            else if (g_isElevated && !g_d2dHost.isSharing && rc::d2d::Hit(g_d2dHost.trustInput, x, y)) SetFocus(g_d2dHost.editTrust);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_d2dHost.pressId) {
            const int pid = g_d2dHost.pressId;
            g_d2dHost.pressId = 0;
            ReleaseCapture();
            const float s = rc::d2d::WindowScale(hwnd);
            const int hit = g_d2dHost.HitButton(GET_X_LPARAM(lParam) / s, GET_Y_LPARAM(lParam) / s);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (hit == pid) g_d2dHost.FireButton(pid);
        }
        return 0;
    case WM_LBUTTONDBLCLK: {
        const float s = rc::d2d::WindowScale(hwnd);
        const int ai = g_d2dHost.HitAddress(GET_X_LPARAM(lParam) / s, GET_Y_LPARAM(lParam) / s);
        if (ai >= 0) {
            g_d2dHost.selectedAddr = ai;
            g_d2dHost.FireButton(rc::d2d::HostUi::kBtnCopy);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const float s = rc::d2d::WindowScale(hwnd);
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);
        if (g_isElevated && !g_d2dHost.unattendedTab && rc::d2d::Hit(g_d2dHost.trustBox,pt.x/s,pt.y/s)) {
            g_d2dHost.trustScroll=std::clamp(g_d2dHost.trustScroll+(GET_WHEEL_DELTA_WPARAM(wParam)>0?-1:1),0,std::max(0,int(g_d2dHost.trustedIps.size())-2));
            InvalidateRect(hwnd,nullptr,FALSE);return 0;
        }
        if (rc::d2d::Hit(g_d2dHost.addrBox, pt.x / s, pt.y / s) && g_d2dHost.addresses.size() > size_t(g_d2dHost.AddressRows())) {
            const int maxS = static_cast<int>(g_d2dHost.addresses.size()) - g_d2dHost.AddressRows();
            g_d2dHost.addrScroll = std::clamp(g_d2dHost.addrScroll + (GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -1 : 1), 0, maxS);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_CTLCOLOREDIT:
        SetBkColor(reinterpret_cast<HDC>(wParam), RGB(255, 255, 255));
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(24, 28, 29));
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    case WM_CTLCOLORSTATIC: {
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        if (ctrl == g_d2dHost.editPort || ctrl == g_d2dHost.editPass || ctrl == g_d2dHost.editTrust ||
            ctrl == g_d2dHost.editSvcPort || ctrl == g_d2dHost.editSvcPass || ctrl == g_d2dHost.editSvcAllowIps) {
            static HBRUSH disabledBrush = CreateSolidBrush(RGB(241, 244, 244));
            SetBkColor(reinterpret_cast<HDC>(wParam), RGB(241, 244, 244));
            SetTextColor(reinterpret_cast<HDC>(wParam), RGB(120, 128, 129));
            return reinterpret_cast<LRESULT>(disabledBrush);
        }
        break;
    }
    case WM_COMMAND: {
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        if ((ctrl == g_d2dHost.editPort || ctrl == g_d2dHost.editPass || ctrl == g_d2dHost.editTrust ||
             ctrl == g_d2dHost.editSvcPort || ctrl == g_d2dHost.editSvcPass || ctrl == g_d2dHost.editSvcAllowIps) &&
            (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_INITMENU:
        if(reinterpret_cast<HMENU>(wParam)==GetSystemMenu(hwnd,FALSE)){
            CheckMenuItem(reinterpret_cast<HMENU>(wParam),kSoftwareVideoMenu,MF_BYCOMMAND|(!g_config.preferHardwareVideo?MF_CHECKED:MF_UNCHECKED));
            EnableMenuItem(reinterpret_cast<HMENU>(wParam),kSoftwareVideoMenu,MF_BYCOMMAND|(g_agentRunning?MF_GRAYED:MF_ENABLED));
            if(!g_isElevated)EnableMenuItem(reinterpret_cast<HMENU>(wParam),kOpenAdminMenu,MF_BYCOMMAND|(g_agentRunning?MF_GRAYED:MF_ENABLED));
        }
        if(!g_isElevated && reinterpret_cast<HMENU>(wParam)==GetSystemMenu(hwnd,FALSE)){
            TrustedStartupProfile p{};const bool startup=rc::signin::enabled();
            CheckMenuItem(reinterpret_cast<HMENU>(wParam),kSignInLaunchMenu,MF_BYCOMMAND|(startup?MF_CHECKED:MF_UNCHECKED));
            CheckMenuItem(reinterpret_cast<HMENU>(wParam),kTrustedSignInMenu,MF_BYCOMMAND|(startup&&ReadTrustedStartup(p)?MF_CHECKED:MF_UNCHECKED));
        }
        break;
    case WM_SYSCOMMAND:
        if((wParam&0xFFF0)==kOpenLogMenu){rc::diagnostics::openConnectionLog(hwnd);return 0;}
        if((wParam&0xFFF0)==kOpenUnattendedMenu){ShowUnattendedDialog(hwnd);return 0;}
        if((wParam&0xFFF0)==kOpenAdminMenu){OpenAdminHost(hwnd);return 0;}
        if((wParam&0xFFF0)==kSoftwareVideoMenu){if(!g_agentRunning)g_config.preferHardwareVideo=!g_config.preferHardwareVideo;return 0;}
        if(!g_isElevated && (wParam&0xFFF0)==kSignInLaunchMenu) {
            const bool enable=!rc::signin::enabled();
            if(enable && MessageBoxW(hwnd,L"Open the normal Remote Expert Host window each time you sign in to Windows? This setting only launches the visible window.",L"Open host at Windows sign-in",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return 0;
            if(!enable&&!rc::trust::store::remove(rc::trust::store::startupName)){MessageBoxW(hwnd,L"Could not revoke the saved startup profile. Check Windows Credential Manager.",L"Remote Expert",MB_OK|MB_ICONWARNING);return 0;}
            if(!rc::signin::setEnabled(enable))MessageBoxW(hwnd,L"Windows could not update the startup shortcut.",L"Remote Expert Host",MB_OK|MB_ICONWARNING);
            return 0;
        }
        if(!g_isElevated && (wParam&0xFFF0)==kTrustedSignInMenu){
            if(g_pGuiAgentServer&&!g_pGuiAgentServer->IdleForHostSettings()){
                MessageBoxW(hwnd,L"Disconnect the viewer and wait until the host is ready before changing automatic sharing.",L"Remote Expert",MB_OK|MB_ICONINFORMATION);return 0;
            }
            TrustedStartupProfile existing{};
            if(ReadTrustedStartup(existing)){
                const bool ok=rc::trust::store::remove(rc::trust::store::startupName);
                if(!ok||!rc::signin::setEnabled(true,false))MessageBoxW(hwnd,L"Check your startup shortcut and Credential Manager settings.",L"Remote Expert",MB_OK|MB_ICONWARNING);
                else MessageBoxW(hwnd,L"Automatic trusted sharing at sign-in disabled. Current sharing is unchanged.",L"Remote Expert",MB_OK|MB_ICONINFORMATION);
                return 0;
            }
            if(!g_agentRunning||g_config.sessionPassword.size()<12||!rc::trust::store::hasViewers()){
                MessageBoxW(hwnd,L"Start normal sharing using a password of at least 12 characters and locally enroll your first viewer. Then enable this setting.",L"Trusted sign-in sharing",MB_OK|MB_ICONINFORMATION);return 0;
            }
            if(MessageBoxW(hwnd,L"Automatically start visible sharing after you sign in to Windows? ONLY previously approved viewers with the correct password may control the selected display. Unknown devices are refused. Built-in file tools, clipboard synchronization, chat and administrator access are disabled. A viewer can still use your ordinary desktop apps. Protected UAC prompts pause sharing until completed locally; Windows lock or sign-out ends the session. Your password and selected display will be stored in Windows Credential Manager. Stop or revoke trust any time.",L"Enable trusted sharing at Windows sign-in",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES){
                if(!SaveTrustedStartup())MessageBoxW(hwnd,L"Could not save the trusted startup settings.",L"Remote Expert",MB_OK|MB_ICONWARNING);
                else MessageBoxW(hwnd,L"Trusted sharing will start at your next Windows sign-in. Current sharing is unchanged.",L"Remote Expert",MB_OK|MB_ICONINFORMATION);
            }return 0;
        }
        if(!g_isElevated && (wParam&0xFFF0)==kRevokeTrustMenu){
            if(g_agentRunning){MessageBoxW(hwnd,L"Stop sharing before revoking enrolled devices.",L"Remote Expert",MB_OK|MB_ICONINFORMATION);return 0;}
            if(MessageBoxW(hwnd,L"Revoke every enrolled viewer and disable automatic trusted sharing at sign-in? Devices must be verified locally again.",L"Revoke trusted viewers",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES){
                DWORD n=0;const bool profileRemoved=rc::trust::store::remove(rc::trust::store::startupName);
                const bool removed=rc::trust::store::enumerate(rc::trust::store::hostPrefix,n,true);
                if(rc::signin::enabled())rc::signin::setEnabled(true,false);
                SyncD2DHostBadge(profileRemoved&&removed?L"All trusted viewers revoked.":L"Could not revoke all trust. Check Credential Manager.");
            }return 0;
        }
        break;
    case kLaunchTrustedProfile:
        ApplyTrustedStartup(hwnd);return 0;
    case kOpenUnattendedMsg:
        ShowUnattendedDialog(hwnd);return 0;
    case unattended_ui::kMsgEnrollCode:
        unattended_ui::HandleEnrollCode(hwnd);
        return 0;
    case unattended_ui::kMsgEnrollDone:
        g_d2dHost.svcEnrolling = false;
        if (unattended_ui::g_enroll) {
            std::lock_guard<std::mutex> lock(unattended_ui::g_enroll->mutex);
            unattended_ui::SetBanner(hwnd, unattended_ui::g_enroll->status, false);
        }
        SyncUnattendedStatus(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_APP + 20: {
        std::unique_ptr<std::string> st(reinterpret_cast<std::string*>(lParam));
        if (st) {
            const auto message=(g_config.trustedOnly&&st->rfind("Connected:",0)!=0&&st->rfind("Paused:",0)!=0)?"Trusted only | "+*st:*st;
            SyncD2DHostBadge(rc::d2d::Utf8ToWide(message));
            if(st->find(" | Trusted screen/control")!=std::string::npos){
                if(IsIconic(hwnd))ShowWindow(hwnd,SW_RESTORE);
                FLASHWINFO flash{sizeof(flash),hwnd,FLASHW_ALL,3,0};FlashWindowEx(&flash);
            }
        }
        return 0;
    }
    case WM_APP + 10: {
        std::unique_ptr<std::string> pMsg(reinterpret_cast<std::string*>(lParam));
        if (pMsg) {
            if (!g_hAgentChatWnd) ShowD2DAgentChat();
            if (g_hAgentChatWnd) {
                g_d2dChat.list.Add(rc::d2d::MsgKind::Incoming, "Viewer", *pMsg);
                InvalidateRect(g_hAgentChatWnd, nullptr, FALSE);
            }
        }
        return 0;
    }
    case kAgentWorkerDone:
        if (g_hAgentThread) { WaitForSingleObject(g_hAgentThread, INFINITE); CloseHandle(g_hAgentThread); g_hAgentThread = nullptr; }
        delete g_pGuiAgentServer; g_pGuiAgentServer = nullptr;
        g_agentRunning = false;
        g_d2dHost.isStopping = false;
        if (g_closeAfterStop) DestroyWindow(hwnd);
        else { SyncD2DHostMonitors(); SyncD2DHostBadge(L"Status: Stopped"); }
        return 0;
    case WM_CLOSE:
        if (g_pGuiAgentServer) {
            g_closeAfterStop = true;
            g_d2dHost.isStopping = true;
            SyncD2DHostBadge(L"Stopping... Dismiss any pending approval prompt.");
            g_pGuiAgentServer->RequestStop("Host window closed.");
        } else {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (IsSessionEndEvent(wParam)) {
            g_sessionEndEpoch.fetch_add(1);
            if (g_pGuiAgentServer) g_pGuiAgentServer->NotifySessionLocked("Windows session locked or ended. Local unlock is required before reconnecting.");
        }
        return 0;
    case WM_ENDSESSION:
        if (wParam != 0) {
            g_sessionEndEpoch.fetch_add(1);
            if (g_pGuiAgentServer) g_pGuiAgentServer->NotifySessionLocked("Windows is signing out or shutting down.");
        }
        break;
    case WM_DESTROY:
        unattended_ui::CancelActiveEnroll();
        UnregisterSessionMonitor(hwnd);
        KillTimer(hwnd,kServiceStatusTimer);
        KillTimer(hwnd,kStartupAdapterTimer);g_startupAddresses.reset();
        g_d2dHost.addressesLoading=false;
        g_d2dHostStatusWnd = nullptr;
        g_d2dHost.Cleanup();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowD2DHostDashboard() {
    rc::startup::trace.mark("Host UI initialization");
    rc::d2d::Context::Get();
    WNDCLASSW wc{};
    wc.lpfnWndProc = D2DHostProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RCD2DHostDashboard";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.style = CS_DBLCLKS;
    RegisterClassW(&wc);

    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    const float s = rc::d2d::WindowScale(nullptr);
    RECT outer{ 0, 0, static_cast<LONG>(rc::d2d::HostUi::kDesignW * s), static_cast<LONG>((g_isElevated?rc::d2d::HostUi::kAdminH:rc::d2d::HostUi::kDesignH) * s) };
    AdjustWindowRectEx(&outer, style, FALSE, 0);
    const int winW = outer.right - outer.left, winH = outer.bottom - outer.top;
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int px = work.left + (work.right - work.left - winW) / 2;
    const int py = work.top + std::max(0L, (work.bottom - work.top - winH) / 2);

    rc::startup::trace.mark("Host CreateWindow begin");
    HWND hwnd = CreateWindowExW(0, L"RCD2DHostDashboard",
                                g_isElevated ? L"Remote Expert Administrator Host" : L"Remote Expert Host",
                                style, px, py, winW, winH, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) return;
    g_hAgentWnd = hwnd;
    g_d2dHostStatusWnd = hwnd;
    rc::startup::trace.mark("Host window created");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    rc::startup::trace.mark("Host ShowWindow/UpdateWindow returned");rc::startup::trace.flush();
    if(g_trustedSignInRequested)PostMessageW(hwnd,kLaunchTrustedProfile,0,0);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

static int RunServiceWorker(const std::wstring& pipeName, const std::string& expectedDesktop) {
    if (!g_isElevated) return rc::svc::kWorkerExitFailed;
    if (!rc::svc::validWorkerPipePrefix(pipeName) || !rc::svc::validDesktopName(expectedDesktop)) {
        return rc::svc::kWorkerExitFailed;
    }
    g_workerMode = true;
    g_workerExpectedDesktop = expectedDesktop;
    const bool isWinlogon = (expectedDesktop == "Winlogon");

    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 40; ++attempt) {
        pipe = CreateFileW(pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        if (GetLastError() == ERROR_PIPE_BUSY) WaitNamedPipeW(pipeName.c_str(), 100);
        else Sleep(50);
    }
    if (pipe == INVALID_HANDLE_VALUE) return rc::svc::kWorkerExitFailed;

    std::atomic<bool> pipeCancel{false};
    auto ovWriteAll = [&](const void* data, std::size_t len) -> bool {
        const auto* p = static_cast<const uint8_t*>(data);
        std::size_t sent = 0;
        while (sent < len && !pipeCancel.load()) {
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!ov.hEvent) return false;
            DWORD chunk = static_cast<DWORD>((len - sent) > 65536 ? 65536 : (len - sent));
            DWORD written = 0;
            BOOL ok = WriteFile(pipe, p + sent, chunk, &written, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                const DWORD w = WaitForSingleObject(ov.hEvent, 5000);
                if (w == WAIT_OBJECT_0) ok = GetOverlappedResult(pipe, &ov, &written, FALSE);
                else { CancelIoEx(pipe, &ov); ok = FALSE; }
            }
            CloseHandle(ov.hEvent);
            if (!ok || written == 0) return false;
            sent += written;
        }
        return sent == len;
    };
    auto ovReadAll = [&](void* data, std::size_t len) -> bool {
        auto* p = static_cast<uint8_t*>(data);
        std::size_t got = 0;
        while (got < len && !pipeCancel.load()) {
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!ov.hEvent) return false;
            DWORD chunk = static_cast<DWORD>((len - got) > 65536 ? 65536 : (len - got));
            DWORD readBytes = 0;
            BOOL ok = ReadFile(pipe, p + got, chunk, &readBytes, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                while (!pipeCancel.load()) {
                    const DWORD w = WaitForSingleObject(ov.hEvent, 250);
                    if (w == WAIT_OBJECT_0) { ok = GetOverlappedResult(pipe, &ov, &readBytes, FALSE); break; }
                    if (w != WAIT_TIMEOUT) { CancelIoEx(pipe, &ov); ok = FALSE; break; }
                }
                if (pipeCancel.load()) { CancelIoEx(pipe, &ov); ok = FALSE; }
            }
            CloseHandle(ov.hEvent);
            if (!ok || readBytes == 0) return false;
            got += readBytes;
        }
        return got == len;
    };
    auto ovRecv = [&](rc::svc::IpcHeader& hdr, std::vector<uint8_t>& payload) -> bool {
        if (!ovReadAll(&hdr, sizeof(hdr)) || !rc::svc::validIpcHeader(hdr)) return false;
        payload.resize(hdr.length);
        return hdr.length == 0 || ovReadAll(payload.data(), hdr.length);
    };

    std::mutex pipeWriteMutex;
    auto sendMsg = [&](uint8_t type, const void* data, std::size_t len) {
        rc::svc::IpcHeader hdr{rc::svc::kIpcMagic, type, static_cast<uint32_t>(len)};
        if (!rc::svc::validIpcHeader(hdr)) return false;
        std::lock_guard<std::mutex> lock(pipeWriteMutex);
        if (!ovWriteAll(&hdr, sizeof(hdr))) return false;
        if (len > 0 && (!data || !ovWriteAll(data, len))) return false;
        return true;
    };
    auto logMsg = [&](const std::string& msg) {
        sendMsg(rc::svc::IPC_WORKER_LOG, msg.data(), std::min<std::size_t>(msg.size(), rc::svc::kMaxIpcLogBytes));
    };

    auto detectDesktopSwitch = [&](std::string& nextDesktop) -> bool {
        std::wstring current;
        if (!QueryInputDesktopName(current)) return false;
        if (_wcsicmp(current.c_str(), isWinlogon ? L"Winlogon" : L"Default") == 0) return false;
        if (_wcsicmp(current.c_str(), L"Winlogon") == 0) { nextDesktop = "Winlogon"; return true; }
        if (_wcsicmp(current.c_str(), L"Default") == 0) { nextDesktop = "Default"; return true; }
        // Unknown protected desktop (e.g. screen saver); treat as Winlogon switch.
        if (!isWinlogon) { nextDesktop = "Winlogon"; return true; }
        return false;
    };

    // Wait for start configuration from service first so pipe handshake completes cleanly.
    rc::svc::IpcHeader initHdr{};
    std::vector<uint8_t> initPayload;
    if (!ovRecv(initHdr, initPayload) ||
        initHdr.type != rc::svc::IPC_START_CONFIG ||
        initPayload.size() != sizeof(rc::svc::WorkerStartConfig)) {
        CloseHandle(pipe);
        return rc::svc::kWorkerExitFailed;
    }
    rc::svc::WorkerStartConfig wcfg{};
    memcpy(&wcfg, initPayload.data(), sizeof(wcfg));

    std::string switchTarget;
    if (detectDesktopSwitch(switchTarget)) {
        sendMsg(rc::svc::IPC_DESKTOP_CHANGED, switchTarget.data(), switchTarget.size());
        CloseHandle(pipe);
        return rc::svc::kWorkerExitDesktopChanged;
    }

    ScreenCapture capture;
    if (!capture.Initialize(wcfg.scale, "")) {
        logMsg("Failed to initialize monitor capture on " + expectedDesktop);
        CloseHandle(pipe);
        return rc::svc::kWorkerExitMonitorChanged;
    }
    const bool forceGdi = isWinlogon || (wcfg.forceGdi != 0);
    capture.BeginSession(forceGdi);

    InputSimulator input;
    input.Initialize(capture);

    rc::svc::WorkerHello hello{};
    hello.width = static_cast<uint16_t>(capture.GetWidth());
    hello.height = static_cast<uint16_t>(capture.GetHeight());
    hello.fullWidth = static_cast<uint16_t>(capture.GetFullWidth());
    hello.fullHeight = static_cast<uint16_t>(capture.GetFullHeight());
    hello.scale = capture.GetScale();
    hello.desktopIsWinlogon = isWinlogon ? 1 : 0;
    hello.h264Available = rc::video::available ? 1 : 0;
    if (!sendMsg(rc::svc::IPC_WORKER_HELLO, &hello, sizeof(hello))) {
        CloseHandle(pipe);
        return rc::svc::kWorkerExitFailed;
    }
    logMsg("Worker ready on " + expectedDesktop + " " + std::to_string(hello.width) + "x" +
           std::to_string(hello.height) + (forceGdi ? " (GDI)" : " (DXGI/GDI)"));

    std::atomic<bool> workerRunning{true};
    std::atomic<bool> keyframeReq{false};
    std::atomic<int> exitCode{rc::svc::kWorkerExitOk};

    std::thread rx([&] {
        while (workerRunning.load()) {
            rc::svc::IpcHeader hdr{};
            std::vector<uint8_t> payload;
            if (!ovRecv(hdr, payload)) {
                workerRunning = false;
                break;
            }
            if (hdr.type == rc::svc::IPC_SHUTDOWN) {
                workerRunning = false;
                break;
            }
            if (hdr.type == rc::svc::IPC_KEYFRAME_REQ) {
                keyframeReq = true;
                continue;
            }
            if (hdr.type == rc::svc::IPC_CONTROL_MOUSE && payload.size() == sizeof(ControlPacket)) {
                ControlPacket pkt{};
                memcpy(&pkt, payload.data(), sizeof(pkt));
                input.HandleMouse(pkt);
            } else if (hdr.type == rc::svc::IPC_CONTROL_KEYBOARD && payload.size() == sizeof(ControlPacket)) {
                ControlPacket pkt{};
                memcpy(&pkt, payload.data(), sizeof(pkt));
                input.HandleKeyboard(pkt);
            } else if (hdr.type == rc::svc::IPC_SPECIAL_KEY && payload.size() == sizeof(SpecialKeyPacket)) {
                SpecialKeyPacket pkt{};
                memcpy(&pkt, payload.data(), sizeof(pkt));
                if (pkt.keyCmd == 2) LockWorkStation();
                else if (pkt.keyCmd == 3 && !isWinlogon) ShellExecuteA(nullptr, "open", "taskmgr.exe", nullptr, nullptr, SW_SHOW);
            } else if (hdr.type == rc::svc::IPC_SET_CLIPBOARD && !isWinlogon && !payload.empty()) {
                std::string text(reinterpret_cast<const char*>(payload.data()), payload.size());
                ClipboardHelper::SetText(text);
            }
        }
    });

    const int fps = std::clamp<int>(wcfg.fps, 1, 60);
    const int quality = std::clamp<int>(wcfg.quality, 10, 100);
    bool useH264 = (wcfg.useH264 != 0) && rc::video::available &&
                   rc::video::validSize(capture.GetWidth(), capture.GetHeight());
    rc::video::HostH264Encoder encoder(wcfg.preferHardware != 0 && !isWinlogon);
    rc::video::FramePacer pacer;
    rc::video::AdaptiveStream adaptive(fps, quality);
    std::vector<uint8_t> encoded, packet;
    uint32_t frameId = 0;
    int consecutiveErrors = 0;
    DWORD lastClipCheck = 0;
    std::string lastClip;

    while (workerRunning.load()) {
        const auto startTime = rc::video::FramePacer::Clock::now();
        if (detectDesktopSwitch(switchTarget)) {
            input.ReleaseAllInputs();
            sendMsg(rc::svc::IPC_DESKTOP_CHANGED, switchTarget.data(), switchTarget.size());
            exitCode = rc::svc::kWorkerExitDesktopChanged;
            workerRunning = false;
            break;
        }
        if (!capture.StillSelected()) {
            input.ReleaseAllInputs();
            exitCode = rc::svc::kWorkerExitMonitorChanged;
            workerRunning = false;
            break;
        }
        if (!isWinlogon && GetTickCount() - lastClipCheck > 500) {
            lastClipCheck = GetTickCount();
            std::string clip = ClipboardHelper::GetText();
            if (!clip.empty() && clip != lastClip && clip.size() <= rc::svc::kMaxIpcClipboardBytes) {
                lastClip = clip;
                if (!sendMsg(rc::svc::IPC_CLIPBOARD_TEXT, clip.data(), clip.size())) {
                    workerRunning = false;
                    break;
                }
            }
        }
        if (keyframeReq.exchange(false) && useH264) {
            encoder.reset();
            capture.ResetFrameHistory();
        }

        bool changed = true, h264 = false, rateSkipped = false, desktopProtected = false;
        uint64_t captureUs = 0;
        const auto encStart = rc::video::FramePacer::Clock::now();
        if (!capture.CaptureAndEncode(encoded, adaptive.quality(), &changed,
                                      useH264 ? &encoder : nullptr, fps, &h264,
                                      adaptive.bitratePercent(), &rateSkipped, &captureUs, &desktopProtected)) {
            if (desktopProtected && detectDesktopSwitch(switchTarget)) {
                input.ReleaseAllInputs();
                sendMsg(rc::svc::IPC_DESKTOP_CHANGED, switchTarget.data(), switchTarget.size());
                exitCode = rc::svc::kWorkerExitDesktopChanged;
                workerRunning = false;
                break;
            }
            if (++consecutiveErrors >= 25) {
                exitCode = rc::svc::kWorkerExitMonitorChanged;
                workerRunning = false;
                break;
            }
            Sleep(60);
            continue;
        }
        consecutiveErrors = 0;
        const auto encUs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(rc::video::FramePacer::Clock::now() - encStart).count());
        if (!changed) {
            if (rateSkipped) adaptive.observeUs(GetTickCount64(), encUs, 0);
            else adaptive.observeIdle(GetTickCount64(), captureUs);
            std::this_thread::sleep_until(pacer.next(startTime, rc::video::FramePacer::Clock::now(), std::min(adaptive.fps(), encoder.maxFps())));
            continue;
        }
        if (useH264 && !h264) {
            useH264 = false;
            encoder.reset();
        }
        FrameHeader fh{};
        fh.frameId = frameId++;
        fh.dataSize = static_cast<uint32_t>(encoded.size());
        fh.width = static_cast<uint16_t>(capture.GetWidth());
        fh.height = static_cast<uint16_t>(capture.GetHeight());
        fh.quality = static_cast<uint8_t>(adaptive.quality());
        fh.scale = capture.GetScale();
        packet.resize(sizeof(fh) + encoded.size());
        memcpy(packet.data(), &fh, sizeof(fh));
        memcpy(packet.data() + sizeof(fh), encoded.data(), encoded.size());
        const auto sendStart = rc::video::FramePacer::Clock::now();
        if (!sendMsg(h264 ? rc::svc::IPC_FRAME_H264 : rc::svc::IPC_FRAME_JPEG, packet.data(), packet.size())) {
            workerRunning = false;
            break;
        }
        const auto sendUs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(rc::video::FramePacer::Clock::now() - sendStart).count());
        adaptive.observeUs(GetTickCount64(), encUs, sendUs);
        std::this_thread::sleep_until(pacer.next(startTime, rc::video::FramePacer::Clock::now(), std::min(adaptive.fps(), encoder.maxFps())));
    }

    input.ReleaseAllInputs();
    capture.EndSession();
    pipeCancel = true;
    CancelIoEx(pipe, nullptr);
    if (rx.joinable()) rx.join();
    CloseHandle(pipe);
    return exitCode.load();
}

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    rc::startup::trace.start("Host");
    if (!QueryElevation(g_isElevated)) {
        MessageBoxA(nullptr, "Could not verify the host's permissions. Sharing was not started.",
                    "Remote Expert Host", MB_OK | MB_ICONERROR);
        return 1;
    }
    EnableDPIAwareness();

    int argc=0;LPWSTR* args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if (args && argc == 6 && wcscmp(args[1], L"--service-worker") == 0 &&
        wcscmp(args[2], L"--pipe") == 0 && wcscmp(args[4], L"--desktop") == 0) {
        std::wstring pipeName(args[3]);
        std::wstring deskW(args[5]);
        LocalFree(args);
        std::string desk;
        for (wchar_t ch : deskW) desk.push_back(ch < 128 ? static_cast<char>(ch) : '?');
        return RunServiceWorker(pipeName, desk);
    }

    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX),ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    InstallCrashDiagnostics();

    // Only the visible native UI may open a protected startup profile that the host owner
    // previously enabled. The argument itself cannot set passwords, ACLs or grant access.
    g_trustedSignInRequested=!g_isElevated&&args&&argc==2&&wcscmp(args[1],L"--trusted-signin")==0;
    g_unattendedSetupRequested=g_isElevated&&args&&argc==2&&wcscmp(args[1],L"--unattended-setup")==0;
    if(args)LocalFree(args);

#ifdef RC_QT_UI
    return RunQtHostDashboard();
#else
    ShowD2DHostDashboard();
    return 0;
#endif
}

int main() {
    return WinMain(GetModuleHandle(nullptr), nullptr, GetCommandLineA(), SW_SHOW);
}

