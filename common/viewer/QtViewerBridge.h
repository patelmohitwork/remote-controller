#pragma once
#include <QEvent>
#include <QKeyEvent>
#include <QObject>
#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <functional>

namespace rc::qtui {

class LauncherBridge : public QObject {
    Q_OBJECT
public:
    explicit LauncherBridge(QObject* parent = nullptr) : QObject(parent) {}

    std::function<void(const QString&, const QString&, const QString&, int)> onConnect;
    std::function<void()> onPaste;

public slots:
    void connectHost(const QString& address, const QString& port, const QString& password, int videoMode) {
        if (onConnect) onConnect(address, port, password, videoMode);
    }
    void pasteAddress() {
        if (onPaste) onPaste();
    }
};

class ViewerBridge : public QObject {
    Q_OBJECT
public:
    explicit ViewerBridge(QObject* parent = nullptr) : QObject(parent) {}

    std::function<void()> onFiles;
    std::function<void()> onDisconnect;
    std::function<void(const QString&)> onChatSent;
    std::function<void(int, int, int, int)> onMouse;
    std::function<void()> onFrameDrawn;
    std::function<void(int, bool)> onKey;

public slots:
    void openFiles() {
        if (onFiles) onFiles();
    }
    void disconnectSession() {
        if (onDisconnect) onDisconnect();
    }
    void sendChat(const QString& text) {
        if (onChatSent) onChatSent(text);
    }
    void remoteMouse(int mouseType, int imgX, int imgY, int scrollDelta) {
        if (onMouse) onMouse(mouseType, imgX, imgY, scrollDelta);
    }
    void frameDrawn() {
        if (onFrameDrawn) onFrameDrawn();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if ((event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) && onKey) {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (!ke->isAutoRepeat()) {
                const int key = ke->key();
                if (key == Qt::Key_F8 || key == Qt::Key_F11 || key == Qt::Key_Escape) {
                    return false;
                }
                if (auto* win = qobject_cast<QQuickWindow*>(watched)) {
                    if (QQuickItem* focused = win->activeFocusItem()) {
                        const QString cls = QString::fromLatin1(focused->metaObject()->className());
                        if (cls.contains(QStringLiteral("TextInput")) || cls.contains(QStringLiteral("TextField")) ||
                            cls.contains(QStringLiteral("TextEdit"))) {
                            return false;
                        }
                    }
                }
                const int vk = static_cast<int>(ke->nativeVirtualKey());
                if (vk > 0 && vk < 256) {
                    onKey(vk, event->type() == QEvent::KeyPress);
                    return true;
                }
            }
        }
        return false;
    }
};

} // namespace rc::qtui
