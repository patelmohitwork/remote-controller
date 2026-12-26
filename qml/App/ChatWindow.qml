import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import App.Style

// Standalone frameless desktop window for Session Chat (opened by Host or --screen chat).
Window {
    id: win

    property bool liveMode: false
    property string peerName: "Viewer"

    signal sendMessageRequested(string messageText)
    signal attachRequested

    function receiveIncomingMessage(sender: string, text: string): void {
        chat.appendMessage(sender, text, "incoming", "");
    }

    function addSystemMessage(text: string): void {
        chat.addSystemMessage(text);
    }

    width: Theme.chatWindowWidth
    height: Theme.chatWindowHeight
    minimumWidth: Theme.chatMinWidth
    minimumHeight: Theme.chatMinHeight
    visible: true
    color: "transparent"
    flags: Qt.Window | Qt.FramelessWindowHint
    title: qsTr("Remote Expert · Session chat")

    Rectangle {
        anchors.fill: parent
        color: Theme.surface
        radius: Theme.radiusMd
        border.width: Theme.borderWidth
        border.color: Theme.border
        clip: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.borderWidth
            spacing: 0

            TitleBar {
                Layout.fillWidth: true
                title: qsTr("Session chat · %1").arg(win.peerName)
                badgeGlyph: Icons.chatBubbleOutline
                targetWindow: win
            }

            ChatPanel {
                id: chat

                Layout.fillWidth: true
                Layout.fillHeight: true
                showHeader: false
                showCloseButton: false
                showLeftBorder: false
                loadMockMessages: !win.liveMode
                localSenderName: win.liveMode ? qsTr("You") : "Host"
                onSendMessageRequested: messageText => win.sendMessageRequested(messageText)
                onAttachRequested: win.attachRequested()
            }
        }
    }
}
