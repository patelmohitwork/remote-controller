import QtQuick
import QtQuick.Layouts
import App.Controls
import App.Style

// Custom desktop window title bar with app badge, title, and min/max/close buttons.
Rectangle {
    id: root

    property string title: ""
    property string badgeGlyph: ""
    property Window targetWindow: null
    property bool showDivider: true

    signal minimizeClicked
    signal maximizeClicked
    signal closeClicked

    implicitHeight: Theme.titleBarHeight
    color: Theme.surface
    topLeftRadius: Theme.radiusMd - Theme.borderWidth
    topRightRadius: Theme.radiusMd - Theme.borderWidth

    DragHandler {
        target: null
        onActiveChanged: {
            if (active && root.targetWindow)
                root.targetWindow.startSystemMove();
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.spaceLg
        anchors.rightMargin: Theme.spaceLg
        anchors.bottomMargin: root.showDivider ? Theme.dividerHeight : 0
        spacing: Theme.spaceSm

        Rectangle {
            Layout.preferredWidth: Theme.iconBadgeSize
            Layout.preferredHeight: Theme.iconBadgeSize
            Layout.alignment: Qt.AlignVCenter
            radius: Theme.radiusSm
            color: Theme.secondaryContainer

            Text {
                anchors.centerIn: parent
                text: root.badgeGlyph
                font: Theme.iconMd
                color: Theme.accent
                verticalAlignment: Text.AlignVCenter
                Accessible.ignored: true
            }
        }

        Text {
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredHeight: Theme.lhLabelMd
            text: root.title
            font: Theme.labelMd
            color: Theme.text
            verticalAlignment: Text.AlignVCenter
        }

        Item {
            Layout.fillWidth: true
        }

        Row {
            Layout.alignment: Qt.AlignVCenter
            spacing: Theme.spaceXs

            IconButton {
                glyph: Icons.remove
                text: qsTr("Minimize window")
                onClicked: {
                    if (root.targetWindow)
                        root.targetWindow.showMinimized();
                    root.minimizeClicked();
                }
            }
            IconButton {
                glyph: Icons.cropSquare
                text: qsTr("Maximize window")
                onClicked: {
                    if (root.targetWindow) {
                        if (root.targetWindow.visibility === Window.Maximized)
                            root.targetWindow.showNormal();
                        else
                            root.targetWindow.showMaximized();
                    }
                    root.maximizeClicked();
                }
            }
            IconButton {
                glyph: Icons.close
                text: qsTr("Close window")
                onClicked: {
                    if (root.targetWindow)
                        root.targetWindow.close();
                    root.closeClicked();
                }
            }
        }
    }

    Rectangle {
        visible: root.showDivider
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.dividerHeight
        color: Theme.divider
    }
}
