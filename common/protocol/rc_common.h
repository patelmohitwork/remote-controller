/*
 * Remote Controller - Common Protocol & Encryption Header
 * Uses key exchange + AES-256 encryption
 * Cryptography is provided by the shared native CNG module on Windows
 */

#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#if defined(__has_include)
#if __has_include(<mstcpip.h>)
#include <mstcpip.h>
#endif
#endif
#include <iostream>
#include <vector>
#include <string>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <map>
#include <ctime>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <functional>
#include <atomic>
#include <mutex>
#include <cstdlib>
#include "../crypto/Crypto.h"
#include "TransferValidation.h"

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Advapi32.lib")

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

#ifndef SIO_KEEPALIVE_VALS
#define SIO_KEEPALIVE_VALS _WSAIOW(IOC_VENDOR, 4)
#endif

// ============================================================================
// CONSOLE UI HELPERS
// ============================================================================

namespace Console {
    enum Color {
        BLACK = 0, BLUE = 1, GREEN = 2, CYAN = 3, RED = 4, MAGENTA = 5,
        YELLOW = 6, WHITE = 7, GRAY = 8, BRIGHT_BLUE = 9, BRIGHT_GREEN = 10,
        BRIGHT_CYAN = 11, BRIGHT_RED = 12, BRIGHT_MAGENTA = 13, BRIGHT_YELLOW = 14, BRIGHT_WHITE = 15
    };

    inline void InitConsole() {
        // Enable UTF-8 output
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
        // Enable ANSI/VT100 sequences
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        GetConsoleMode(hOut, &mode);
        SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }

    inline void SetColor(Color fg, Color bg = BLACK) {
        SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), (WORD)(fg | (bg << 4)));
    }

    inline void ResetColor() {
        SetConsoleTextAttribute(GetStdHandle(STD_OUTPUT_HANDLE), WHITE);
    }

    inline void ClearScreen() {
        system("cls");
    }

    inline void SetTitle(const char* title) {
        SetConsoleTitleA(title);
    }

    inline void PrintLogo() {
        // Logo banner removed
    }

    inline void PrintBox(const std::string& title, const std::string& content) {
        SetColor(BRIGHT_WHITE);
        std::cout << "\n   +";
        for (size_t i = 0; i < title.length() + 4; i++) std::cout << "-";
        std::cout << "+\n";
        std::cout << "   |  " << title << "  |\n";
        std::cout << "   +";
        for (size_t i = 0; i < title.length() + 4; i++) std::cout << "-";
        std::cout << "+\n";
        ResetColor();
        SetColor(GRAY);
        std::cout << "   " << content << "\n";
        ResetColor();
    }

    inline void PrintStatus(const std::string& msg, Color color = GREEN) {
        SetColor(BRIGHT_WHITE);
        std::cout << "   [";
        SetColor(color);
        std::cout << "*";
        SetColor(BRIGHT_WHITE);
        std::cout << "] ";
        ResetColor();
        std::cout << msg << std::endl;
    }

    inline void PrintError(const std::string& msg) {
        PrintStatus(msg, RED);
    }

    inline void PrintSuccess(const std::string& msg) {
        PrintStatus(msg, GREEN);
    }

    inline void PrintInfo(const std::string& msg) {
        PrintStatus(msg, CYAN);
    }

    inline void PrintWarning(const std::string& msg) {
        PrintStatus(msg, YELLOW);
    }

    inline std::string GetInput(const std::string& prompt) {
        SetColor(BRIGHT_YELLOW);
        std::cout << "\n   > " << prompt << ": ";
        SetColor(BRIGHT_WHITE);
        std::string input;
        std::getline(std::cin, input);
        ResetColor();
        return input;
    }

    inline int GetMenuChoice(const std::vector<std::string>& options) {
        SetColor(BRIGHT_WHITE);
        std::cout << "\n   +======================================+\n";
        std::cout << "   |          SELECT OPTION               |\n";
        std::cout << "   +======================================+\n";
        for (size_t i = 0; i < options.size(); i++) {
            std::cout << "   |  ";
            SetColor(BRIGHT_CYAN);
            std::cout << "[" << (i + 1) << "]";
            SetColor(BRIGHT_WHITE);
            std::cout << " " << options[i];
            for (size_t j = options[i].length(); j < 30; j++) std::cout << " ";
            std::cout << "|\n";
        }
        std::cout << "   +======================================+\n";
        ResetColor();

        std::string input = GetInput("Enter choice");
        try {
            return std::stoi(input);
        } catch (...) {
            return -1;
        }
    }
}

