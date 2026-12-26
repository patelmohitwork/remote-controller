/*
 * Remote Controller - Viewer Application
 * Connects to agent, receives encrypted frames, sends control commands
 * Features: Auto-scaling, contact management, secure handshake
 */

#include "rc_common.h"
#include "FileBrowserFilter.h"
#include "SessionPairing.h"
#include "TrustedCredentialStore.h"
#include "SessionConsent.h"
static_assert(GetPacketPayloadLimit(MSG_CONNECT_ACCEPT) == rc::consent::encodeAccept(false,false).size(), "Session grant must fit packet limit");
#include "TransferTelemetry.h"
#include "UploadPause.h"
#include "StreamStats.h"
#include "H264.h"
#include "VideoNegotiation.h"
#include "ConnectionInput.h"
#include "SessionDisconnect.h"
#include "ProtectedDesktopPolicy.h"
#include "LocalDiagnostics.h"
#include "StreamProfiles.h"
#include "ProcessMemory.h"
#include "CockpitDemo.h"
#include "NativeTheme.h"
#include "MinimalLayout.h"
#include "WebPanel.h"
#include "ChatUi.h"
#include "D2DLauncher.h"
#include "DeferredStartupRead.h"
#ifdef RC_QT_UI
#include "QtStreamProvider.h"
#include "QtViewerBridge.h"
#include <QClipboard>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QMetaObject>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <cstdio>
#endif
#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>
#include <commctrl.h>
#include <memory>
#include <mutex>
#include <thread>
#include <stdexcept>

// stb_image for JPEG decoding
#include "JpegCodec.h"

// ============================================================================
// CONFIGURATION
// ============================================================================

struct ViewerConfig {
    std::string agentIP;
    uint16_t port = RC_DEFAULT_PORT;
    std::string viewerName = "Viewer";
    std::string password;
    int requestedFPS = 60;
    bool preferH264 = true;
    int jpegQuality = 75;
    bool autoScale = true;
    int zoomMode = 0;  // 0=fit, 1=100%, 2=custom
    float customScale = 1.0f;
    bool autoReconnect = true;
    int reconnectAttempts = 3;
    int reconnectDelayMs = 1500;
};

ViewerConfig g_viewerConfig;

// Worker threads only update this model; the Files window renders it on a timer.
static std::mutex g_fileStatusMutex;
static std::string g_fileStatus = "Select a file on either side.";
static std::atomic<int> g_fileProgress{0};
static void SetFileStatus(std::string message, int progress=0) {
    g_fileProgress=std::clamp(progress,0,100);
    std::lock_guard<std::mutex> lock(g_fileStatusMutex);
    g_fileStatus = std::move(message);
}
static std::string GetFileStatus() {
    std::lock_guard<std::mutex> lock(g_fileStatusMutex);
    return g_fileStatus;
}
static void ShowTransferProgress(const char* label, uint64_t done, uint64_t total, uint64_t elapsedMs, uint64_t initialBytes=0) {
    const unsigned percent = total ? static_cast<unsigned>(std::min(100.0, 100.0 * double(done) / double(total))) : 100;
    const auto display = [](uint64_t bytes) {
        if (bytes < 1024) return std::to_string(bytes) + " B";
        return std::to_string(bytes / 1024) + " KB";
    };
    std::string details = std::string(label) + "  " + std::to_string(percent) + "%  (" + display(done) + " / " + display(total) + ")";
    const auto rate = initialBytes <= done && initialBytes <= total
        ? rc::transfer::estimateRate(done-initialBytes, total-initialBytes, elapsedMs) : rc::transfer::TransferRate{};
    if (rate.bytesPerSecond && done < total) {
        details += "  " + display(rate.bytesPerSecond) + "/s";
        if (rate.etaSeconds <= 24 * 60 * 60) {
            details += rate.etaSeconds < 60 ? "  ~" + std::to_string(rate.etaSeconds) + "s"
                : "  ~" + std::to_string((rate.etaSeconds + 59) / 60) + "min";
        }
    }
    SetFileStatus(details, percent);
}

class ViewerClient;
static ViewerClient* g_pViewerClient = nullptr;
bool SendChatToActiveClient(const std::string& text);
void ShowFileManagerWindow(HWND parentHwnd);
void UpdateRemoteFileListInUI(const char* path, const FileItem* items, uint32_t count);
void SendSpecialKeyToActiveClient(uint8_t keyCmd);

// ============================================================================
// VIEWER WINDOW
// ============================================================================

#define WM_APP_NEWFRAME (WM_APP + 1)
#define WM_APP_RESIZE   (WM_APP + 2)
#define WM_APP_DISCONNECT (WM_APP + 3)

