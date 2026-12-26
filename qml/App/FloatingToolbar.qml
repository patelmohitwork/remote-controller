import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import QtQuick.Templates as T
import App.Controls
import App.Style

// Hidden-until-clicked floating control dock for the Remote Viewer.
// Collapsed: tiny unobtrusive pill handle at top-center.
// Expanded: floating white/teal pill bar with Fit, Full screen, Files, Chat, Stats, Disconnect.
Item {
    id: root

    property bool expanded: false
    property string hostName: "localhost"
    property bool fitMode: true
    property bool fullScreen: false
    property bool chatOpen: false
    property bool statsVisible: false
    property bool filesAllowed: true
    property bool isLive: true
    property bool isStale: false
    property int unreadCount: 0

    signal toggleFitRequested
    signal toggleFullScreenRequested
    signal filesRequested
    signal toggleChatRequested
    signal toggleStatsRequested
    signal disconnectRequested

    implicitWidth: root.expanded ? expandedBar.implicitWidth : collapsedHandle.implicitWidth
    implicitHeight: root.expanded ? Theme.floatingToolbarHeight : Theme.pillHandleHeight

    Behavior on implicitWidth {
        NumberAnimation {
            duration: Theme.motionNormal
            easing.type: Easing.OutCubic
        }
    }

    // Collapsed pill handle (visible by default — hides all session buttons until clicked)
    T.Button {
        id: collapsedHandle

        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        visible: !root.expanded
        implicitWidth: handleRow.implicitWidth + Theme.spaceLg
        implicitHeight: Theme.pillHandleHeight
        padding: 0
        focusPolicy: Qt.StrongFocus
        hoverEnabled: true
        Accessible.name: qsTr("Show session controls")
        onClicked: root.expanded = true

        contentItem: Item {
            Row {
                id: handleRow

                anchors.centerIn: parent
                spacing: Theme.spaceXs + 2

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.liveDotSize
                    height: Theme.liveDotSize
                    radius: Theme.liveDotSize / 2
                    color: Theme.live
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.hostName
                    font: Theme.labelSm
                    color: Theme.text
                    verticalAlignment: Text.AlignVCenter
                }
                Rectangle {
                    visible: root.unreadCount > 0 && !root.chatOpen
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.unreadDotSize
                    height: Theme.unreadDotSize
                    radius: Theme.unreadDotSize / 2
                    color: Theme.accent
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: Icons.arrowDown
                    font: Theme.iconMd
                    color: Theme.textMuted
                    verticalAlignment: Text.AlignVCenter
                    Accessible.ignored: true
                }
            }
        }

        background: Rectangle {
            id: handleBg

            radius: Theme.radiusPill
            color: collapsedHandle.down ? Theme.surfaceHigh : collapsedHandle.hovered ? Theme.surface : Theme.glassBg
            border.width: Theme.borderWidth
            border.color: collapsedHandle.hovered ? Theme.borderStrong : Theme.glassBorder
            layer.enabled: true
            layer.effect: MultiEffect {
                shadowEnabled: true
                shadowColor: Theme.shadowStrong
                shadowHorizontalOffset: 0
                shadowVerticalOffset: 2
                shadowBlur: 0.6
                blurMax: 12
                autoPaddingEnabled: true
            }

            FocusRing {
                visible: collapsedHandle.visualFocus
                baseRadius: handleBg.radius
            }
        }
    }

    // Expanded floating toolbar pill
    Rectangle {
        id: expandedBar

        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        visible: root.expanded
        implicitWidth: barRow.implicitWidth + Theme.spaceSm * 2
        height: Theme.floatingToolbarHeight
        radius: Theme.radiusPill
        color: Theme.glassBg
        border.width: Theme.borderWidth
        border.color: Theme.glassBorder
        layer.enabled: true
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: Theme.shadowStrong
            shadowHorizontalOffset: 0
            shadowVerticalOffset: 4
            shadowBlur: 0.75
            blurMax: 18
            autoPaddingEnabled: true
        }

        Row {
            id: barRow

            anchors.centerIn: parent
            spacing: Theme.spaceXs

            // Live pill indicator
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: liveLabelRow.implicitWidth + Theme.spaceMd
                height: Theme.floatingBtnHeight - Theme.spaceXs
                radius: Theme.radiusPill
                color: Theme.liveSoft

                Row {
                    id: liveLabelRow

                    anchors.centerIn: parent
                    spacing: Theme.spaceXs

                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Theme.liveDotSize
                        height: Theme.liveDotSize
                        radius: Theme.liveDotSize / 2
                        color: root.isLive && !root.isStale ? Theme.live : Theme.borderStrong
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.isLive ? (root.isStale ? qsTr("PAUSED") : qsTr("LIVE")) : qsTr("WAIT")
                        font: Theme.labelSm
                        color: root.isLive && !root.isStale ? Theme.liveInk : Theme.textMuted
                    }
                }
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.dividerHeight
                height: Theme.iconSizeLg + Theme.spaceXs
                color: Theme.divider
            }

            DockPillButton {
                anchors.verticalCenter: parent.verticalCenter
                glyph: root.fitMode ? Icons.fitScreen : Icons.aspectRatio
                text: root.fitMode ? qsTr("Fit") : qsTr("1:1")
                active: root.fitMode
                onClicked: root.toggleFitRequested()
            }

            DockPillButton {
                anchors.verticalCenter: parent.verticalCenter
                glyph: root.fullScreen ? Icons.fullscreenExit : Icons.fullscreen
                text: qsTr("Full screen")
                active: root.fullScreen
                onClicked: root.toggleFullScreenRequested()
            }

            DockPillButton {
                anchors.verticalCenter: parent.verticalCenter
                enabled: root.filesAllowed
                opacity: enabled ? 1.0 : Theme.disabledOpacity
                glyph: Icons.folderOpen
                text: qsTr("Files")
                onClicked: root.filesRequested()
            }

            DockPillButton {
                anchors.verticalCenter: parent.verticalCenter
                glyph: Icons.chatBubbleOutline
                text: qsTr("Chat")
                active: root.chatOpen
                showDot: root.unreadCount > 0 && !root.chatOpen
                onClicked: root.toggleChatRequested()
            }

            DockPillButton {
                anchors.verticalCenter: parent.verticalCenter
                glyph: Icons.monitoring
                text: qsTr("Stats")
                active: root.statsVisible
                onClicked: root.toggleStatsRequested()
            }

            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.dividerHeight
                height: Theme.iconSizeLg + Theme.spaceXs
                color: Theme.divider
            }

            DockPillButton {
                anchors.verticalCenter: parent.verticalCenter
                glyph: Icons.callEnd
                text: qsTr("Disconnect")
                danger: true
                onClicked: root.disconnectRequested()
            }

            IconButton {
                anchors.verticalCenter: parent.verticalCenter
                buttonSize: Theme.floatingBtnHeight
                bgRadius: Theme.radiusPill
                glyph: Icons.arrowUp
                text: qsTr("Hide session controls")
                onClicked: root.expanded = false
            }
        }
    }

    component DockPillButton: T.Button {
        id: btn

        property string glyph: ""
        property bool active: false
        property bool danger: false
        property bool showDot: false

        implicitWidth: btnRow.implicitWidth + Theme.spaceMd + Theme.spaceXs
        implicitHeight: Theme.floatingBtnHeight
        padding: 0
        focusPolicy: Qt.StrongFocus
        hoverEnabled: true

        contentItem: Item {
            Row {
                id: btnRow

                anchors.centerIn: parent
                spacing: Theme.spaceXs + 2

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: btn.glyph
                    font: Theme.iconMd
                    color: btn.danger ? Theme.dangerInk : btn.active ? Theme.accent : Theme.textMuted
                    verticalAlignment: Text.AlignVCenter
                    Accessible.ignored: true
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: btn.text
                    font: Theme.labelMd
                    color: btn.danger ? Theme.dangerInk : btn.active ? Theme.accent : Theme.text
                    verticalAlignment: Text.AlignVCenter
                }
            }

            Rectangle {
                visible: btn.showDot
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.rightMargin: Theme.spaceXs
                anchors.topMargin: Theme.spaceXs
                width: Theme.unreadDotSize
                height: Theme.unreadDotSize
                radius: Theme.unreadDotSize / 2
                color: Theme.accent
            }
        }

        background: Rectangle {
            id: pillBg

            radius: Theme.radiusPill
            color: btn.danger ? (btn.down ? Theme.dangerPressed : btn.hovered ? Theme.dangerHover : Theme.danger) : btn.active ? (btn.down ? Theme.secondaryContainerPressed : btn.hovered ? Theme.secondaryContainerHover : Theme.toolbarBtnActive) : btn.down ? Theme.surfacePressed : btn.hovered ? Theme.surfaceLow : "transparent"

            FocusRing {
                visible: btn.visualFocus
                baseRadius: pillBg.radius
            }
        }
    }
}