inline LONG WINAPI RemoteControllerUnhandledExceptionFilter(EXCEPTION_POINTERS* exceptionInfo) {
    const DWORD exceptionCode = exceptionInfo && exceptionInfo->ExceptionRecord
        ? exceptionInfo->ExceptionRecord->ExceptionCode : 0;
    const ULONG_PTR exceptionAddress = exceptionInfo && exceptionInfo->ExceptionRecord
        ? (ULONG_PTR)exceptionInfo->ExceptionRecord->ExceptionAddress : 0;

    char modulePath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, modulePath, sizeof(modulePath));
    char faultModule[MAX_PATH] = "unknown";
    HMODULE faultModuleHandle = nullptr;
    MEMORY_BASIC_INFORMATION memoryInfo{};
    if (exceptionAddress && VirtualQuery((LPCVOID)exceptionAddress, &memoryInfo, sizeof(memoryInfo)) &&
        memoryInfo.AllocationBase) {
        faultModuleHandle = (HMODULE)memoryInfo.AllocationBase;
        GetModuleFileNameA(faultModuleHandle, faultModule, sizeof(faultModule));
    }

    void* stack[16] = {};
    typedef USHORT (WINAPI* CaptureStackBackTraceFn)(DWORD, DWORD, void**, PDWORD);
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    CaptureStackBackTraceFn captureStack = kernel32
        ? reinterpret_cast<CaptureStackBackTraceFn>(GetProcAddress(kernel32, "RtlCaptureStackBackTrace"))
        : nullptr;
    USHORT stackCount = captureStack ? captureStack(0, 16, stack, nullptr) : 0;
    std::ofstream log("remote_controller_crash.log", std::ios::app);
    if (log.is_open()) {
        log << "Unhandled exception in " << modulePath
            << ": code=0x" << std::uppercase << std::hex << exceptionCode
            << ", address=0x" << exceptionAddress
            << ", module=" << faultModule << std::dec << "\n";
        log << "Stack:";
        for (USHORT i = 0; i < stackCount; ++i) {
            log << " 0x" << std::uppercase << std::hex << (ULONG_PTR)stack[i];
        }
        log << std::dec << "\n";
        log.flush();
    }

    char message[512] = {};
    std::snprintf(message, sizeof(message),
                  "Remote Controller crashed.\n\nException: 0x%08lX\nAddress: 0x%p\nModule: %s\n\nDetails saved to remote_controller_crash.log.",
                  (unsigned long)exceptionCode,
                  (void*)exceptionAddress,
                  faultModule);
    MessageBoxA(nullptr, message, "Remote Controller Crash", MB_OK | MB_ICONERROR | MB_TOPMOST);
    return EXCEPTION_EXECUTE_HANDLER;
}

inline void InstallCrashDiagnostics() {
    SetUnhandledExceptionFilter(RemoteControllerUnhandledExceptionFilter);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
}

// ============================================================================
// PROTOCOL DEFINITIONS
// ============================================================================

#define RC_VERSION          "2.0.0"
#define RC_DEFAULT_PORT     5000
#define RC_CONTROL_PORT     5001
#define RC_MAGIC            0x52435043  // "RCPC"

constexpr uint32_t RC_MAX_PACKET_SIZE = 16u * 1024u * 1024u;
constexpr uint32_t RC_MAX_CONTROL_PACKET_SIZE = 4096u;
constexpr uint32_t RC_MAX_CHAT_PACKET_SIZE = 1024u * 1024u;
constexpr uint32_t RC_MAX_FILE_CHUNK_SIZE = 1024u * 1024u;
constexpr uint32_t RC_MAX_FILE_LIST_SIZE = 4u * 1024u * 1024u;

