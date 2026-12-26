import QtQuick
import QtQuick.Templates as T
import App.Style

// Square icon-only button. `text` is the accessible name (not drawn).
T.Button {
    id: control

    property string glyph: ""
    property font glyphFont: Theme.iconMd
    property Component iconComponent: null
    property color iconColor: checked ? Theme.accent : Theme.textMuted
    property real buttonSize: Theme.winBtnSize
    property real bgRadius: Theme.radiusSm

    implicitWidth: control.buttonSize
    implicitHeight: control.buttonSize
    padding: 0
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    opacity: enabled ? 1.0 : Theme.disabledOpacity
    Accessible.name: text

    contentItem: Item {
        Text {
            anchors.centerIn: parent
            visible: control.glyph !== ""
            text: control.glyph
            font: control.glyphFont
            color: control.iconColor
            verticalAlignment: Text.AlignVCenter
            Accessible.ignored: true
        }
        Loader {
            anchors.centerIn: parent
            active: control.iconComponent !== null
            sourceComponent: control.iconComponent
        }
    }

    background: Rectangle {
        id: bg

        radius: control.bgRadius
        color: control.down ? Theme.surfacePressed : control.checked ? (control.hovered ? Theme.surfacePressed : Theme.surfaceHover) : control.hovered ? Theme.surfaceHover : "transparent"

        FocusRing {
            visible: control.visualFocus
            baseRadius: bg.radius
        }
    }
}
