import QtQuick
import QtQuick.Templates as T
import App.Style

// Push button. variant: "primary" | "secondary" | "ghost" | "danger".
T.Button {
    id: control

    property string variant: "primary"
    property string glyph: ""
    property font glyphFont: variant === "primary" ? Theme.iconBtn : Theme.iconMd
    property color glyphColor: variant === "primary" ? Theme.accentInk : variant === "danger" ? Theme.dangerInk : Theme.textMuted
    property bool compact: false
    property real buttonHeight: control.compact ? Theme.controlHeightSm : Theme.controlHeight

    readonly property color fillColor: {
        if (!enabled)
            return variant === "secondary" ? Theme.surfaceLow : variant === "primary" ? Theme.accent : "transparent";
        if (variant === "primary")
            return down ? Theme.accentPressed : hovered ? Theme.accentHover : Theme.accent;
        if (variant === "danger")
            return down ? Theme.dangerPressed : hovered ? Theme.dangerHover : Theme.danger;
        if (variant === "secondary")
            return down ? Theme.surfacePressed : hovered ? Theme.surfaceHover : Theme.surface;
        return down ? Theme.surfacePressed : hovered ? Theme.surfaceHover : "transparent";
    }
    readonly property color inkColor: {
        if (!enabled && variant === "secondary")
            return Theme.textMuted;
        return variant === "primary" ? Theme.accentInk : variant === "danger" ? Theme.dangerInk : Theme.text;
    }

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    leftPadding: control.compact ? Theme.spaceMd : Theme.spaceLg
    rightPadding: control.compact ? Theme.spaceMd : Theme.spaceLg
    spacing: Theme.spaceSm
    font: control.compact ? Theme.labelMd : Theme.labelLg
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    opacity: enabled ? 1.0 : Theme.disabledOpacity
    layer.enabled: !enabled

    contentItem: Item {
        implicitWidth: row.implicitWidth
        implicitHeight: row.implicitHeight

        Row {
            id: row

            anchors.centerIn: parent
            spacing: control.spacing

            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible: control.glyph !== ""
                text: control.glyph
                font: control.glyphFont
                color: control.enabled ? control.glyphColor : Theme.textMuted
                verticalAlignment: Text.AlignVCenter
                Accessible.ignored: true
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: control.text
                font: control.font
                color: control.inkColor
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    background: Rectangle {
        id: bg

        implicitWidth: implicitHeight * 2
        implicitHeight: control.buttonHeight
        radius: Theme.radiusControl
        color: control.fillColor
        border.width: control.variant === "secondary" ? Theme.borderWidth : 0
        border.color: control.variant === "secondary" ? Theme.border : "transparent"

        FocusRing {
            visible: control.visualFocus
            baseRadius: bg.radius
        }
    }
}