// Message types
enum MessageType : uint8_t {
    MSG_HANDSHAKE_INIT      = 0x01,  // Viewer -> Agent: Start handshake
    MSG_HANDSHAKE_PUBKEY    = 0x02,  // Exchange ECDH public keys
    MSG_HANDSHAKE_VERIFY    = 0x03,  // Verify shared secret
    MSG_HANDSHAKE_OK        = 0x04,  // Handshake complete
    MSG_CONNECT_REQUEST     = 0x10,  // Viewer requests connection
    MSG_CONNECT_ACCEPT      = 0x11,  // Agent accepts
    MSG_CONNECT_REJECT      = 0x12,  // Agent rejects
    MSG_FRAME_DATA          = 0x20,  // Legacy JPEG frame
    MSG_FRAME_H264          = 0x21,  // Annex B access unit; only after agreement
    MSG_CONTROL_MOUSE       = 0x30,  // Mouse event
    MSG_CONTROL_KEYBOARD    = 0x31,  // Keyboard event
    MSG_SPECIAL_KEY         = 0x32,  // Ctrl+Alt+Del, Win+L, TaskMgr
    MSG_CLIPBOARD_TEXT      = 0x35,  // Encrypted clipboard text exchange
    MSG_CHAT_TEXT           = 0x36,  // Encrypted live text chat
    MSG_PING                = 0x40,
    MSG_PONG                = 0x41,
    MSG_SESSION_STATE       = 0x42,  // Host->viewer: 1 byte (0=active, 1=paused for UAC/protected desktop)
    MSG_FILE_TRANSFER_BEGIN = 0x50,  // File transfer start
    MSG_FILE_TRANSFER_CHUNK = 0x51,  // File transfer data chunk
    MSG_FILE_TRANSFER_END   = 0x52,  // File transfer complete
    MSG_FILE_TRANSFER_REQ   = 0x53,  // Pre-transfer handshake request
    MSG_FILE_TRANSFER_ACK   = 0x54,  // Pre-transfer handshake response
    MSG_FILE_TRANSFER_CHUNK_ACK = 0x55,// Chunk verification ACK
    MSG_FILE_LIST_REQ       = 0x56,  // Request directory listing
    MSG_FILE_LIST_RESP      = 0x57,  // Directory listing response
    MSG_FILE_DELETE_REQ     = 0x58,  // Remote file/folder deletion
    MSG_FILE_MKDIR_REQ      = 0x59,  // Remote directory creation
    MSG_FILE_OPERATION_RESULT = 0x5A, // File operation result
    MSG_FILE_DOWNLOAD_REQ   = 0x5B,  // Request remote file download
    MSG_FILE_TRANSFER_COMMIT_ACK = 0x5C, // Receiver verified and committed upload
    MSG_FILE_DOWNLOAD_CANCEL = 0x5D, // Stop the one active download in this authenticated session
    MSG_FILE_DOWNLOAD_RESUME = 0x62, // Explicitly continue a checked download prefix
    MSG_DISCONNECT          = 0xFF
};

#pragma pack(push, 1)

// Base packet header
struct PacketHeader {
    uint32_t magic;       // RC_MAGIC
    uint8_t  type;        // MessageType
    uint32_t length;      // Payload length
    uint32_t sequence;    // Packet sequence number
};

// Handshake init message
struct HandshakeInit {
    char     version[16];      // Version string
    char     deviceId[32];     // Unique device ID
    uint8_t  unattendedMode;   // Reserved, must be zero
};

// Standard P-256 uncompressed public point: 04 || X(32) || Y(32).
struct ECDHKeyExchange {
    uint8_t  publicKey[65];
};

// Connection request (from viewer)
struct ConnectRequest {
    char     viewerName[64];   // Name/description of viewer
    uint32_t requestedFPS;     // Requested framerate
    uint8_t  quality;          // JPEG quality (1-100)
    char     password[64];     // Optional password; never replaces local approval
};

// Control packet (mouse/keyboard)
struct ControlPacket {
    uint8_t  kind;        // 1 = mouse, 2 = keyboard
    uint8_t  mouseType;   // 1=move, 2=Ldown, 3=Lup, 4=Rdown, 5=Rup, 6=scroll
    int32_t  x;           // Mouse X (in image coords)
    int32_t  y;           // Mouse Y
    int16_t  scrollDelta; // Mouse scroll delta
    uint16_t vk;          // Virtual key code
    uint8_t  keyDown;     // 1 = down, 0 = up
};

// Frame header
struct FrameHeader {
    uint32_t frameId;
    uint32_t dataSize;    // Size of encoded video data
    uint16_t width;       // Original width
    uint16_t height;      // Original height
    uint8_t  quality;     // JPEG quality used
    float    scale;       // Scale factor used
};

struct FileTransferBegin {
    uint32_t transferId;
    uint64_t fileSize;
    uint32_t chunkSize;
    uint8_t sha256[32];
    char     fileName[260];
};

struct FileTransferChunkHeader {
    uint32_t transferId;
    uint32_t chunkIndex;
    uint32_t chunkSize;
};

struct FileTransferEnd {
    uint32_t transferId;
    uint32_t status;
};

struct FileTransferRequest {
    uint32_t transferId;
    uint64_t fileSize;
    uint32_t chunkSize;
    uint32_t totalChunks;
    uint8_t sha256[32];
    char     fileName[260];
};

struct FileTransferResponse {
    uint32_t transferId;
    uint8_t  accepted;   // 1 = accept, 0 = reject
    uint64_t resumeOffset;
};

