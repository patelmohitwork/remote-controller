import QtQuick
import QtQuick.Window
import App.Style

// Native frameless desktop window for Remote Expert | Session launcher.
Window {
    id: win

    property bool liveMode: false
    property alias statusMessage: launcher.statusMessage
    property alias videoModesModel: launcher.videoModesModel
    property alias savedComputersModel: launcher.savedComputersModel
    property alias videoModeEnabled: launcher.videoModeEnabled
    property alias addressText: launcher.addressText
    property alias portText: launcher.portText
    property alias videoModeIndex: launcher.videoModeIndex

    signal connectRequested(string address, string port, string password, int videoMode)
    signal pasteRequested

    function applyPastedAddress(text: string): void {
        launcher.applyPastedAddress(text);
    }

    width: Theme.cardWidth
    height: Theme.launcherCardHeight
    minimumWidth: Theme.cardWidth
    minimumHeight: Theme.launcherCardHeight
    visible: true
    color: "transparent"
    flags: Qt.Window | Qt.FramelessWindowHint
    title: qsTr("Remote Expert | Session launcher")

    LauncherView {
        id: launcher

        anchors.fill: parent
        targetWindow: win
        liveMode: win.liveMode
        onConnectRequested: (address, port, password, videoMode) => win.connectRequested(address, port, password, videoMode)
        onPasteRequested: win.pasteRequested()
    }
}
