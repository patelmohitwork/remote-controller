pragma Singleton
import QtQuick
import App.Style

// Sample data matching the reference screens (replace with a Python backend when live).
QtObject {
    readonly property var videoModes: ["Auto: H.264 then JPEG", "H.264 hardware stream", "Lossless / JPEG frames"]

    readonly property var screenQualities: ["Medium (50%)", "High (75%)", "Native (100%)"]

    readonly property var monitors: ["Primary - \\\\.\\DISPLAY1 (2560 x 1440)", "Secondary - \\\\.\\DISPLAY2 (1920 x 1080)"]

    readonly property var addresses: [
        {
            name: "Ethernet (vEthernet (Default Switch))",
            ip: "172.29.176.1",
            icon: Icons.lan
        },
        {
            name: "Ethernet (vEthernet (WSL (Hyper-V firewall)))",
            ip: "172.20.64.1",
            icon: Icons.lan
        },
        {
            name: "Wi-Fi",
            ip: "192.168.0.107",
            icon: Icons.wifi
        },
        {
            name: "Tailscale",
            ip: "169.254.83.107",
            icon: Icons.vpnLock
        }
    ]

    readonly property var savedComputers: []

    readonly property var chatMessages: [
        {
            sender: "System",
            text: "Encrypted session established with localhost (H.264, 1280 x 720).",
            time: "00:28",
            kind: "system"
        },
        {
            sender: "Host (localhost)",
            text: "Hi! You can see my primary display now. Let me know which folder to check.",
            time: "00:28",
            kind: "incoming"
        },
        {
            sender: "You",
            text: "Got it — opening received_files now.",
            time: "00:29",
            kind: "outgoing"
        },
        {
            sender: "Host (localhost)",
            text: "Perfect. Send over the updated log when ready.",
            time: "00:29",
            kind: "incoming"
        }
    ]
}