struct FileTransferChunkAck {
    uint32_t transferId;
    uint32_t chunkIndex;
    uint8_t  status;     // 1 = OK, 0 = Fail
};

struct FileTransferCommitAck {
    uint32_t transferId;
    uint8_t success;
    uint32_t errorCode;
    char fileName[260];
};

struct SpecialKeyPacket {
    uint8_t keyCmd;      // 1 = Ctrl+Alt+Del, 2 = Win+L, 3 = TaskMgr
};

struct FileListRequest {
    char path[260];
};

struct FileItem {
    char name[260];
    uint64_t size;
    uint8_t isDir;
    uint64_t lastModified;
};

struct FileListResponseHeader {
    char path[260];
    uint32_t itemCount;
};

struct FileDeleteRequest {
    char path[260];
};

struct FileMkdirRequest {
    char path[260];
};

struct FileDownloadRequest {
    char path[260];
};

struct FileDownloadResumeRequest {
    FileDownloadRequest file;
    uint64_t fileSize;
    uint64_t offset;
    uint8_t sha256[32];
    uint8_t prefixSha256[32];
};

struct FileOperationResult {
    uint8_t operation;
    uint8_t success;
    uint32_t errorCode;
    char path[260];
};

#pragma pack(pop)

inline constexpr uint32_t GetPacketPayloadLimit(uint8_t type) {
    switch (type) {
    case MSG_HANDSHAKE_INIT: return sizeof(HandshakeInit);
    case MSG_HANDSHAKE_PUBKEY: return sizeof(ECDHKeyExchange);
    case MSG_HANDSHAKE_OK: return 0;
    case MSG_CONNECT_REQUEST: return sizeof(ConnectRequest);
    case MSG_CONNECT_ACCEPT: return 2; // codec and session file grant
    case MSG_CONNECT_REJECT: return 0;
    case 0x13: case 0x14: return 32; // verified pairing proof
    case 0x15: return 16; // protected host identity
    case 0x16: case 0x17: return 48; // trust request and grant
    case MSG_CONTROL_MOUSE:
    case MSG_CONTROL_KEYBOARD:
    case MSG_SPECIAL_KEY:
    case MSG_PING:
    case MSG_PONG:
    case MSG_DISCONNECT:
        return RC_MAX_CONTROL_PACKET_SIZE;
    case MSG_SESSION_STATE:
        return 1;
    case MSG_CHAT_TEXT:
    case MSG_CLIPBOARD_TEXT:
        return RC_MAX_CHAT_PACKET_SIZE;
    case MSG_FILE_TRANSFER_BEGIN: return sizeof(FileTransferBegin);
    case MSG_FILE_TRANSFER_REQ: return sizeof(FileTransferRequest);
    case MSG_FILE_TRANSFER_ACK: return sizeof(FileTransferResponse);
    case MSG_FILE_TRANSFER_END: return sizeof(FileTransferEnd);
    case MSG_FILE_TRANSFER_CHUNK_ACK: return sizeof(FileTransferChunkAck);
    case MSG_FILE_TRANSFER_COMMIT_ACK: return sizeof(FileTransferCommitAck);
    case MSG_FILE_OPERATION_RESULT: return sizeof(FileOperationResult);
    case MSG_FILE_LIST_REQ: return sizeof(FileListRequest);
    case MSG_FILE_DELETE_REQ: return sizeof(FileDeleteRequest);
    case MSG_FILE_MKDIR_REQ: return sizeof(FileMkdirRequest);
    case MSG_FILE_DOWNLOAD_REQ: return sizeof(FileDownloadRequest);
    case MSG_FILE_DOWNLOAD_CANCEL: return 0;
    case MSG_FILE_DOWNLOAD_RESUME: return sizeof(FileDownloadResumeRequest);
    case MSG_FILE_TRANSFER_CHUNK:
        return RC_MAX_FILE_CHUNK_SIZE + sizeof(FileTransferChunkHeader);
    case MSG_FILE_LIST_RESP:
        return RC_MAX_FILE_LIST_SIZE;
    default:
        return RC_MAX_PACKET_SIZE;
    }
}

// Active shared cryptography interface (Windows CNG by default).
using SecureChannel = remote_controller::crypto::SecureChannel;

// ============================================================================
// CONTACT STORAGE (IP Address Book)
// ============================================================================

struct Contact {
    std::string name;
    std::string ip;
    uint16_t port=0;
    std::string deviceId;
    time_t lastConnected=0;
    bool unattendedEnabled=false;
};

class ContactManager {
private:
    std::map<std::string, Contact> contacts;
    std::string filePath;

public:
    ContactManager(const std::string& path = "contacts.dat") : filePath(path) {
        Load();
    }

