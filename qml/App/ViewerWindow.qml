import QtQuick
import QtQuick.Window
import App.Style

// Native resizable frameless window for Remote Viewer.
Window {
    id: win

    property bool liveMode: false
    property bool isFullScreen: win.visibility === Window.FullScreen
    property alias hostName: viewer.hostName
    property alias streamSource: viewer.streamSource
    property alias hasFrame: viewer.hasFrame
    property alias isLive: viewer.isLive
    property alias isStale: viewer.isStale
    property alias filesAllowed: viewer.filesAllowed
    property alias frameWidth: viewer.frameWidth
    property alias frameHeight: viewer.frameHeight
    property alias streamResolution: viewer.streamResolution
    property alias streamDecodedFps: viewer.streamDecodedFps
    property alias streamPaintedFps: viewer.streamPaintedFps
    property alias streamBitrate: viewer.streamBitrate
    property alias streamCodec: viewer.streamCodec

    signal filesRequested
    signal disconnectRequested
    signal chatMessageSent(string messageText)
    signal remoteMouseEvent(int mouseType, int imgX, int imgY, int scrollDelta)
    signal frameDrawn

    function toggleFullScreen(): void {
        if (win.visibility === Window.FullScreen)
            win.showNormal();
        else
            win.showFullScreen();
    }

    function receiveIncomingMessage(sender: string, text: string): void {
        viewer.receiveIncomingMessage(sender, text);
    }

    function addSystemMessage(text: string): void {
        viewer.addSystemMessage(text);
    }

    width: Theme.viewerWidth
    height: Theme.viewerHeight
    minimumWidth: Theme.viewerMinWidth
    minimumHeight: Theme.viewerMinHeight
    visible: true
    color: "transparent"
    flags: Qt.Window | Qt.FramelessWindowHint
    title: qsTr("Remote Viewer · %1").arg(viewer.hostName)

    Shortcut {
        sequence: "F8"
        onActivated: viewer.statsVisible = !viewer.statsVisible
    }
    Shortcut {
        sequence: "F11"
        onActivated: win.toggleFullScreen()
    }
    Shortcut {
        sequence: "Escape"
        onActivated: viewer.handleEscape()
    }

    ViewerView {
        id: viewer

        anchors.fill: parent
        targetWindow: win
        liveMode: win.liveMode
        fullScreen: win.isFullScreen
        onToggleFullScreenRequested: win.toggleFullScreen()
        onFilesRequested: win.filesRequested()
        onDisconnectRequested: win.disconnectRequested()
        onChatMessageSent: messageText => win.chatMessageSent(messageText)
        onRemoteMouseEvent: (mouseType, imgX, imgY, scrollDelta) => win.remoteMouseEvent(mouseType, imgX, imgY, scrollDelta)
        onFrameDrawn: win.frameDrawn()
    }
}
