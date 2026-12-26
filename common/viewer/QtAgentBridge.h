#pragma once
#include <QObject>
#include <QString>
#include <functional>

namespace rc::qtui {

class AgentBridge : public QObject {
    Q_OBJECT
public:
    explicit AgentBridge(QObject* parent = nullptr) : QObject(parent) {}

    std::function<void(const QString&, const QString&, int, int)> onStartStop;
    std::function<void()> onDisconnect;
    std::function<void()> onRefresh;
    std::function<void(const QString&)> onCopyIp;
    std::function<void()> onOpenFiles;
    std::function<void()> onOpenChat;
    std::function<void(const QString&)> onSendChat;

public slots:
    void startStop(const QString& port, const QString& passwordOrIp, int qualityIndex, int monitorIndex) {
        if (onStartStop) onStartStop(port, passwordOrIp, qualityIndex, monitorIndex);
    }
    void disconnectViewer() {
        if (onDisconnect) onDisconnect();
    }
    void refresh() {
        if (onRefresh) onRefresh();
    }
    void copyIp(const QString& ip) {
        if (onCopyIp) onCopyIp(ip);
    }
    void openReceivedFiles() {
        if (onOpenFiles) onOpenFiles();
    }
    void openChat() {
        if (onOpenChat) onOpenChat();
    }
    void sendChat(const QString& text) {
        if (onSendChat) onSendChat(text);
    }
};

} // namespace rc::qtui