    void Load() {
        std::ifstream file(filePath);
        if (!file.is_open()) return;

        contacts.clear();
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty() || line[0] == '#') continue;
            
            std::istringstream iss(line);
            Contact c;
            std::string lastConn, unattended;
            
            if (std::getline(iss, c.name, '|') &&
                std::getline(iss, c.ip, '|') &&
                iss >> c.port) {
                iss.ignore();
                std::getline(iss, c.deviceId, '|');
                iss >> c.lastConnected;
                iss.ignore();
                iss >> c.unattendedEnabled;
                contacts[c.name] = c;
            }
        }
    }

    void Save() {
        std::ofstream file(filePath);
        file << "# Remote Controller Contact List\n";
        file << "# Format: name|ip|port|deviceId|lastConnected|unattended\n";
        
        for (const auto& kv : contacts) {
            const Contact& c = kv.second;
            file << c.name << "|" << c.ip << "|" << c.port << "|"
                 << c.deviceId << "|" << c.lastConnected << "|"
                 << c.unattendedEnabled << "\n";
        }
    }

    void AddContact(const Contact& c) {
        contacts[c.name] = c;
        Save();
    }

    bool RemoveContact(const std::string& name) {
        if (contacts.erase(name) > 0) {
            Save();
            return true;
        }
        return false;
    }

    Contact* GetContact(const std::string& name) {
        auto it = contacts.find(name);
        return (it != contacts.end()) ? &it->second : nullptr;
    }

    std::vector<Contact> GetAllContacts() const {
        std::vector<Contact> result;
        for (const auto& kv : contacts) {
            result.push_back(kv.second);
        }
        return result;
    }

    void DisplayContacts() {
        if (contacts.empty()) {
            Console::PrintInfo("No saved contacts.");
            return;
        }

        Console::SetColor(Console::BRIGHT_WHITE);
        std::cout << "\n   +====+====================+==================+=======+\n";
        std::cout << "   | #  | Name               | IP Address       | Port  |\n";
        std::cout << "   +====+====================+==================+=======+\n";
        
        int idx = 1;
        for (const auto& kv : contacts) {
            const Contact& c = kv.second;
            std::cout << "   | " << std::setw(2) << idx++ << " | "
                      << std::setw(18) << std::left << c.name.substr(0, 18) << " | "
                      << std::setw(16) << std::left << c.ip << " | "
                      << std::setw(5) << c.port << " |\n";
        }
        std::cout << "   +====+====================+==================+=======+\n";
        Console::ResetColor();
    }

    Contact* GetContactByIndex(int index) {
        if (index < 1 || index > (int)contacts.size()) return nullptr;
        auto it = contacts.begin();
        std::advance(it, index - 1);
        return &it->second;
    }
};

// ============================================================================
// NETWORK HELPERS
// ============================================================================

class NetworkHelper {
    inline static thread_local std::string lastFailure;
    inline static std::mutex diagnosticMutex;
    inline static std::atomic<bool> diagnosticsEnabled{true};
    static bool Fail(const std::string& text) {
        lastFailure=text;
        LogConnectionEvent(text);
        return false;
    }
    static bool SendFailure(SOCKET sock, const std::string& text) {
        Fail(text);
        // A failed encrypted packet may have put only its header or prefix on
        // the TCP stream. Never continue at a different sequence or framing.
        if(sock!=INVALID_SOCKET) shutdown(sock, SD_BOTH);
        return false;
    }
public:
    static void SetDiagnosticsEnabled(bool enabled) {diagnosticsEnabled=enabled;}
    static const std::string& LastFailure() { return lastFailure; }
    static void LogConnectionEvent(const std::string& text) {
        if(!diagnosticsEnabled) return;
        // Diagnostic events contain only controlled reason strings, never credentials,
        // clipboard, frame/file contents or peer addresses.
        std::lock_guard<std::mutex> lock(diagnosticMutex);
        std::ifstream existing("remote_expert_connection.log",std::ios::binary|std::ios::ate);
        if(existing && existing.tellg()>=512*1024) return;
        existing.close();
        std::ofstream log("remote_expert_connection.log",std::ios::app);
        if(log) {
            SYSTEMTIME time{}; GetLocalTime(&time);
            log<<time.wYear<<'-'<<time.wMonth<<'-'<<time.wDay<<' '
               <<time.wHour<<':'<<time.wMinute<<':'<<time.wSecond<<" PID "<<GetCurrentProcessId()<<": "<<text<<'\n';
        }
    }
    static bool InitWinsock() {
        WSADATA wsaData;
        return WSAStartup(MAKEWORD(2, 2), &wsaData) == 0;
    }

