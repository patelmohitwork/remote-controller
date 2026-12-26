import QtQuick
import QtQuick.Layouts
import App.Style

// Single chat bubble supporting "incoming", "outgoing", and "system" messages.
Item {
    id: root

    property string senderName: ""
    property string messageText: ""
    property string timestamp: ""
    property string messageKind: "incoming"

    readonly property bool isOutgoing: messageKind === "outgoing"
    readonly property bool isSystem: messageKind === "system"

    implicitHeight: isSystem ? sysPill.implicitHeight : bubbleCol.implicitHeight
    width: parent ? parent.width : Theme.chatPanelWidth

    // Centered system event pill
    Rectangle {
        id: sysPill

        visible: root.isSystem
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - Theme.spaceXl, sysLabel.implicitWidth + Theme.spaceLg)
        implicitHeight: sysLabel.implicitHeight + Theme.spaceXs * 2
        radius: Theme.radiusPill
        color: Theme.bubbleSystem

        Text {
            id: sysLabel

            anchors.centerIn: parent
            width: Math.min(parent.width - Theme.spaceMd, implicitWidth)
            text: root.messageText
            font: Theme.bodySm
            color: Theme.textMuted
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }
    }

    // Incoming / Outgoing message bubble
    ColumnLayout {
        id: bubbleCol

        visible: !root.isSystem
        anchors.left: root.isOutgoing ? undefined : parent.left
        anchors.right: root.isOutgoing ? parent.right : undefined
        width: Math.min(parent.width * 0.82, Math.max(bubbleRect.implicitWidth, metaRow.implicitWidth))
        spacing: Theme.spaceXs

        RowLayout {
            id: metaRow

            Layout.fillWidth: true
            spacing: Theme.spaceSm

            Item {
                visible: root.isOutgoing
                Layout.fillWidth: true
            }
            Text {
                text: root.senderName
                font: Theme.labelSm
                color: Theme.textMuted
            }
            Text {
                text: root.timestamp
                font: Theme.bodySm
                color: Theme.textMuted
            }
            Item {
                visible: !root.isOutgoing
                Layout.fillWidth: true
            }
        }

        Rectangle {
            id: bubbleRect

            readonly property real maxTextWidth: Math.max(Theme.spaceXl, root.width * 0.82 - Theme.spaceMd * 2)

            Layout.alignment: root.isOutgoing ? Qt.AlignRight : Qt.AlignLeft
            implicitWidth: Math.min(maxTextWidth, msgText.implicitWidth) + Theme.spaceMd * 2
            implicitHeight: msgText.implicitHeight + Theme.spaceSm * 2
            radius: Theme.radiusMd
            bottomRightRadius: root.isOutgoing ? Theme.radiusSm / 2 : Theme.radiusMd
            bottomLeftRadius: root.isOutgoing ? Theme.radiusMd : Theme.radiusSm / 2
            color: root.isOutgoing ? Theme.bubbleOutgoing : Theme.bubbleIncoming
            border.width: root.isOutgoing ? 0 : Theme.borderWidth
            border.color: Theme.divider

            Text {
                id: msgText

                x: Theme.spaceMd
                y: Theme.spaceSm
                width: bubbleRect.implicitWidth - Theme.spaceMd * 2
                text: root.messageText
                font: Theme.bodyMd
                color: root.isOutgoing ? Theme.accentInk : Theme.text
                wrapMode: Text.WordWrap
                lineHeight: Theme.lhBodyMd
                lineHeightMode: Text.FixedHeight
            }
        }
    }
}
