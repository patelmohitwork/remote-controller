pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T
import App.Controls
import App.Style

// Reusable session chat panel (used inside ViewerView slide-over drawer and ChatWindow).
Rectangle {
    id: root

    property string peerName: "localhost"
    property bool showHeader: true
    property bool showCloseButton: true
    property bool showLeftBorder: true
    property bool loadMockMessages: true
    property string localSenderName: "You"

    signal sendMessageRequested(string messageText)
    signal attachRequested
    signal closeRequested

    function clearMessages(): void {
        messagesModel.clear();
    }

    function addSystemMessage(text: string): void {
        root.appendMessage("System", text, "system", "");
    }

    function appendMessage(sender: string, text: string, kind: string, timeStr: string): void {
        const ts = timeStr !== "" ? timeStr : Qt.formatDateTime(new Date(), "hh:mm");
        messagesModel.append({
            sender: sender,
            text: text,
            time: ts,
            kind: kind
        });
        Qt.callLater(function () {
            messageList.positionViewAtEnd();
        });
    }

    function sendCurrentText(): void {
        const trimmed = composer.text.trim();
        if (trimmed === "")
            return;
        composer.text = "";
        root.appendMessage(root.localSenderName, trimmed, "outgoing", "");
        root.sendMessageRequested(trimmed);
    }

    color: Theme.surface

    Component.onCompleted: {
        if (!root.loadMockMessages)
            return;
        for (let i = 0; i < MockData.chatMessages.length; ++i) {
            const m = MockData.chatMessages[i];
            messagesModel.append(m);
        }
        Qt.callLater(function () {
            messageList.positionViewAtEnd();
        });
    }

    ListModel {
        id: messagesModel
    }

    // Optional left border divider when docked over the viewer canvas
    Rectangle {
        visible: root.showLeftBorder
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Theme.dividerHeight
        color: Theme.border
        z: 2
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: root.showLeftBorder ? Theme.dividerHeight : 0
        spacing: 0

        // Panel header
        Rectangle {
            visible: root.showHeader
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.titleBarHeight + Theme.spaceXs * 2
            color: Theme.surface

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spaceLg
                anchors.rightMargin: Theme.spaceSm
                spacing: Theme.spaceSm

                Rectangle {
                    Layout.preferredWidth: Theme.iconBadgeSize + Theme.spaceXs
                    Layout.preferredHeight: Theme.iconBadgeSize + Theme.spaceXs
                    Layout.alignment: Qt.AlignVCenter
                    radius: Theme.radiusSm
                    color: Theme.secondaryContainer

                    Text {
                        anchors.centerIn: parent
                        text: Icons.chatBubbleOutline
                        font: Theme.iconMd
                        color: Theme.accent
                        Accessible.ignored: true
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 0

                    Text {
                        text: qsTr("Session chat")
                        font: Theme.labelLg
                        color: Theme.text
                        Accessible.role: Accessible.Heading
                    }
                    Row {
                        spacing: Theme.spaceXs

                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: Theme.liveDotSize
                            height: Theme.liveDotSize
                            radius: Theme.liveDotSize / 2
                            color: Theme.live
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("%1 · Encrypted").arg(root.peerName)
                            font: Theme.bodySm
                            color: Theme.textMuted
                        }
                    }
                }

                IconButton {
                    visible: root.showCloseButton
                    glyph: Icons.close
                    text: qsTr("Close chat")
                    onClicked: root.closeRequested()
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Theme.dividerHeight
                color: Theme.divider
            }
        }

        // Message list
        ListView {
            id: messageList

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: messagesModel
            spacing: Theme.spaceMd
            topMargin: Theme.spaceLg
            bottomMargin: Theme.spaceLg
            leftMargin: Theme.spaceLg
            rightMargin: Theme.spaceLg
            boundsBehavior: Flickable.StopAtBounds

            T.ScrollBar.vertical: T.ScrollBar {
                policy: T.ScrollBar.AsNeeded

                contentItem: Rectangle {
                    implicitWidth: Theme.spaceXs + 2
                    radius: Theme.radiusPill
                    color: Theme.alpha(Theme.borderStrong, 0.45)
                }
            }

            delegate: ChatMessageBubble {
                required property string sender
                required property string text
                required property string time
                required property string kind

                width: messageList.width - messageList.leftMargin - messageList.rightMargin
                senderName: sender
                messageText: text
                timestamp: time
                messageKind: kind
            }
        }

        // Composer bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.controlHeight + Theme.spaceMd * 2
            color: Theme.surface

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: Theme.dividerHeight
                color: Theme.divider
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spaceMd
                anchors.rightMargin: Theme.spaceMd
                spacing: Theme.spaceSm

                IconButton {
                    Layout.alignment: Qt.AlignVCenter
                    buttonSize: Theme.sendBtnSize
                    bgRadius: Theme.radiusControl
                    glyph: Icons.attachFile
                    text: qsTr("Attach file")
                    onClicked: {
                        root.attachRequested();
                        root.appendMessage("System", qsTr("File picker opened — select a file to send."), "system", "");
                    }
                }

                TextField {
                    id: composer

                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.controlHeight
                    font: Theme.bodyMd
                    placeholderText: qsTr("Type a message…")
                    accessibleLabel: qsTr("Chat message")
                    onAccepted: root.sendCurrentText()
                }

                IconButton {
                    id: sendBtn

                    Layout.alignment: Qt.AlignVCenter
                    buttonSize: Theme.sendBtnSize
                    bgRadius: Theme.radiusControl
                    glyph: Icons.send
                    iconColor: enabled ? Theme.accentInk : Theme.textMuted
                    enabled: composer.text.trim() !== ""
                    text: qsTr("Send message")
                    onClicked: root.sendCurrentText()

                    background: Rectangle {
                        id: sendBg

                        radius: sendBtn.bgRadius
                        color: !sendBtn.enabled ? Theme.surfaceLow : sendBtn.down ? Theme.accentPressed : sendBtn.hovered ? Theme.accentHover : Theme.accent
                        border.width: sendBtn.enabled ? 0 : Theme.borderWidth
                        border.color: Theme.divider

                        FocusRing {
                            visible: sendBtn.visualFocus
                            baseRadius: sendBg.radius
                        }
                    }
                }
            }
        }
    }
}