    static void CleanupWinsock() {
        WSACleanup();
    }

    static SOCKET CreateTCPSocket() {
        return socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    }

    static bool SetSocketTimeout(SOCKET sock, int sendMs, int recvMs) {
        const bool sent=setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sendMs), sizeof(sendMs)) == 0;
        const bool received=setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&recvMs), sizeof(recvMs)) == 0;
        if(!sent || !received) return Fail("Could not configure socket timeouts.");
        return true;
    }

    static bool SetSocketNoDelay(SOCKET sock) {
        int flag = 1;
        return setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (char*)&flag, sizeof(flag)) == 0;
    }

    static bool SetSocketKeepalive(SOCKET sock) {
        // Enable TCP keepalive
        int keepalive = 1;
        setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, (char*)&keepalive, sizeof(keepalive));

        // Set keepalive parameters (Windows-specific)
        struct tcp_keepalive {
            ULONG onoff;
            ULONG keepalivetime;
            ULONG keepaliveinterval;
        } alive;
        alive.onoff = 1;
        alive.keepalivetime = 30000;     // Allow ordinary transient stalls before probing
        alive.keepaliveinterval = 3000;  // 3 seconds between probes
        
        DWORD bytesReturned;
        WSAIoctl(sock, SIO_KEEPALIVE_VALS, &alive, sizeof(alive), nullptr, 0, &bytesReturned, nullptr, nullptr);
        
        return true;
    }

    static bool SetSocketBuffers(SOCKET sock, int sendBuf = 256 * 1024, int recvBuf = 256 * 1024) {
        // Larger buffers for better throughput
        setsockopt(sock, SOL_SOCKET, SO_SNDBUF, (char*)&sendBuf, sizeof(sendBuf));
        setsockopt(sock, SOL_SOCKET, SO_RCVBUF, (char*)&recvBuf, sizeof(recvBuf));
        return true;
    }

    static bool SendAll(SOCKET sock, const void* data, size_t len) {
        const char* ptr = (const char*)data;
        size_t sent = 0;
        while (sent < len) {
            int r = send(sock, ptr + sent, (int)(len - sent), 0);
            if (r <= 0) return false;
            sent += r;
        }
        return true;
    }

    static bool RecvAll(SOCKET sock, void* data, size_t len, bool* idle = nullptr) {
        if(idle) *idle=false;
        // Active-session inactivity is normal (unchanged screen, no keyboard input).
        // Poll readability at the start of a packet, not a blocking recv timeout.
        // If a partial packet arrives, keep the ordinary receive timeout and
        // terminate rather than losing bytes or treating a truncated packet as idle.
        if(idle && len) {
            fd_set readable{}; FD_SET(sock,&readable);
            timeval wait{1,0};
            const int result=select(0,&readable,nullptr,nullptr,&wait);
            if(result==0) { *idle=true; return false; }
            if(result==SOCKET_ERROR) return Fail("Readiness check failed (Winsock "+std::to_string(WSAGetLastError())+").");
        }
        char* ptr = static_cast<char*>(data);
        size_t received = 0;
        while (received < len) {
            const int r = recv(sock, ptr + received, static_cast<int>(len - received), 0);
            if (r==0) return Fail(received?"Peer closed during a partial packet.":"Peer closed the connection.");
            if (r==SOCKET_ERROR) return Fail("Receive failed (Winsock "+std::to_string(WSAGetLastError())+").");
            received += static_cast<size_t>(r);
        }
        return true;
    }

    static bool SendPacket(SOCKET sock, uint8_t type, const void* payload, size_t payloadLen,
                          SecureChannel* crypto = nullptr, uint32_t seq = 0) {
        lastFailure.clear();
        if ((crypto && !crypto->IsReady()) || payloadLen > GetPacketPayloadLimit(type) || payloadLen > UINT32_MAX ||
            (payloadLen > 0 && payload == nullptr)) {
            return SendFailure(sock,"Send rejected by packet validation.");
        }

        PacketHeader header{};
        header.magic = RC_MAGIC;
        header.type = type;
        header.sequence = seq;
        if (crypto) {
            if (payloadLen > UINT32_MAX-crypto->GetWireOverhead()) return SendFailure(sock,"Encrypted packet length overflow.");
            header.length = static_cast<uint32_t>(payloadLen + crypto->GetWireOverhead());
            auto encrypted = crypto->Encrypt(static_cast<const uint8_t*>(payload), payloadLen,
                                              reinterpret_cast<const uint8_t*>(&header), sizeof(header));
            if (encrypted.empty() || encrypted.size() != header.length) return SendFailure(sock,"Packet encryption failed.");
            if (!SendAll(sock, &header, sizeof(header)) || !SendAll(sock, encrypted.data(), encrypted.size()))
                return SendFailure(sock,"Encrypted send failed (Winsock "+std::to_string(WSAGetLastError())+").");
        } else {
            header.length = static_cast<uint32_t>(payloadLen);
            if (!SendAll(sock, &header, sizeof(header)) || (payloadLen && !SendAll(sock, payload, payloadLen)))
                return SendFailure(sock,"Handshake send failed (Winsock "+std::to_string(WSAGetLastError())+").");
        }
        return true;
    }

    static bool RecvPacket(SOCKET sock, PacketHeader& header, std::vector<uint8_t>& payload,
                          SecureChannel* crypto = nullptr, uint32_t* expectedSequence = nullptr, bool* idle = nullptr) {
        lastFailure.clear();
        if(idle) *idle=false;
        if (crypto && !crypto->IsReady()) return Fail("Encryption channel is not ready.");
        if (!RecvAll(sock, &header, sizeof(header), idle)) return false;
        if (header.magic != RC_MAGIC) return Fail("Invalid packet magic.");
        if (expectedSequence && header.sequence != *expectedSequence) return Fail("Packet sequence mismatch (expected "+std::to_string(*expectedSequence)+", received "+std::to_string(header.sequence)+").");
        uint64_t wireLimit = GetPacketPayloadLimit(header.type);
        if (crypto) wireLimit += crypto->GetWireOverhead();
        if (header.length > wireLimit ||
            (crypto && header.length < crypto->GetWireOverhead())) return Fail("Invalid packet length.");
        if (header.length > 0) {
            std::vector<uint8_t> raw(header.length);
            if (!RecvAll(sock, raw.data(), header.length)) return false;
            if (crypto) {
                if (!crypto->TryDecrypt(raw.data(), raw.size(), reinterpret_cast<const uint8_t*>(&header), sizeof(header), payload)) return Fail("Packet authentication failed.");
            } else payload = std::move(raw);
        } else payload.clear();
        if (expectedSequence) *expectedSequence = header.sequence + 1;
        return true;
    }

    static std::string GetLocalIP() {
        char hostname[256];
        gethostname(hostname, sizeof(hostname));
        
        struct addrinfo hints = {}, *info;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        
        if (getaddrinfo(hostname, nullptr, &hints, &info) == 0) {
            const sockaddr_in* addr = (const sockaddr_in*)info->ai_addr;
            const char* ip = inet_ntoa(addr->sin_addr);
            freeaddrinfo(info);
            return ip ? ip : "127.0.0.1";
        }
        return "127.0.0.1";
    }
};

