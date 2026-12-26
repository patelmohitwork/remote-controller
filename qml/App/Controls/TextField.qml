import QtQuick
import QtQuick.Templates as T
import App.Style

// Single-line text input with placeholder, error state and focus ring.
T.TextField {
    id: control

    property bool error: false
    property string glyph: ""
    property string accessibleLabel: ""

    implicitWidth: implicitBackgroundWidth + leftInset + rightInset || Math.max(contentWidth, placeholder.implicitWidth) + leftPadding + rightPadding
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding, placeholder.implicitHeight + topPadding + bottomPadding)
    leftPadding: glyph !== "" ? Theme.controlPadding * 2 + font.pixelSize : Theme.fieldPaddingH
    rightPadding: Theme.fieldPaddingH
    verticalAlignment: TextInput.AlignVCenter
    font: Theme.bodyMd
    color: Theme.text
    placeholderTextColor: Theme.placeholder
    selectionColor: Theme.secondaryContainer
    selectedTextColor: Theme.text
    hoverEnabled: true
    opacity: enabled ? 1.0 : Theme.disabledOpacity
    Accessible.name: control.accessibleLabel !== "" ? control.accessibleLabel : control.placeholderText

    Text {
        id: placeholder

        x: control.leftPadding
        y: control.topPadding
        width: control.width - (control.leftPadding + control.rightPadding)
        height: control.height - (control.topPadding + control.bottomPadding)
        text: control.placeholderText
        font: control.font
        color: control.placeholderTextColor
        verticalAlignment: control.verticalAlignment
        elide: Text.ElideRight
        visible: !control.length && !control.preeditText
        Accessible.ignored: true
    }
    Text {
        x: Theme.controlPadding
        anchors.verticalCenter: parent.verticalCenter
        visible: control.glyph !== ""
        text: control.glyph
        font: Theme.iconMd
        color: control.error ? Theme.danger : Theme.textMuted
        Accessible.ignored: true
    }

    background: Rectangle {
        id: bg

        implicitWidth: Theme.controlHeight * 6
        implicitHeight: Theme.controlHeight
        radius: Theme.radiusControl
        color: control.error ? Theme.dangerSoft : Theme.surface
        border.width: Theme.borderWidth
        border.color: control.error ? (control.hovered ? Theme.dangerHover : Theme.danger) : control.activeFocus ? Theme.accent : control.hovered ? Theme.borderStrong : Theme.border

        Behavior on border.color {
            ColorAnimation {
                duration: Theme.motionFast
            }
        }

        FocusRing {
            visible: control.activeFocus
            baseRadius: bg.radius
            ringColor: control.error ? Theme.alpha(Theme.danger, 0.3) : Theme.focusRing
        }
    }
}
