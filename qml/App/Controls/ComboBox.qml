pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import QtQuick.Templates as T
import App.Style

// Drop-down list styled to match Tailwind Forms native <select>.
T.ComboBox {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding, implicitIndicatorHeight + topPadding + bottomPadding)
    leftPadding: Theme.fieldPaddingH
    rightPadding: Theme.chevronRightInset + Theme.chevronWidth + Theme.spaceMd
    font: Theme.bodyMd
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    opacity: enabled ? 1.0 : Theme.disabledOpacity

    delegate: T.ItemDelegate {
        id: row

        required property int index

        width: ListView.view.width
        implicitHeight: Theme.controlHeight
        leftPadding: Theme.controlPadding
        rightPadding: Theme.controlPadding
        text: control.textAt(index)
        font: control.font
        highlighted: control.highlightedIndex === index

        contentItem: Text {
            text: row.text
            font: row.font
            color: control.currentIndex === row.index ? Theme.accent : Theme.text
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: Theme.radiusSm
            color: row.down ? Theme.surfacePressed : row.highlighted || row.hovered ? Theme.surfaceHover : "transparent"
        }
    }

    indicator: Shape {
        x: control.width - width - Theme.chevronRightInset
        y: (control.height - height) / 2
        width: Theme.chevronWidth
        height: Theme.chevronHeight
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: Theme.chevron
            strokeWidth: 1.5
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin

            PathPolyline {
                path: [Qt.point(0.75, 0.75), Qt.point(Theme.chevronWidth / 2, Theme.chevronHeight - 0.75), Qt.point(Theme.chevronWidth - 0.75, 0.75)]
            }
        }
    }

    contentItem: Text {
        text: control.displayText
        font: control.font
        color: Theme.text
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        id: bg

        implicitWidth: Theme.controlHeight * 5
        implicitHeight: Theme.controlHeight
        radius: Theme.radiusControl
        color: control.down ? Theme.surfacePressed : Theme.surface
        border.width: Theme.borderWidth
        border.color: control.popup.visible || control.activeFocus ? Theme.accent : control.hovered ? Theme.borderStrong : Theme.border

        Behavior on border.color {
            ColorAnimation {
                duration: Theme.motionFast
            }
        }

        FocusRing {
            visible: control.visualFocus
            baseRadius: bg.radius
        }
    }

    popup: T.Popup {
        y: control.height + Theme.spaceXs
        width: control.width
        implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, Theme.controlHeight * 8)
        padding: Theme.spaceXs

        contentItem: ListView {
            implicitHeight: contentHeight
            clip: true
            model: control.popup.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
        }
        background: Rectangle {
            radius: Theme.radiusControl
            color: Theme.surface
            border.width: Theme.borderWidth
            border.color: Theme.border
        }
    }
}
