pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T
import App.Controls
import App.Style

// Remote Expert | Session launcher card (576 x 554 design size).
Rectangle {
    id: root

    property Window targetWindow: null
    property bool liveMode: false
    property string statusMessage: ""
    property var videoModesModel: MockData.videoModes
    property var savedComputersModel: MockData.savedComputers
    property bool videoModeEnabled: true
    property alias addressText: addressField.text
    property alias portText: portField.text
    property alias passwordText: passwordField.text
    property alias videoModeIndex: videoModeCombo.currentIndex

    signal connectRequested(string address, string port, string password, int videoMode)
    signal pasteRequested

    function applyPastedAddress(text: string): void {
        const cleaned = text.trim();
        if (cleaned !== "")
            addressField.text = cleaned;
        else if (!root.liveMode)
            addressField.text = "192.168.0.107";
        addressField.forceActiveFocus();
    }

    implicitWidth: Theme.cardWidth
    implicitHeight: Theme.launcherCardHeight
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
            title: qsTr("Remote Expert | Session launcher")
            badgeGlyph: Icons.desktopWindows
            targetWindow: root.targetWindow
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ColumnLayout {
                id: bodyCol

                anchors.fill: parent
                anchors.margins: Theme.spaceXl
                spacing: Theme.spaceXl

                // Heading & subtitle
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceXs

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhHeadlineLg
                        text: qsTr("Remote Expert")
                        font: Theme.headlineLg
                        color: Theme.text
                        verticalAlignment: Text.AlignVCenter
                        Accessible.role: Accessible.Heading
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhBodyMd
                        text: qsTr("Connect securely to a computer you own or have permission to use.")
                        font: Theme.bodyMd
                        color: Theme.textMuted
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                // Connection inputs
                ColumnLayout {
                    id: inputsSection

                    Layout.fillWidth: true
                    spacing: Theme.spaceMd

                    Row {
                        id: addrRow

                        readonly property real colUnit: (width - 11 * Theme.spaceMd) / 12

                        Layout.fillWidth: true
                        height: Theme.lhLabelMd + Theme.spaceXs + Theme.controlHeightSm
                        spacing: Theme.spaceMd

                        Column {
                            width: addrRow.colUnit * 9 + 8 * Theme.spaceMd
                            spacing: Theme.spaceXs

                            Text {
                                width: parent.width
                                height: Theme.lhLabelMd
                                text: qsTr("Computer address (IP or hostname)")
                                font: Theme.labelMd
                                color: Theme.text
                                verticalAlignment: Text.AlignVCenter
                            }
                            TextField {
                                id: addressField

                                width: parent.width
                                height: Theme.controlHeightSm
                                font: Theme.monoMd
                                placeholderText: qsTr("192.168.0.107 or workstation")
                                accessibleLabel: qsTr("Computer address (IP or hostname)")
                                onAccepted: root.connectRequested(addressField.text, portField.text, passwordField.text, videoModeCombo.currentIndex)
                            }
                        }

                        Column {
                            width: addrRow.colUnit * 3 + 2 * Theme.spaceMd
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
                                font: Theme.monoMd
                                text: qsTr("5000")
                                accessibleLabel: qsTr("Port")
                                inputMethodHints: Qt.ImhDigitsOnly
                                onAccepted: root.connectRequested(addressField.text, portField.text, passwordField.text, videoModeCombo.currentIndex)
                            }
                        }
                    }

                    Row {
                        id: pwdModeRow

                        readonly property real halfWidth: (width - Theme.spaceMd) / 2

                        Layout.fillWidth: true
                        height: Theme.lhLabelMd + Theme.spaceXs + Theme.controlHeight
                        spacing: Theme.spaceMd

                        Column {
                            width: pwdModeRow.halfWidth
                            spacing: Theme.spaceXs

                            Text {
                                width: parent.width
                                height: Theme.lhLabelMd
                                text: qsTr("Password (if configured on host)")
                                font: Theme.labelMd
                                color: Theme.text
                                verticalAlignment: Text.AlignVCenter
                            }
                            TextField {
                                id: passwordField

                                width: parent.width
                                height: Theme.controlHeight
                                font: Theme.bodyMd
                                echoMode: TextInput.Password
                                placeholderText: qsTr("Optional session password")
                                accessibleLabel: qsTr("Password (if configured on host)")
                                onAccepted: root.connectRequested(addressField.text, portField.text, passwordField.text, videoModeCombo.currentIndex)
                            }
                        }

                        Column {
                            width: pwdModeRow.halfWidth
                            spacing: Theme.spaceXs

                            Text {
                                width: parent.width
                                height: Theme.lhLabelMd
                                text: qsTr("Video mode")
                                font: Theme.labelMd
                                color: Theme.text
                                verticalAlignment: Text.AlignVCenter
                            }
                            ComboBox {
                                id: videoModeCombo

                                width: parent.width
                                height: Theme.controlHeight
                                enabled: root.videoModeEnabled
                                model: root.videoModesModel
                                currentIndex: 0
                                Accessible.name: qsTr("Video mode")
                            }
                        }
                    }
                }

                // Primary & Paste actions
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceSm

                    Row {
                        id: actionRow

                        readonly property real colUnit: (width - 11 * Theme.spaceSm) / 12

                        Layout.fillWidth: true
                        height: Theme.buttonLgHeight
                        spacing: Theme.spaceSm

                        Button {
                            width: actionRow.colUnit * 8 + 7 * Theme.spaceSm
                            height: Theme.buttonLgHeight
                            buttonHeight: Theme.buttonLgHeight
                            variant: "primary"
                            glyph: Icons.login
                            text: qsTr("Connect")
                            onClicked: root.connectRequested(addressField.text, portField.text, passwordField.text, videoModeCombo.currentIndex)
                        }

                        Button {
                            width: actionRow.colUnit * 4 + 3 * Theme.spaceSm
                            height: Theme.buttonLgHeight
                            buttonHeight: Theme.buttonLgHeight
                            variant: "secondary"
                            glyph: Icons.contentPaste
                            text: qsTr("Paste address")
                            onClicked: root.pasteRequested()
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhBodySm
                        text: root.statusMessage !== "" ? root.statusMessage : qsTr("Connect only to a computer you own or have permission to use.")
                        font: Theme.bodySm
                        color: Theme.textMuted
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                // Saved computers section
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceSm

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.dividerHeight
                        color: Theme.divider
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.lhLabelMd
                        text: qsTr("Saved computers")
                        font: Theme.labelMd
                        color: Theme.text
                        verticalAlignment: Text.AlignVCenter
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.savedBoxHeight
                        radius: Theme.radiusControl
                        color: Theme.surface
                        border.width: Theme.borderWidth
                        border.color: Theme.border

                        // Empty state (shown when no saved computers)
                        Column {
                            anchors.centerIn: parent
                            visible: root.savedComputersModel.length === 0
                            spacing: Theme.spaceXs

                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                height: Theme.iconSizeLg
                                text: Icons.devices
                                font: Theme.iconLg
                                color: Theme.textMuted
                                verticalAlignment: Text.AlignVCenter
                                Accessible.ignored: true
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                height: Theme.lhBodyMd
                                text: qsTr("No saved computers yet.")
                                font: Theme.bodyMd
                                color: Theme.textMuted
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        // Real saved computers list when non-empty
                        ListView {
                            id: savedList

                            anchors.fill: parent
                            anchors.margins: Theme.borderWidth
                            visible: root.savedComputersModel.length > 0
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            model: root.savedComputersModel

                            delegate: T.ItemDelegate {
                                id: savedRow

                                required property int index
                                required property var modelData

                                width: savedList.width
                                height: Theme.addressRowHeight
                                hoverEnabled: true
                                onClicked: {
                                    addressField.text = modelData.address || "";
                                    portField.text = String(modelData.port || 5000);
                                    passwordField.text = "";
                                }

                                background: Rectangle {
                                    color: savedRow.down ? Theme.surfacePressed : savedRow.hovered ? Theme.surfaceHover : "transparent"

                                    Rectangle {
                                        visible: savedRow.index > 0
                                        anchors.top: parent.top
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        height: Theme.dividerHeight
                                        color: Theme.divider
                                    }
                                }

                                contentItem: RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spaceMd
                                    anchors.rightMargin: Theme.spaceMd
                                    spacing: Theme.spaceSm

                                    Text {
                                        text: Icons.desktopWindows
                                        font: Theme.iconMd
                                        color: Theme.accent
                                        Accessible.ignored: true
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: savedRow.modelData.name || ""
                                        font: Theme.bodyMd
                                        color: Theme.text
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        text: (savedRow.modelData.address || "") + ":" + (savedRow.modelData.port || 5000)
                                        font: Theme.monoMd
                                        color: Theme.textMuted
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
