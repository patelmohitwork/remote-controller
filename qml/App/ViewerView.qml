import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import App.Style

// Redesigned Remote Viewer canvas with hidden-until-clicked floating toolbar,
// optional floating stats HUD (F8), and slide-over Session Chat drawer.
Rectangle {
    id: root

    property Window targetWindow: null
    property string hostName: "localhost"
    property url streamSource: ""
    property bool liveMode: false
    property bool hasFrame: false
    property bool isLive: false
    property bool isStale: false
    property bool filesAllowed: true
    property int frameWidth: 0
    property int frameHeight: 0
    property bool toolbarExpanded: false
    property bool fitMode: true
    property bool fullScreen: false
    property bool chatOpen: false
    property bool statsVisible: false
    property int unreadCount: 0
    property string streamResolution: "1280 x 720"
    property string streamDecodedFps: "0.0"
    property string streamPaintedFps: "0.0"
    property string streamBitrate: "0.00 Mb/s"
    property string streamCodec: "JPEG"
    property string toastText: ""

    signal toggleFullScreenRequested
    signal filesRequested
    signal disconnectRequested
    signal chatMessageSent(string messageText)
    signal remoteMouseEvent(int mouseType, int imgX, int imgY, int scrollDelta)
    signal frameDrawn

    function showToast(message: string): void {
        toastText = message;
        toastTimer.restart();
    }

    function receiveIncomingMessage(sender: string, text: string): void {
        chatPanel.appendMessage(sender, text, "incoming", "");
        if (!root.chatOpen)
            root.unreadCount += 1;
    }

    function addSystemMessage(text: string): void {
        chatPanel.addSystemMessage(text);
    }

    function handleEscape(): bool {
        if (root.chatOpen) {
            root.chatOpen = false;
            return true;
        }
        if (root.toolbarExpanded) {
            root.toolbarExpanded = false;
            return true;
        }
        if (root.fullScreen) {
            root.toggleFullScreenRequested();
            return true;
        }
        return false;
    }

    function mapToImage(mx: real, my: real): var {
        if (root.frameWidth <= 0 || root.frameHeight <= 0 || stage.width <= 0 || stage.height <= 0)
            return null;
        const availW = root.chatOpen ? Math.max(0, stage.width - Theme.chatPanelWidth) : stage.width;
        const availH = stage.height;
        const scale = root.fitMode ? Math.min(availW / root.frameWidth, availH / root.frameHeight) : 1.0;
        if (scale <= 0)
            return null;
        const dw = root.frameWidth * scale;
        const dh = root.frameHeight * scale;
        const dx = (availW - dw) / 2;
        const dy = (availH - dh) / 2;
        if (mx < dx || mx >= dx + dw || my < dy || my >= dy + dh)
            return null;
        return {
            x: Math.max(0, Math.min(root.frameWidth - 1, Math.floor((mx - dx) / scale))),
            y: Math.max(0, Math.min(root.frameHeight - 1, Math.floor((my - dy) / scale)))
        };
    }

    Timer {
        id: toastTimer

        interval: Theme.toastDuration
        repeat: false
        onTriggered: root.toastText = ""
    }

    color: Theme.surface
    radius: root.fullScreen ? 0 : Theme.radiusMd
    border.width: root.fullScreen ? 0 : Theme.borderWidth
    border.color: Theme.border
    clip: true

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: root.fullScreen ? 0 : Theme.borderWidth
        spacing: 0

        // Standard white/teal title bar (auto-hidden in full screen)
        TitleBar {
            visible: !root.fullScreen
            Layout.fillWidth: true
            title: qsTr("Remote Viewer · %1").arg(root.hostName)
            badgeGlyph: Icons.monitor
            targetWindow: root.targetWindow
        }

        // Full-bleed remote desktop stage
        Rectangle {
            id: stage

            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.canvasBg
            bottomLeftRadius: root.fullScreen ? 0 : Theme.radiusMd - Theme.borderWidth
            bottomRightRadius: root.fullScreen ? 0 : Theme.radiusMd - Theme.borderWidth
            clip: true

            // Live frame Image slot (zero-copy via QQuickImageProvider in C++ mode)
            Image {
                id: streamImage

                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.rightMargin: root.chatOpen ? Theme.chatPanelWidth : 0
                visible: root.streamSource.toString() !== ""
                source: root.streamSource
                cache: false
                asynchronous: false
                fillMode: root.fitMode ? Image.PreserveAspectFit : Image.Pad
                smooth: true
                onStatusChanged: {
                    if (status === Image.Ready)
                        root.frameDrawn();
                }
            }

            // Mouse / wheel input surface strictly below FloatingToolbar (z: 20) and ChatPanel (z: 30)
            MouseArea {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.rightMargin: root.chatOpen ? Theme.chatPanelWidth : 0
                z: 2
                enabled: root.liveMode && root.hasFrame
                hoverEnabled: true
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                onPositionChanged: mouse => {
                    const pt = root.mapToImage(mouse.x, mouse.y);
                    if (pt)
                        root.remoteMouseEvent(1, pt.x, pt.y, 0);
                }
                onPressed: mouse => {
                    const pt = root.mapToImage(mouse.x, mouse.y);
                    if (pt)
                        root.remoteMouseEvent(mouse.button === Qt.RightButton ? 4 : 2, pt.x, pt.y, 0);
                }
                onReleased: mouse => {
                    const pt = root.mapToImage(mouse.x, mouse.y);
                    if (pt)
                        root.remoteMouseEvent(mouse.button === Qt.RightButton ? 5 : 3, pt.x, pt.y, 0);
                }
                onWheel: wheel => {
                    const pt = root.mapToImage(wheel.x, wheel.y);
                    if (pt)
                        root.remoteMouseEvent(6, pt.x, pt.y, Math.round(wheel.angleDelta.y / 120));
                }
            }

            // Studio placeholder stage shown before first live frame arrives
            Rectangle {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: root.chatOpen ? -Theme.chatPanelWidth / 2 : 0
                visible: root.streamSource.toString() === ""
                width: Math.min(stage.width - (root.chatOpen ? Theme.chatPanelWidth : 0) - Theme.spaceXl * 3, 520)
                height: Math.min(stage.height - Theme.spaceXl * 3, 260)
                radius: Theme.radiusLg
                color: Theme.canvasSurface
                border.width: Theme.borderWidth
                border.color: Theme.canvasBorder

                Behavior on anchors.horizontalCenterOffset {
                    NumberAnimation {
                        duration: Theme.motionNormal
                        easing.type: Easing.OutCubic
                    }
                }

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.spaceMd

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Theme.touchTarget + Theme.spaceMd
                        height: Theme.touchTarget + Theme.spaceMd
                        radius: Theme.radiusMd
                        color: Theme.alpha(Theme.accent, 0.25)
                        border.width: Theme.borderWidth
                        border.color: Theme.alpha(Theme.secondaryContainer, 0.35)

                        Text {
                            anchors.centerIn: parent
                            text: Icons.desktopWindows
                            font: Theme.iconLg
                            color: Theme.secondaryContainer
                            Accessible.ignored: true
                        }
                    }

                    Column {
                        anchors.horizontalCenter: parent.horizontalCenter
                        spacing: Theme.spaceXs

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("Connected to %1").arg(root.hostName)
                            font: Theme.headlineMd
                            color: Theme.canvasText
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: root.liveMode ? qsTr("Waiting for video frames…") : qsTr("%1 · %2 stream · %3 mode").arg(root.streamResolution).arg(root.streamCodec).arg(root.fitMode ? qsTr("Fit") : qsTr("1:1"))
                            font: Theme.monoMd
                            color: Theme.canvasTextMuted
                        }
                    }

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("Click the top pill to open controls · F8 for stats · F11 for full screen")
                        font: Theme.bodySm
                        color: Theme.canvasTextMuted
                    }
                }
            }

            // Hidden-until-clicked floating toolbar at top center
            FloatingToolbar {
                id: floatingToolbar

                anchors.top: parent.top
                anchors.topMargin: Theme.spaceMd
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.horizontalCenterOffset: root.chatOpen ? -Theme.chatPanelWidth / 2 : 0
                z: 20
                expanded: root.toolbarExpanded
                hostName: root.hostName
                fitMode: root.fitMode
                fullScreen: root.fullScreen
                chatOpen: root.chatOpen
                statsVisible: root.statsVisible
                filesAllowed: root.filesAllowed
                isLive: root.liveMode ? root.isLive : true
                isStale: root.liveMode ? root.isStale : false
                unreadCount: root.unreadCount
                onExpandedChanged: root.toolbarExpanded = expanded
                onToggleFitRequested: {
                    root.fitMode = !root.fitMode;
                    root.showToast(root.fitMode ? qsTr("Display mode: Fit to window") : qsTr("Display mode: 1:1 native pixels"));
                }
                onToggleFullScreenRequested: root.toggleFullScreenRequested()
                onFilesRequested: {
                    root.filesRequested();
                    if (!root.liveMode)
                        root.showToast(qsTr("Opened file transfer panel"));
                }
                onToggleChatRequested: {
                    root.chatOpen = !root.chatOpen;
                    if (root.chatOpen)
                        root.unreadCount = 0;
                }
                onToggleStatsRequested: root.statsVisible = !root.statsVisible
                onDisconnectRequested: {
                    root.disconnectRequested();
                    if (!root.liveMode)
                        root.showToast(qsTr("Disconnect requested"));
                }

                Behavior on anchors.horizontalCenterOffset {
                    NumberAnimation {
                        duration: Theme.motionNormal
                        easing.type: Easing.OutCubic
                    }
                }
            }

            // Floating Stats HUD (hidden by default; toggle via Stats button or F8)
            Rectangle {
                id: statsHud

                visible: root.statsVisible
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: Theme.spaceMd
                width: statsRow.implicitWidth + Theme.spaceLg
                height: Theme.hudHeight
                radius: Theme.radiusPill
                color: Theme.glassBg
                border.width: Theme.borderWidth
                border.color: Theme.glassBorder
                z: 15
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

                Row {
                    id: statsRow

                    anchors.centerIn: parent
                    spacing: Theme.spaceSm

                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Theme.liveDotSize
                        height: Theme.liveDotSize
                        radius: Theme.liveDotSize / 2
                        color: (!root.liveMode || (root.isLive && !root.isStale)) ? Theme.live : Theme.borderStrong
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: (root.liveMode && !root.hasFrame) ? qsTr("WAITING FOR FIRST FRAME") : qsTr("%1 · %2 · %3 dec / %4 paint FPS · %5 · %6").arg((!root.liveMode || !root.isStale) ? qsTr("LIVE") : qsTr("PAUSED")).arg(root.streamResolution).arg(root.streamDecodedFps).arg(root.streamPaintedFps).arg(root.streamBitrate).arg(root.streamCodec)
                        font: Theme.monoMd
                        color: Theme.text
                    }
                }
            }

            // Shortcut hint chip (shown with stats HUD when there is comfortable space)
            Rectangle {
                visible: root.statsVisible && (stage.width - (root.chatOpen ? Theme.chatPanelWidth : 0) >= statsHud.width + width + Theme.spaceLg * 2)
                anchors.right: parent.right
                anchors.rightMargin: root.chatOpen ? Theme.chatPanelWidth + Theme.spaceMd : Theme.spaceMd
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.spaceMd
                width: hintLabel.implicitWidth + Theme.spaceLg
                height: Theme.hudHeight
                radius: Theme.radiusPill
                color: Theme.glassBg
                border.width: Theme.borderWidth
                border.color: Theme.glassBorder
                z: 15

                Text {
                    id: hintLabel

                    anchors.centerIn: parent
                    text: qsTr("F8: stats · F11: full screen · Esc: hide")
                    font: Theme.bodySm
                    color: Theme.textMuted
                }
            }

            // Transient toast notification
            Rectangle {
                visible: root.toastText !== ""
                anchors.bottom: parent.bottom
                anchors.bottomMargin: root.statsVisible ? Theme.hudHeight + Theme.spaceXl : Theme.spaceXl
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.horizontalCenterOffset: root.chatOpen ? -Theme.chatPanelWidth / 2 : 0
                width: toastLabel.implicitWidth + Theme.spaceXl
                height: Theme.hudHeight
                radius: Theme.radiusPill
                color: Theme.toastBg
                z: 25

                Text {
                    id: toastLabel

                    anchors.centerIn: parent
                    text: root.toastText
                    font: Theme.labelMd
                    color: Theme.accentInk
                }
            }

            // Slide-over Chat drawer
            ChatPanel {
                id: chatPanel

                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                anchors.rightMargin: root.chatOpen ? 0 : -Theme.chatPanelWidth
                width: Theme.chatPanelWidth
                visible: anchors.rightMargin > -Theme.chatPanelWidth
                peerName: root.hostName
                loadMockMessages: !root.liveMode
                z: 30
                onCloseRequested: root.chatOpen = false
                onSendMessageRequested: messageText => root.chatMessageSent(messageText)

                Behavior on anchors.rightMargin {
                    NumberAnimation {
                        duration: Theme.motionNormal
                        easing.type: Easing.OutCubic
                    }
                }
            }
        }
    }
}