inline bool ComputeFileSHA256(const std::string& path, uint8_t digest[32]) {
    if (!digest) return false;

    std::ifstream file(path.c_str(), std::ios::binary);
    if (!file.is_open()) return false;

    std::array<uint8_t, 32> result{};
    if (!remote_controller::crypto::SecureChannel::Sha256Stream(file, result)) return false;
    memcpy(digest, result.data(), result.size());
    return true;
}

// ============================================================================
// DEVICE ID GENERATOR (from unique_generator.cpp)
// ============================================================================

#include <iphlpapi.h>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "crypt32.lib")

class DeviceID {
public:
    static std::string Generate() {
        std::string combined;
        
        // Get volume serial
        DWORD serial = 0;
        GetVolumeInformationA("C:\\", nullptr, 0, &serial, nullptr, nullptr, nullptr, 0);
        combined += std::to_string(serial) + "|";

        // Get computer name
        char compName[MAX_COMPUTERNAME_LENGTH + 1];
        DWORD size = sizeof(compName);
        GetComputerNameA(compName, &size);
        combined += std::string(compName) + "|";

        // Get MAC address
        DWORD adapterSize = 0;
        GetAdaptersInfo(nullptr, &adapterSize);
        if (adapterSize > 0) {
            std::vector<BYTE> buf(adapterSize);
            PIP_ADAPTER_INFO info = (PIP_ADAPTER_INFO)buf.data();
            if (GetAdaptersInfo(info, &adapterSize) == ERROR_SUCCESS) {
                char mac[32];
                std::snprintf(mac, sizeof(mac), "%02X%02X%02X%02X%02X%02X",
                              info->Address[0], info->Address[1], info->Address[2],
                              info->Address[3], info->Address[4], info->Address[5]);
                combined += mac;
            }
        }

        std::array<uint8_t, 32> hash{};
        bool hashReady = remote_controller::crypto::SecureChannel::Sha256(
            reinterpret_cast<const uint8_t*>(combined.data()), combined.size(), hash);

        // Convert to readable format: XXX-XXX-XXX
        uint64_t val = 0;
        if (hashReady) {
            memcpy(&val, hash.data(), sizeof(uint64_t));
        } else {
            // Fallback keeps deterministic ID format even if crypto APIs fail.
            val = (uint64_t)std::hash<std::string>{}(combined);
        }
        val %= 1000000000ULL;

        std::ostringstream oss;
        oss << std::setw(3) << std::setfill('0') << ((val / 1000000) % 1000)
            << "-" << std::setw(3) << std::setfill('0') << ((val / 1000) % 1000)
            << "-" << std::setw(3) << std::setfill('0') << (val % 1000);

        return oss.str();
    }
};

