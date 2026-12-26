pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import App.Controls
import App.Style

// Remote Expert | Host card (576 x 826 design size).
// Defaults match the Stitch reference; when driven by C++ (liveMode: true) every field and button connects to AgentServer.
Rectangle {
    id: root

    property Window targetWindow: null
    property bool liveMode: false
    property bool isSharing: false
    property bool isStopping: false
    property bool isConnected: false
    property bool isAdminMode: false
    property bool chatEnabled: true
    property bool filesEnabled: true
    property bool canDisconnect: false
    property string badgeText: ""
    property string statusText: ""
    property var addressesModel: MockData.addresses
    property var monitorsModel: MockData.monitors
    property var qualitiesModel: MockData.screenQualities
    property int selectedAddressIndex: 0
    property bool copiedFeedback: false
    property alias portText: portField.text
    property alias passwordText: passwordField.text
    property alias qualityIndex: qualityCombo.currentIndex
    property alias monitorIndex: monitorCombo.currentIndex

    readonly property string selectedIp: (selectedAddressIndex >= 0 && selectedAddressIndex < addressesModel.length) ? addressesModel[selectedAddressIndex].ip : ""
    readonly property string displayBadge: badgeText !== "" ? badgeText : (root.isSharing ? qsTr("Sharing") : qsTr("Ready"))
    readonly property string displayStatus: statusText !== "" ? statusText : (root.isSharing ? qsTr("Listening on port %1. Waiting for a viewer to connect.").arg(portField.text) : qsTr("Ready to share. Choose a display and start."))

    signal copyIpRequested(string ip)
    signal refreshRequested
    signal receivedFilesRequested
    signal chatRequested
    signal disconnectViewerRequested
    signal sharingToggled(bool sharing, string port)
    signal startStopRequested(string port, string passwordOrIp, int qualityIndex, int monitorIndex)

    function resolveIcon(iconName: string): string {
        if (iconName === "wifi")
            return Icons.wifi;
        if (iconName === "vpn_lock")
            return Icons.vpnLock;
        if (iconName === "lan")
            return Icons.lan;
        return iconName !== "" ? iconName : Icons.lan;
    }

    function flashCopied(): void {
        root.copiedFeedback = true;
        copyResetTimer.restart();
    }

    Timer {
        id: copyResetTimer

        interval: 1400
        repeat: false
        onTriggered: root.copiedFeedback = false
    }

    implicitWidth: Theme.cardWidth
    implicitHeight: Theme.hostCardHeight
    color: Theme.surface
    radius: Theme.radiusMd
    border.width: Theme.borderWidth
    border.color: Theme.border

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.borderWidth
        spacing: 0

        TitleBar {
            Layout.fillWidth: true
            title: root.isAdminMode ? qsTr("Remote Expert Admin Host") : qsTr("Remote Expert Host")
            badgeGlyph: Icons.castConnected
            targetWindow: root.targetWindow
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spaceXl
                spacing: Theme.spaceXl

                // Heading & Status badge
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceXs

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhHeadlineLg
                        spacing: Theme.spaceMd

                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredHeight: Theme.lhHeadlineLg
                            text: root.isAdminMode ? qsTr("Remote Expert | Admin") : qsTr("Remote Expert | Host")
                            font: Theme.headlineLg
                            color: Theme.text
                            verticalAlignment: Text.AlignVCenter
                            Accessible.role: Accessible.Heading
                        }

                        Item {
                            Layout.fillWidth: true
                        }

                        Rectangle {
                            id: statusBadge

                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredWidth: badgeRow.implicitWidth + Theme.badgePaddingH * 2
                            Layout.preferredHeight: Theme.statusBadgeHeight
                            radius: Theme.statusBadgeHeight / 2
                            color: root.isConnected ? Theme.liveSoft : Theme.surfaceLow
                            border.width: Theme.borderWidth
                            border.color: root.isConnected ? Theme.live : Theme.border
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Status: %1").arg(root.displayBadge)

                            Row {
                                id: badgeRow

                                anchors.centerIn: parent
                                spacing: Theme.spaceXs

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: Theme.lhBodySm
                                    text: Icons.checkCircle
                                    font: Theme.iconSm
                                    color: root.isConnected ? Theme.liveInk : Theme.accent
                                    verticalAlignment: Text.AlignVCenter
                                    Accessible.ignored: true
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: Theme.lhLabelSm
                                    text: root.displayBadge
                                    font: Theme.labelSm
                                    color: root.isConnected ? Theme.liveInk : Theme.textMuted
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhBodyMd
                        text: root.displayStatus
                        font: Theme.bodyMd
                        color: Theme.textMuted
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                // Connection configuration
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceMd

                    Row {
                        id: configRow

                        readonly property real colUnit: (width - 11 * Theme.spaceMd) / 12

                        Layout.fillWidth: true
                        height: Theme.lhLabelMd + Theme.spaceXs + Theme.controlHeight
                        spacing: Theme.spaceMd

                        Column {
                            width: configRow.colUnit * 4 + 3 * Theme.spaceMd
                            spacing: Theme.spaceXs

                            Text {
                                width: parent.width
                                height: Theme.lhLabelMd
                                text: qsTr("Port")
                                font: Theme.labelMd
                                color: Theme.text
                                verticalAlignment: Text.AlignVCenter
                            }
                            TextField {
                                id: portField

                                width: parent.width
                                height: Theme.controlHeightSm
                                enabled: !root.isSharing
                                font: Theme.monoMd
                                text: qsTr("5000")
                                accessibleLabel: qsTr("Port")
                                inputMethodHints: Qt.ImhDigitsOnly
                            }
                        }

                        Column {
                            width: configRow.colUnit * 8 + 7 * Theme.spaceMd
                            spacing: Theme.spaceXs

                            Text {
                                width: parent.width
                                height: Theme.lhLabelMd
                                text: qsTr("Screen quality")
                                font: Theme.labelMd
                                color: Theme.text
                                verticalAlignment: Text.AlignVCenter
                            }
                            ComboBox {
                                id: qualityCombo

                                width: parent.width
                                height: Theme.controlHeight
                                enabled: !root.isSharing
                                model: root.qualitiesModel
                                currentIndex: root.qualitiesModel.length > 1 ? 1 : 0
                                Accessible.name: qsTr("Screen quality")
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spaceXs

                        Text {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Theme.lhLabelMd
                            text: root.isAdminMode ? qsTr("Verified viewer private IPv4 (required)") : qsTr("Password (optional)")
                            font: Theme.labelMd
                            color: Theme.text
                            verticalAlignment: Text.AlignVCenter
                        }
                        TextField {
                            id: passwordField

                            Layout.fillWidth: true
                            Layout.preferredHeight: Theme.controlHeight
                            enabled: !root.isSharing
                            font: Theme.bodyMd
                            echoMode: root.isAdminMode ? TextInput.Normal : TextInput.Password
                            placeholderText: root.isAdminMode ? qsTr("192.168.1.20") : qsTr("Leave blank to approve each connection manually")
                            accessibleLabel: root.isAdminMode ? qsTr("Verified viewer private IPv4") : qsTr("Password (optional)")
                        }
                        Text {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Theme.lhBodySm
                            text: root.isAdminMode ? qsTr("Administrator sharing requires verification and separate local approval.") : qsTr("Verify and choose session access once per connection.")
                            font: Theme.bodySm
                            color: Theme.textMuted
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }

                // Primary & Session actions
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceSm

                    Button {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.buttonPrimaryHeight
                        buttonHeight: Theme.buttonPrimaryHeight
                        enabled: !root.isStopping
                        variant: root.isSharing ? "danger" : "primary"
                        glyph: Icons.screenShare
                        text: root.isStopping ? qsTr("Stopping...") : (root.isSharing ? qsTr("Stop sharing") : qsTr("Start sharing"))
                        onClicked: {
                            if (root.liveMode) {
                                root.startStopRequested(portField.text, passwordField.text, qualityCombo.currentIndex, monitorCombo.currentIndex);
                            } else {
                                root.isSharing = !root.isSharing;
                                root.sharingToggled(root.isSharing, portField.text);
                            }
                        }
                    }

                    Row {
                        id: sessionBtnRow

                        readonly property real halfWidth: (width - Theme.spaceSm) / 2

                        Layout.fillWidth: true
                        height: Theme.controlHeight
                        spacing: Theme.spaceSm

                        Button {
                            width: sessionBtnRow.halfWidth
                            height: Theme.controlHeight
                            buttonHeight: Theme.controlHeight
                            enabled: root.chatEnabled && !root.isAdminMode
                            variant: "secondary"
                            glyph: Icons.chatBubbleOutline
                            text: root.isAdminMode ? qsTr("Control only") : qsTr("Chat")
                            onClicked: root.chatRequested()
                        }

                        Button {
                            width: sessionBtnRow.halfWidth
                            height: Theme.controlHeight
                            buttonHeight: Theme.controlHeight
                            enabled: root.liveMode ? root.canDisconnect : root.isSharing
                            variant: "secondary"
                            glyph: Icons.personOff
                            text: qsTr("Disconnect viewer")
                            onClicked: root.disconnectViewerRequested()
                        }
                    }
                }

                // This PC's addresses
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceSm

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.dividerHeight
                        color: Theme.divider
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhLabelMd

                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredHeight: Theme.lhLabelMd
                            text: qsTr("This PC's addresses")
                            font: Theme.labelMd
                            color: Theme.text
                            verticalAlignment: Text.AlignVCenter
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Text {
                            Layout.alignment: Qt.AlignVCenter
                            Layout.preferredHeight: Theme.lhBodySm
                            text: qsTr("Select an interface to copy")
                            font: Theme.bodySm
                            color: Theme.textMuted
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Rectangle {
                        id: addressListBox

                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.addressListHeight
                        radius: Theme.radiusControl
                        color: Theme.surface
                        border.width: Theme.borderWidth
                        border.color: Theme.border

                        ListView {
                            id: addressListView

                            anchors.fill: parent
                            anchors.margins: Theme.borderWidth
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            model: root.addressesModel

                            delegate: AddressRow {
                                required property int index
                                required property var modelData

                                width: addressListView.width
                                iconGlyph: root.resolveIcon(modelData.icon || "")
                                interfaceName: modelData.name || ""
                                ipAddress: modelData.ip || ""
                                selected: root.selectedAddressIndex === index
                                isFirst: index === 0
                                isLast: index === root.addressesModel.length - 1
                                onClicked: {
                                    root.selectedAddressIndex = index;
                                    root.copiedFeedback = false;
                                }
                            }
                        }

                        Text {
                            anchors.centerIn: parent
                            visible: root.addressesModel.length === 0
                            text: qsTr("No active IPv4 addresses found. Connect and refresh.")
                            font: Theme.bodySm
                            color: Theme.textMuted
                        }
                    }

                    Row {
                        id: addrActionsRow

                        readonly property real colWidth: (width - Theme.spaceSm * 2) / 3

                        Layout.fillWidth: true
                        height: Theme.controlHeightSm
                        spacing: Theme.spaceSm

                        Button {
                            width: addrActionsRow.colWidth
                            height: Theme.controlHeightSm
                            compact: true
                            enabled: root.selectedIp !== ""
                            variant: "secondary"
                            glyph: Icons.contentCopy
                            text: root.copiedFeedback ? qsTr("Copied") : qsTr("Copy IP")
                            onClicked: {
                                root.copyIpRequested(root.selectedIp);
                                root.flashCopied();
                            }
                        }

                        Button {
                            width: addrActionsRow.colWidth
                            height: Theme.controlHeightSm
                            compact: true
                            variant: "secondary"
                            glyph: Icons.refresh
                            text: qsTr("Refresh")
                            onClicked: {
                                root.copiedFeedback = false;
                                root.refreshRequested();
                            }
                        }

                        Button {
                            width: addrActionsRow.colWidth
                            height: Theme.controlHeightSm
                            compact: true
                            enabled: root.filesEnabled && !root.isAdminMode
                            variant: "secondary"
                            glyph: Icons.folderOpen
                            text: root.isAdminMode ? qsTr("Files unavailable") : qsTr("Received files")
                            onClicked: root.receivedFilesRequested()
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhBodySm * 2
                        text: qsTr("Use Wi-Fi/Ethernet on the same LAN, or Tailscale on the same tailnet. Enter the port separately.")
                        font: Theme.bodySm
                        color: Theme.textMuted
                        wrapMode: Text.WordWrap
                        lineHeight: Theme.lhBodySm
                        lineHeightMode: Text.FixedHeight
                        verticalAlignment: Text.AlignTop
                    }
                }

                // Monitor selection
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceXs

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.dividerHeight
                        Layout.bottomMargin: Theme.spaceXs
                        color: Theme.divider
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhLabelMd
                        text: qsTr("Monitor to share")
                        font: Theme.labelMd
                        color: Theme.text
                        verticalAlignment: Text.AlignVCenter
                    }
                    ComboBox {
                        id: monitorCombo

                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeight
                        enabled: !root.isSharing
                        model: root.monitorsModel
                        currentIndex: 0
                        Accessible.name: qsTr("Monitor to share")
                    }
                }
            }
        }
    }
}