class ViewerWindow {
private:
    HWND hWnd = nullptr;
    CRITICAL_SECTION cs;
    std::shared_ptr<std::vector<uint8_t>> framePixels;
    std::shared_ptr<std::vector<uint8_t>> decodeScratch;
    uint64_t lastScratchUse=0;
    uint64_t frameSerial=0,paintedSerial=0;
    rc::StreamStats paintedStats;
    HDC paintBuffer=nullptr;
    HBITMAP paintBitmap=nullptr;
    HGDIOBJ paintOld=nullptr;
    int paintW=0,paintH=0;
    void ClearPaintBuffer() {
        if(paintBuffer && paintOld) SelectObject(paintBuffer,paintOld);
        if(paintBuffer) DeleteDC(paintBuffer);
        if(paintBitmap) DeleteObject(paintBitmap);
        paintBuffer=nullptr;paintBitmap=nullptr;paintOld=nullptr;paintW=paintH=0;
    }
    HDC PaintBuffer(HDC screen,int w,int h) {
        if(paintBuffer && paintW==w && paintH==h)return paintBuffer;
        ClearPaintBuffer();
        paintBuffer=CreateCompatibleDC(screen);
        if(!paintBuffer)return screen;
        paintBitmap=CreateCompatibleBitmap(screen,w,h);
        if(!paintBitmap){ClearPaintBuffer();return screen;}
        paintOld=SelectObject(paintBuffer,paintBitmap);
        if(!paintOld || paintOld==HGDI_ERROR){paintOld=nullptr;ClearPaintBuffer();return screen;}
        paintW=w;paintH=h;
        return paintBuffer;
    }
    BITMAPINFO bmpInfo{};
    int imgWidth = 0;
    int imgHeight = 0;
    float imgScale = 1.0f;
    std::atomic<bool> hasFrame{false};
    std::atomic<bool> hostProtectedPaused{false};
    rc::StreamStats streamStats;
    bool frameH264 = false;
    bool showHud = false;
    bool toolbarExpanded = false;
    static constexpr int hudHeight = 0;
    static constexpr int toolbarHeight = 0;
    static constexpr int chatHeaderHeight = 52;
    static constexpr int chatComposerHeight = 58;
    std::string hostLabel = "Remote session";
    struct OverlayButton { int id; RECT rect; bool enabled; };
    std::vector<OverlayButton> overlayButtons;
    RECT overlayOuter{};
    RECT chatCloseRect{};
    int hoveredOverlayId = 0;
    int pressedOverlayId = 0;
    bool hoveredChatClose = false;
    bool pressedChatClose = false;
    bool trackingLeave = false;
    bool chatOpen=false, filesAllowed=false, chatAllowed=true;
    unsigned unreadChat=0;
    HWND chatList=nullptr, chatInput=nullptr, chatSend=nullptr;
    rc::chatui::FontPack uiFonts;
    rc::d2d::Surface d2dSurf;
    rc::d2d::ComPtr<ID2D1Bitmap> d2dFrameBmp;
    int d2dBmpW = 0, d2dBmpH = 0;
    uint64_t d2dBmpSerial = 0;
    rc::d2d::ChatList d2dChat;
    HFONT d2dEditFont = nullptr;
    RECT chatSendBtnRect{};
    bool hoveredChatSend = false, pressedChatSend = false;
    int videoWidth(int width) const {return rc::ui::videoWidth(width,chatOpen);}
    bool IsOverOverlay(int x, int y) const {
        if (overlayOuter.right > overlayOuter.left && PtInRect(&overlayOuter, POINT{x, y})) return true;
        if (chatOpen && hWnd) {
            RECT r{}; GetClientRect(hWnd, &r);
            if (x >= videoWidth(r.right - r.left)) return true;
        }
        return false;
    }
    void LayoutControls(HWND hwnd) {
        RECT r{}; GetClientRect(hwnd,&r);
        const int w=r.right,h=r.bottom;
        const float s = rc::d2d::WindowScale(hwnd);
        const int pane=rc::ui::chatWidth(w,chatOpen);
        if(chatOpen && pane>0) {
            const int px=w-pane;
            const int sendSize=static_cast<int>(36*s), padR=static_cast<int>(12*s), padL=static_cast<int>(12*s), gap=static_cast<int>(8*s);
            const int compH=static_cast<int>(chatComposerHeight*s);
            const int compTop=h-compH;
            const int inputW=std::max(40,pane-padL-padR-sendSize-gap);
            if(chatInput) {
                if (d2dEditFont) DeleteObject(d2dEditFont);
                d2dEditFont = rc::d2d::Context::Get().MakeGdiFont(static_cast<int>(14.0f*s), false);
                SendMessageW(chatInput, WM_SETFONT, reinterpret_cast<WPARAM>(d2dEditFont), TRUE);
                MoveWindow(chatInput,px+padL+static_cast<int>(12*s),compTop+static_cast<int>(20*s),
                           std::max(20,inputW-static_cast<int>(24*s)),static_cast<int>(19*s),TRUE);
            }
            chatSendBtnRect={w-padR-sendSize,compTop+static_cast<int>(11*s),w-padR,compTop+static_cast<int>(11*s)+sendSize};
            chatCloseRect={w-static_cast<int>(40*s),static_cast<int>(12*s),w-static_cast<int>(12*s),static_cast<int>(40*s)};
        } else {
            chatCloseRect={};
            chatSendBtnRect={};
        }
    }
    void UpdateChatButton() {
        if(hWnd) InvalidateRect(hWnd,nullptr,FALSE);
    }
    void ToggleChat(HWND hwnd) {
        if(!chatAllowed)return;
        chatOpen=!chatOpen;
        if(chatOpen)unreadChat=0;
        if(chatInput) ShowWindow(chatInput,chatOpen?SW_SHOW:SW_HIDE);
        LayoutControls(hwnd);
        if(chatOpen && chatInput) SetFocus(chatInput);
        else SetFocus(hwnd);
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    void AppendChat(const std::string& prefix,const std::string& message) {
        using rc::d2d::MsgKind;
        MsgKind kind=MsgKind::Incoming;
        std::string sender=prefix;
        while(!sender.empty() && (sender.back()==' ' || sender.back()==':')) sender.pop_back();
        if(sender=="You" || sender=="Me") { kind=MsgKind::Outgoing; sender="You"; }
        else if(sender=="System") { kind=MsgKind::System; }
        else if(sender.empty()) { sender="Host"; }
        d2dChat.Add(kind,sender,message);
        if(hWnd) InvalidateRect(hWnd,nullptr,FALSE);
    }
    static constexpr UINT_PTR hudTimer = 5;

    int videoHeight(int clientHeight) const {
        return std::max(0, clientHeight);
    }
    SOCKET sock = INVALID_SOCKET;
    SecureChannel* crypto = nullptr;
    std::function<void(const std::vector<std::string>&)> dropHandler;
    std::atomic<uint32_t>* sequence = nullptr;
    CRITICAL_SECTION* sendLock = nullptr;
#ifdef RC_QT_UI
public:
    std::function<void(const QImage&, int, int, uint64_t)> qtFrameSink;
    std::function<void(const std::string&)> qtChatSink;
    std::function<void(std::vector<uint8_t>)> qtFileListSink;
    std::function<void()> qtDisconnectSink;
    void RecordPaintedFrame(int w, int h) {
        EnterCriticalSection(&cs);
        paintedStats.record(GetTickCount64(), 0, w, h);
        LeaveCriticalSection(&cs);
    }
    void GetStatsSnapshot(rc::StreamSnapshot& stats, rc::StreamSnapshot& rendered, bool& h264) {
        EnterCriticalSection(&cs);
        const uint64_t now = GetTickCount64();
        stats = streamStats.snapshot(now);
        rendered = paintedStats.snapshot(now);
        h264 = frameH264;
        LeaveCriticalSection(&cs);
    }
    void ResetSessionState() {
        EnterCriticalSection(&cs);
        streamStats = {};
        paintedStats = {};
        hasFrame = false;
        framePixels.reset();
        decodeScratch.reset();
        frameSerial = paintedSerial = 0;
        imgWidth = imgHeight = 0;
        LeaveCriticalSection(&cs);
    }
private:
#endif

    // Window state
    int windowWidth = 1280;
    int windowHeight = 720;
    bool isFullscreen = false;
    RECT windowedRect{};
    LONG windowedStyle = 0;

public:
    ViewerWindow() {
        InitializeCriticalSection(&cs);
    }

    ~ViewerWindow() {
        ClearPaintBuffer();
        DeleteCriticalSection(&cs);
    }

    void SetFilesAllowed(bool allowed) {filesAllowed=allowed;}
    void SetTrustedControlOnly(bool trusted){chatAllowed=!trusted;}
    void SetHostProtectedPaused(bool paused){
        hostProtectedPaused.store(paused);
        if(hWnd) InvalidateRect(hWnd,nullptr,FALSE);
    }
    bool IsHostProtectedPaused() const { return hostProtectedPaused.load(); }
    void SetSocket(SOCKET s) { sock = s; }
    void SetCrypto(SecureChannel* c) { crypto = c; }
    void SetSequenceCounter(std::atomic<uint32_t>* counter, CRITICAL_SECTION* lock) { sequence = counter; sendLock = lock; }
    void SetDropHandler(const std::function<void(const std::vector<std::string>&)>& handler) { dropHandler = handler; }
    HWND GetHWnd() const { return hWnd; }

    // Receive worker owns scratch. Release the spare BGRA buffer during an idle
    // desktop; keep the actual last frame visible and preserve H.264 decoder state.
    void ReleaseIdleScratch(uint64_t now){
        if(decodeScratch&&now-lastScratchUse>=5000)decodeScratch.reset();
    }
    void UpdateFrame(const uint8_t* data, size_t count, int w, int h, float scale,
                     rc::video::Decoder* decoder) {
        if (!data || count == 0 || count > RC_MAX_PACKET_SIZE || w < 1 || h < 1 ||
            w > 8192 || h > 8192 || static_cast<uint64_t>(w) * h > 32'000'000 ||
            !std::isfinite(scale) || scale <= 0 || scale > 4) return;
        int decW = 0, decH = 0, comp = 0;
        auto pixels=std::move(decodeScratch);
        if(!pixels)pixels=std::make_shared<std::vector<uint8_t>>();
        if (decoder) {
            if (!rc::video::validSize(w,h) || !decoder->decode(data,count,*pixels,decW,decH) ||
                decW != w || decH != h) return;
        } else {
            if (!rc_jpeg_info(data, static_cast<int>(count), &decW, &decH, &comp) ||
                decW != w || decH != h) return;
            std::unique_ptr<unsigned char, decltype(&rc_jpeg_free)> rgb(
                rc_jpeg_load(data, static_cast<int>(count), &decW, &decH, &comp, 3), rc_jpeg_free);
            if (!rgb || decW != w || decH != h) return;
            // Reuse the previous buffer when no renderer still owns it.
            pixels->resize(static_cast<size_t>(w)*h*4);
            for (size_t i = 0; i < static_cast<size_t>(w)*h; ++i) {
                (*pixels)[i*4]=rgb.get()[i*3+2]; (*pixels)[i*4+1]=rgb.get()[i*3+1];
                (*pixels)[i*4+2]=rgb.get()[i*3]; (*pixels)[i*4+3]=255;
            }
        }

        EnterCriticalSection(&cs);
        const bool geometryChanged = imgWidth != decW || imgHeight != decH;
        imgWidth = decW;
        imgHeight = decH;
        imgScale = scale;
        if (frameH264 != (decoder != nullptr)) streamStats = {};
        frameH264 = decoder != nullptr;
        framePixels.swap(pixels);
        ++frameSerial;

        ZeroMemory(&bmpInfo, sizeof(bmpInfo));
        bmpInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmpInfo.bmiHeader.biWidth = decW;
        bmpInfo.bmiHeader.biHeight = -decH;  // Top-down
        bmpInfo.bmiHeader.biPlanes = 1;
        bmpInfo.bmiHeader.biBitCount = 32;
        bmpInfo.bmiHeader.biCompression = BI_RGB;

        streamStats.record(GetTickCount64(), count, decW, decH);
        hasFrame = true;
#ifdef RC_QT_UI
        QImage qtCopy;
        const uint64_t qtSerial = frameSerial;
        const bool sendQt = static_cast<bool>(qtFrameSink) && framePixels && !framePixels->empty();
        if (sendQt) {
            qtCopy = QImage(framePixels->data(), decW, decH, decW * 4, QImage::Format_RGB32).copy();
        }
#endif
        LeaveCriticalSection(&cs);
        if(pixels && pixels.use_count()==1)decodeScratch=std::move(pixels);
        lastScratchUse=GetTickCount64();
#ifdef RC_QT_UI
        if (sendQt) {
            qtFrameSink(qtCopy, decW, decH, qtSerial);
            return;
        }
#endif

        // Decode and stage on the worker; never wait on a synchronous UI repaint.
        if (hWnd) {
            InvalidateRect(hWnd, nullptr, FALSE);
            if (g_viewerConfig.autoScale && geometryChanged)
                PostMessage(hWnd, WM_APP_RESIZE, (WPARAM)decW, (LPARAM)decH);
        }
    }

    void SendMouseEvent(uint8_t mouseType, int imgX, int imgY, int16_t scrollDelta = 0) {
        if (sock == INVALID_SOCKET || !crypto || hostProtectedPaused.load()) return;

        ControlPacket pkt{};
        pkt.kind = 1;
        pkt.mouseType = mouseType;
        pkt.x = imgX;
        pkt.y = imgY;
        pkt.scrollDelta = scrollDelta;

        if (sequence && sendLock) {
            EnterCriticalSection(sendLock);
            NetworkHelper::SendPacket(sock, MSG_CONTROL_MOUSE, &pkt, sizeof(pkt), crypto, sequence->fetch_add(1));
            LeaveCriticalSection(sendLock);
        }
    }

    void SendKeyEvent(uint16_t vk, bool down) {
        if (sock == INVALID_SOCKET || !crypto || hostProtectedPaused.load()) return;

        ControlPacket pkt{};
        pkt.kind = 2;
        pkt.vk = vk;
        pkt.keyDown = down ? 1 : 0;

        if (sequence && sendLock) {
            EnterCriticalSection(sendLock);
            NetworkHelper::SendPacket(sock, MSG_CONTROL_KEYBOARD, &pkt, sizeof(pkt), crypto, sequence->fetch_add(1));
            LeaveCriticalSection(sendLock);
        }
    }

    void ToggleFullscreen() {
        if (!isFullscreen) {
            // Save current window state
            GetWindowRect(hWnd, &windowedRect);
            windowedStyle = GetWindowLong(hWnd, GWL_STYLE);

            // Go fullscreen
            MONITORINFO mi = { sizeof(mi) };
            GetMonitorInfo(MonitorFromWindow(hWnd, MONITOR_DEFAULTTOPRIMARY), &mi);

            SetWindowLong(hWnd, GWL_STYLE, windowedStyle & ~(WS_CAPTION | WS_THICKFRAME));
            SetWindowPos(hWnd, HWND_TOP,
                        mi.rcMonitor.left, mi.rcMonitor.top,
                        mi.rcMonitor.right - mi.rcMonitor.left,
                        mi.rcMonitor.bottom - mi.rcMonitor.top,
                        SWP_NOOWNERZORDER | SWP_FRAMECHANGED);

            isFullscreen = true;
        } else {
            // Restore windowed mode
            SetWindowLong(hWnd, GWL_STYLE, windowedStyle);
            SetWindowPos(hWnd, nullptr,
                        windowedRect.left, windowedRect.top,
                        windowedRect.right - windowedRect.left,
                        windowedRect.bottom - windowedRect.top,
                        SWP_NOOWNERZORDER | SWP_FRAMECHANGED);

            isFullscreen = false;
        }
    }

    double ComputeScale(int winW, int winH) {
        if (imgWidth <= 0 || imgHeight <= 0) return 1.0;

        switch (g_viewerConfig.zoomMode) {
            case 1: return 1.0;  // 100%
            case 2: return g_viewerConfig.customScale;  // Custom
            default: {  // Fit
                double sx = (double)winW / (double)imgWidth;
                double sy = (double)winH / (double)imgHeight;
                double s = (sx < sy) ? sx : sy;
                return (s <= 0.0) ? 1.0 : s;
            }
        }
    }

    void ConvertWindowToImageCoords(int winX, int winY, int& imgX, int& imgY) {
        EnterCriticalSection(&cs);
        RECT rc;
        GetClientRect(hWnd, &rc);
        int winW = rc.right - rc.left;
        int winH = rc.bottom - rc.top;

        winH = videoHeight(winH);
        winW = videoWidth(winW);
        double scale = ComputeScale(winW, winH);
        int destW = (int)(imgWidth * scale);
        int destH = (int)(imgHeight * scale);
        int destX = (winW - destW) / 2;
        int destY = toolbarHeight + (winH - destH) / 2;

        int localX = winX - destX;
        int localY = winY - destY;

        imgX = (int)(localX / scale);
        imgY = (int)(localY / scale);

        // Clamp
        if (imgX < 0) imgX = 0;
        if (imgY < 0) imgY = 0;
        if (imgX >= imgWidth) imgX = imgWidth - 1;
        if (imgY >= imgHeight) imgY = imgHeight - 1;
        LeaveCriticalSection(&cs);
    }

    bool IsInsideImage(int winX, int winY) {
        EnterCriticalSection(&cs);
        RECT rc;
        GetClientRect(hWnd, &rc);
        int winW = rc.right - rc.left;
        int winH = rc.bottom - rc.top;

        winH = videoHeight(winH);
        winW = videoWidth(winW);
        double scale = ComputeScale(winW, winH);
        int destW = (int)(imgWidth * scale);
        int destH = (int)(imgHeight * scale);
        int destX = (winW - destW) / 2;
        int destY = toolbarHeight + (winH - destH) / 2;

        const bool inside=(!IsOverOverlay(winX,winY) && winX>=0 && winX<winW && winY >= 0 && winY < winH && winX >= destX && winX < destX + destW &&
                winY >= destY && winY < destY + destH);
        LeaveCriticalSection(&cs);
        return inside;
    }

#define IDC_VIEWER_BTN_CHAT    4001
#define IDC_VIEWER_BTN_FILES   4002
#define IDC_VIEWER_BTN_FIT     4003
#define IDC_VIEWER_BTN_FULL    4004
#define IDC_VIEWER_BTN_CLOSE   4005
#define IDC_VIEWER_CHAT_SEND_INLINE 4006
#define IDC_VIEWER_BTN_PILL_TOGGLE 4010
#define IDC_VIEWER_BTN_STATS   4011
#define IDC_VIEWER_BTN_PILL_HIDE 4012

    int HitOverlay(int x, int y) const {
        for (const auto& b : overlayButtons) {
            if (b.enabled && PtInRect(&b.rect, POINT{x, y})) return b.id;
        }
        return 0;
    }

    void PaintFloatingOverlayD2D(float videoW, float winH, float scale, bool frameReady, bool stale,
                                 const rc::StreamSnapshot& stats, const rc::StreamSnapshot& rendered, bool h264) {
        using namespace rc::d2d;
        auto& ctx = Context::Get();
        overlayButtons.clear();
        auto toPx = [&](const D2D1_RECT_F& r) {
            return RECT{ static_cast<LONG>(r.left * scale), static_cast<LONG>(r.top * scale),
                         static_cast<LONG>(r.right * scale), static_cast<LONG>(r.bottom * scale) };
        };
        const float centerX = videoW * 0.5f;

        if (!toolbarExpanded) {
            const std::wstring hostW = Utf8ToWide(hostLabel);
            const float textW = d2dSurf.MeasureText(hostW, ctx.badge.Get());
            const bool showUnread = (unreadChat > 0 && !chatOpen);
            const float pillW = std::clamp(textW + (showUnread ? 58.0f : 46.0f), 96.0f, std::max(96.0f, videoW - 24.0f));
            const float pillH = 28.0f;
            D2D1_RECT_F pr = RectF(centerX - pillW * 0.5f, 12.0f, pillW, pillH);
            overlayOuter = toPx(pr);
            const bool hot = (hoveredOverlayId == IDC_VIEWER_BTN_PILL_TOGGLE);
            const bool down = (pressedOverlayId == IDC_VIEWER_BTN_PILL_TOGGLE);
            d2dSurf.Shadow(pr, pillH * 0.5f, 2.0f, 3.0f, true);
            d2dSurf.FillRoundBorder(pr, pillH * 0.5f,
                                    down ? col::surfaceHigh : hot ? col::surface : col::glassBg,
                                    hot ? col::borderStrong : col::borderSoft, 1.0f);
            d2dSurf.Circle(pr.left + 13.0f, pr.top + pillH * 0.5f, 3.5f,
                           frameReady && !stale ? col::live : col::borderStrong);
            d2dSurf.Text(hostW, D2D1::RectF(pr.left + 22.0f, pr.top, pr.right - (showUnread ? 32.0f : 22.0f), pr.bottom),
                         ctx.badge.Get(), col::ink, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
            if (showUnread) d2dSurf.Circle(pr.right - 25.0f, pr.top + pillH * 0.5f, 3.5f, col::accent);
            d2dSurf.Icon(rc::iconfonts::glyph::arrowDown, D2D1::RectF(pr.right - 22.0f, pr.top, pr.right - 6.0f, pr.bottom), 14.0f, col::muted);
            overlayButtons.push_back({ IDC_VIEWER_BTN_PILL_TOGGLE, overlayOuter, true });
        } else {
            struct Item { int id; const wchar_t* glyph; std::wstring label; bool active; bool enabled; bool dot; };
            std::vector<Item> items = {
                { IDC_VIEWER_BTN_FIT, g_viewerConfig.zoomMode == 1 ? rc::iconfonts::glyph::aspectRatio : rc::iconfonts::glyph::fitScreen,
                  g_viewerConfig.zoomMode == 1 ? L"1:1" : L"Fit", g_viewerConfig.zoomMode == 0, true, false },
                { IDC_VIEWER_BTN_FULL, isFullscreen ? rc::iconfonts::glyph::fullscreenExit : rc::iconfonts::glyph::fullscreen,
                  L"Full screen", isFullscreen, true, false },
                { IDC_VIEWER_BTN_FILES, rc::iconfonts::glyph::folderOpen, L"Files", false, filesAllowed, false },
                { IDC_VIEWER_BTN_CHAT, rc::iconfonts::glyph::chatBubbleOutline, L"Chat", chatOpen, chatAllowed, unreadChat > 0 && !chatOpen },
                { IDC_VIEWER_BTN_STATS, rc::iconfonts::glyph::monitoring, L"Stats", showHud, true, false },
            };
            const std::wstring liveText = frameReady ? (stale ? L"PAUSED" : L"LIVE") : L"WAIT";
            const float liveW = d2dSurf.MeasureText(liveText, ctx.badge.Get()) + 26.0f;
            float totalW = 8.0f + liveW + 13.0f;
            std::vector<float> widths;
            for (const auto& it : items) {
                float iw = d2dSurf.MeasureText(it.label, ctx.buttonSm.Get()) + 34.0f;
                widths.push_back(iw);
                totalW += iw + 4.0f;
            }
            const float discW = d2dSurf.MeasureText(L"Disconnect", ctx.buttonSm.Get()) + 34.0f;
            const float hideW = 30.0f;
            totalW += 13.0f + discW + 4.0f + hideW + 8.0f;

            const float barH = 44.0f;
            const float barX = std::max(8.0f, centerX - totalW * 0.5f);
            D2D1_RECT_F barR = RectF(barX, 12.0f, totalW, barH);
            overlayOuter = toPx(barR);
            d2dSurf.Shadow(barR, barH * 0.5f, 3.0f, 4.0f, true);
            d2dSurf.FillRoundBorder(barR, barH * 0.5f, col::glassBg, col::borderSoft, 1.0f);

            float x = barR.left + 8.0f;
            const float cy = barR.top + barH * 0.5f;
            D2D1_RECT_F liveR = RectF(x, barR.top + 8.0f, liveW, 28.0f);
            d2dSurf.FillRound(liveR, 14.0f, frameReady && !stale ? col::liveSoft : col::surfaceLow);
            d2dSurf.Circle(liveR.left + 10.0f, cy, 3.5f, frameReady && !stale ? col::live : col::borderStrong);
            d2dSurf.Text(liveText, D2D1::RectF(liveR.left + 16.0f, liveR.top, liveR.right - 6.0f, liveR.bottom),
                         ctx.badge.Get(), frameReady && !stale ? col::liveInk : col::muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            x += liveW + 6.0f;
            d2dSurf.Fill(RectF(x, barR.top + 11.0f, 1.0f, 22.0f), col::divider);
            x += 7.0f;

            for (size_t i = 0; i < items.size(); ++i) {
                const auto& it = items[i];
                D2D1_RECT_F br = RectF(x, barR.top + 6.0f, widths[i], 32.0f);
                const bool hot = it.enabled && (hoveredOverlayId == it.id);
                const bool down = it.enabled && (pressedOverlayId == it.id);
                if (it.active || hot || down) {
                    D2D1_COLOR_F bg = it.active ? (down ? col::accentSoftPrs : hot ? col::accentSoftHov : col::accentSoft)
                                                : (down ? col::surfaceHigh : col::surfaceLow);
                    d2dSurf.FillRound(br, 16.0f, bg);
                }
                D2D1_COLOR_F fg = it.active ? col::accent : col::ink;
                D2D1_COLOR_F ic = it.active ? col::accent : col::muted;
                if (!it.enabled) { fg.a = 0.45f; ic.a = 0.45f; }
                d2dSurf.Icon(it.glyph, D2D1::RectF(br.left + 8.0f, br.top, br.left + 24.0f, br.bottom), 14.0f, ic);
                d2dSurf.Text(it.label, D2D1::RectF(br.left + 27.0f, br.top, br.right - 6.0f, br.bottom),
                             ctx.buttonSm.Get(), fg, DWRITE_TEXT_ALIGNMENT_LEADING);
                if (it.dot) d2dSurf.Circle(br.right - 7.0f, br.top + 7.0f, 3.5f, col::accent);
                overlayButtons.push_back({ it.id, toPx(br), it.enabled });
                x += widths[i] + 4.0f;
            }
            d2dSurf.Fill(RectF(x + 2.0f, barR.top + 11.0f, 1.0f, 22.0f), col::divider);
            x += 9.0f;

            D2D1_RECT_F dr = RectF(x, barR.top + 6.0f, discW, 32.0f);
            const bool dHot = (hoveredOverlayId == IDC_VIEWER_BTN_CLOSE);
            const bool dDown = (pressedOverlayId == IDC_VIEWER_BTN_CLOSE);
            d2dSurf.FillRound(dr, 16.0f, dDown ? col::dangerPressed : dHot ? col::dangerHover : col::danger);
            d2dSurf.Icon(rc::iconfonts::glyph::callEnd, D2D1::RectF(dr.left + 8.0f, dr.top, dr.left + 24.0f, dr.bottom), 14.0f, col::white);
            d2dSurf.Text(L"Disconnect", D2D1::RectF(dr.left + 27.0f, dr.top, dr.right - 6.0f, dr.bottom),
                         ctx.buttonSm.Get(), col::white);
            overlayButtons.push_back({ IDC_VIEWER_BTN_CLOSE, toPx(dr), true });
            x += discW + 4.0f;

            D2D1_RECT_F hr = RectF(x, barR.top + 6.0f, hideW, 32.0f);
            if (hoveredOverlayId == IDC_VIEWER_BTN_PILL_HIDE || pressedOverlayId == IDC_VIEWER_BTN_PILL_HIDE) {
                d2dSurf.FillRound(hr, 16.0f, pressedOverlayId == IDC_VIEWER_BTN_PILL_HIDE ? col::surfaceHigh : col::surfaceLow);
            }
            d2dSurf.Icon(rc::iconfonts::glyph::arrowUp, hr, 14.0f, col::muted);
            overlayButtons.push_back({ IDC_VIEWER_BTN_PILL_HIDE, toPx(hr), true });
        }

        if (showHud) {
            char label[192] = "WAITING FOR FIRST FRAME";
            if (stats.hasFrame) {
                std::snprintf(label, sizeof(label), "%s  \xC2\xB7  %u x %u  \xC2\xB7  %.1f dec / %.1f paint FPS  \xC2\xB7  %.2f Mb/s  \xC2\xB7  %s",
                              stats.stale ? "PAUSED" : "LIVE", stats.width, stats.height,
                              stats.framesPerSecond, rendered.framesPerSecond, stats.payloadMbps, h264 ? "H.264" : "JPEG");
            }
            const std::wstring wl = Utf8ToWide(label);
            const float hudW = std::min(videoW - 24.0f, d2dSurf.MeasureText(wl, ctx.monoSm.Get()) + 38.0f);
            D2D1_RECT_F hr = RectF(12.0f, winH - 46.0f, hudW, 34.0f);
            d2dSurf.Shadow(hr, 17.0f, 2.0f, 3.0f, true);
            d2dSurf.FillRoundBorder(hr, 17.0f, col::glassBg, col::borderSoft, 1.0f);
            d2dSurf.Circle(hr.left + 13.0f, hr.top + 17.0f, 3.5f, stats.hasFrame && !stats.stale ? col::live : col::borderStrong);
            d2dSurf.Text(wl, D2D1::RectF(hr.left + 23.0f, hr.top, hr.right - 12.0f, hr.bottom),
                         ctx.monoSm.Get(), col::ink, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);

            const std::wstring hint = L"F8: stats  \u00B7  F11: full screen  \u00B7  Esc: hide";
            const float hintW = d2dSurf.MeasureText(hint, ctx.smallText.Get()) + 24.0f;
            if (videoW >= hudW + hintW + 36.0f) {
                D2D1_RECT_F kr = RectF(videoW - 12.0f - hintW, winH - 46.0f, hintW, 34.0f);
                d2dSurf.FillRoundBorder(kr, 17.0f, col::glassBg, col::borderSoft, 1.0f);
                d2dSurf.Text(hint, kr, ctx.smallText.Get(), col::muted, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        ViewerWindow* self = (ViewerWindow*)GetWindowLongPtr(hwnd, GWLP_USERDATA);

        switch (msg) {
        case WM_SYSCOMMAND:
            if ((wParam & 0xFFF0) == 0xE210) {
                SendSpecialKeyToActiveClient(1);
                return 0;
            }
            break;

        case WM_TIMER:
            if (wParam == hudTimer && self && self->showHud) {
                RECT client{};
                GetClientRect(hwnd, &client);
                client.top = std::max(0L, client.bottom - 64);
                InvalidateRect(hwnd, &client, FALSE);
                return 0;
            }
            break;
        case WM_CREATE: {
            CREATESTRUCT* cs = (CREATESTRUCT*)lParam;
            SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
            SetTimer(hwnd, hudTimer, 300, nullptr);
            self=static_cast<ViewerWindow*>(cs->lpCreateParams);
            if(!self)return -1;
            if (HMENU sysMenu = GetSystemMenu(hwnd, FALSE)) {
                InsertMenuW(sysMenu, 0, MF_BYPOSITION | MF_STRING, 0xE210, L"Send Ctrl+Alt+Del (unattended service)");
                InsertMenuW(sysMenu, 1, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
            }
            rc::d2d::Context::Get();
            self->chatInput=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL|WS_TABSTOP,
                0,0,1,1,hwnd,nullptr,nullptr,nullptr);
            if(self->chatInput) {
                SendMessageW(self->chatInput,EM_SETLIMITTEXT,511,0);
                SendMessageW(self->chatInput,EM_SETCUEBANNER,FALSE,reinterpret_cast<LPARAM>(L"Type a message..."));
                rc::d2d::HookEnter(self->chatInput,IDC_VIEWER_CHAT_SEND_INLINE);
            }
            self->d2dChat.items.clear();
            self->d2dChat.Add(rc::d2d::MsgKind::System,"System",
                              "Encrypted chat ready with "+self->hostLabel+".");
            self->LayoutControls(hwnd);
            return 0;
        }

        case WM_CTLCOLOREDIT:
            SetBkColor(reinterpret_cast<HDC>(wParam),RGB(255,255,255));
            SetTextColor(reinterpret_cast<HDC>(wParam),RGB(24,28,29));
            return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_VIEWER_BTN_CHAT && self) {
                self->ToggleChat(hwnd);
                return 0;
            }
            if (id == IDC_VIEWER_BTN_PILL_TOGGLE && self) {
                self->toolbarExpanded = true;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id == IDC_VIEWER_BTN_PILL_HIDE && self) {
                self->toolbarExpanded = false;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id == IDC_VIEWER_BTN_STATS && self) {
                self->showHud = !self->showHud;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if(id==IDC_VIEWER_CHAT_SEND_INLINE && self && self->chatOpen) {
                wchar_t message[512]{};
                GetWindowTextW(self->chatInput,message,512);
                std::wstring ws(message);
                while(!ws.empty() && std::iswspace(ws.front())) ws.erase(ws.begin());
                while(!ws.empty() && std::iswspace(ws.back())) ws.pop_back();
                if(!ws.empty()) {
                    int n=WideCharToMultiByte(CP_UTF8,0,ws.c_str(),static_cast<int>(ws.size()),nullptr,0,nullptr,nullptr);
                    std::string utf8(n,'\0');
                    WideCharToMultiByte(CP_UTF8,0,ws.c_str(),static_cast<int>(ws.size()),utf8.data(),n,nullptr,nullptr);
                    if(SendChatToActiveClient(utf8)) {
                        self->AppendChat("You: ",utf8);
                        SetWindowTextW(self->chatInput,L"");
                    }
                }
                SetFocus(self->chatInput);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (id == IDC_VIEWER_BTN_FILES && self && self->filesAllowed) {
                ShowFileManagerWindow(hwnd);
                return 0;
            }
            if (id == IDC_VIEWER_BTN_FIT) {
                g_viewerConfig.zoomMode = (g_viewerConfig.zoomMode == 1) ? 0 : 1;
                g_viewerConfig.customScale = 1.0f;
                SetFocus(hwnd); InvalidateRect(hwnd,nullptr,FALSE); return 0;
            }
            if (id == IDC_VIEWER_BTN_FULL) {
                if (self) self->ToggleFullscreen();
                SetFocus(hwnd); return 0;
            }
            if (id == IDC_VIEWER_BTN_CLOSE) {
                DestroyWindow(hwnd); return 0;
            }
            if (self && lParam == reinterpret_cast<LPARAM>(self->chatInput) &&
                (HIWORD(wParam) == EN_CHANGE || HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }

        case WM_APP_RESIZE: {
            int imgW = (int)wParam;
            int imgH = (int)lParam;

            RECT rc = {0, 0, imgW, imgH};
            DWORD style = GetWindowLong(hwnd, GWL_STYLE);
            AdjustWindowRect(&rc, style, FALSE);

            RECT curRect;
            GetWindowRect(hwnd, &curRect);

            int screenW = GetSystemMetrics(SM_CXSCREEN);
            int screenH = GetSystemMetrics(SM_CYSCREEN);
            int newW = (int)std::min(std::max(640L,rc.right-rc.left), (LONG)(screenW - 100));
            int newH = (int)std::min(std::max(330L,rc.bottom-rc.top), (LONG)(screenH - 100));

            MoveWindow(hwnd, curRect.left, curRect.top, newW, newH, TRUE);
            return 0;
        }

        case WM_DROPFILES: {
            HDROP drop = (HDROP)wParam;
            if (!self || !self->dropHandler) {
                DragFinish(drop);
                return 0;
            }

            UINT fileCount = DragQueryFileA(drop, 0xFFFFFFFF, nullptr, 0);
            std::vector<std::string> droppedFiles;
            droppedFiles.reserve(fileCount);

            for (UINT i = 0; i < fileCount; i++) {
                UINT pathLen = DragQueryFileA(drop, i, nullptr, 0);
                std::vector<char> buffer(pathLen + 1);
                DragQueryFileA(drop, i, buffer.data(), (UINT)buffer.size());
                droppedFiles.push_back(buffer.data());
            }

            DragFinish(drop);
            self->dropHandler(droppedFiles);
            return 0;
        }

        case WM_APP_DISCONNECT:
            // Close window immediately when agent disconnects
            DestroyWindow(hwnd);
            return 0;

        case WM_APP + 10: {
            std::unique_ptr<std::string> message(reinterpret_cast<std::string*>(lParam));
            if(message && self) {
                self->AppendChat("Host: ",*message);
                if(!self->chatOpen){self->unreadChat=std::min(99u,self->unreadChat+1);self->UpdateChatButton();}
            }
            return 0;
        }

        case WM_APP + 11: {
            std::vector<uint8_t>* pData = (std::vector<uint8_t>*)lParam;
            if (pData && pData->size() >= sizeof(FileListResponseHeader)) {
                FileListResponseHeader* hdr = (FileListResponseHeader*)pData->data();
                uint32_t count = hdr->itemCount;
                size_t available = pData->size() - sizeof(FileListResponseHeader);
                if (memchr(hdr->path,0,sizeof(hdr->path)) && count <= 4096 && count <= available / sizeof(FileItem)) {
                    FileItem* items = (FileItem*)(pData->data() + sizeof(FileListResponseHeader));
                    UpdateRemoteFileListInUI(hdr->path, items, count);
                }
                delete pData;
            }
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);

            RECT rc;
            GetClientRect(hwnd, &rc);
            int winWPx = rc.right - rc.left;
            int winHPx = rc.bottom - rc.top;

            if (self && winWPx > 0 && winHPx > 0 && self->d2dSurf.Ensure(hwnd)) {
                using namespace rc::d2d;
                self->d2dSurf.SyncDpi();
                const float s = WindowScale(hwnd);
                const float winW = winWPx / s;
                const float winH = winHPx / s;
                const int videoWPx = self->videoWidth(winWPx);
                const float videoW = videoWPx / s;
                auto& ctx = Context::Get();

                std::shared_ptr<std::vector<uint8_t>> frame;
                uint64_t serial = 0;
                int fw = 0, fh = 0;
                double imgScale = 1;
                bool h264 = false;
                rc::StreamSnapshot stats{};
                EnterCriticalSection(&self->cs);
                frame = self->framePixels;
                serial = self->frameSerial;
                fw = self->imgWidth; fh = self->imgHeight;
                imgScale = self->ComputeScale(videoWPx, winHPx);
                stats = self->streamStats.snapshot(GetTickCount64());
                h264 = self->frameH264;
                LeaveCriticalSection(&self->cs);

                const bool frameReady = frame && !frame->empty() && fw > 0 && fh > 0;
                if (frameReady) {
                    if (!self->d2dFrameBmp || self->d2dBmpW != fw || self->d2dBmpH != fh) {
                        self->d2dFrameBmp.Reset();
                        D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
                            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
                        if (SUCCEEDED(self->d2dSurf.rt->CreateBitmap(D2D1::SizeU(fw, fh), bp, &self->d2dFrameBmp))) {
                            self->d2dBmpW = fw; self->d2dBmpH = fh; self->d2dBmpSerial = 0;
                        }
                    }
                    if (self->d2dFrameBmp && serial != self->d2dBmpSerial) {
                        D2D1_RECT_U dst = D2D1::RectU(0, 0, fw, fh);
                        const HRESULT copied=self->d2dFrameBmp->CopyFromMemory(&dst, frame->data(), static_cast<UINT32>(fw * 4));
                        if(FAILED(copied)){self->d2dFrameBmp.Reset();self->d2dBmpSerial=0;}
                        else self->d2dBmpSerial = serial;
                        if (SUCCEEDED(copied)&&serial != self->paintedSerial) {
                            self->paintedSerial = serial;
                            self->paintedStats.record(GetTickCount64(), 0, fw, fh);
                        }
                    }
                }

                self->d2dSurf.rt->BeginDraw();
                self->d2dSurf.Fill(RectF(0, 0, videoW, winH), col::canvasBg);

                self->d2dSurf.rt->PushAxisAlignedClip(RectF(0, 0, videoW, winH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                if (frameReady && self->d2dFrameBmp) {
                    const float dw = static_cast<float>(fw * imgScale) / s;
                    const float dh = static_cast<float>(fh * imgScale) / s;
                    const float dx = (videoW - dw) * 0.5f;
                    const float dy = (winH - dh) * 0.5f;
                    self->d2dSurf.rt->DrawBitmap(self->d2dFrameBmp.Get(), RectF(dx, dy, dw, dh), 1.0f,
                                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                } else {
                    const float cw = std::min(std::max(260.0f, videoW - 64.0f), 480.0f);
                    const float ch = std::min(std::max(160.0f, winH - 120.0f), 220.0f);
                    const float cx = (videoW - cw) * 0.5f;
                    const float cy = (winH - ch) * 0.5f;
                    D2D1_RECT_F card = RectF(cx, cy, cw, ch);
                    self->d2dSurf.FillRoundBorder(card, 16.0f, col::canvasCard, col::canvasBorder, 1.0f);
                    D2D1_RECT_F badge = RectF(videoW * 0.5f - 28.0f, cy + 34.0f, 56.0f, 56.0f);
                    self->d2dSurf.FillRoundBorder(badge, 12.0f, Hex(0x00555D, 0.30f), Hex(0xC7E5E9, 0.35f), 1.0f);
                    self->d2dSurf.Icon(rc::iconfonts::glyph::desktopWindows, badge, 22.0f, col::accentSoft);
                    self->d2dSurf.Text(L"Connected to " + Utf8ToWide(self->hostLabel),
                                       RectF(cx + 20.0f, cy + 104.0f, cw - 40.0f, 26.0f), ctx.heading.Get(), col::canvasText,
                                       DWRITE_TEXT_ALIGNMENT_CENTER);
                    self->d2dSurf.Text(L"Waiting for video frames\u2026",
                                       RectF(cx + 20.0f, cy + 132.0f, cw - 40.0f, 22.0f), ctx.mono.Get(), col::canvasMuted,
                                       DWRITE_TEXT_ALIGNMENT_CENTER);
                    self->d2dSurf.Text(L"Click the top pill to open controls  \u00B7  F8 stats  \u00B7  F11 full screen",
                                       RectF(cx + 16.0f, cy + 166.0f, cw - 32.0f, 20.0f), ctx.smallText.Get(), col::canvasMuted,
                                       DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                const auto rendered = self->paintedStats.snapshot(GetTickCount64());
                const bool pausedForUac = self->hostProtectedPaused.load();
                self->PaintFloatingOverlayD2D(videoW, winH, s, stats.hasFrame, stats.stale || pausedForUac, stats, rendered, h264);
                if (pausedForUac) {
                    const std::wstring notice = L"Paused \u2014 Windows UAC prompt on host PC. Complete it locally to resume.";
                    const float bannerW = std::min(std::max(260.0f, videoW - 32.0f), self->d2dSurf.MeasureText(notice, ctx.buttonSm.Get()) + 36.0f);
                    const float bannerY = self->toolbarExpanded ? 66.0f : 50.0f;
                    D2D1_RECT_F br = RectF((videoW - bannerW) * 0.5f, bannerY, bannerW, 34.0f);
                    self->d2dSurf.Shadow(br, 17.0f, 2.0f, 3.0f, true);
                    self->d2dSurf.FillRoundBorder(br, 17.0f, Hex(0x181C1D, 0.90f), Hex(0xF59E0B, 0.70f), 1.0f);
                    self->d2dSurf.Text(notice, br, ctx.buttonSm.Get(), Hex(0xFEF3C7, 1.0f),
                                       DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
                }
                self->d2dSurf.rt->PopAxisAlignedClip();

                // Slide-over white/teal Chat drawer
                if (self->chatOpen && videoW < winW) {
                    const float px = videoW;
                    const float pw = winW - px;
                    self->d2dSurf.Fill(RectF(px, 0, pw, winH), col::surface);
                    self->d2dSurf.Fill(RectF(px, 0, 1.0f, winH), col::border);

                    D2D1_RECT_F iconBadge = RectF(px + 14.0f, 12.0f, 28.0f, 28.0f);
                    self->d2dSurf.FillRound(iconBadge, 6.0f, col::accentSoft);
                    self->d2dSurf.Icon(rc::iconfonts::glyph::chatBubbleOutline, iconBadge, 14.0f, col::accent);
                    self->d2dSurf.Text(L"Session chat", RectF(px + 50.0f, 8.0f, pw - 94.0f, 20.0f), ctx.heading.Get(), col::ink);
                    self->d2dSurf.Circle(px + 53.5f, 35.0f, 3.5f, col::live);
                    self->d2dSurf.Text(Utf8ToWide(self->hostLabel) + L" \u00B7 Encrypted",
                                       RectF(px + 62.0f, 26.0f, pw - 106.0f, 18.0f), ctx.smallText.Get(), col::muted,
                                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);

                    D2D1_RECT_F cr = RectF(winW - 40.0f, 12.0f, 28.0f, 28.0f);
                    if (self->hoveredChatClose || self->pressedChatClose) {
                        self->d2dSurf.FillRound(cr, 6.0f, self->pressedChatClose ? col::surfaceHigh : col::surfaceLow);
                    }
                    self->d2dSurf.Icon(rc::iconfonts::glyph::close, cr, 14.0f, col::muted);
                    self->d2dSurf.Fill(RectF(px + 1.0f, static_cast<float>(chatHeaderHeight - 1), pw - 1.0f, 1.0f), col::divider);

                    // Message bubbles
                    const float compTop = winH - static_cast<float>(chatComposerHeight);
                    self->d2dChat.Draw(self->d2dSurf, RectF(px + 1.0f, static_cast<float>(chatHeaderHeight),
                                                            pw - 1.0f, std::max(10.0f, compTop - static_cast<float>(chatHeaderHeight))));

                    // Composer
                    self->d2dSurf.Fill(RectF(px + 1.0f, compTop, pw - 1.0f, 1.0f), col::divider);
                    const float sendSize = 36.0f, padL = 12.0f, padR = 12.0f, gap = 8.0f;
                    const float inputW = std::max(40.0f, pw - padL - padR - sendSize - gap);
                    self->d2dSurf.InputFrame(RectF(px + padL, compTop + 11.0f, inputW, 36.0f),
                                             false, GetFocus() == self->chatInput, true);

                    wchar_t cur[4]{};
                    const bool canSend = self->chatInput && GetWindowTextW(self->chatInput, cur, 4) > 0;
                    D2D1_RECT_F sr = RectF(winW - padR - sendSize, compTop + 11.0f, sendSize, sendSize);
                    self->d2dSurf.FillRoundBorder(sr, 8.0f,
                        !canSend ? col::surfaceLow : self->pressedChatSend ? col::accentPressed : self->hoveredChatSend ? col::accentHover : col::accent,
                        canSend ? col::accent : col::divider, canSend ? 0.0f : 1.0f);
                    self->d2dSurf.Icon(rc::iconfonts::glyph::send, sr, 15.0f, canSend ? col::white : col::muted);
                }

                if (self->d2dSurf.rt->EndDraw() == D2DERR_RECREATE_TARGET) {
                    self->d2dFrameBmp.Reset();
                    self->d2dSurf.Reset();
                }
            }

            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (self) {
                self->trackingLeave = false;
                self->hoveredOverlayId = 0; self->pressedOverlayId = 0;
                self->hoveredChatClose = self->pressedChatClose = false;
                self->hoveredChatSend = self->pressedChatSend = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        // Mouse events (floating pill toolbar + chat header/send intercepted before remote control)
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP: {
            if (!self) break;
            int x = GET_X_LPARAM(lParam);
            int y = GET_Y_LPARAM(lParam);

            if (msg == WM_MOUSEMOVE) {
                if (!self->trackingLeave) {
                    TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                    TrackMouseEvent(&tme);
                    self->trackingLeave = true;
                }
                const int newHover = self->HitOverlay(x, y);
                const bool newCloseHover = self->chatOpen && PtInRect(&self->chatCloseRect, POINT{x, y});
                const bool newSendHover = self->chatOpen && PtInRect(&self->chatSendBtnRect, POINT{x, y});
                if (newHover != self->hoveredOverlayId || newCloseHover != self->hoveredChatClose || newSendHover != self->hoveredChatSend) {
                    self->hoveredOverlayId = newHover;
                    self->hoveredChatClose = newCloseHover;
                    self->hoveredChatSend = newSendHover;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                if (newHover || newCloseHover || newSendHover) {
                    SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
                    return 0;
                }
            } else if (msg == WM_LBUTTONDOWN) {
                const int hit = self->HitOverlay(x, y);
                if (hit) {
                    self->pressedOverlayId = hit;
                    SetCapture(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (self->chatOpen && PtInRect(&self->chatCloseRect, POINT{x, y})) {
                    self->pressedChatClose = true;
                    SetCapture(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (self->chatOpen && PtInRect(&self->chatSendBtnRect, POINT{x, y})) {
                    self->pressedChatSend = true;
                    SetCapture(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            } else if (msg == WM_LBUTTONUP) {
                if (self->pressedOverlayId) {
                    const int pressed = self->pressedOverlayId;
                    self->pressedOverlayId = 0;
                    ReleaseCapture();
                    const int hit = self->HitOverlay(x, y);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    if (hit == pressed) {
                        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(static_cast<WORD>(hit), BN_CLICKED), 0);
                    }
                    return 0;
                }
                if (self->pressedChatClose) {
                    self->pressedChatClose = false;
                    ReleaseCapture();
                    if (self->chatOpen && PtInRect(&self->chatCloseRect, POINT{x, y})) self->ToggleChat(hwnd);
                    else InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (self->pressedChatSend) {
                    self->pressedChatSend = false;
                    ReleaseCapture();
                    if (self->chatOpen && PtInRect(&self->chatSendBtnRect, POINT{x, y})) {
                        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_VIEWER_CHAT_SEND_INLINE, BN_CLICKED), 0);
                    } else {
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
            }

            if (self->IsOverOverlay(x, y)) return 0;
            if (!self->hasFrame) break;
            if (!self->IsInsideImage(x, y)) return 0;

            int imgX, imgY;
            self->ConvertWindowToImageCoords(x, y, imgX, imgY);

            uint8_t mouseType = 1;
            if (msg == WM_LBUTTONDOWN) mouseType = 2;
            else if (msg == WM_LBUTTONUP) mouseType = 3;
            else if (msg == WM_RBUTTONDOWN) mouseType = 4;
            else if (msg == WM_RBUTTONUP) mouseType = 5;

            self->SendMouseEvent(mouseType, imgX, imgY);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (!self) break;

            POINT pt;
            pt.x = GET_X_LPARAM(lParam);
            pt.y = GET_Y_LPARAM(lParam);
            ScreenToClient(hwnd, &pt);

            if (self->chatOpen) {
                RECT cr{}; GetClientRect(hwnd, &cr);
                if (pt.x >= self->videoWidth(cr.right - cr.left)) {
                    const float s = rc::d2d::WindowScale(hwnd);
                    const float viewH = (cr.bottom - cr.top) / s - static_cast<float>(chatHeaderHeight + chatComposerHeight);
                    self->d2dChat.Wheel(static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)), std::max(10.0f, viewH));
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            if (!self->hasFrame) break;
            if (!self->IsInsideImage(pt.x, pt.y)) return 0;

            int imgX, imgY;
            self->ConvertWindowToImageCoords(pt.x, pt.y, imgX, imgY);

            int16_t delta = GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA;
            self->SendMouseEvent(6, imgX, imgY, delta);
            return 0;
        }

        // Keyboard events
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            uint16_t vk = (uint16_t)wParam;

            // Local hotkeys
            if (vk == VK_F8) {
                if (self && !(lParam & (1LL << 30))) {
                    self->showHud = !self->showHud;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (vk == VK_F11) {
                if (self) self->ToggleFullscreen();
                return 0;
            }
            if (vk == VK_ESCAPE && self) {
                if (self->chatOpen) { self->ToggleChat(hwnd); return 0; }
                if (self->toolbarExpanded) { self->toolbarExpanded = false; InvalidateRect(hwnd, nullptr, FALSE); return 0; }
                if (self->isFullscreen) { self->ToggleFullscreen(); return 0; }
            }
            // Zoom controls: Ctrl+Plus, Ctrl+Minus, Ctrl+0
            if (GetKeyState(VK_CONTROL) & 0x8000) {
                if (vk == VK_OEM_PLUS || vk == VK_ADD) {
                    g_viewerConfig.customScale += 0.1f;
                    g_viewerConfig.zoomMode = 2;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) {
                    g_viewerConfig.customScale -= 0.1f;
                    if (g_viewerConfig.customScale < 0.1f) g_viewerConfig.customScale = 0.1f;
                    g_viewerConfig.zoomMode = 2;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                if (vk == '0') {
                    g_viewerConfig.zoomMode = 0;  // Reset to fit
                    g_viewerConfig.customScale = 1.0f;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            if (self) self->SendKeyEvent(vk, true);
            return 0;
        }

        case WM_KEYUP:
        case WM_SYSKEYUP: {
            uint16_t vk = (uint16_t)wParam;
            if (vk == VK_F8 || vk == VK_F11 || vk == VK_ESCAPE) return 0;
            if (self) self->SendKeyEvent(vk, false);
            return 0;
        }

        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize.x=640;
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize.y=330;
            return 0;
        case WM_SIZE:
            if(self&&wParam==SIZE_MINIMIZED){
                // Decode keeps only the latest frame; free the invisible GPU bitmap
                // and render target until the window is restored.
                self->d2dFrameBmp.Reset();self->d2dBmpSerial=0;self->d2dSurf.Reset();self->ClearPaintBuffer();
                return 0;
            }
            if(self)self->LayoutControls(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_DESTROY:
            if(self){
                self->d2dFrameBmp.Reset();
                self->d2dSurf.Reset();
                if(self->d2dEditFont){DeleteObject(self->d2dEditFont);self->d2dEditFont=nullptr;}
                self->ClearPaintBuffer();
                self->uiFonts.Destroy();
            }
            KillTimer(hwnd, hudTimer);
            PostQuitMessage(0);
            return 0;
        }

        return DefWindowProc(hwnd, msg, wParam, lParam);
    }

    bool Create(const std::string& title) {
        const std::string prefix = "Remote Viewer - ";
        hostLabel = (title.rfind(prefix, 0) == 0 && title.size() > prefix.size())
            ? title.substr(prefix.size()) : title;
        EnterCriticalSection(&cs);
        streamStats = {};
        hasFrame = false;
        toolbarExpanded = false;
        showHud = false;
        chatOpen = false;
        unreadChat = 0;
        hoveredOverlayId = pressedOverlayId = 0;
        hoveredChatClose = pressedChatClose = false;
        trackingLeave = false;
        overlayOuter = {};
        overlayButtons.clear();
        framePixels.reset();decodeScratch.reset();
        frameSerial=paintedSerial=0;paintedStats={};
        imgWidth = imgHeight = 0;
        LeaveCriticalSection(&cs);
        HINSTANCE hInstance = GetModuleHandle(nullptr);

        WNDCLASSA wc{};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = "RCViewerClass";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;

        if (!RegisterClassA(&wc)) {
            // May already be registered
        }

        hWnd = CreateWindowA(
            wc.lpszClassName,
            title.c_str(),
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT,
            windowWidth, windowHeight,
            nullptr, nullptr, hInstance, this
        );

        if (!hWnd) return false;

        DragAcceptFiles(hWnd, TRUE);
        ShowWindow(hWnd, SW_SHOW);
        UpdateWindow(hWnd);
        return true;
    }

    void MessageLoop() {
        MSG msg;
        while (GetMessage(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
};

// ============================================================================
// VIEWER CLIENT
// ============================================================================

#ifdef RC_QT_UI
static QGuiApplication* EnsureViewerQtApp();
#endif
class ViewerClient {
private:
    struct ActiveDownload {
        uint32_t transferId = 0;
        uint32_t expectedChunkIndex = 0;
        uint32_t chunkSize = 0;
        uint64_t expectedSize = 0;
        uint64_t receivedSize = 0;
        uint64_t startedAt = 0, lastUpdate = 0, startOffset = 0, pausedAt = 0;
        uint8_t expectedSHA256[32] = {};
        std::string path, temporary, remote;
        std::ofstream stream;
        bool began = false, cancelled = false, invalid = false;
        bool pauseRequested = false, paused = false, resuming = false;
    } download;
    std::mutex downloadMutex, uploadPhaseMutex;
    std::thread uploadThread;
    std::atomic<bool> uploadBusy{false}, uploadCancel{false};
    rc::transfer::UploadPause uploadPause;
    std::atomic<uint32_t> uploadId{0};
    std::atomic<int> uploadAcceptance{0}, uploadCommit{0};
    std::atomic<bool> uploadChunkRejected{false}, uploadAwaitingCommit{false};
    std::atomic<DWORD> commitError{0};
    std::mutex commitNameMutex;
    std::string commitName;

    bool SendTransferPacket(uint8_t kind, const void* data, size_t size) {
        EnterCriticalSection(&cs);
        const bool sent=running && sessionFilesAllowed && NetworkHelper::SendPacket(sock,kind,data,size,&crypto,sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
        return sent;
    }
    void ClearDownload() {
        if(download.stream.is_open()) download.stream.close();
        if(!download.temporary.empty()) DeleteFileA(download.temporary.c_str());
        download=ActiveDownload();
    }
    SOCKET sock = INVALID_SOCKET;
    SecureChannel crypto{true};
    ViewerWindow window;
    HANDLE recvThread = nullptr;
    std::atomic<bool> running{false};
    bool reconnectRecommended = false;
    bool winsockInitialized = false;
    std::string connectionNotice;
    std::atomic<uint32_t> sequence{0};
    uint32_t receiveSequence = 0;
    bool negotiatedH264 = false;
    bool trustedSession=false;
    rc::trust::Id trustedHostId{};
    std::atomic<bool> sessionFilesAllowed{false};
    uint32_t nextTransferId = 1;
    ContactManager contacts;
    CRITICAL_SECTION cs;

public:
    ViewerClient() {
        InitializeCriticalSection(&cs);
    }

    ~ViewerClient() {
        Disconnect();
        DeleteCriticalSection(&cs);
    }

    bool Connect(const std::string& ip, uint16_t port) {
        connectionNotice = "Network initialization failed.";
        if (!NetworkHelper::InitWinsock()) {
            Console::PrintError("Failed to initialize Winsock");
            return false;
        }

        winsockInitialized = true;
        sock = NetworkHelper::CreateTCPSocket();
        if (sock == INVALID_SOCKET) {
            Console::PrintError("Failed to create socket");
            return false;
        }

        struct addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        std::string portStr = std::to_string(port);

        if (getaddrinfo(ip.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
            connectionNotice = "Could not resolve the host address. Check the entered IP or name.";
            Console::PrintError("Failed to resolve IP or hostname: " + ip);
            closesocket(sock);
            sock = INVALID_SOCKET;
            return false;
        }

        u_long nonblocking = 1;
        int socketError = 0;
        if (ioctlsocket(sock, FIONBIO, &nonblocking) != 0) socketError = WSAGetLastError();
        if (!socketError && connect(sock, res->ai_addr, static_cast<int>(res->ai_addrlen)) == SOCKET_ERROR) {
            socketError = WSAGetLastError();
            if (socketError == WSAEWOULDBLOCK) {
                fd_set writeSet, errorSet;
                FD_ZERO(&writeSet); FD_ZERO(&errorSet);
                FD_SET(sock, &writeSet); FD_SET(sock, &errorSet);
                timeval timeout{8, 0};
                const int ready = select(0, nullptr, &writeSet, &errorSet, &timeout);
                if (ready > 0) {
                    int length = sizeof(socketError);
                    if (getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&socketError), &length))
                        socketError = WSAGetLastError();
                } else socketError = ready == 0 ? WSAETIMEDOUT : WSAGetLastError();
            }
        }
        nonblocking = 0;
        if (!socketError && ioctlsocket(sock, FIONBIO, &nonblocking)) socketError = WSAGetLastError();
        if (socketError) {
            connectionNotice = rc::session::connectFailure(socketError);
            Console::PrintError(connectionNotice);
            freeaddrinfo(res);
            closesocket(sock);
            sock = INVALID_SOCKET;
            return false;
        }
        freeaddrinfo(res);

        NetworkHelper::SetSocketNoDelay(sock);
        NetworkHelper::SetSocketKeepalive(sock);
        NetworkHelper::SetSocketBuffers(sock);
        NetworkHelper::SetSocketTimeout(sock, 15000, 15000);

        Console::PrintSuccess("Connected to agent!");
        return true;
    }

    bool PerformHandshake() {
        connectionNotice = "Verified pairing handshake failed. Update both host and viewer to the pairing-enabled release.";
        Console::PrintInfo("Starting secure handshake...");

        if (!crypto.Initialize()) {
            Console::PrintError("Failed to initialize encryption");
            return false;
        }
        sequence.store(0);
        receiveSequence = 0;

        // Send handshake init
        HandshakeInit init{};
        std::snprintf(init.version, sizeof(init.version), "%s", rc::pairing::version);
        // No hardware-derived ID is disclosed before verified pairing.
        init.deviceId[0]=0;
        init.unattendedMode = 0;

        if (!NetworkHelper::SendPacket(sock, MSG_HANDSHAKE_INIT, &init, sizeof(init))) {
            Console::PrintError("Failed to send handshake init");
            return false;
        }

        // Receive agent's public key
        PacketHeader header;
        std::vector<uint8_t> payload;

        if (!NetworkHelper::RecvPacket(sock, header, payload, nullptr)) {
            Console::PrintError("Failed to receive agent public key");
            return false;
        }

        if (header.type != MSG_HANDSHAKE_PUBKEY || payload.size() != sizeof(ECDHKeyExchange)) {
            Console::PrintError("Invalid handshake response");
            return false;
        }

        ECDHKeyExchange* agentKey = (ECDHKeyExchange*)payload.data();

        // Send our public key
        const auto& pubKey = crypto.GetPublicKey();
        ECDHKeyExchange keyEx;
        memset(&keyEx, 0, sizeof(keyEx));
        if (pubKey.size() != sizeof(keyEx.publicKey)) return false;
        memcpy(keyEx.publicKey, pubKey.data(), sizeof(keyEx.publicKey));

        if (!NetworkHelper::SendPacket(sock, MSG_HANDSHAKE_PUBKEY, &keyEx, sizeof(keyEx))) {
            Console::PrintError("Failed to send public key");
            return false;
        }

        // Derive shared secret
        if (!crypto.DeriveSharedSecret(agentKey->publicKey, sizeof(agentKey->publicKey))) {
            Console::PrintError("Failed to derive shared secret");
            return false;
        }

        rc::pairing::Digest fingerprint{};
        if (!rc::pairing::fingerprint(reinterpret_cast<const uint8_t*>(&init), sizeof(init),
                                      agentKey->publicKey, sizeof(agentKey->publicKey),
                                      keyEx.publicKey, sizeof(keyEx.publicKey), fingerprint)) return false;

        // Wait for handshake OK
        if (!NetworkHelper::RecvPacket(sock, header, payload, nullptr)) {
            Console::PrintError("Failed to receive handshake confirmation");
            return false;
        }

        if (header.type != MSG_HANDSHAKE_OK) {
            Console::PrintError("Handshake failed");
            return false;
        }

        if (!rc::pairing::setTimeouts(sock, 15000, 120000)) return false;
        trustedHostId={};trustedSession=false;
        if(!NetworkHelper::RecvPacket(sock,header,payload,&crypto,&receiveSequence)||header.type!=rc::trust::hostIdentityMessage||payload.size()!=trustedHostId.size())return false;
        memcpy(trustedHostId.data(),payload.data(),trustedHostId.size());
        rc::trust::Credential credential;
        if(rc::trust::nonzero(trustedHostId)&&rc::trust::store::load(rc::trust::store::viewerPrefix,trustedHostId,credential)){
            rc::trust::Key proof{},expected{};
            if(!rc::trust::proof(credential,trustedHostId,fingerprint,true,proof)||!rc::trust::proof(credential,trustedHostId,fingerprint,false,expected))return false;
            auto request=rc::trust::encodeRecord(credential.id,proof);
            connectionNotice="Trusted device authentication failed. The host may have revoked your enrollment. To pair again, forget trust in the launcher title-bar menu, then verify locally.";
            if(!NetworkHelper::SendPacket(sock,rc::trust::requestMessage,request.data(),request.size(),&crypto,sequence.fetch_add(1))||
               !NetworkHelper::RecvPacket(sock,header,payload,&crypto,&receiveSequence)||header.type!=rc::pairing::hostProofMessage||payload.size()!=expected.size()||!rc::trust::equal(expected.data(),payload.data(),expected.size()))return false;
            trustedSession=true;NetworkHelper::LogConnectionEvent("Viewer: trusted host authenticated; sending configured password.");return true;
        }
        if(!NetworkHelper::SendPacket(sock,rc::trust::requestMessage,nullptr,0,&crypto,sequence.fetch_add(1)))return false;
        const std::string pairingText = "Compare every character with the host fingerprint over a separate trusted channel.\n\n" +
            rc::pairing::display(fingerprint) + "\n\nIf it matches, click Yes. If the host cannot show a fingerprint, click No.";
        if (MessageBoxA(nullptr, pairingText.c_str(), "Verify this session",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND | MB_TOPMOST) != IDYES) {
            connectionNotice = "Pairing cancelled by you. No session was started.";
            return false;
        }
        connectionNotice = "Waiting for host fingerprint approval. Pairing timed out or was rejected.";
        if (!NetworkHelper::SendPacket(sock, rc::pairing::viewerProofMessage, fingerprint.data(),
                                       fingerprint.size(), &crypto, sequence.fetch_add(1)) ||
            !NetworkHelper::RecvPacket(sock, header, payload, &crypto, &receiveSequence) ||
            header.type != rc::pairing::hostProofMessage || !rc::pairing::matches(fingerprint, payload))
            return false;
        Console::PrintSuccess("Secure handshake completed!");
        return true;
    }

    bool RequestConnection() {
        sessionFilesAllowed=false;
        connectionNotice = "Host approval timed out or the connection closed.";
        Console::PrintInfo("Requesting connection...");
        Console::PrintInfo("Requesting FPS: " + std::to_string(g_viewerConfig.requestedFPS) + 
                          ", Quality: " + std::to_string(g_viewerConfig.jpegQuality));

        ConnectRequest req{};
        std::snprintf(req.viewerName, sizeof(req.viewerName), "%s", g_viewerConfig.viewerName.c_str());
        std::snprintf(req.password, sizeof(req.password), "%s", g_viewerConfig.password.c_str());
        req.requestedFPS = g_viewerConfig.requestedFPS;
        req.quality = (uint8_t)g_viewerConfig.jpegQuality;
        negotiatedH264 = false;
        const bool offer = rc::video::available && g_viewerConfig.preferH264;
        if (offer) rc::video::offerH264(req.viewerName);

        const bool sentAuth=NetworkHelper::SendPacket(sock, MSG_CONNECT_REQUEST, &req, sizeof(req), &crypto, sequence.fetch_add(1));
        SecureZeroMemory(req.password,sizeof(req.password));
        if (!sentAuth) {
            Console::PrintError("Failed to send connection request");
            return false;
        }

        // Wait for response
        PacketHeader header;
        std::vector<uint8_t> payload;

        if (!NetworkHelper::RecvPacket(sock, header, payload, &crypto, &receiveSequence)) {
            Console::PrintError("No response from agent");
            return false;
        }

        if (header.type == MSG_CONNECT_ACCEPT) {
            rc::consent::AcceptSession accepted{};
            if (!rc::consent::decodeAccept(payload.data(), payload.size(), offer, accepted)) {
                connectionNotice="Host did not supply a valid session permission response. Update both endpoints.";
                return false;
            }
            if(!NetworkHelper::RecvPacket(sock,header,payload,&crypto,&receiveSequence)||header.type!=rc::trust::grantMessage||(!payload.empty()&&payload.size()!=rc::trust::recordSize))return false;
            if(!payload.empty()){
                rc::trust::Credential grant;
                const bool valid=!trustedSession&&!accepted.files&&rc::trust::nonzero(trustedHostId)&&rc::trust::decodeRecord(payload.data(),payload.size(),grant);
                rc::trust::wipe(payload.data(),payload.size());
                if(!valid)return false;
                const bool saved=rc::trust::store::save(rc::trust::store::viewerPrefix,trustedHostId,grant);
                if(!saved){connectionNotice="Windows Credential Manager could not save the trusted host. The enrolled host entry can be revoked locally.";return false;}
                NetworkHelper::LogConnectionEvent("Viewer: trusted host enrollment saved in Windows Credential Manager.");
                trustedSession=true;
            }
            if(trustedSession&&accepted.files)return false;
            if (!rc::pairing::setTimeouts(sock, 15000, 30000)) {connectionNotice="Could not configure session socket timeouts.";return false;}
            NetworkHelper::LogConnectionEvent("Viewer: authenticated host approval received.");
            negotiatedH264 = accepted.h264;
            sessionFilesAllowed = accepted.files;
            Console::PrintSuccess("Connection accepted by agent!");
            return true;
        } else if (header.type == MSG_CONNECT_REJECT) {
            connectionNotice = "The host declined access or the supplied password was rejected.";
            Console::PrintWarning("Connection rejected by agent");
            return false;
        }

        Console::PrintError("Unexpected response");
        return false;
    }

    bool SendFile(const std::string& filePath) {
        if (!HasFilePermission()) {
            SetFileStatus("The host did not grant file access for this session."); return false;
        }
        if (!running || sock == INVALID_SOCKET || !crypto.IsReady()) {
            SetFileStatus("Cannot upload: session is not ready."); return false;
        }
        std::ifstream file(filePath.c_str(),std::ios::binary|std::ios::ate);
        if(!file.is_open()) {SetFileStatus("Could not open the selected file.");return false;}
        const auto sizePos=file.tellg();
        if(sizePos<0 || static_cast<uint64_t>(sizePos)>rc::transfer::maxFileBytes) {
            SetFileStatus("File size unavailable or above the 16 GiB limit.");return false;
        }
        const uint64_t fileSize=static_cast<uint64_t>(sizePos);
        file.seekg(0,std::ios::beg);
        if(!file) {SetFileStatus("Could not read the selected file.");return false;}
        std::string fileName=SanitizeFileName(GetBaseFileName(filePath));
        if(fileName.size()>=260 || fileName=="." || fileName=="..") {SetFileStatus("File name is not supported.");return false;}
        SetFileStatus("Preparing " + fileName + " (SHA-256)...");
        uint8_t sha256[32]{};
        if(!ComputeFileSHA256(filePath,sha256)) {SetFileStatus("Could not calculate the file checksum.");return false;}
        if(uploadCancel || !running) {SetFileStatus("Upload cancelled before sending.");return false;}
        constexpr uint32_t chunkSize=64*1024;
        uint32_t id=nextTransferId++;
        if(!id) id=nextTransferId++;
        uploadAcceptance=0;uploadCommit=0;uploadChunkRejected=false;commitError=0;
        {std::lock_guard<std::mutex> lock(commitNameMutex);commitName.clear();}
        uploadId=id;
        struct ResetUpload {std::atomic<uint32_t>& id;std::atomic<bool>& waiting;~ResetUpload(){id=0;waiting=false;}} reset{uploadId,uploadAwaitingCommit};
        FileTransferRequest req{};
        req.transferId=id;req.fileSize=fileSize;req.chunkSize=chunkSize;
        req.totalChunks=static_cast<uint32_t>(rc::transfer::chunkCount(fileSize,chunkSize));
        memcpy(req.sha256,sha256,sizeof(sha256));
        std::snprintf(req.fileName,sizeof(req.fileName),"%s",fileName.c_str());
        SetFileStatus("Checking transfer offer: " + fileName + "...");
        if(!SendTransferPacket(MSG_FILE_TRANSFER_REQ,&req,sizeof(req))) {SetFileStatus("Upload offer could not be sent.");return false;}
        auto abort=[&] {
            uploadAwaitingCommit=true;
            FileTransferEnd end{};end.transferId=id;end.status=1;
            if (!SendTransferPacket(MSG_FILE_TRANSFER_END,&end,sizeof(end))) {
                running=false;
                if(sock!=INVALID_SOCKET) shutdown(sock,SD_BOTH);
                return false;
            }
            const auto requested=GetTickCount64();
            while(running && !uploadCommit && GetTickCount64()-requested<5000) Sleep(25);
            return uploadCommit==-1 && commitError==ERROR_CANCELLED;
        };
        auto started=GetTickCount64();
        while(running && !uploadCancel && !uploadAcceptance && GetTickCount64()-started<10000) Sleep(25);
        if(uploadAcceptance!=1 || uploadCancel || !running) {
            const bool stopped=uploadAcceptance!=-1 && running && abort();
            SetFileStatus(uploadCancel ? (stopped ? "Upload cancelled; host removed the partial file." : "Upload stopped locally; host cancellation not confirmed.")
                : uploadAcceptance==-1 ? "Host declined the upload." : "No host acceptance received. Check host mode/connection.");
            return false;
        }
        uploadPause.begin();
        struct ResetPause {rc::transfer::UploadPause& state;~ResetPause(){state.end();}} resetPause{uploadPause};
        using PauseMode=rc::transfer::UploadPause::Mode;
        std::vector<uint8_t> payload(sizeof(FileTransferChunkHeader)+chunkSize);
        uint64_t sentBytes=0;uint32_t chunkIndex=0;ULONGLONG lastUpdate=0;
        const auto sendStarted=GetTickCount64();
        ULONGLONG lastKeepAlive=sendStarted, pauseStarted=0, pausedTotal=0;
        bool ok=true,pauseExpired=false,displayedPause=false;
        while(sentBytes<fileSize && running && !uploadCancel && !uploadChunkRejected) {
            const auto now=GetTickCount64();const auto mode=uploadPause.mode(now);
            if(mode==PauseMode::Expired){pauseExpired=true;break;}
            if(mode==PauseMode::Paused){
                if(!displayedPause){pauseStarted=now;displayedPause=true;ShowTransferProgress("Paused (resume within 120 seconds)",sentBytes,fileSize,0);}
                if(now-lastKeepAlive>=3000){if(!SendTransferPacket(MSG_PING,nullptr,0)){ok=false;break;}lastKeepAlive=now;}
                Sleep(25);continue;
            }
            if(displayedPause){pausedTotal+=now-pauseStarted;displayedPause=false;ShowTransferProgress("Resuming upload",sentBytes,fileSize,0);}
            file.read(reinterpret_cast<char*>(payload.data()+sizeof(FileTransferChunkHeader)),static_cast<std::streamsize>(std::min<uint64_t>(chunkSize,fileSize-sentBytes)));
            const auto count=file.gcount();if(count<=0){ok=false;break;}
            FileTransferChunkHeader chunk{id,chunkIndex++,static_cast<uint32_t>(count)};
            memcpy(payload.data(),&chunk,sizeof(chunk));
            if(!SendTransferPacket(MSG_FILE_TRANSFER_CHUNK,payload.data(),sizeof(chunk)+static_cast<size_t>(count))) {ok=false;break;}
            sentBytes+=static_cast<uint64_t>(count);
            const auto progressNow=GetTickCount64();if(progressNow-lastUpdate>=150 || sentBytes==fileSize){ShowTransferProgress("Uploading",sentBytes,fileSize,progressNow-sendStarted-pausedTotal);lastUpdate=progressNow;}
        }
        uploadPause.end();
        bool readyToCommit = false;
        {
            std::lock_guard<std::mutex> lock(uploadPhaseMutex);
            readyToCommit = ok && !pauseExpired && !uploadCancel && running && !uploadChunkRejected && sentBytes==fileSize;
            if (readyToCommit) uploadAwaitingCommit = true;
        }
        if (!readyToCommit) {
            const bool stopped = running && abort();
            SetFileStatus(pauseExpired ? (stopped?"Upload pause expired; host removed partial file.":"Upload pause expired; host cleanup not confirmed.") : uploadCancel ? (stopped ? "Upload cancelled; host removed the partial file." : "Upload stopped locally; host cancellation not confirmed.")
                : "Upload interrupted or rejected; not saved as complete.");
            return false;
        }
        SetFileStatus("Sent. Waiting for the host to verify and save " + fileName + "...",100);
        FileTransferEnd end{};end.transferId=id;end.status=0;
        if(!SendTransferPacket(MSG_FILE_TRANSFER_END,&end,sizeof(end))) {SetFileStatus("Upload sent but final delivery was not confirmed.");return false;}
        started=GetTickCount64();
        const uint64_t waitMs=std::min<uint64_t>(180000,15000+(fileSize/(16*1024*1024))*1000);
        while(running && !uploadCommit && GetTickCount64()-started<waitMs) Sleep(40);
        if(uploadCommit==1) {
            std::string name;{std::lock_guard<std::mutex> lock(commitNameMutex);name=commitName;}
            SetFileStatus("Host verified and saved: " + (name.empty()?fileName:name),100);return true;
        }
        SetFileStatus(uploadCommit==-1?"Host rejected the upload (Windows error " + std::to_string(commitError.load()) + ").":"Upload sent, but host commit was not confirmed. Check the host before retrying.");
        return false;
    }

    bool ToggleUploadPause() {
        if(!uploadBusy)return false;
        if(uploadCancel){SetFileStatus("Upload is stopping.");return true;}
        using PauseMode=rc::transfer::UploadPause::Mode;
        const auto mode=uploadPause.toggle(GetTickCount64());
        if(mode==PauseMode::Paused) SetFileStatus("Upload pausing at next chunk boundary. Resume within 120 seconds.",g_fileProgress.load());
        else if(mode==PauseMode::Sending) SetFileStatus("Resuming upload on this connection...",g_fileProgress.load());
        else if(mode==PauseMode::Expired) SetFileStatus("Upload pause expired; stopping.");
        else SetFileStatus("Pause is available only while upload data is being sent.");
        return true;
    }

    bool HasFilePermission() const {
        return running && sessionFilesAllowed;
    }

    bool TransferBusy() {
        if(uploadBusy) return true;
        std::unique_lock<std::mutex> lock(downloadMutex,std::try_to_lock);
        return !lock.owns_lock() || !download.path.empty();
    }

    void CancelTransfer() {
        if(uploadBusy) {
            std::lock_guard<std::mutex> lock(uploadPhaseMutex);
            if(uploadAwaitingCommit || uploadCancel) return;
            uploadCancel=true;
            SetFileStatus("Stopping upload...");
            return;
        }
        std::unique_lock<std::mutex> lock(downloadMutex,std::try_to_lock);
        if(!lock.owns_lock()) {SetFileStatus("Finishing the current download. Please wait.");return;}
        if(download.path.empty() || download.cancelled) return;
        if (download.paused) {
            ClearDownload();
            SetFileStatus("Paused download discarded.");
            return;
        }
        download.pauseRequested=false;
        download.cancelled=true;
        if(download.stream.is_open()) download.stream.close();
        if(!download.temporary.empty()) {
            if (DeleteFileA(download.temporary.c_str())) download.temporary.clear();
        }
        // Keep the cancellation message ordered before another request; the
        // active slot stays occupied until end/error or the session closes.
        if (SendTransferPacket(MSG_FILE_DOWNLOAD_CANCEL, nullptr, 0)) {
            SetFileStatus("Stopping download. Waiting for the host...");
        } else {
            SetFileStatus("Download stopped locally; host cancellation not confirmed.");
            if (sock != INVALID_SOCKET) shutdown(sock, SD_BOTH);
        }
    }

    void ToggleDownloadPause() {
        std::unique_lock<std::mutex> lock(downloadMutex,std::try_to_lock);
        if (!lock.owns_lock() || download.path.empty() || download.cancelled || download.invalid || download.pauseRequested) return;
        if (download.paused) {
            if (GetTickCount64()-download.pausedAt >= rc::transfer::downloadPauseMs) {
                ClearDownload();
                SetFileStatus("The paused download expired. Start a fresh download.");
                return;
            }
            WIN32_FILE_ATTRIBUTE_DATA stage{};
            FileDownloadResumeRequest request{};
            if (download.remote.size() >= sizeof(request.file.path) ||
                GetFileAttributesA(download.path.c_str()) != INVALID_FILE_ATTRIBUTES ||
                !GetFileAttributesExA(download.temporary.c_str(), GetFileExInfoStandard, &stage) ||
                (stage.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                ((static_cast<uint64_t>(stage.nFileSizeHigh) << 32) | stage.nFileSizeLow) != download.receivedSize ||
                !ComputeFileSHA256(download.temporary, request.prefixSha256)) {
                ClearDownload();
                SetFileStatus("Cannot verify the paused file or the destination already exists.");
                return;
            }
            snprintf(request.file.path, sizeof(request.file.path), "%s", download.remote.c_str());
            request.fileSize=download.expectedSize;
            request.offset=download.receivedSize;
            memcpy(request.sha256,download.expectedSHA256,sizeof(request.sha256));
            download.startOffset=download.receivedSize;
            download.paused=false;
            download.resuming=true;
            if (!SendTransferPacket(MSG_FILE_DOWNLOAD_RESUME, &request, sizeof(request))) {
                ClearDownload();
                SetFileStatus("Resume request could not be sent. No partial kept.");
                if (sock != INVALID_SOCKET) shutdown(sock, SD_BOTH);
                return;
            }
            SetFileStatus("Checking that the source file and saved prefix still match...");
        } else if (download.began && rc::transfer::validDownloadPrefix(download.expectedSize,download.receivedSize)) {
            download.pauseRequested=true;
            if (SendTransferPacket(MSG_FILE_DOWNLOAD_CANCEL, nullptr, 0)) {
                SetFileStatus("Pausing download. Waiting for the host...");
            } else {
                ClearDownload();
                SetFileStatus("Pause request failed. No partial kept.");
                if (sock != INVALID_SOCKET) shutdown(sock, SD_BOTH);
            }
        } else {
            SetFileStatus("Download can pause after one full chunk, during the first 32 MB.");
        }
    }

    void ExpirePausedDownload() {
        std::unique_lock<std::mutex> lock(downloadMutex,std::try_to_lock);
        if (lock.owns_lock() && download.paused && GetTickCount64()-download.pausedAt >= rc::transfer::downloadPauseMs) {
            ClearDownload();
            SetFileStatus("Paused download expired. No partial kept.");
        }
    }

    void HandleDroppedFiles(const std::vector<std::string>& files) {
        if (!HasFilePermission()) {
            SetFileStatus("The host did not grant file access for this session."); return;
        }
        if(files.empty() || !running) return;
        if(TransferBusy()) { SetFileStatus("A transfer is already running."); return; }
        if(uploadThread.joinable()) uploadThread.join();
        uploadBusy=true;
        uploadCancel=false;
        SetFileStatus("Preparing upload...");
        try {
            uploadThread=std::thread([this,files] {
                bool ok=true;
                try {
                    for(const auto& path:files) {
                        if(uploadCancel || !SendFile(path)) {ok=false;break;}
                    }
                    if(ok && files.size()>1) SetFileStatus("All " + std::to_string(files.size()) + " uploads verified and saved by host.",100);
                } catch(...) {ok=false;SetFileStatus("Upload failed unexpectedly.");}
                uploadBusy=false;
            });
        } catch(...) { uploadBusy=false; SetFileStatus("Could not start upload."); }
    }

    static DWORD WINAPI RecvThreadProc(LPVOID param) {
        ViewerClient* self = (ViewerClient*)param;
        self->ReceiveLoop();
        return 0;
    }

    void ReceiveLoop() {
        Console::PrintInfo("Frame receiver started");
        reconnectRecommended = false;
        rc::video::Decoder decoder;
        bool decodingH264 = false;
        bool firstFrame=true;
        NetworkHelper::LogConnectionEvent("Viewer: frame receive worker started.");
        uint64_t lastMemoryLog=0;
        auto memoryCheck=[&](){
            const auto now=GetTickCount64();window.ReleaseIdleScratch(now);
            if(now-lastMemoryLog>=5000){
                const auto usage=rc::diagnostics::memoryStats();
                if(!usage.empty())NetworkHelper::LogConnectionEvent("Viewer memory:"+usage);
                lastMemoryLog=now;
            }
        };
        while (running) {
            ExpirePausedDownload();memoryCheck();
            PacketHeader header{};
            std::vector<uint8_t> payload;
            bool idle = false;

            if (!NetworkHelper::RecvPacket(sock, header, payload, &crypto, &receiveSequence, &idle)) {
                if (idle) {memoryCheck();continue;}
                reconnectRecommended = running;
                if(running) connectionNotice = "Connection ended: "+NetworkHelper::LastFailure();
                break;
            }

            if (rc::consent::fileMessage(header.type) && !sessionFilesAllowed) {
                connectionNotice="Connection ended: unauthorized file traffic.";
                NetworkHelper::LogConnectionEvent("Viewer: unauthorized file traffic.");
                SetFileStatus("Unexpected file traffic outside the approved session permissions.");
                break;
            }
            if ((header.type == MSG_FRAME_DATA || header.type == MSG_FRAME_H264)
                && payload.size() > sizeof(FrameHeader)) {
                FrameHeader fh{};
                memcpy(&fh,payload.data(),sizeof(fh));
                const size_t size = payload.size() - sizeof(FrameHeader);
                const bool h264 = header.type == MSG_FRAME_H264;
                if (fh.dataSize != size || (h264 && !negotiatedH264)) continue;
                if (decodingH264 && !h264) decoder.reset();
                decodingH264 = h264;
                if(firstFrame) {firstFrame=false;NetworkHelper::LogConnectionEvent(h264?"Viewer: first H.264 packet received.":"Viewer: first JPEG packet received.");}
                window.UpdateFrame(payload.data()+sizeof(FrameHeader), size, fh.width, fh.height,
                                   fh.scale, h264 ? &decoder : nullptr);
            }
            else if (header.type == MSG_PONG) {
                // Ping response received
            }
            else if (header.type == MSG_CHAT_TEXT && !payload.empty()) {
                std::string* pChatMsg = new std::string((char*)payload.data(), payload.size());
#ifdef RC_QT_UI
                if (window.qtChatSink) {
                    const std::string copy = *pChatMsg;
                    delete pChatMsg;
                    window.qtChatSink(copy);
                } else
#endif
                if (!PostMessageA(window.GetHWnd(), WM_APP + 10, 0, (LPARAM)pChatMsg)) delete pChatMsg;
            }
            else if (header.type == MSG_FILE_LIST_RESP && payload.size() >= sizeof(FileListResponseHeader)) {
                std::vector<uint8_t>* pData = new std::vector<uint8_t>(payload);
#ifdef RC_QT_UI
                if (window.qtFileListSink) {
                    window.qtFileListSink(std::move(*pData));
                    delete pData;
                } else
#endif
                if (!PostMessageA(window.GetHWnd(), WM_APP + 11, 0, (LPARAM)pData)) delete pData;
            }
            else if (header.type==MSG_FILE_TRANSFER_ACK && payload.size()==sizeof(FileTransferResponse)) {
                FileTransferResponse ack{};memcpy(&ack,payload.data(),sizeof(ack));
                if(uploadId && ack.transferId==uploadId) uploadAcceptance=ack.accepted==1 && ack.resumeOffset==0?1:-1;
            }
            else if (header.type==MSG_FILE_TRANSFER_CHUNK_ACK && payload.size()==sizeof(FileTransferChunkAck)) {
                FileTransferChunkAck ack{};memcpy(&ack,payload.data(),sizeof(ack));
                if(uploadId && ack.transferId==uploadId && ack.status!=1) uploadChunkRejected=true;
            }
            else if (header.type==MSG_FILE_TRANSFER_COMMIT_ACK && payload.size()==sizeof(FileTransferCommitAck)) {
                FileTransferCommitAck ack{};memcpy(&ack,payload.data(),sizeof(ack));
                if(uploadId && ack.transferId==uploadId && uploadAwaitingCommit) {
                    const auto* end=static_cast<const char*>(memchr(ack.fileName,0,sizeof(ack.fileName)));
                    if(!end) continue;
                    {std::lock_guard<std::mutex> lock(commitNameMutex);commitName.assign(ack.fileName,end-ack.fileName);}
                    commitError=ack.errorCode;uploadCommit=ack.success==1?1:-1;
                }
            }
            else if (header.type == MSG_FILE_OPERATION_RESULT && payload.size() == sizeof(FileOperationResult)) {
                FileOperationResult result{};
                memcpy(&result,payload.data(),sizeof(result));
                const auto* end=static_cast<const char*>(memchr(result.path,0,sizeof(result.path)));
                if(!end) continue;
                if((result.operation==MSG_FILE_DOWNLOAD_REQ || result.operation==MSG_FILE_DOWNLOAD_RESUME) && !result.success) {
                    std::lock_guard<std::mutex> lock(downloadMutex);
                    const std::string reported(result.path,static_cast<size_t>(end-result.path));
                    if(!download.path.empty() && !download.began && !download.paused &&
                       (result.operation==MSG_FILE_DOWNLOAD_RESUME)==download.resuming &&
                       (reported.empty() || GetBaseFileName(download.remote)==GetBaseFileName(reported))) {
                        const bool cancelled=download.cancelled;
                        const bool resuming=download.resuming;
                        ClearDownload();
                        SetFileStatus(cancelled ? (result.errorCode == ERROR_CANCELLED
                            ? "Download cancelled on both devices." : "Download cancelled locally; host could not send the file.")
                            : resuming ? "The host did not verify the file and prefix. No partial kept."
                            : "Host could not send the file (Windows error " + std::to_string(result.errorCode) + ").");
                    }
                } else if(result.operation==MSG_FILE_TRANSFER_END) {
                    // Older hosts report no transfer ID; do not treat it as verified commit.
                } else {
                    SetFileStatus(result.success ? "Remote file operation completed." :
                        "Remote file operation failed (Windows error " + std::to_string(result.errorCode) + ").");
                }
            }
            else if (header.type == MSG_FILE_TRANSFER_BEGIN && payload.size() == sizeof(FileTransferBegin)) {
                const FileTransferBegin* begin = (const FileTransferBegin*)payload.data();
                std::lock_guard<std::mutex> lock(downloadMutex);
                if(download.path.empty() || download.began || download.paused) continue;
                if (download.resuming && (download.expectedSize!=begin->fileSize || begin->chunkSize!=download.chunkSize ||
                    memcmp(download.expectedSHA256,begin->sha256,sizeof(download.expectedSHA256))!=0)) {
                    ClearDownload();
                    SetFileStatus("Resumed file did not match the confirmed source. No partial kept.");
                    shutdown(sock, SD_BOTH);
                    break;
                }
                download.began=true;
                download.transferId=begin->transferId;
                download.expectedSize=begin->fileSize;
                download.chunkSize=begin->chunkSize;
                memcpy(download.expectedSHA256,begin->sha256,sizeof(download.expectedSHA256));
                if(download.cancelled) continue;
                if(!rc::transfer::validOffer(begin->fileSize,begin->chunkSize,rc::transfer::chunkCount(begin->fileSize,begin->chunkSize))) {
                    download.invalid=true;
                    SetFileStatus("Host reported an invalid transfer size.");
                    continue;
                }
                download.stream.clear();
                download.stream.open(download.temporary.c_str(),std::ios::binary|
                    (download.resuming ? std::ios::app : std::ios::trunc));
                download.resuming=false;
                download.invalid=!download.stream;
                if(download.invalid) SetFileStatus("Unable to write in the selected folder.");
                else {
                    download.startedAt=download.lastUpdate=GetTickCount64();
                    ShowTransferProgress("Downloading",download.receivedSize,download.expectedSize,0,download.startOffset);
                }
            }
            else if (header.type == MSG_FILE_TRANSFER_CHUNK && payload.size() >= sizeof(FileTransferChunkHeader)) {
                const auto* chunk = (const FileTransferChunkHeader*)payload.data();
                const size_t count=payload.size()-sizeof(FileTransferChunkHeader);
                std::lock_guard<std::mutex> lock(downloadMutex);
                if(!download.began || chunk->transferId!=download.transferId || download.cancelled || download.invalid || download.pauseRequested) continue;
                if(chunk->chunkSize!=count || count>RC_MAX_FILE_CHUNK_SIZE || !rc::transfer::validChunk(download.expectedSize,download.receivedSize,download.chunkSize,download.expectedChunkIndex,chunk->chunkIndex,static_cast<uint32_t>(count))) {
                    download.invalid=true;
                    continue;
                }
                download.stream.write((const char*)payload.data()+sizeof(FileTransferChunkHeader),(std::streamsize)count);
                if(!download.stream) {download.invalid=true;continue;}
                download.receivedSize+=count;
                ++download.expectedChunkIndex;
                const auto now=GetTickCount64();
                if(now-download.lastUpdate>=150 || download.receivedSize==download.expectedSize) {
                    ShowTransferProgress("Downloading",download.receivedSize,download.expectedSize,now-download.startedAt,download.startOffset);
                    download.lastUpdate=now;
                }
            }
            else if (header.type == MSG_FILE_TRANSFER_END && payload.size() == sizeof(FileTransferEnd)) {
                const auto* end=(const FileTransferEnd*)payload.data();
                std::lock_guard<std::mutex> lock(downloadMutex);
                if(!download.began || end->transferId!=download.transferId) continue;
                if(download.stream.is_open()) download.stream.close();
                if (download.pauseRequested && !download.cancelled) {
                    if (end->status==rc::transfer::downloadStoppedStatus && !download.invalid && !download.stream.fail() &&
                        rc::transfer::validDownloadPrefix(download.expectedSize,download.receivedSize)) {
                        download.began=false;
                        download.pauseRequested=false;
                        download.paused=true;
                        download.pausedAt=GetTickCount64();
                        SetFileStatus("Download paused. Use Pause/Resume to continue within five minutes.");
                    } else {
                        ClearDownload();
                        SetFileStatus("The host did not confirm a pause. No partial kept.");
                    }
                    continue;
                }
                uint8_t digest[32]={};
                if(!download.cancelled && !download.invalid && end->status==0)
                    SetFileStatus("Verifying the downloaded file...");
                const bool valid=!download.cancelled && !download.invalid && !download.stream.fail() && end->status==0 &&
                    download.receivedSize==download.expectedSize && ComputeFileSHA256(download.temporary,digest) &&
                    memcmp(digest,download.expectedSHA256,sizeof(digest))==0;
                const bool saved=valid && MoveFileA(download.temporary.c_str(),download.path.c_str());
                SetFileStatus(saved ? "Download complete. File verified and saved." : (download.cancelled ?
                    (end->status == 0 ? "Download not saved; host finished sending before it could stop." : "Download cancelled; host ended the transfer.") : (valid ? "Download not saved. The destination may already exist." :
                    "Download failed. No partial file was kept.")),saved?100:0);
                ClearDownload();
            }
            else if (header.type == MSG_SESSION_STATE) {
                bool paused = false;
                if (rc::session::decodeSessionState(payload.data(), payload.size(), paused)) {
                    const bool wasPaused = window.IsHostProtectedPaused();
                    window.SetHostProtectedPaused(paused);
                    if (!paused && decodingH264) decoder.reset();
                    if (wasPaused != paused) {
                        NetworkHelper::LogConnectionEvent(paused
                            ? "Viewer: host paused session for Windows UAC prompt."
                            : "Viewer: host resumed session after Windows UAC prompt.");
                    }
                }
            }
            else if (header.type == MSG_DISCONNECT) {
                connectionNotice=rc::session::disconnectNotice(payload.data(),payload.size());
                NetworkHelper::LogConnectionEvent("Viewer: "+connectionNotice);
                reconnectRecommended = false;
                break;
            }
        }

        running = false;
        sessionFilesAllowed = false;
#ifdef RC_QT_UI
        if (window.qtDisconnectSink) window.qtDisconnectSink();
        else
#endif
        if (window.GetHWnd()) PostMessage(window.GetHWnd(), WM_APP_DISCONNECT, 0, 0);
    }

    void Disconnect() {
        sessionFilesAllowed = false;
        const bool graceful=running.exchange(false) && !uploadBusy;
        uploadCancel=true;
        if (sock != INVALID_SOCKET) {
            if(graceful) {
                EnterCriticalSection(&cs);
                NetworkHelper::SendPacket(sock, MSG_DISCONNECT, nullptr, 0, &crypto, sequence.fetch_add(1));
                LeaveCriticalSection(&cs);
            }
            // Unblock both send and receive before joining worker threads.
            shutdown(sock, SD_BOTH);
        }
        if(uploadThread.joinable()) uploadThread.join();

        if (recvThread) {
            WaitForSingleObject(recvThread, INFINITE);
            CloseHandle(recvThread);
            recvThread = nullptr;
        }

        if (sock != INVALID_SOCKET) {
            closesocket(sock);
            sock = INVALID_SOCKET;
        }

        {
            std::lock_guard<std::mutex> lock(downloadMutex);
            if(!download.path.empty()) {
                ClearDownload();
                SetFileStatus("Disconnected. The partial download was removed.");
            }
        }
        crypto.Cleanup();
        if(winsockInitialized) { NetworkHelper::CleanupWinsock(); winsockInitialized=false; }
    }

    void SendSpecialKey(uint8_t keyCmd) {
        const bool allowInTrusted = (keyCmd == 1); // Interactive hosts still reject SAS; unattended service handles it via SendSAS.
        if (sock != INVALID_SOCKET && (!trustedSession || allowInTrusted) && !window.IsHostProtectedPaused()) {
            SpecialKeyPacket pkt{};
            pkt.keyCmd = keyCmd;
            EnterCriticalSection(&cs);
            NetworkHelper::SendPacket(sock, MSG_SPECIAL_KEY, &pkt, sizeof(pkt), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
        }
    }

    bool SendChatMessage(const std::string& text) {
        if (sock == INVALID_SOCKET || !running || trustedSession) return false;
        EnterCriticalSection(&cs);
        const bool ok=NetworkHelper::SendPacket(sock,MSG_CHAT_TEXT,text.data(),text.size(),&crypto,sequence.fetch_add(1));
        LeaveCriticalSection(&cs);
        return ok;
    }

    void RequestRemoteFileList(const std::string& path) {
        if (!HasFilePermission()) {
            SetFileStatus("The host did not grant file access for this session."); return;
        }
        if (sock != INVALID_SOCKET) {
            FileListRequest req{};
            snprintf(req.path, sizeof(req.path), "%s", path.c_str());
            EnterCriticalSection(&cs);
            NetworkHelper::SendPacket(sock, MSG_FILE_LIST_REQ, &req, sizeof(req), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
        }
    }

    void RequestRemoteFileDelete(const std::string& path) {
        if (!HasFilePermission()) {
            SetFileStatus("The host did not grant file access for this session."); return;
        }
        if (sock != INVALID_SOCKET) {
            FileDeleteRequest req{};
            snprintf(req.path, sizeof(req.path), "%s", path.c_str());
            EnterCriticalSection(&cs);
            NetworkHelper::SendPacket(sock, MSG_FILE_DELETE_REQ, &req, sizeof(req), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
        }
    }

    void RequestRemoteFileMkdir(const std::string& path) {
        if (!HasFilePermission()) {
            SetFileStatus("The host did not grant file access for this session."); return;
        }
        if (sock != INVALID_SOCKET) {
            FileMkdirRequest req{};
            snprintf(req.path, sizeof(req.path), "%s", path.c_str());
            EnterCriticalSection(&cs);
            NetworkHelper::SendPacket(sock, MSG_FILE_MKDIR_REQ, &req, sizeof(req), &crypto, sequence.fetch_add(1));
            LeaveCriticalSection(&cs);
        }
    }

    void RequestRemoteFileDownload(const std::string& remotePath, const std::string& localDirectory) {
        if (!HasFilePermission()) {
            SetFileStatus("The host did not grant file access for this session."); return;
        }
        if (!running || sock == INVALID_SOCKET || !crypto.IsReady()) return;
        if(TransferBusy()) return;
        std::lock_guard<std::mutex> lock(downloadMutex);
        FileDownloadRequest req{};
        if(remotePath.size()>=sizeof(req.path)) {SetFileStatus("The selected host path is too long.");return;}
        snprintf(req.path, sizeof(req.path), "%s", remotePath.c_str());
        const auto name=GetBaseFileName(remotePath);
        if(name.empty() || name=="." || name==".." || SanitizeFileName(name)!=name) {SetFileStatus("Invalid file name.");return;}
        const std::string dir=localDirectory.empty() ? "." : localDirectory;
        const auto path=dir + ((dir.back()=='\\' || dir.back()=='/') ? "" : "\\") + name;
        if(GetFileAttributesA(path.c_str())!=INVALID_FILE_ATTRIBUTES) {
            SetFileStatus("A local file with that name exists. Select another folder.");
            return;
        }
        char stage[MAX_PATH]={};
        if(!GetTempFileNameA(dir.c_str(),"rex",0,stage)) {SetFileStatus("Cannot create a file in this folder.");return;}
        download.path=path;
        download.remote=remotePath;
        download.temporary=stage;
        SetFileStatus("Waiting for the host to start the download...");
        if(!SendTransferPacket(MSG_FILE_DOWNLOAD_REQ,&req,sizeof(req))) {
            ClearDownload();
            SetFileStatus("Download request failed. Check the connection.");
        }
    }

#ifdef RC_QT_UI
static void RunQtViewerSession(ViewerWindow& window,
                               bool filesAllowed, const std::string& hostName,
                               const std::function<HANDLE()>& startRecvThread) {
    QGuiApplication* app = ::EnsureViewerQtApp();
    window.ResetSessionState();
    window.SetFilesAllowed(filesAllowed);

    auto* provider = new rc::qtui::StreamImageProvider();
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("stream"), provider);
    engine.addImportPath(QStringLiteral("qrc:/qml"));
    engine.loadFromModule("App", "ViewerWindow");
    if (engine.rootObjects().isEmpty()) {
        MessageBoxA(nullptr, "Could not load the Remote Viewer QML interface.", "Remote Expert", MB_OK | MB_ICONERROR);
        return;
    }
    auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (!win) return;

    win->setProperty("liveMode", true);
    win->setProperty("hostName", QString::fromLocal8Bit(hostName.c_str()));
    win->setProperty("filesAllowed", filesAllowed);
    QMetaObject::invokeMethod(win, "addSystemMessage",
                              Q_ARG(QVariant, QVariant(QStringLiteral("Encrypted session established with %1.").arg(QString::fromLocal8Bit(hostName.c_str())))));

    std::atomic<int> lastW{0}, lastH{0};
    rc::qtui::ViewerBridge bridge(app);
    bridge.onFiles = [&]() {
        if (filesAllowed) ShowFileManagerWindow(reinterpret_cast<HWND>(win->winId()));
    };
    bridge.onDisconnect = [&]() { win->close(); };
    bridge.onChatSent = [&](const QString& text) {
        SendChatToActiveClient(text.toUtf8().toStdString());
    };
    bridge.onMouse = [&](int mouseType, int imgX, int imgY, int scrollDelta) {
        window.SendMouseEvent(static_cast<uint8_t>(mouseType), imgX, imgY, static_cast<int16_t>(scrollDelta));
    };
    bridge.onKey = [&](int vk, bool down) {
        window.SendKeyEvent(static_cast<uint16_t>(vk), down);
    };
    bridge.onFrameDrawn = [&]() {
        const int w = lastW.load();
        const int h = lastH.load();
        if (w > 0 && h > 0) window.RecordPaintedFrame(w, h);
    };

    win->installEventFilter(&bridge);
    QObject::connect(win, SIGNAL(filesRequested()), &bridge, SLOT(openFiles()));
    QObject::connect(win, SIGNAL(disconnectRequested()), &bridge, SLOT(disconnectSession()));
    QObject::connect(win, SIGNAL(chatMessageSent(QString)), &bridge, SLOT(sendChat(QString)));
    QObject::connect(win, SIGNAL(remoteMouseEvent(int,int,int,int)), &bridge, SLOT(remoteMouse(int,int,int,int)));
    QObject::connect(win, SIGNAL(frameDrawn()), &bridge, SLOT(frameDrawn()));

    window.qtFrameSink = [app, win, provider, &lastW, &lastH](const QImage& img, int w, int h, uint64_t serial) {
        provider->setFrame(img);
        lastW.store(w);
        lastH.store(h);
        QMetaObject::invokeMethod(win, [win, w, h, serial]() {
            win->setProperty("hasFrame", true);
            win->setProperty("frameWidth", w);
            win->setProperty("frameHeight", h);
            win->setProperty("streamSource", QUrl(QStringLiteral("image://stream/frame?%1").arg(serial)));
        }, Qt::QueuedConnection);
    };
    window.qtChatSink = [app, win](const std::string& text) {
        const QString qs = QString::fromUtf8(text.c_str(), static_cast<int>(text.size()));
        QMetaObject::invokeMethod(win, [win, qs]() {
            QMetaObject::invokeMethod(win, "receiveIncomingMessage",
                                      Q_ARG(QVariant, QVariant(QStringLiteral("Host"))),
                                      Q_ARG(QVariant, QVariant(qs)));
        }, Qt::QueuedConnection);
    };
    window.qtFileListSink = [app](std::vector<uint8_t> data) {
        QMetaObject::invokeMethod(app, [buf = std::move(data)]() mutable {
            if (buf.size() >= sizeof(FileListResponseHeader)) {
                auto* hdr = reinterpret_cast<FileListResponseHeader*>(buf.data());
                uint32_t count = hdr->itemCount;
                size_t available = buf.size() - sizeof(FileListResponseHeader);
                if (memchr(hdr->path, 0, sizeof(hdr->path)) && count <= 4096 && count <= available / sizeof(FileItem)) {
                    auto* items = reinterpret_cast<FileItem*>(buf.data() + sizeof(FileListResponseHeader));
                    UpdateRemoteFileListInUI(hdr->path, items, count);
                }
            }
        }, Qt::QueuedConnection);
    };
    window.qtDisconnectSink = [app, win]() {
        QMetaObject::invokeMethod(win, [win]() { win->close(); }, Qt::QueuedConnection);
    };

    QTimer statsTimer(app);
    statsTimer.setInterval(250);
    QObject::connect(&statsTimer, &QTimer::timeout, app, [&]() {
        rc::StreamSnapshot stats{}, rendered{};
        bool h264 = false;
        window.GetStatsSnapshot(stats, rendered, h264);
        win->setProperty("isLive", stats.hasFrame);
        win->setProperty("isStale", stats.stale);
        if (stats.hasFrame) {
            win->setProperty("streamResolution", QStringLiteral("%1 x %2").arg(stats.width).arg(stats.height));
            win->setProperty("streamDecodedFps", QString::number(stats.framesPerSecond, 'f', 1));
            win->setProperty("streamPaintedFps", QString::number(rendered.framesPerSecond, 'f', 1));
            win->setProperty("streamBitrate", QStringLiteral("%1 Mb/s").arg(QString::number(stats.payloadMbps, 'f', 2)));
            win->setProperty("streamCodec", h264 ? QStringLiteral("H.264") : QStringLiteral("JPEG"));
        }
    });
    statsTimer.start();

    QObject::connect(win, &QWindow::visibleChanged, win, [app](bool visible) {
        if (!visible) app->quit();
    });

    HANDLE rt = startRecvThread();
    if (!rt) {
        MessageBoxA(reinterpret_cast<HWND>(win->winId()), "Could not start the video receiver.", "Remote Expert", MB_OK | MB_ICONERROR);
    } else {
        app->exec();
    }

    statsTimer.stop();
    window.qtFrameSink = nullptr;
    window.qtChatSink = nullptr;
    window.qtFileListSink = nullptr;
    window.qtDisconnectSink = nullptr;
}
#endif

    void Run() {
        g_pViewerClient = this;
        running = true;
        reconnectRecommended = false;
        connectionNotice="Session ended.";

#ifdef RC_QT_UI
        window.SetSocket(sock);
        window.SetCrypto(&crypto);
        window.SetSequenceCounter(&sequence, &cs);
        RunQtViewerSession(window, sessionFilesAllowed, g_viewerConfig.agentIP,
                           [this]() -> HANDLE {
                               recvThread = CreateThread(nullptr, 0, RecvThreadProc, this, 0, nullptr);
                               return recvThread;
                           });
        Disconnect();
        g_pViewerClient = nullptr;
        return;
#else
        // Create window
        std::string title = "Remote Viewer - " + g_viewerConfig.agentIP+(trustedSession?" | Trusted screen/control":"");
        window.SetFilesAllowed(sessionFilesAllowed);
        window.SetTrustedControlOnly(trustedSession);
        window.SetHostProtectedPaused(false);
        if (!window.Create(title)) {
            connectionNotice="Failed to create viewer window (Windows error "+std::to_string(GetLastError())+").";
            NetworkHelper::LogConnectionEvent(connectionNotice);
            g_pViewerClient = nullptr;
            return;
        }

        NetworkHelper::LogConnectionEvent("Viewer: session window created.");
        window.SetSocket(sock);
        window.SetCrypto(&crypto);
        window.SetSequenceCounter(&sequence, &cs);
        window.SetDropHandler([this](const std::vector<std::string>& files) {
            this->HandleDroppedFiles(files);
        });

        // Start receive thread
        recvThread = CreateThread(nullptr, 0, RecvThreadProc, this, 0, nullptr);

        if (!recvThread) {
            MessageBoxA(window.GetHWnd(), "Could not start the video receiver.", "Remote Expert", MB_OK | MB_ICONERROR);
            DestroyWindow(window.GetHWnd());
        }
        // Run message loop, including any quit posted by window cleanup.
        window.MessageLoop();

        Disconnect();
        g_pViewerClient = nullptr;
#endif
    }

    bool ShouldReconnect() const { return reconnectRecommended; }
    const std::string& ConnectionNotice() const { return connectionNotice; }

    ContactManager& GetContactManager() { return contacts; }
};

bool SendChatToActiveClient(const std::string& text) {return g_pViewerClient && g_pViewerClient->SendChatMessage(text);}

void SendSpecialKeyToActiveClient(uint8_t keyCmd) {
    if (g_pViewerClient) {
        g_pViewerClient->SendSpecialKey(keyCmd);
    }
}

bool StartSessionWithReconnect(ViewerClient& client) {
    int attempts = 1; // Every new connection needs an explicit Connect action.

    for (int attempt = 1; attempt <= attempts; ++attempt) {
        if (attempt > 1) {
            Console::PrintWarning("Reconnecting (attempt " + std::to_string(attempt) +
                                 " of " + std::to_string(attempts) + ")...");
            Sleep(g_viewerConfig.reconnectDelayMs);
        }

        if (!client.Connect(g_viewerConfig.agentIP, g_viewerConfig.port)) {
            client.Disconnect();
            continue;
        }

        if (!client.PerformHandshake()) {
            client.Disconnect();
            return false;
        }

        if (!client.RequestConnection()) {
            client.Disconnect();
            return false;
        }

        Console::PrintSuccess("Starting remote session...");
        Console::PrintInfo("Press F11 for fullscreen, Ctrl+0 to reset zoom");
        // Start receiving immediately; delaying here queues up to 48 initial frames at 60 FPS.
        client.Run();

        client.Disconnect();
        // The launcher presents the connection result inline.
        return true;
    }

    Console::PrintError("Reconnect attempts exhausted.");
    return false;
}

// ============================================================================
// CONTACT MANAGEMENT UI
// ============================================================================

void ManageContacts(ContactManager& contacts) {
    while (true) {
        Console::ClearScreen();
        Console::SetColor(Console::BRIGHT_CYAN);
        std::cout << "\n   ===================================================\n";
        std::cout << "                  CONTACT MANAGEMENT\n";
        std::cout << "   ===================================================\n\n";
        Console::ResetColor();

        contacts.DisplayContacts();

        std::vector<std::string> options = {
            "Add New Contact",
            "Remove Contact",
            "Back to Main Menu"
        };

        int choice = Console::GetMenuChoice(options);

        switch (choice) {
            case 1: {
                std::string name = Console::GetInput("Contact Name");
                std::string ip = Console::GetInput("IP Address");
                std::string portStr = Console::GetInput("Port (default: 5000)");

                Contact c;
                c.name = name;
                c.ip = ip;
                c.port = 5000;
                if (!portStr.empty()) {
                    try {
                        int parsedPort = std::stoi(portStr);
                        if (parsedPort >= 1 && parsedPort <= 65535) {
                            c.port = (uint16_t)parsedPort;
                        } else {
                            Console::PrintWarning("Invalid port range, using default 5000");
                        }
                    } catch (...) {
                        Console::PrintWarning("Invalid port value, using default 5000");
                    }
                }
                c.lastConnected = time(nullptr);
                c.unattendedEnabled = false;

                contacts.AddContact(c);
                Console::PrintSuccess("Contact added!");
                Sleep(1000);
                break;
            }
            case 2: {
                contacts.DisplayContacts();
                std::string idxStr = Console::GetInput("Contact number to remove");
                try {
                    int idx = std::stoi(idxStr);
                    Contact* c = contacts.GetContactByIndex(idx);
                    if (c) {
                        contacts.RemoveContact(c->name);
                        Console::PrintSuccess("Contact removed!");
                    } else {
                        Console::PrintError("Invalid contact number");
                    }
                } catch (...) {
                    Console::PrintError("Invalid input");
                }
                Sleep(1000);
                break;
            }
            case 3:
            default:
                return;
        }
    }
}

// ============================================================================
// CONNECTION MENU
// ============================================================================

bool SelectConnection(ViewerClient& client) {
    ContactManager& contacts = client.GetContactManager();

    Console::ClearScreen();
    Console::SetColor(Console::BRIGHT_CYAN);
    std::cout << "\n   ===================================================\n";
    std::cout << "                   CONNECT TO AGENT\n";
    std::cout << "   ===================================================\n\n";
    Console::ResetColor();

    contacts.DisplayContacts();

    std::vector<std::string> options = {
        "Connect to Saved Contact",
        "Enter IP Manually",
        "Back"
    };

    int choice = Console::GetMenuChoice(options);

    switch (choice) {
        case 1: {
            if (contacts.GetAllContacts().empty()) {
                Console::PrintWarning("No saved contacts. Please add one first.");
                Sleep(1500);
                return false;
            }
            contacts.DisplayContacts();
            std::string idxStr = Console::GetInput("Select contact number");
            try {
                int idx = std::stoi(idxStr);
                Contact* c = contacts.GetContactByIndex(idx);
                if (c) {
                    g_viewerConfig.agentIP = c->ip;
                    g_viewerConfig.port = c->port;
                    c->lastConnected = time(nullptr);
                    contacts.AddContact(*c);  // Update last connected
                    return true;
                }
            } catch (...) {}
            Console::PrintError("Invalid selection");
            Sleep(1000);
            return false;
        }
        case 2: {
            std::string ip = Console::GetInput("Agent IP Address");
            std::string portStr = Console::GetInput("Port (default: 5000)");
            
            g_viewerConfig.agentIP = ip;
            g_viewerConfig.port = 5000;
            if (!portStr.empty()) {
                try {
                    int parsedPort = std::stoi(portStr);
                    if (parsedPort >= 1 && parsedPort <= 65535) {
                        g_viewerConfig.port = (uint16_t)parsedPort;
                    } else {
                        Console::PrintWarning("Invalid port range, using default 5000");
                    }
                } catch (...) {
                    Console::PrintWarning("Invalid port value, using default 5000");
                }
            }

            // Quick FPS/Quality settings
            Console::PrintInfo("Current settings - FPS: " + std::to_string(g_viewerConfig.requestedFPS) + 
                             ", Quality: " + std::to_string(g_viewerConfig.jpegQuality));
            std::string fpsStr = Console::GetInput("FPS (1-60, Enter to keep " + std::to_string(g_viewerConfig.requestedFPS) + ")");
            if (!fpsStr.empty()) {
                try {
                    int fps = std::stoi(fpsStr);
                    if (fps >= 1 && fps <= 60) g_viewerConfig.requestedFPS = fps;
                } catch (...) {}
            }

            // Ask to save
            std::string save = Console::GetInput("Save this contact? (y/n)");
            if (save == "y" || save == "Y") {
                std::string name = Console::GetInput("Contact name");
                Contact c;
                c.name = name;
                c.ip = ip;
                c.port = g_viewerConfig.port;
                c.lastConnected = time(nullptr);
                contacts.AddContact(c);
                Console::PrintSuccess("Contact saved!");
            }
            return true;
        }
        default:
            return false;
    }
}

// ============================================================================
// SETTINGS MENU
// ============================================================================

void ConfigureSettings() {
    Console::ClearScreen();
    Console::SetColor(Console::BRIGHT_CYAN);
    std::cout << "\n   ===================================================\n";
    std::cout << "                      SETTINGS\n";
    std::cout << "   ===================================================\n\n";
    Console::ResetColor();

    // Viewer name
    std::string name = Console::GetInput("Your name (for identification)");
    if (!name.empty()) g_viewerConfig.viewerName = name;

    // FPS
    Console::PrintInfo("Current FPS: " + std::to_string(g_viewerConfig.requestedFPS));
    std::string fpsStr = Console::GetInput("Requested FPS 1-60 (default: 60)");
    if (!fpsStr.empty()) {
        try {
            int fps = std::stoi(fpsStr);
            if (fps >= 1 && fps <= 60) {
                g_viewerConfig.requestedFPS = fps;
            } else {
                Console::PrintWarning("FPS must be between 1 and 60");
            }
        } catch (...) {
            Console::PrintError("Invalid FPS value");
        }
    }

    // Quality
    Console::PrintInfo("Current Quality: " + std::to_string(g_viewerConfig.jpegQuality));
    std::string qualityStr = Console::GetInput("JPEG Quality 1-100 (default: 75)");
    if (!qualityStr.empty()) {
        try {
            int quality = std::stoi(qualityStr);
            if (quality >= 1 && quality <= 100) {
                g_viewerConfig.jpegQuality = quality;
            } else {
                Console::PrintWarning("Quality must be between 1 and 100");
            }
        } catch (...) {
            Console::PrintError("Invalid quality value");
        }
    }

    // Auto scale
    std::string autoScale = Console::GetInput("Auto-resize window to fit? (y/n, default: y)");
    g_viewerConfig.autoScale = (autoScale != "n" && autoScale != "N");

    // Auto reconnect
    std::string autoReconnect = Console::GetInput("Auto-reconnect on drop? (y/n, default: y)");
    g_viewerConfig.autoReconnect = (autoReconnect != "n" && autoReconnect != "N");

    if (g_viewerConfig.autoReconnect) {
        Console::PrintInfo("Current reconnect attempts: " + std::to_string(g_viewerConfig.reconnectAttempts));
        std::string retryStr = Console::GetInput("Reconnect attempts 1-10 (default: 3)");
        if (!retryStr.empty()) {
            try {
                int retries = std::stoi(retryStr);
                if (retries >= 1 && retries <= 10) {
                    g_viewerConfig.reconnectAttempts = retries;
                } else {
                    Console::PrintWarning("Reconnect attempts must be between 1 and 10");
                }
            } catch (...) {
                Console::PrintError("Invalid reconnect attempts value");
            }
        }
    }

    Console::PrintSuccess("Settings saved!");
    Sleep(1000);
}

// ============================================================================
// MAIN MENU
// ============================================================================

// ============================================================================
// GRAPHICAL GUI CONNECTION LAUNCHER
// ============================================================================

#define IDC_EDIT_IP      1001
#define IDC_EDIT_PORT    1002
#define IDC_BTN_CONNECT  1003
#define IDC_LIST_CONTACTS 1005
#define IDC_EDIT_PASS    1006

// --- DUAL PANE REMOTE FILE MANAGER ---

#define IDC_FM_LOCAL_PATH   3201
#define IDC_FM_LOCAL_LIST   3202
#define IDC_FM_LOCAL_UP     3203
#define IDC_FM_REMOTE_PATH  3204
#define IDC_FM_REMOTE_LIST  3205
#define IDC_FM_REMOTE_UP    3206
#define IDC_FM_BTN_UPLOAD   3207
#define IDC_FM_BTN_DNLOAD   3208
#define IDC_FM_BTN_DELETE   3209
#define IDC_FM_BTN_MKDIR    3210
#define IDC_FM_CANCEL      3211
#define IDC_FM_PAUSE       3215
#define IDC_FM_REFRESH     3212
#define IDC_FM_STATUS      3213
#define IDC_FM_PROGRESS    3214
#define IDC_FM_FOLDER_NAME 3216
#define IDC_FM_LOCAL_SEARCH 3217
#define IDC_FM_LOCAL_TYPE   3218
#define IDC_FM_REMOTE_SEARCH 3219
#define IDC_FM_REMOTE_TYPE   3220
#define IDC_FM_LOCAL_COUNT 3221
#define IDC_FM_REMOTE_COUNT 3222
#define IDC_FM_HOST_ROOT 3223
#define IDC_FM_LOCAL_DRIVE 3224

static HWND g_hFmWnd = nullptr;
static HWND g_hFmLocalPath = nullptr;
static HWND g_hFmLocalList = nullptr;
static HWND g_hFmRemotePath = nullptr;
static HWND g_hFmRemoteList = nullptr;

static std::vector<rc::fileui::Entry> g_localEntries, g_remoteEntries;
static HWND g_localSearch=nullptr, g_remoteSearch=nullptr, g_localType=nullptr, g_remoteType=nullptr;
static HWND g_localCount=nullptr, g_remoteCount=nullptr;
static HWND g_localDrive=nullptr;
static std::vector<std::string> g_localDrives;

static void PopulateLocalDrives() {
    if(!g_localDrive) return;
    g_localDrives.clear();
    SendMessageA(g_localDrive,CB_RESETCONTENT,0,0);
    const DWORD mask=GetLogicalDrives();
    for(unsigned n=0;n<26;++n) {
        if(!(mask & (1UL<<n))) continue;
        const char root[]={static_cast<char>('A'+n),':','\\',0};
        const UINT type=GetDriveTypeA(root);
        if(type!=DRIVE_FIXED && type!=DRIVE_REMOVABLE) continue;
        g_localDrives.emplace_back(root);
        SendMessageA(g_localDrive,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(root));
    }
}

static void ApplyFileFilter(bool remote) {
    const HWND list=remote?g_hFmRemoteList:g_hFmLocalList;
    const HWND search=remote?g_remoteSearch:g_localSearch;
    const HWND type=remote?g_remoteType:g_localType;
    const HWND count=remote?g_remoteCount:g_localCount;
    if(!list) return;
    const auto& entries=remote?g_remoteEntries:g_localEntries;
    char query[261]{};
    if(search) GetWindowTextA(search,query,sizeof(query));
    const auto selected=type?SendMessageA(type,CB_GETCURSEL,0,0):CB_ERR;
    const auto kind=selected == 1 ? rc::fileui::Kind::folders :
        selected == 2 ? rc::fileui::Kind::files : rc::fileui::Kind::all;
    const auto previous=SendMessageA(list,LB_GETCURSEL,0,0);
    std::string keep;
    if(previous!=LB_ERR) {
        const auto n=SendMessageA(list,LB_GETTEXTLEN,previous,0);
        if(n>=0 && n<=MAX_PATH+6) {
            keep.resize(static_cast<size_t>(n)+1);
            if(SendMessageA(list,LB_GETTEXT,previous,reinterpret_cast<LPARAM>(keep.data()))==LB_ERR) keep.clear();
            else keep.resize(static_cast<size_t>(n));
        }
    }
    const auto filtered=rc::fileui::filter(entries,query,kind);
    SendMessageA(list,WM_SETREDRAW,FALSE,0);
    SendMessageA(list,LB_RESETCONTENT,0,0);
    for(const auto& entry:filtered) {
        const auto label=(entry.directory?"[DIR] ":"      ")+entry.name;
        const auto index=SendMessageA(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        if(!keep.empty() && keep==label && index>=0) SendMessageA(list,LB_SETCURSEL,index,0);
    }
    SendMessageA(list,WM_SETREDRAW,TRUE,0);
    InvalidateRect(list,nullptr,TRUE);
    if(count) SetWindowTextA(count,(std::to_string(filtered.size())+" of "+std::to_string(entries.size())+" items").c_str());
}

static std::string g_currentLocalPath;
static std::string g_currentRemotePath = "C:\\RemoteControllerShare";

void PopulateLocalFileList(const std::string& path) {
    g_currentLocalPath = path;
    if (g_hFmLocalPath) SetWindowTextA(g_hFmLocalPath, path.empty()?"Choose a drive":path.c_str());
    if (!g_hFmLocalList) return;

    g_localEntries.clear();
    SendMessage(g_hFmLocalList, LB_RESETCONTENT, 0, 0);

    if(path.empty()) { ApplyFileFilter(false); return; }
    std::string searchPath = g_currentLocalPath;
    if (searchPath.back() != '\\' && searchPath.back() != '/') searchPath += "\\";
    searchPath += "*";

    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(searchPath.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            g_localEntries.push_back({fd.cFileName,(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)!=0});
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }
    ApplyFileFilter(false);
}

void UpdateRemoteFileListInUI(const char* path, const FileItem* items, uint32_t count) {
    if(!path || !rc::fileui::insideShare(path)) return;
    g_currentRemotePath = path;
    if (g_hFmRemotePath) SetWindowTextA(g_hFmRemotePath, g_currentRemotePath.c_str());
    if (!g_hFmRemoteList) return;

    g_remoteEntries.clear();
    SendMessage(g_hFmRemoteList, LB_RESETCONTENT, 0, 0);

    for (uint32_t i = 0; i < count; i++) {
        if (!memchr(items[i].name,0,sizeof(items[i].name))) continue;
        const std::string name=items[i].name;
        if(name.empty() || name=="." || name==".." || name.find_first_of("\\/:")!=std::string::npos) continue;
        g_remoteEntries.push_back({name,items[i].isDir!=0});
    }
    ApplyFileFilter(true);
    if(g_hFmWnd) EnableWindow(GetDlgItem(g_hFmWnd,IDC_FM_REMOTE_UP),rc::fileui::folded(g_currentRemotePath)!=rc::fileui::folded(rc::fileui::shareRoot));
}

static HFONT g_filesFont=nullptr;
static HBRUSH g_filesBackground=nullptr;
static LRESULT CALLBACK FileManagerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_filesFont=rcui::font(14);
        g_filesBackground=CreateSolidBrush(rcui::pageColor);
        HFONT hFont=g_filesFont?g_filesFont:(HFONT)GetStockObject(DEFAULT_GUI_FONT);

        HWND hLocalTitle = CreateWindowA("STATIC", "Your files", WS_CHILD | WS_VISIBLE, 15, 10, 310, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessage(hLocalTitle, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_localDrive = CreateWindowA("COMBOBOX","",WS_CHILD|WS_VISIBLE|WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,
            15,32,56,180,hwnd,(HMENU)(INT_PTR)IDC_FM_LOCAL_DRIVE,nullptr,nullptr);
        SendMessageA(g_localDrive,WM_SETFONT,(WPARAM)hFont,TRUE);
        PopulateLocalDrives();

        g_hFmLocalPath = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "Choose a drive", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY, 78, 32, 197, 24, hwnd, (HMENU)IDC_FM_LOCAL_PATH, nullptr, nullptr);
        SendMessage(g_hFmLocalPath, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hLocalUp = CreateWindowA("BUTTON", "Up", WS_CHILD | WS_VISIBLE, 280, 32, 45, 24, hwnd, (HMENU)IDC_FM_LOCAL_UP, nullptr, nullptr);
        SendMessage(hLocalUp, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hFmLocalList = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", nullptr, WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | WS_TABSTOP, 15, 112, 310, 270, hwnd, (HMENU)IDC_FM_LOCAL_LIST, nullptr, nullptr);
        SendMessage(g_hFmLocalList, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hRemoteTitle = CreateWindowA("STATIC", "Host shared files", WS_CHILD | WS_VISIBLE, 455, 10, 310, 20, hwnd, nullptr, nullptr, nullptr);
        SendMessage(hRemoteTitle, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hFmRemotePath = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "C:\\", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY, 455, 32, 260, 24, hwnd, (HMENU)IDC_FM_REMOTE_PATH, nullptr, nullptr);
        SendMessage(g_hFmRemotePath, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hRemoteUp = CreateWindowA("BUTTON", "Up", WS_CHILD | WS_VISIBLE, 720, 32, 45, 24, hwnd, (HMENU)IDC_FM_REMOTE_UP, nullptr, nullptr);
        SendMessage(hRemoteUp, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hFmRemoteList = CreateWindowExA(WS_EX_CLIENTEDGE, "LISTBOX", nullptr, WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT | WS_TABSTOP, 455, 112, 310, 270, hwnd, (HMENU)IDC_FM_REMOTE_LIST, nullptr, nullptr);
        SendMessage(g_hFmRemoteList, WM_SETFONT, (WPARAM)hFont, TRUE);

        const auto filterBar=[&](int x,bool remote) {
            HWND& search=remote?g_remoteSearch:g_localSearch;
            HWND& type=remote?g_remoteType:g_localType;
            HWND& count=remote?g_remoteCount:g_localCount;
            HWND label=CreateWindowA("STATIC","Search this folder",WS_CHILD|WS_VISIBLE,x,60,192,18,hwnd,nullptr,nullptr,nullptr);
            SendMessageA(label,WM_SETFONT,(WPARAM)hFont,TRUE);
            search=CreateWindowExA(WS_EX_CLIENTEDGE,"EDIT","",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
                x,81,192,24,hwnd,(HMENU)(INT_PTR)(remote?IDC_FM_REMOTE_SEARCH:IDC_FM_LOCAL_SEARCH),nullptr,nullptr);
            SendMessageA(search,WM_SETFONT,(WPARAM)hFont,TRUE);
            SendMessageA(search,EM_SETLIMITTEXT,260,0);
            type=CreateWindowA("COMBOBOX","",WS_CHILD|WS_VISIBLE|WS_TABSTOP|CBS_DROPDOWNLIST,
                x+200,81,110,130,hwnd,(HMENU)(INT_PTR)(remote?IDC_FM_REMOTE_TYPE:IDC_FM_LOCAL_TYPE),nullptr,nullptr);
            SendMessageA(type,WM_SETFONT,(WPARAM)hFont,TRUE);
            for(const char* label : {"All items","Folders","Files"}) SendMessageA(type,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
            SendMessageA(type,CB_SETCURSEL,0,0);
            count=CreateWindowA("STATIC","0 items",WS_CHILD|WS_VISIBLE,x,387,310,19,hwnd,
                (HMENU)(INT_PTR)(remote?IDC_FM_REMOTE_COUNT:IDC_FM_LOCAL_COUNT),nullptr,nullptr);
            SendMessageA(count,WM_SETFONT,(WPARAM)hFont,TRUE);
        };
        filterBar(15,false);
        filterBar(455,true);
        HWND hUpload = CreateWindowA("BUTTON", "Upload >>", WS_CHILD | WS_VISIBLE, 335, 150, 110, 32, hwnd, (HMENU)IDC_FM_BTN_UPLOAD, nullptr, nullptr);
        SendMessage(hUpload, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hDnload = CreateWindowA("BUTTON", "<< Download", WS_CHILD | WS_VISIBLE, 335, 187, 110, 32, hwnd, (HMENU)IDC_FM_BTN_DNLOAD, nullptr, nullptr);
        SendMessage(hDnload, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hDelete = CreateWindowA("BUTTON", "Delete Remote", WS_CHILD | WS_VISIBLE, 335, 232, 110, 32, hwnd, (HMENU)IDC_FM_BTN_DELETE, nullptr, nullptr);
        SendMessage(hDelete, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hMkdir = CreateWindowA("BUTTON", "New Folder", WS_CHILD | WS_VISIBLE, 335, 298, 110, 28, hwnd, (HMENU)IDC_FM_BTN_MKDIR, nullptr, nullptr);
        SendMessage(hMkdir, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND folder=CreateWindowExA(WS_EX_CLIENTEDGE,"EDIT","",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
                                    335,273,110,22,hwnd,(HMENU)(INT_PTR)IDC_FM_FOLDER_NAME,nullptr,nullptr);
        SendMessage(folder,WM_SETFONT,(WPARAM)hFont,TRUE);
        SendMessage(folder,EM_LIMITTEXT,80,0);
        const auto addButton = [&](int id,const char* caption,int x,int y,int w) {
            HWND button=CreateWindowA("BUTTON",caption,WS_CHILD|WS_VISIBLE|WS_TABSTOP,x,y,w,28,hwnd,
                                      (HMENU)(INT_PTR)id,nullptr,nullptr);
            SendMessage(button,WM_SETFONT,(WPARAM)hFont,TRUE);
        };
        addButton(IDC_FM_REFRESH,"Refresh both",335,112,110);
        addButton(IDC_FM_HOST_ROOT,"Shared folder",335,330,110);
        addButton(IDC_FM_CANCEL,"Cancel transfer",520,412,115);
        addButton(IDC_FM_PAUSE,"Pause / Resume",650,412,115);
        HWND scope=CreateWindowA("STATIC","Uploads: host received_files folder. Downloads: local folder on the left.",
                                   WS_CHILD|WS_VISIBLE,15,413,488,35,hwnd,nullptr,nullptr,nullptr);
        SendMessage(scope,WM_SETFONT,(WPARAM)hFont,TRUE);
        HWND status=CreateWindowA("STATIC","",WS_CHILD|WS_VISIBLE|SS_ENDELLIPSIS,15,451,750,26,hwnd,
                                  (HMENU)(INT_PTR)IDC_FM_STATUS,nullptr,nullptr);
        SendMessage(status,WM_SETFONT,(WPARAM)hFont,TRUE);
        HWND progress=CreateWindowExA(0,PROGRESS_CLASSA,"",WS_CHILD|WS_VISIBLE|PBS_SMOOTH,
                                      15,480,750,16,hwnd,(HMENU)(INT_PTR)IDC_FM_PROGRESS,nullptr,nullptr);
        SendMessage(progress,PBM_SETRANGE32,0,100);
        for(int id:{IDC_FM_LOCAL_UP,IDC_FM_REMOTE_UP,IDC_FM_BTN_UPLOAD,IDC_FM_BTN_DNLOAD,IDC_FM_BTN_DELETE,IDC_FM_BTN_MKDIR,IDC_FM_REFRESH,IDC_FM_HOST_ROOT,IDC_FM_CANCEL,IDC_FM_PAUSE})rcui::styleButton(GetDlgItem(hwnd,id));
        SendMessage(progress,PBM_SETBARCOLOR,0,RGB(17,114,124));
        SetTimer(hwnd,9,150,nullptr);
        g_remoteEntries.clear();
        ApplyFileFilter(true);
        g_currentLocalPath.clear();
        PopulateLocalFileList(g_currentLocalPath);
        if(g_localDrives.empty()) SetWindowTextA(g_hFmLocalPath,"No fixed/removable drives");
        if (g_pViewerClient) {
            g_pViewerClient->RequestRemoteFileList(g_currentRemotePath);
        }
        return 0;
    }

    case WM_TIMER: {
        if(wParam!=9) break;
        const auto status=GetFileStatus();
        char current[512]={};
        HWND target=GetDlgItem(hwnd,IDC_FM_STATUS);
        GetWindowTextA(target,current,sizeof(current));
        if(status!=current) {
            SetWindowTextA(target,status.c_str());
            if(status.rfind("Download complete.",0)==0) PopulateLocalFileList(g_currentLocalPath);
        }
        SendDlgItemMessage(hwnd,IDC_FM_PROGRESS,PBM_SETPOS,g_fileProgress.load(),0);
        const bool busy=g_pViewerClient && g_pViewerClient->TransferBusy();
        EnableWindow(GetDlgItem(hwnd,IDC_FM_CANCEL),busy);
        EnableWindow(GetDlgItem(hwnd,IDC_FM_PAUSE),busy);
        for(int id : {IDC_FM_BTN_DELETE,IDC_FM_BTN_MKDIR,IDC_FM_REFRESH,IDC_FM_HOST_ROOT})
            EnableWindow(GetDlgItem(hwnd,id),!busy);
        for(int id : {IDC_FM_BTN_UPLOAD,IDC_FM_BTN_DNLOAD,IDC_FM_LOCAL_UP})
            EnableWindow(GetDlgItem(hwnd,id),!busy&&!g_currentLocalPath.empty());
        EnableWindow(g_localDrive,!busy);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);
        if(id==IDC_FM_LOCAL_DRIVE && code==CBN_SELCHANGE) {
            if(g_pViewerClient && g_pViewerClient->TransferBusy()) return 0;
            const auto selected=SendMessageA(g_localDrive,CB_GETCURSEL,0,0);
            if(selected>=0 && static_cast<size_t>(selected)<g_localDrives.size()) {
                SetWindowTextA(g_localSearch,"");
                PopulateLocalFileList(g_localDrives[static_cast<size_t>(selected)]);
            }
            return 0;
        }
        if((id==IDC_FM_LOCAL_SEARCH || id==IDC_FM_REMOTE_SEARCH) && code==EN_CHANGE) {
            ApplyFileFilter(id==IDC_FM_REMOTE_SEARCH); return 0;
        }
        if((id==IDC_FM_LOCAL_TYPE || id==IDC_FM_REMOTE_TYPE) && code==CBN_SELCHANGE) {
            ApplyFileFilter(id==IDC_FM_REMOTE_TYPE); return 0;
        }
        if(id==IDC_FM_HOST_ROOT) {
            if(g_pViewerClient && !g_pViewerClient->TransferBusy())
                g_pViewerClient->RequestRemoteFileList(rc::fileui::shareRoot);
            return 0;
        }
        if(id==IDC_FM_CANCEL) {if(g_pViewerClient) g_pViewerClient->CancelTransfer();return 0;}
        if(id==IDC_FM_PAUSE) {if(g_pViewerClient && !g_pViewerClient->ToggleUploadPause()) g_pViewerClient->ToggleDownloadPause();return 0;}
        if(id==IDC_FM_REFRESH) {
            PopulateLocalDrives();
            int select=-1;
            for(size_t i=0;i<g_localDrives.size();++i)
                if(g_currentLocalPath.size()>=3 && rc::fileui::folded(g_currentLocalPath.substr(0,3))==rc::fileui::folded(g_localDrives[i]))
                    select=static_cast<int>(i);
            if(select<0) g_currentLocalPath.clear();
            else SendMessageA(g_localDrive,CB_SETCURSEL,select,0);
            PopulateLocalFileList(g_currentLocalPath);
            if(g_localDrives.empty()) SetWindowTextA(g_hFmLocalPath,"No fixed/removable drives");
            if(g_pViewerClient) g_pViewerClient->RequestRemoteFileList(g_currentRemotePath);
            return 0;
        }
        if((id==IDC_FM_BTN_UPLOAD || id==IDC_FM_BTN_DNLOAD || id==IDC_FM_BTN_DELETE || id==IDC_FM_BTN_MKDIR ||
            id==IDC_FM_REMOTE_UP || (id==IDC_FM_REMOTE_LIST && code==LBN_DBLCLK)) &&
           g_pViewerClient && g_pViewerClient->TransferBusy()) return 0;

        if (id == IDC_FM_LOCAL_UP) {
            size_t p = g_currentLocalPath.find_last_of("\\/");
            if (p != std::string::npos && p > 0) {
                std::string parentPath = g_currentLocalPath.substr(0, p);
                if (parentPath.length() == 2 && parentPath[1] == ':') parentPath += "\\";
                PopulateLocalFileList(parentPath);
            }
            return 0;
        }

        if (id == IDC_FM_LOCAL_LIST && code == LBN_DBLCLK) {
            int sel = (int)SendMessage(g_hFmLocalList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                const auto length=SendMessageA(g_hFmLocalList,LB_GETTEXTLEN,sel,0);
                if(length<6 || length>MAX_PATH+6) return 0;
                std::string nameStr(static_cast<size_t>(length)+1,'\0');
                if(SendMessageA(g_hFmLocalList,LB_GETTEXT,sel,(LPARAM)nameStr.data())==LB_ERR) return 0;
                nameStr.resize(static_cast<size_t>(length));
                if (nameStr.rfind("[DIR] ", 0) == 0) {
                    std::string dirName = nameStr.substr(6);
                    std::string newPath = g_currentLocalPath;
                    if (newPath.back() != '\\' && newPath.back() != '/') newPath += "\\";
                    newPath += dirName;
                    PopulateLocalFileList(newPath);
                }
            }
            return 0;
        }

        if (id == IDC_FM_REMOTE_UP) {
            size_t p = g_currentRemotePath.find_last_of("\\/");
            if (p != std::string::npos && p > 0) {
                std::string parentPath = g_currentRemotePath.substr(0, p);
                if (parentPath.length() == 2 && parentPath[1] == ':') parentPath += "\\";
                if (g_pViewerClient && rc::fileui::insideShare(parentPath))
                    g_pViewerClient->RequestRemoteFileList(parentPath);
            }
            return 0;
        }

        if (id == IDC_FM_REMOTE_LIST && code == LBN_DBLCLK) {
            int sel = (int)SendMessage(g_hFmRemoteList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                const auto length=SendMessageA(g_hFmRemoteList,LB_GETTEXTLEN,sel,0);
                if(length<6 || length>MAX_PATH+6) return 0;
                std::string nameStr(static_cast<size_t>(length)+1,'\0');
                if(SendMessageA(g_hFmRemoteList,LB_GETTEXT,sel,(LPARAM)nameStr.data())==LB_ERR) return 0;
                nameStr.resize(static_cast<size_t>(length));
                if (nameStr.rfind("[DIR] ", 0) == 0) {
                    std::string dirName = nameStr.substr(6);
                    std::string newPath = g_currentRemotePath;
                    if (newPath.back() != '\\' && newPath.back() != '/') newPath += "\\";
                    newPath += dirName;
                    if (g_pViewerClient && rc::fileui::insideShare(newPath) && newPath.size()<sizeof(FileListRequest{}.path))
                        g_pViewerClient->RequestRemoteFileList(newPath);
                }
            }
            return 0;
        }

        if ((id == IDC_FM_BTN_UPLOAD || id == IDC_FM_BTN_DNLOAD) && g_currentLocalPath.empty()) {
            SetFileStatus("Choose a local drive and folder first.");
            return 0;
        }

        if (id == IDC_FM_BTN_UPLOAD) {
            int sel = (int)SendMessage(g_hFmLocalList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                const auto length=SendMessageA(g_hFmLocalList,LB_GETTEXTLEN,sel,0);
                if(length<6 || length>MAX_PATH+6) return 0;
                std::string nameStr(static_cast<size_t>(length)+1,'\0');
                if(SendMessageA(g_hFmLocalList,LB_GETTEXT,sel,(LPARAM)nameStr.data())==LB_ERR) return 0;
                nameStr.resize(static_cast<size_t>(length));
                if (nameStr.rfind("[DIR] ", 0) != 0) {
                    std::string fileName = nameStr.substr(6);
                    std::string fullLocalPath = g_currentLocalPath;
                    if (fullLocalPath.back() != '\\' && fullLocalPath.back() != '/') fullLocalPath += "\\";
                    fullLocalPath += fileName;
                    if (g_pViewerClient) {
                        g_pViewerClient->HandleDroppedFiles({fullLocalPath});
                    }
                }
            }
            return 0;
        }

        if (id == IDC_FM_BTN_DNLOAD) {
            int sel = (int)SendMessage(g_hFmRemoteList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                const auto length=SendMessageA(g_hFmRemoteList,LB_GETTEXTLEN,sel,0);
                if(length<6 || length>MAX_PATH+6) return 0;
                std::string nameStr(static_cast<size_t>(length)+1,'\0');
                if(SendMessageA(g_hFmRemoteList,LB_GETTEXT,sel,(LPARAM)nameStr.data())==LB_ERR) return 0;
                nameStr.resize(static_cast<size_t>(length));
                if (nameStr.rfind("[DIR] ", 0) != 0) {
                    std::string fileName = nameStr.substr(6);
                    std::string fullRemotePath = g_currentRemotePath;
                    if (fullRemotePath.back() != '\\' && fullRemotePath.back() != '/') fullRemotePath += '\\';
                    fullRemotePath += fileName;
                    if (g_pViewerClient) {
                        g_pViewerClient->RequestRemoteFileDownload(fullRemotePath, g_currentLocalPath);
                    }
                }
            }
            return 0;
        }

        if (id == IDC_FM_BTN_MKDIR) {
            char name[81]={};
            HWND field=GetDlgItem(hwnd,IDC_FM_FOLDER_NAME);
            GetWindowTextA(field,name,sizeof(name));
            const std::string folder=name;
            if(folder.empty() || folder.back()=='.' || folder.back()==' ' ||
               SanitizeFileName(folder)!=folder) {
                SetFileStatus("Enter a folder name in the box above New Folder.");
                SetFocus(field);
                return 0;
            }
            const std::string path=g_currentRemotePath + "\\" + folder;
            if(path.size()>=sizeof(FileMkdirRequest{}.path)) {
                SetFileStatus("That host folder path is too long.");
                return 0;
            }
            if(g_pViewerClient) {
                g_pViewerClient->RequestRemoteFileMkdir(path);
                g_pViewerClient->RequestRemoteFileList(g_currentRemotePath);
                SetWindowTextA(field,"");
            }
            return 0;
        }
        if (id == IDC_FM_BTN_DELETE) {
            int sel = (int)SendMessage(g_hFmRemoteList, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) {
                const auto length=SendMessageA(g_hFmRemoteList,LB_GETTEXTLEN,sel,0);
                if(length<6 || length>MAX_PATH+6) return 0;
                std::string nameStr(static_cast<size_t>(length)+1,'\0');
                if(SendMessageA(g_hFmRemoteList,LB_GETTEXT,sel,(LPARAM)nameStr.data())==LB_ERR) return 0;
                nameStr.resize(static_cast<size_t>(length));
                std::string fileName = (nameStr.rfind("[DIR] ", 0) == 0) ? nameStr.substr(6) : nameStr.substr(6);
                std::string fullRemotePath = g_currentRemotePath;
                if (fullRemotePath.back() != '\\' && fullRemotePath.back() != '/') fullRemotePath += "\\";
                fullRemotePath += fileName;
                if (g_pViewerClient) {
                    if(MessageBoxA(hwnd,("Delete from host?\n"+fileName).c_str(),"Delete remote file",
                                   MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)==IDYES) {
                        g_pViewerClient->RequestRemoteFileDelete(fullRemotePath);
                        g_pViewerClient->RequestRemoteFileList(g_currentRemotePath);
                    }
                }
            }
            return 0;
        }
        break;
    }

    case WM_DRAWITEM: {
        auto* item=reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if(rcui::drawButton(item,item && (item->CtlID==IDC_FM_BTN_UPLOAD || item->CtlID==IDC_FM_BTN_DNLOAD),
            item && item->CtlID==IDC_FM_BTN_DELETE))return TRUE;
        break;
    }
    case WM_CTLCOLORSTATIC:
        SetBkColor(reinterpret_cast<HDC>(wParam),rcui::pageColor);
        SetTextColor(reinterpret_cast<HDC>(wParam),rcui::inkColor);
        return reinterpret_cast<LRESULT>(g_filesBackground?g_filesBackground:GetSysColorBrush(COLOR_WINDOW));
    case WM_ERASEBKGND: {
        RECT r{};GetClientRect(hwnd,&r);FillRect(reinterpret_cast<HDC>(wParam),&r,g_filesBackground?g_filesBackground:GetSysColorBrush(COLOR_WINDOW));return 1;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_NCDESTROY:
        KillTimer(hwnd,9);
        if(g_filesFont){DeleteObject(g_filesFont);g_filesFont=nullptr;}
        if(g_filesBackground){DeleteObject(g_filesBackground);g_filesBackground=nullptr;}
        g_hFmWnd=g_hFmLocalPath=g_hFmLocalList=g_hFmRemotePath=g_hFmRemoteList=nullptr;
        g_localSearch=g_remoteSearch=g_localType=g_remoteType=g_localCount=g_remoteCount=g_localDrive=nullptr;
        g_localDrives.clear();
        g_localEntries.clear();g_remoteEntries.clear();
        break;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

void ShowFileManagerWindow(HWND parentHwnd = nullptr) {
    if (!g_pViewerClient || !g_pViewerClient->HasFilePermission()) {
        MessageBoxA(parentHwnd,"Host did not grant file access for this session.","File transfers",MB_OK|MB_ICONINFORMATION);
        return;
    }
    if (g_hFmWnd) {
        SetForegroundWindow(g_hFmWnd);
        return;
    }
    HINSTANCE hInstance = GetModuleHandle(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc = FileManagerProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "RCFileManagerClass";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    RegisterClassA(&wc);

    g_hFmWnd = CreateWindowA(
        wc.lpszClassName,
        "Remote Expert | File transfers",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 795, 551,
        parentHwnd, nullptr, hInstance, nullptr
    );

    if (g_hFmWnd) {
        ShowWindow(g_hFmWnd, SW_SHOW);
        UpdateWindow(g_hFmWnd);
    }
}

static HWND g_hIpEdit=nullptr, g_hPortEdit=nullptr, g_hPassEdit=nullptr, g_hContactsList=nullptr;
static HWND g_videoMode=nullptr, g_launcherStatus=nullptr;
static HFONT g_launcherTitle=nullptr;
static HBRUSH g_launcherBrush=nullptr;
static HFONT g_launcherFont=nullptr;
static std::vector<Contact> g_launcherContacts;
static std::string g_launcherNotice;
static bool g_dialogConnected=false;
static constexpr int kPasteButton=8030, kVideoMode=8031;

#ifdef RC_WEBVIEW_UI
static std::shared_ptr<rcweb::Panel> g_viewerWeb;
static uint64_t g_viewerWebStart=0;
static constexpr UINT_PTR kViewerWebTimer=78;
static void ViewerWebState(bool initialize=false){
    if(!g_viewerWeb||!g_viewerWeb->active())return;
    std::string json="{\"type\":\"viewer\",\"initialize\":"+rcweb::boolean(initialize)+",\"status\":"+rcweb::quote(rcweb::text(g_launcherStatus));
    json+=",\"address\":"+rcweb::quote(rcweb::text(g_hIpEdit))+",\"port\":"+rcweb::quote(rcweb::text(g_hPortEdit));
    json+=",\"h264\":"+rcweb::boolean(rc::video::available)+",\"video\":"+rcweb::quote(SendMessage(g_videoMode,CB_GETCURSEL,0,0)==0?"auto":"jpeg");
    json+=",\"contacts\":[";
    bool first=true;
    for(const auto& c:g_launcherContacts){
        if(!first)json+=',';first=false;
        json+="{\"name\":"+rcweb::quote(rcweb::ansiText(c.name))+",\"address\":"+rcweb::quote(rcweb::ansiText(c.ip))+",\"port\":"+std::to_string(c.port)+"}";
    }
    g_viewerWeb->send(json+"]}");
}
static void ViewerWebMessage(HWND hwnd,const std::vector<std::string>& fields){
    if(fields.empty())return;
    const auto& action=fields[0];
    if(action=="ready"&&fields.size()==1){
        RECT screen{};SystemParametersInfoW(SPI_GETWORKAREA,0,&screen,0);
        const int w=std::min(630L,screen.right-screen.left), h=std::min(565L,screen.bottom-screen.top);
        SetWindowPos(hwnd,nullptr,screen.left+(screen.right-screen.left-w)/2,screen.top+(screen.bottom-screen.top-h)/2,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        ViewerWebState(true);return;
    }
    if(action=="connect"&&fields.size()==5&&!g_dialogConnected){
        const auto host=rc::trimEndpoint(fields[1]);
        const auto port=rc::parsePort(fields[2]);
        if(!rc::validHost(host)||!port||(fields[4]!="auto"&&fields[4]!="jpeg")||
            !rcweb::setText(g_hIpEdit,std::string(host),253)||!rcweb::setText(g_hPassEdit,fields[3],63)){
            SetWindowTextA(g_launcherStatus,"Check the address, port (1–65535) and password (up to 63 native bytes).");
            ViewerWebState();return;
        }
        SetWindowTextA(g_hPortEdit,fields[2].c_str());
        SendMessage(g_videoMode,CB_SETCURSEL,(fields[4]=="auto"&&rc::video::available)?0:1,0);
        PostMessage(hwnd,WM_COMMAND,MAKEWPARAM(IDC_BTN_CONNECT,BN_CLICKED),reinterpret_cast<LPARAM>(GetDlgItem(hwnd,IDC_BTN_CONNECT)));return;
    }
    if(action=="paste"&&fields.size()==1){
        std::wstring address,status;
        if(OpenClipboard(hwnd)){
            HANDLE data=GetClipboardData(CF_UNICODETEXT);
            if(data){
                auto* chars=static_cast<const wchar_t*>(GlobalLock(data));
                if(chars){size_t cap=std::min<size_t>(GlobalSize(data)/sizeof(wchar_t),1024);size_t n=0;while(n<cap&&chars[n])++n;
                    if(n<cap&&n<=253)address.assign(chars,n);
                    GlobalUnlock(data);
                }
            }
            CloseClipboard();
        }
        const auto narrow=rcweb::utf8(address);
        auto trimmed=rc::trimEndpoint(narrow);
        if(!rc::validHost(trimmed)){address=rcweb::text(g_hIpEdit);status=L"Clipboard does not contain a valid computer address.";}
        else address=rcweb::wide(std::string(trimmed));
        g_viewerWeb->send("{\"type\":\"paste\",\"address\":"+rcweb::quote(address)+",\"status\":"+rcweb::quote(status)+"}");
    }
}
#endif

static LRESULT CALLBACK GuiDialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
#ifdef RC_WEBVIEW_UI
    case WM_SIZE:if(g_viewerWeb)g_viewerWeb->resize();break;
    case WM_TIMER:
        if(wParam==kViewerWebTimer&&g_viewerWeb&& !g_viewerWeb->active() && GetTickCount64()-g_viewerWebStart>15000)
            PostMessage(hwnd,rcweb::failureMessage,0,0);
        return 0;
    case rcweb::failureMessage:
        if(g_viewerWeb){g_viewerWeb->close(true);g_viewerWeb.reset();}
        NetworkHelper::LogConnectionEvent("Viewer HTML interface unavailable; native controls restored.");
        KillTimer(hwnd,kViewerWebTimer);return 0;
#endif

    case WM_CREATE: {
        g_launcherFont=rcui::font(15);
        const auto font=g_launcherFont?g_launcherFont:GetStockObject(DEFAULT_GUI_FONT);
        g_launcherBrush=CreateSolidBrush(rcui::pageColor);
        g_launcherTitle=CreateFontA(-24,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,"Segoe UI");
        auto child=[&](const char* cls,const char* text,DWORD style,int x,int y,int w,int h,int id=0,DWORD ex=0) {
            HWND control=CreateWindowExA(ex,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),nullptr,nullptr);
            SendMessage(control,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
            return control;
        };
        const auto title=child("STATIC","Remote Expert",0,26,16,500,38);
        if (g_launcherTitle) SendMessage(title,WM_SETFONT,reinterpret_cast<WPARAM>(g_launcherTitle),TRUE);
        child("STATIC","Connect securely to a computer you own or have permission to use.",0,26,60,510,20);
        child("STATIC","Computer address (IP or hostname)",0,26,98,360,21);
        child("STATIC","Port",0,424,98,100,21);
        g_hIpEdit=child("EDIT",g_viewerConfig.agentIP.c_str(),WS_TABSTOP|ES_AUTOHSCROLL,26,120,380,28,IDC_EDIT_IP,WS_EX_CLIENTEDGE);
        g_hPortEdit=child("EDIT",std::to_string(g_viewerConfig.port).c_str(),WS_TABSTOP|ES_NUMBER,424,120,101,28,IDC_EDIT_PORT,WS_EX_CLIENTEDGE);
        SendMessage(g_hIpEdit,EM_SETLIMITTEXT,253,0);
        SendMessage(g_hPortEdit,EM_SETLIMITTEXT,5,0);
        child("STATIC","Password (if configured on host)",0,26,165,260,21);
        child("STATIC","Video mode",0,304,165,200,21);
        g_hPassEdit=child("EDIT","",WS_TABSTOP|ES_PASSWORD|ES_AUTOHSCROLL,26,187,260,28,IDC_EDIT_PASS,WS_EX_CLIENTEDGE);
        SendMessage(g_hPassEdit,EM_SETLIMITTEXT,63,0);
        g_videoMode=child("COMBOBOX","",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,304,187,221,100,kVideoMode);
        SendMessageA(g_videoMode,CB_ADDSTRING,0,(LPARAM)"Auto: H.264 then JPEG");
        SendMessageA(g_videoMode,CB_ADDSTRING,0,(LPARAM)"JPEG compatibility");
        SendMessage(g_videoMode,CB_SETCURSEL,(g_viewerConfig.preferH264 && rc::video::available) ? 0 : 1,0);
        if (!rc::video::available) EnableWindow(g_videoMode,FALSE);
        rcui::styleButton(child("BUTTON","Connect",WS_TABSTOP|BS_DEFPUSHBUTTON,26,233,314,36,IDC_BTN_CONNECT));
        rcui::styleButton(child("BUTTON","Paste address",WS_TABSTOP,352,233,173,36,kPasteButton));
        g_launcherStatus=child("STATIC",g_launcherNotice.empty() ? "Connect only to a computer you own or have permission to use." :
            g_launcherNotice.c_str(),0,26,285,500,42);
        child("STATIC","Saved computers",0,26,337,500,21);
        g_hContactsList=child("LISTBOX","",WS_TABSTOP|LBS_NOTIFY|WS_VSCROLL,26,361,499,81,IDC_LIST_CONTACTS,WS_EX_CLIENTEDGE);
        ContactManager manager;
        g_launcherContacts=manager.GetAllContacts();
        if (g_launcherContacts.empty()) {
            SendMessageA(g_hContactsList,LB_ADDSTRING,0,(LPARAM)"No saved computers yet.");
            EnableWindow(g_hContactsList,FALSE);
        } else {
            for (size_t i=0;i<g_launcherContacts.size();++i) {
                const auto& c=g_launcherContacts[i];
                const std::string row=c.name+"  /  "+c.ip+":"+std::to_string(c.port);
                const auto idx=SendMessageA(g_hContactsList,LB_ADDSTRING,0,(LPARAM)row.c_str());
                if(idx>=0) SendMessage(g_hContactsList,LB_SETITEMDATA,idx,static_cast<LPARAM>(i));
            }
        }
        return 0;
    }
    case WM_DRAWITEM: {
        auto* item=reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if(rcui::drawButton(item,item && item->CtlID==IDC_BTN_CONNECT))return TRUE;
        break;
    }
    case WM_CTLCOLORSTATIC:
        SetBkColor(reinterpret_cast<HDC>(wParam),rcui::pageColor);
        SetTextColor(reinterpret_cast<HDC>(wParam),RGB(20,37,55));
        return reinterpret_cast<LRESULT>(g_launcherBrush ? g_launcherBrush : GetSysColorBrush(COLOR_WINDOW));
    case WM_ERASEBKGND: {
        RECT rect{}; GetClientRect(hwnd,&rect);
        FillRect(reinterpret_cast<HDC>(wParam),&rect,g_launcherBrush ? g_launcherBrush : GetSysColorBrush(COLOR_WINDOW));
        return 1;
    }
    case WM_COMMAND: {
        const int id=LOWORD(wParam), code=HIWORD(wParam);
        if(id==kPasteButton && code==BN_CLICKED) { SetFocus(g_hIpEdit); SendMessage(g_hIpEdit,EM_SETSEL,0,-1); SendMessage(g_hIpEdit,WM_PASTE,0,0); return 0; }
        if(id==IDC_LIST_CONTACTS && (code==LBN_SELCHANGE || code==LBN_DBLCLK)) {
            const auto index=SendMessage(g_hContactsList,LB_GETCURSEL,0,0);
            if (index!=LB_ERR) {
                const auto i=SendMessage(g_hContactsList,LB_GETITEMDATA,index,0);
                if (i>=0 && static_cast<size_t>(i)<g_launcherContacts.size()) {
                    const auto& c=g_launcherContacts[static_cast<size_t>(i)];
                    SetWindowTextA(g_hIpEdit,c.ip.c_str());
                    SetWindowTextA(g_hPortEdit,std::to_string(c.port).c_str());
                    SetWindowTextA(g_hPassEdit,"");
                }
            }
            return 0;
        }
        if((id==IDC_BTN_CONNECT && code==BN_CLICKED) || id==IDOK) {
            char host[256]{}, port[16]{}, pass[64]{};
            GetWindowTextA(g_hIpEdit,host,sizeof(host));
            GetWindowTextA(g_hPortEdit,port,sizeof(port));
            const auto address=rc::trimEndpoint(host);
            const auto acceptedPort=rc::parsePort(port);
            if(!rc::validHost(address)) {
                SetWindowTextA(g_launcherStatus,"Enter the host's IPv4 address or computer name.");
                SetFocus(g_hIpEdit); return 0;
            }
            if(!acceptedPort) {
                SetWindowTextA(g_launcherStatus,"Enter a port from 1 to 65535.");
                SetFocus(g_hPortEdit); return 0;
            }
            GetWindowTextA(g_hPassEdit,pass,sizeof(pass));
            g_viewerConfig.agentIP=std::string(address);
            g_viewerConfig.port=*acceptedPort;
            g_viewerConfig.password=pass;
            SecureZeroMemory(pass,sizeof(pass));
            g_viewerConfig.preferH264=rc::video::available && SendMessage(g_videoMode,CB_GETCURSEL,0,0)==0;
            g_dialogConnected=true;
            g_launcherNotice.clear();
            DestroyWindow(hwnd); return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
#ifdef RC_WEBVIEW_UI
        KillTimer(hwnd,kViewerWebTimer);
        if(g_viewerWeb){g_viewerWeb->close();g_viewerWeb.reset();}
#endif
        if(g_launcherTitle) { DeleteObject(g_launcherTitle); g_launcherTitle=nullptr; }
        if(g_launcherFont) { DeleteObject(g_launcherFont); g_launcherFont=nullptr; }
        if(g_launcherBrush) { DeleteObject(g_launcherBrush); g_launcherBrush=nullptr; }
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(hwnd,msg,wParam,lParam);
}

#ifdef RC_QT_UI
static QGuiApplication* EnsureViewerQtApp() {
    static int s_argc = 1;
    static char s_arg0[] = "rc_viewer";
    static char* s_argv[] = { s_arg0, nullptr };
    static QGuiApplication* s_app = nullptr;
    if (!s_app) {
        s_app = new QGuiApplication(s_argc, s_argv);
        QCoreApplication::setApplicationName(QStringLiteral("Remote Expert Viewer"));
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
    }
    return s_app;
}

static bool ShowQtConnectionDialog() {
    QGuiApplication* app = EnsureViewerQtApp();
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qml"));
    engine.loadFromModule("App", "Main");
    if (engine.rootObjects().isEmpty()) {
        MessageBoxA(nullptr, "Could not load the Remote Expert QML launcher.", "Remote Expert", MB_OK | MB_ICONERROR);
        return false;
    }
    auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (!win) return false;

    win->setProperty("liveMode", true);
    win->setProperty("addressText", QString::fromLocal8Bit(g_viewerConfig.agentIP.c_str()));
    win->setProperty("portText", QString::number(g_viewerConfig.port));
    win->setProperty("videoModesModel", QStringList{
        QStringLiteral("Auto: H.264 then JPEG"),
        QStringLiteral("JPEG compatibility")
    });
    win->setProperty("videoModeEnabled", rc::video::available);
    win->setProperty("videoModeIndex", (g_viewerConfig.preferH264 && rc::video::available) ? 0 : 1);
    if (!g_launcherNotice.empty()) {
        win->setProperty("statusMessage", QString::fromLocal8Bit(g_launcherNotice.c_str()));
    }

    ContactManager manager;
    g_launcherContacts = manager.GetAllContacts();
    QVariantList savedList;
    for (const auto& c : g_launcherContacts) {
        QVariantMap item;
        item.insert(QStringLiteral("name"), QString::fromLocal8Bit(c.name.c_str()));
        item.insert(QStringLiteral("address"), QString::fromLocal8Bit(c.ip.c_str()));
        item.insert(QStringLiteral("port"), static_cast<int>(c.port));
        savedList.push_back(item);
    }
    win->setProperty("savedComputersModel", savedList);

    bool accepted = false;
    rc::qtui::LauncherBridge bridge(app);
    bridge.onPaste = [&]() {
        QString text;
        if (QClipboard* cb = QGuiApplication::clipboard()) text = cb->text().trimmed();
        const auto trimmed = rc::trimEndpoint(text.toStdString());
        if (!rc::validHost(trimmed)) {
            win->setProperty("statusMessage", QStringLiteral("Clipboard does not contain a valid computer address."));
            return;
        }
        QMetaObject::invokeMethod(win, "applyPastedAddress",
                                  Q_ARG(QVariant, QVariant(QString::fromStdString(std::string(trimmed)))));
    };
    bridge.onConnect = [&](const QString& addrQ, const QString& portQ, const QString& passQ, int modeIdx) {
        const auto address = rc::trimEndpoint(addrQ.toStdString());
        const auto port = rc::parsePort(portQ.toStdString());
        if (!rc::validHost(address)) {
            win->setProperty("statusMessage", QStringLiteral("Enter the host's IPv4 address or computer name."));
            return;
        }
        if (!port) {
            win->setProperty("statusMessage", QStringLiteral("Enter a port from 1 to 65535."));
            return;
        }
        g_viewerConfig.agentIP = std::string(address);
        g_viewerConfig.port = *port;
        g_viewerConfig.password = passQ.toLocal8Bit().toStdString();
        g_viewerConfig.preferH264 = rc::video::available && (modeIdx == 0);
        g_launcherNotice.clear();
        accepted = true;
        win->close();
    };

    QObject::connect(win, SIGNAL(connectRequested(QString,QString,QString,int)), &bridge, SLOT(connectHost(QString,QString,QString,int)));
    QObject::connect(win, SIGNAL(pasteRequested()), &bridge, SLOT(pasteAddress()));
    QObject::connect(win, &QWindow::visibleChanged, win, [app](bool visible) {
        if (!visible) app->quit();
    });

    app->exec();
    return accepted;
}
#endif

static rc::d2d::LauncherUi g_d2dLauncher;
static bool g_d2dLauncherAccepted = false;
static constexpr UINT_PTR kStartupContactsTimer=1902;
static std::shared_ptr<rc::startup::DeferredRead<std::vector<Contact>>> g_startupContacts;

static std::string WideAscii(const std::wstring& ws){
    std::string out;out.reserve(ws.size());
    for(wchar_t ch:ws)out.push_back(ch>=0&&ch<=127?char(ch):'?');
    return out;
}
static std::string NarrowText(const std::wstring& ws){
    const int n=WideCharToMultiByte(CP_ACP,0,ws.c_str(),-1,nullptr,0,nullptr,nullptr);
    if(n<=0)return {};
    std::string out(size_t(n),'\0');
    if(WideCharToMultiByte(CP_ACP,0,ws.c_str(),-1,out.data(),n,nullptr,nullptr)!=n)return {};
    out.pop_back();return out;
}
static constexpr size_t kBookLimit=64;
static bool g_bookReady=false;
static constexpr wchar_t kBookKey[]=L"Software\\RemoteExpert";
static constexpr wchar_t kBookValue[]=L"ViewerSavedEndpoints";
struct ViewerBookRecord{
    uint32_t version=1,count=0;
    struct Entry {char address[254]{},name[128]{};uint16_t port=0;} items[kBookLimit]{};
};
static std::vector<Contact> ReadViewerBook(){
    ViewerBookRecord r{};DWORD size=sizeof(r);
    auto result=RegGetValueW(HKEY_CURRENT_USER,kBookKey,kBookValue,RRF_RT_REG_BINARY,nullptr,&r,&size);
    std::vector<Contact> out;
    auto add=[&](Contact c){
        if(out.size()>=kBookLimit||c.name.empty()||c.name.size()>=128||!rc::validHost(c.ip)||!c.port)return;
        if(std::any_of(out.begin(),out.end(),[&](const Contact& old){return old.ip==c.ip&&old.port==c.port;}))return;
        c.unattendedEnabled=false;c.deviceId.clear();out.push_back(std::move(c));
    };
    if(result==ERROR_FILE_NOT_FOUND||result==ERROR_PATH_NOT_FOUND){
        // Import legacy contacts on first use without modifying their source.
        ContactManager manager;
        for(auto c:manager.GetAllContacts())add(std::move(c));
    }else if(result==ERROR_SUCCESS&&size==sizeof(r)&&r.version==1&&r.count<=kBookLimit){
        for(uint32_t i=0;i<r.count;++i){
            auto& v=r.items[i];
            const auto* a=static_cast<const char*>(memchr(v.address,0,sizeof(v.address)));
            const auto* n=static_cast<const char*>(memchr(v.name,0,sizeof(v.name)));
            if(!a||!n||!rc::validHost(std::string_view(v.address,size_t(a-v.address)))||!v.port||n==v.name)
                throw std::runtime_error("Invalid saved computer record");
            Contact c{};c.ip.assign(v.address,size_t(a-v.address));c.name.assign(v.name,size_t(n-v.name));c.port=v.port;
            add(std::move(c));
        }
        if(out.size()!=r.count)throw std::runtime_error("Invalid saved computer list");
    }else throw std::runtime_error("Unable to read saved computer list");
    return out;
}
static bool WriteViewerBook(const std::vector<Contact>& contacts){
    if(contacts.size()>kBookLimit)return false;
    ViewerBookRecord r{};r.count=static_cast<uint32_t>(contacts.size());
    for(size_t i=0;i<contacts.size();++i){
        const auto& c=contacts[i];if(!rc::validHost(c.ip)||c.name.empty()||c.name.size()>=sizeof(r.items[i].name)||!c.port)return false;
        memcpy(r.items[i].address,c.ip.data(),c.ip.size());memcpy(r.items[i].name,c.name.data(),c.name.size());r.items[i].port=c.port;
    }
    HKEY key=nullptr;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,kBookKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)!=ERROR_SUCCESS)return false;
    const LONG status=RegSetValueExW(key,kBookValue,0,REG_BINARY,reinterpret_cast<const BYTE*>(&r),sizeof(r));
    RegCloseKey(key);return status==ERROR_SUCCESS;
}
static void RenderViewerBook(HWND hwnd){
    g_d2dLauncher.saved.clear();
    for(const auto& c:g_launcherContacts)
        g_d2dLauncher.saved.push_back({rc::d2d::Utf8ToWide(c.name),rc::d2d::Utf8ToWide(c.ip),c.port});
    g_d2dLauncher.selectedSaved=-1;
    g_d2dLauncher.savedScroll=std::clamp(g_d2dLauncher.savedScroll,0,std::max(0,int(g_d2dLauncher.saved.size())-3));
    InvalidateRect(hwnd,nullptr,FALSE);
}
static constexpr UINT kForgetTrustMenu=0xE110,kViewerLogMenu=0xE120;
static LRESULT CALLBACK D2DLauncherProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_d2dLauncher.hwnd = hwnd;
        if(HMENU menu=GetSystemMenu(hwnd,FALSE)){
            InsertMenuW(menu,0,MF_BYPOSITION|MF_STRING,kForgetTrustMenu,L"Forget all trusted hosts");
            InsertMenuW(menu,1,MF_BYPOSITION|MF_STRING,kViewerLogMenu,L"Open connection log");
            InsertMenuW(menu,2,MF_BYPOSITION|MF_SEPARATOR,0,nullptr);
        }
        g_d2dLauncher.editAddr = CreateWindowExW(0, L"EDIT", rc::d2d::Utf8ToWide(g_viewerConfig.agentIP).c_str(),
                                                 WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                                                 0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        if (g_d2dLauncher.editAddr) {
            SendMessageW(g_d2dLauncher.editAddr, EM_SETLIMITTEXT, 253, 0);
            SendMessageW(g_d2dLauncher.editAddr, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"192.168.0.107 or workstation"));
            rc::d2d::HookEnter(g_d2dLauncher.editAddr, 9001);
        }
        g_d2dLauncher.editPort = CreateWindowExW(0, L"EDIT", std::to_wstring(g_viewerConfig.port).c_str(),
                                                 WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP,
                                                 0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        if (g_d2dLauncher.editPort) {
            SendMessageW(g_d2dLauncher.editPort, EM_SETLIMITTEXT, 5, 0);
            rc::d2d::HookEnter(g_d2dLauncher.editPort, 9001);
        }
        g_d2dLauncher.editPass = CreateWindowExW(0, L"EDIT", L"",
                                                 WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP,
                                                 0, 0, 10, 10, hwnd, nullptr, nullptr, nullptr);
        if (g_d2dLauncher.editPass) {
            SendMessageW(g_d2dLauncher.editPass, EM_SETLIMITTEXT, 63, 0);
            SendMessageW(g_d2dLauncher.editPass, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Optional session password"));
            rc::d2d::HookEnter(g_d2dLauncher.editPass, 9001);
        }
        g_d2dLauncher.videoModeEnabled = rc::video::available;
        g_d2dLauncher.videoModeIdx=rc::viewer::profileIndex(g_viewerConfig.requestedFPS,g_viewerConfig.preferH264,rc::video::available);
        g_d2dLauncher.statusText = g_launcherNotice.empty()
            ? L"Connect only to a computer you own or have permission to use."
            : rc::d2d::Utf8ToWide(g_launcherNotice);
        g_launcherContacts.clear();g_bookReady=false;
        g_d2dLauncher.saved.clear();g_d2dLauncher.savedScroll=0;g_d2dLauncher.selectedSaved=-1;
        g_d2dLauncher.savedLoading=true;
        rc::startup::trace.mark("Saved computer lookup queued");
        g_startupContacts=rc::startup::readAsync<std::vector<Contact>>([]{return ReadViewerBook();});
        if(!SetTimer(hwnd,kStartupContactsTimer,75,nullptr)){g_startupContacts.reset();g_d2dLauncher.savedLoading=false;}
        g_d2dLauncher.cb.onPaste = [hwnd]() {
            std::wstring pasted;
            if (OpenClipboard(hwnd)) {
                if (HANDLE d = GetClipboardData(CF_UNICODETEXT)) {
                    if (auto* p = static_cast<const wchar_t*>(GlobalLock(d))) {
                        size_t cap = std::min<size_t>(GlobalSize(d) / sizeof(wchar_t), 512);
                        size_t n = 0; while (n < cap && p[n]) ++n;
                        pasted.assign(p, n);
                        GlobalUnlock(d);
                    }
                }
                CloseClipboard();
            }
            const std::string narrow=WideAscii(pasted);
            const auto trimmed = rc::trimEndpoint(narrow);
            if (!rc::validHost(trimmed)) {
                g_d2dLauncher.statusText = L"Clipboard does not contain a valid computer address.";
            } else {
                SetWindowTextW(g_d2dLauncher.editAddr, rc::d2d::Utf8ToWide(std::string(trimmed)).c_str());
                g_d2dLauncher.statusText = L"Connect only to a computer you own or have permission to use.";
                SetFocus(g_d2dLauncher.editAddr);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        };
        g_d2dLauncher.cb.onSaveComputer=[hwnd](const std::wstring& addr,const std::wstring& portText){
            if(!g_bookReady){g_d2dLauncher.statusText=L"Saved computers could not be read; reopen the viewer before saving.";InvalidateRect(hwnd,nullptr,FALSE);return;}
            const std::string raw=WideAscii(addr),p=WideAscii(portText);
            const auto ip=rc::trimEndpoint(raw);const auto port=rc::parsePort(p);
            if(!rc::validHost(ip)||!port){g_d2dLauncher.statusText=L"Enter a valid computer address and port first.";InvalidateRect(hwnd,nullptr,FALSE);return;}
            auto next=g_launcherContacts;
            const auto it=std::find_if(next.begin(),next.end(),[&](const Contact& c){return c.ip==ip&&c.port==*port;});
            if(it!=next.end()){g_d2dLauncher.selectedSaved=int(it-next.begin());g_d2dLauncher.savedScroll=std::max(0,g_d2dLauncher.selectedSaved-2);g_d2dLauncher.statusText=L"Already saved.";InvalidateRect(hwnd,nullptr,FALSE);return;}
            Contact c{};c.ip=std::string(ip);c.port=*port;c.name=c.ip.substr(0,100);next.push_back(c);
            if(!WriteViewerBook(next)){g_d2dLauncher.statusText=L"Could not save the computer (64-entry maximum).";}
            else{g_launcherContacts=std::move(next);RenderViewerBook(hwnd);g_d2dLauncher.savedScroll=std::max(0,int(g_launcherContacts.size())-3);g_d2dLauncher.selectedSaved=int(g_launcherContacts.size())-1;g_d2dLauncher.statusText=L"Computer saved. Passwords are not saved.";}
            InvalidateRect(hwnd,nullptr,FALSE);
        };
        g_d2dLauncher.cb.onRemoveComputer=[hwnd](int index){
            if(!g_bookReady||index<0||size_t(index)>=g_launcherContacts.size())return;
            if(MessageBoxW(hwnd,L"Remove this saved address? This does not change the remote PC.",L"Remove saved computer",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
            auto next=g_launcherContacts;next.erase(next.begin()+index);
            if(!WriteViewerBook(next))g_d2dLauncher.statusText=L"Could not remove the saved address.";
            else{g_launcherContacts=std::move(next);RenderViewerBook(hwnd);g_d2dLauncher.statusText=L"Saved address removed.";}
            InvalidateRect(hwnd,nullptr,FALSE);
        };
        g_d2dLauncher.cb.onConnect = [hwnd](const std::wstring& addrWs, const std::wstring& portWs,
                                            const std::wstring& passWs, int modeIdx) {
            std::string aS=WideAscii(addrWs),pS=WideAscii(portWs),pwS=NarrowText(passWs);
            const auto address = rc::trimEndpoint(aS);
            const auto port = rc::parsePort(pS);
            if (!rc::validHost(address)) {
                if(!pwS.empty())SecureZeroMemory(pwS.data(),pwS.size());
                g_d2dLauncher.statusText = L"Enter the host's IPv4 address or computer name.";
                SetFocus(g_d2dLauncher.editAddr);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (!port) {
                if(!pwS.empty())SecureZeroMemory(pwS.data(),pwS.size());
                g_d2dLauncher.statusText = L"Enter a port from 1 to 65535.";
                SetFocus(g_d2dLauncher.editPort);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if(pwS.size()>63){
                SecureZeroMemory(pwS.data(),pwS.size());g_d2dLauncher.statusText=L"Use at most 63 encoded password bytes.";InvalidateRect(hwnd,nullptr,FALSE);return;
            }
            g_viewerConfig.agentIP = std::string(address);
            g_viewerConfig.port = *port;
            g_viewerConfig.password = pwS;
            if (!pwS.empty()) SecureZeroMemory(pwS.data(), pwS.size());
            const auto profile=rc::viewer::streamProfile(modeIdx,rc::video::available);
            g_viewerConfig.preferH264=profile.h264;g_viewerConfig.requestedFPS=profile.fps;g_viewerConfig.jpegQuality=profile.quality;
            g_launcherNotice.clear();
            g_d2dLauncherAccepted = true;
            DestroyWindow(hwnd);
        };
        g_d2dLauncher.LayoutEdits();
        return 0;
    }
    case WM_TIMER:
        if(wParam==kStartupContactsTimer){
            if(g_startupContacts&&g_startupContacts->done.load(std::memory_order_acquire)){
                if(!g_startupContacts->failed){
                    g_launcherContacts=std::move(g_startupContacts->value);g_bookReady=true;
                    RenderViewerBook(hwnd);
                }
                g_startupContacts.reset();KillTimer(hwnd,kStartupContactsTimer);
                g_d2dLauncher.savedLoading=false;
                rc::startup::trace.mark("Saved computer lookup complete");rc::startup::trace.flush();
                InvalidateRect(hwnd,nullptr,FALSE);
            }return 0;
        }break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(hwnd, &ps);
        g_d2dLauncher.Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        g_d2dLauncher.LayoutEdits();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        if (!g_d2dLauncher.trackingLeave) {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            g_d2dLauncher.trackingLeave = true;
        }
        const float s = rc::d2d::WindowScale(hwnd);
        const float x = GET_X_LPARAM(lParam) / s, y = GET_Y_LPARAM(lParam) / s;
        const int nh = g_d2dLauncher.HitButton(x, y);
        const int ns = g_d2dLauncher.HitSaved(x, y);
        const bool ha = rc::d2d::Hit(g_d2dLauncher.addrBox, x, y);
        const bool hp = rc::d2d::Hit(g_d2dLauncher.portBox, x, y);
        const bool hpw = rc::d2d::Hit(g_d2dLauncher.passBox, x, y);
        if (nh != g_d2dLauncher.hoverId || ns != g_d2dLauncher.hoverSaved ||
            ha != g_d2dLauncher.hoverAddr || hp != g_d2dLauncher.hoverPort || hpw != g_d2dLauncher.hoverPass) {
            g_d2dLauncher.hoverId = nh; g_d2dLauncher.hoverSaved = ns;
            g_d2dLauncher.hoverAddr = ha; g_d2dLauncher.hoverPort = hp; g_d2dLauncher.hoverPass = hpw;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (nh || ns >= 0) SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));
        return 0;
    }
    case WM_MOUSELEAVE:
        g_d2dLauncher.trackingLeave = false;
        g_d2dLauncher.hoverId = 0; g_d2dLauncher.hoverSaved = -1;
        g_d2dLauncher.hoverAddr = g_d2dLauncher.hoverPort = g_d2dLauncher.hoverPass = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        const float s = rc::d2d::WindowScale(hwnd);
        const float x = GET_X_LPARAM(lParam) / s, y = GET_Y_LPARAM(lParam) / s;
        const int hit = g_d2dLauncher.HitButton(x, y);
        if (hit) { g_d2dLauncher.pressId = hit; SetCapture(hwnd); InvalidateRect(hwnd, nullptr, FALSE); return 0; }
        const int si = g_d2dLauncher.HitSaved(x, y);
        if (si >= 0) {
            g_d2dLauncher.selectedSaved=si;
            const auto& sc = g_d2dLauncher.saved[si];
            SetWindowTextW(g_d2dLauncher.editAddr, sc.address.c_str());
            SetWindowTextW(g_d2dLauncher.editPort, std::to_wstring(sc.port).c_str());
            SetWindowTextW(g_d2dLauncher.editPass, L"");
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (rc::d2d::Hit(g_d2dLauncher.addrBox, x, y)) SetFocus(g_d2dLauncher.editAddr);
        else if (rc::d2d::Hit(g_d2dLauncher.portBox, x, y)) SetFocus(g_d2dLauncher.editPort);
        else if (rc::d2d::Hit(g_d2dLauncher.passBox, x, y)) SetFocus(g_d2dLauncher.editPass);
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_d2dLauncher.pressId) {
            const int pid = g_d2dLauncher.pressId;
            g_d2dLauncher.pressId = 0;
            ReleaseCapture();
            const float s = rc::d2d::WindowScale(hwnd);
            const int hit = g_d2dLauncher.HitButton(GET_X_LPARAM(lParam) / s, GET_Y_LPARAM(lParam) / s);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (hit == pid) g_d2dLauncher.FireButton(pid);
        }
        return 0;
    case WM_MOUSEWHEEL:{
        POINT pt{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};ScreenToClient(hwnd,&pt);
        const float scale=rc::d2d::WindowScale(hwnd);
        if(rc::d2d::Hit(g_d2dLauncher.savedBox,pt.x/scale,pt.y/scale)){
            g_d2dLauncher.savedScroll=std::clamp(g_d2dLauncher.savedScroll+(GET_WHEEL_DELTA_WPARAM(wParam)>0?-1:1),0,std::max(0,int(g_d2dLauncher.saved.size())-3));
            InvalidateRect(hwnd,nullptr,FALSE);
        }return 0;
    }
    case WM_CTLCOLOREDIT:
        SetBkColor(reinterpret_cast<HDC>(wParam), RGB(255, 255, 255));
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(24, 28, 29));
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    case WM_COMMAND:
        if (LOWORD(wParam) == 9001) { g_d2dLauncher.FireButton(rc::d2d::LauncherUi::kBtnConnect); return 0; }
        if ((reinterpret_cast<HWND>(lParam) == g_d2dLauncher.editAddr ||
             reinterpret_cast<HWND>(lParam) == g_d2dLauncher.editPort ||
             reinterpret_cast<HWND>(lParam) == g_d2dLauncher.editPass) &&
            (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_SYSCOMMAND:
        if((wParam&0xFFF0)==kViewerLogMenu){rc::diagnostics::openConnectionLog(hwnd);return 0;}
        if((wParam&0xFFF0)==kForgetTrustMenu){
            if(MessageBoxW(hwnd,L"Forget all saved trusted-host credentials on this Windows account? You will need to verify those hosts locally again.",L"Forget trusted hosts",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES){
                DWORD count=0;const bool ok=rc::trust::store::enumerate(rc::trust::store::viewerPrefix,count,true);
                g_d2dLauncher.statusText=ok?L"Trusted hosts forgotten.":L"Could not remove all saved trust. Check Credential Manager.";
                InvalidateRect(hwnd,nullptr,FALSE);
            }return 0;
        }break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd,kStartupContactsTimer);g_startupContacts.reset();
        g_d2dLauncher.savedLoading=false;
        g_d2dLauncher.Cleanup();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static bool ShowD2DConnectionDialog() {
    rc::startup::trace.mark("Launcher UI initialization");
    rc::d2d::Context::Get();
    g_d2dLauncherAccepted = false;
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = D2DLauncherProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"RCD2DLauncher";
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        RegisterClassW(&wc);
        reg = true;
    }
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    const float s = rc::d2d::WindowScale(nullptr);
    RECT outer{ 0, 0, static_cast<LONG>(rc::d2d::LauncherUi::kDesignW * s), static_cast<LONG>(rc::d2d::LauncherUi::kDesignH * s) };
    AdjustWindowRectEx(&outer, style, FALSE, 0);
    const int winW = outer.right - outer.left, winH = outer.bottom - outer.top;
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    rc::startup::trace.mark("Launcher CreateWindow begin");
    HWND hwnd = CreateWindowExW(0, L"RCD2DLauncher", L"Remote Expert | Session launcher", style,
                                work.left + (work.right - work.left - winW) / 2,
                                work.top + std::max(0L, (work.bottom - work.top - winH) / 2),
                                winW, winH, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hwnd) return false;
    rc::startup::trace.mark("Launcher window created");
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    rc::startup::trace.mark("Launcher ShowWindow/UpdateWindow returned");rc::startup::trace.flush();
    if (g_d2dLauncher.editAddr) SetFocus(g_d2dLauncher.editAddr);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return g_d2dLauncherAccepted;
}

bool ShowGuiConnectionDialog() {
    HINSTANCE hInstance = GetModuleHandle(nullptr);
    WNDCLASSA wc{};
    wc.lpfnWndProc = GuiDialogProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = "RCViewerLauncherClass";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    RegisterClassA(&wc);

    int scrW = GetSystemMetrics(SM_CXSCREEN);
    int scrH = GetSystemMetrics(SM_CYSCREEN);
    RECT outer{0,0,552,468};
    constexpr DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    AdjustWindowRectEx(&outer,style,FALSE,WS_EX_CONTROLPARENT);
    const int winW=outer.right-outer.left, winH=outer.bottom-outer.top;
    int posX = (scrW - winW) / 2;
    int posY = (scrH - winH) / 2;

    HWND hwnd = CreateWindowExA(
        WS_EX_CONTROLPARENT, wc.lpszClassName,
        "Remote Expert | Session launcher",
        style,
        posX, posY, winW, winH,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!hwnd) return false;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetFocus(g_hIpEdit);
    SendMessage(g_hIpEdit,EM_SETSEL,0,-1);
#ifdef RC_WEBVIEW_UI
    const HRESULT com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(SUCCEEDED(com)&&!rcweb::elevatedOrUnknown()){
        g_viewerWeb=std::make_shared<rcweb::Panel>(hwnd,rcweb::viewerHtml(),[hwnd](const auto& fields){ViewerWebMessage(hwnd,fields);});
        g_viewerWebStart=GetTickCount64();
        if(g_viewerWeb->start())SetTimer(hwnd,kViewerWebTimer,250,nullptr);else {g_viewerWeb.reset();NetworkHelper::LogConnectionEvent("Viewer HTML interface could not start; using native controls.");}
    }
#endif
    MSG msg{};
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
#ifdef RC_WEBVIEW_UI
        if(g_viewerWeb&&g_viewerWeb->active()){TranslateMessage(&msg);DispatchMessageA(&msg);continue;}
#endif
        if(msg.message==WM_KEYDOWN && msg.wParam==VK_RETURN &&
            (msg.hwnd==g_hIpEdit || msg.hwnd==g_hPortEdit || msg.hwnd==g_hPassEdit)) {
            SendMessage(hwnd,WM_COMMAND,MAKEWPARAM(IDC_BTN_CONNECT,BN_CLICKED),
                        reinterpret_cast<LPARAM>(GetDlgItem(hwnd,IDC_BTN_CONNECT)));
            continue;
        }
        if (!IsDialogMessageA(hwnd,&msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    }

#ifdef RC_WEBVIEW_UI
    if(SUCCEEDED(com))CoUninitialize();
#endif
    return g_dialogConnected;
}

// ============================================================================
// MAIN ENTRY POINT
// ============================================================================

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    rc::startup::trace.start("Viewer");
    InstallCrashDiagnostics();
    EnableDPIAwareness();
    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX),ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);

    int argc = 0;
    LPWSTR* argvW = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc == 2 && argvW && wcscmp(argvW[1], L"--demo") == 0) {
        LocalFree(argvW);
        return rcui::runCockpitDemo() ? 0 : 1;
    }
    if (argc >= 2) {
        char ipBuf[256] = {0};
        WideCharToMultiByte(CP_UTF8, 0, argvW[1], -1, ipBuf, sizeof(ipBuf), nullptr, nullptr);
        g_viewerConfig.agentIP = ipBuf;
        if (argc >= 3) {
            char portBuf[32] = {0};
            WideCharToMultiByte(CP_UTF8, 0, argvW[2], -1, portBuf, sizeof(portBuf), nullptr, nullptr);
            const auto port=rc::parsePort(portBuf);
            if(!port) { LocalFree(argvW); MessageBoxA(nullptr,"Port must be 1 to 65535.","Remote Expert",MB_OK|MB_ICONWARNING); return 2; }
            g_viewerConfig.port = *port;
        }
        if (argvW) LocalFree(argvW);
        if (!rc::validHost(g_viewerConfig.agentIP)) return 2;

        ViewerClient client;
        const bool connected = StartSessionWithReconnect(client);
        if (!connected) MessageBoxA(nullptr, client.ConnectionNotice().c_str(), "Remote Expert", MB_OK | MB_ICONWARNING);
        client.Disconnect();
        return connected ? 0 : 1;
    }
    if (argvW) LocalFree(argvW);

    for (;;) {
        g_dialogConnected = false;
#ifdef RC_QT_UI
        const bool connect = ShowQtConnectionDialog();
#else
        const bool connect = ShowD2DConnectionDialog();
#endif
        if (!connect) break;
        ViewerClient client;
        StartSessionWithReconnect(client);
        g_launcherNotice=client.ConnectionNotice();
        client.Disconnect();
        if (!g_viewerConfig.password.empty())
            SecureZeroMemory(g_viewerConfig.password.data(),g_viewerConfig.password.size());
        g_viewerConfig.password.clear();
        g_dialogConnected = false;
    }

    return 0;
}

int main(int argc, char* argv[]) {
    return WinMain(GetModuleHandle(nullptr), nullptr, GetCommandLineA(), SW_SHOW);
}

