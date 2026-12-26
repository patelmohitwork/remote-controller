import QtQuick
import QtQuick.Window
import App.Style

// Native frameless desktop window for Remote Expert | Host.
Window {
    id: win

    property bool liveMode: false
    property alias isSharing: host.isSharing
    property alias isStopping: host.isStopping
    property alias isConnected: host.isConnected
    property alias isAdminMode: host.isAdminMode
    property alias chatEnabled: host.chatEnabled
    property alias filesEnabled: host.filesEnabled
    property alias canDisconnect: host.canDisconnect
    property alias badgeText: host.badgeText
    property alias statusText: host.statusText
    property alias addressesModel: host.addressesModel
    property alias monitorsModel: host.monitorsModel
    property alias qualitiesModel: host.qualitiesModel
    property alias portText: host.portText
    property alias qualityIndex: host.qualityIndex
    property alias monitorIndex: host.monitorIndex

    signal copyIpRequested(string ip)
    signal refreshRequested
    signal receivedFilesRequested
    signal chatRequested
    signal disconnectViewerRequested
    signal sharingToggled(bool sharing, string port)
    signal startStopRequested(string port, string passwordOrIp, int qualityIndex, int monitorIndex)

    width: Theme.cardWidth
    height: Theme.hostCardHeight
    minimumWidth: Theme.cardWidth
    minimumHeight: Theme.hostCardHeight
    visible: true
    color: "transparent"
    flags: Qt.Window | Qt.FramelessWindowHint
    title: qsTr("Remote Expert | Host")

    HostView {
        id: host

        anchors.fill: parent
        targetWindow: win
        liveMode: win.liveMode
        onCopyIpRequested: ip => win.copyIpRequested(ip)
        onRefreshRequested: win.refreshRequested()
        onReceivedFilesRequested: win.receivedFilesRequested()
        onChatRequested: win.chatRequested()
        onDisconnectViewerRequested: win.disconnectViewerRequested()
        onSharingToggled: (sharing, port) => win.sharingToggled(sharing, port)
        onStartStopRequested: (port, passwordOrIp, qualityIndex, monitorIndex) => win.startStopRequested(port, passwordOrIp, qualityIndex, monitorIndex)
    }
}
