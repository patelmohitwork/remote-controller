import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T
import App.Controls
import App.Style

// Selectable network interface row for HostView's address listbox.
T.ItemDelegate {
    id: control

    property string iconGlyph: ""
    property string interfaceName: ""
    property string ipAddress: ""
    property bool selected: false
    property bool isFirst: false
    property bool isLast: false

    readonly property real innerRadius: Theme.radiusControl - Theme.borderWidth

    implicitHeight: isFirst ? Theme.addressRowHeight : Theme.addressRowHeight + Theme.dividerHeight
    padding: 0
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    Accessible.role: Accessible.ListItem
    Accessible.name: qsTr("%1 %2").arg(control.interfaceName).arg(control.ipAddress)

    background: Rectangle {
        id: bg

        color: control.selected ? (control.down ? Theme.secondaryContainerPressed : control.hovered ? Theme.secondaryContainerHover : Theme.secondaryContainer) : (control.down ? Theme.surfacePressed : control.hovered ? Theme.surfaceHover : "transparent")
        topLeftRadius: control.isFirst ? control.innerRadius : 0
        topRightRadius: control.isFirst ? control.innerRadius : 0
        bottomLeftRadius: control.isLast ? control.innerRadius : 0
        bottomRightRadius: control.isLast ? control.innerRadius : 0

        Rectangle {
            visible: !control.isFirst
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Theme.dividerHeight
            color: Theme.divider
        }

        FocusRing {
            visible: control.visualFocus
            baseRadius: control.isFirst || control.isLast ? control.innerRadius : 0
        }
    }

    contentItem: RowLayout {
        anchors.fill: parent
        anchors.topMargin: control.isFirst ? 0 : Theme.dividerHeight
        anchors.leftMargin: Theme.spaceMd
        anchors.rightMargin: Theme.spaceMd
        spacing: Theme.spaceMd

        RowLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.spaceSm

            Text {
                Layout.alignment: Qt.AlignVCenter
                text: control.iconGlyph
                font: Theme.iconMd
                color: control.selected ? Theme.accent : Theme.textMuted
                verticalAlignment: Text.AlignVCenter
                Accessible.ignored: true
            }
            Text {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredHeight: Theme.lhBodyMd
                text: control.interfaceName
                font: Theme.bodyMd
                color: control.selected ? Theme.secondaryContainerInk : Theme.text
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
        }

        Text {
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredHeight: Theme.lhMonoMd
            text: control.ipAddress
            font: Theme.monoMd
            color: control.selected ? Theme.secondaryContainerInk : Theme.textMuted
            verticalAlignment: Text.AlignVCenter
        }
    }
}
