import QtQuick
import QtQuick.Effects
import QtQuick.Window
import App.Style

// Full-canvas verification wrapper matching Chromium's 1280x1024 HTML render.
Window {
    id: win

    width: Theme.designWidth
    height: Theme.designHeight
    visible: true
    color: Theme.bg
    title: qsTr("Remote Expert | Host")

    Rectangle {
        anchors.centerIn: parent
        width: Theme.cardWidth
        height: Theme.hostCardHeight
        radius: Theme.radiusMd
        color: Theme.surface
        layer.enabled: true
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: Theme.shadowColor
            shadowHorizontalOffset: 0
            shadowVerticalOffset: 1
            shadowBlur: 0.5
            blurMax: 8
            autoPaddingEnabled: true
        }
    }

    HostView {
        anchors.centerIn: parent
        targetWindow: win
    }
}