// ============================================================================
// DPI AWARENESS
// ============================================================================

inline void EnableDPIAwareness() {
    HMODULE hUser32 = LoadLibraryA("user32.dll");
    if (!hUser32) return;

    // Try SetProcessDpiAwarenessContext (Windows 10 1703+)
    auto fnContext = (BOOL(WINAPI*)(void*))GetProcAddress(hUser32, "SetProcessDpiAwarenessContext");
    if (fnContext) {
        fnContext((void*)-4);  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        FreeLibrary(hUser32);
        return;
    }

    // Fallback to SetProcessDPIAware
    auto fn = (BOOL(WINAPI*)())GetProcAddress(hUser32, "SetProcessDPIAware");
    if (fn) fn();
    FreeLibrary(hUser32);
}

inline std::string GetBaseFileName(const std::string& path) {
    size_t pos = path.find_last_of("\\/");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

inline std::string SanitizeFileName(const std::string& name) {
    std::string result;
    result.reserve(name.size());

    for (size_t i = 0; i < name.size(); i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 32 || ch == '"' || ch == '<' || ch == '>' || ch == '|' || ch == ':' || ch == '*' || ch == '?' || ch == '\\' || ch == '/') {
            result.push_back('_');
        } else {
            result.push_back((char)ch);
        }
    }

    if (result.empty()) {
        result = "file.bin";
    }

    return result;
}

// ============================================================================
// LOW-SPEC OPTIMIZER: FAST FRAME DIFFERENCE DETECTOR
// ============================================================================

class FastFrameDiff {
public:
    static bool HasScreenChanged(const uint8_t* prevBuf, const uint8_t* currBuf, size_t size, uint32_t threshold = 100) {
        if (!prevBuf || !currBuf || size == 0) return true;
        
        size_t changedBytes = 0;
        size_t stride = 16;  // Sample every 16th byte (sub-millisecond low-CPU check)
        for (size_t i = 0; i < size; i += stride) {
            if (prevBuf[i] != currBuf[i]) {
                changedBytes++;
                if (changedBytes > threshold) return true;
            }
        }
        return false;
    }
};

// ============================================================================
// CLIPBOARD UTILITIES
// ============================================================================

class ClipboardHelper {
public:
    static std::string GetText() {
        if (!OpenClipboard(nullptr)) return "";
        HANDLE hData = GetClipboardData(CF_TEXT);
        if (!hData) {
            hData = GetClipboardData(CF_UNICODETEXT);
            if (!hData) {
                CloseClipboard();
                return "";
            }
            wchar_t* wstr = (wchar_t*)GlobalLock(hData);
            if (!wstr) { CloseClipboard(); return ""; }
            int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
            std::string result(len, '\0');
            WideCharToMultiByte(CP_UTF8, 0, wstr, -1, &result[0], len, nullptr, nullptr);
            GlobalUnlock(hData);
            CloseClipboard();
            if (!result.empty() && result.back() == '\0') result.pop_back();
            return result;
        }
        char* str = (char*)GlobalLock(hData);
        std::string result = str ? str : "";
        GlobalUnlock(hData);
        CloseClipboard();
        return result;
    }

    static bool SetText(const std::string& text) {
        if (text.empty()) return false;
        if (!OpenClipboard(nullptr)) return false;
        EmptyClipboard();
        HGLOBAL hGlob = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
        if (!hGlob) { CloseClipboard(); return false; }
        char* ptr = (char*)GlobalLock(hGlob);
        if (ptr) {
            memcpy(ptr, text.c_str(), text.size() + 1);
            GlobalUnlock(hGlob);
            SetClipboardData(CF_TEXT, hGlob);
        }
        CloseClipboard();
        return true;
    }
};

