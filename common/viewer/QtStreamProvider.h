#pragma once
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

namespace rc::qtui {

// Thread-safe in-process image provider delivering decoded BGRA/RGB32 video frames straight to QML Image.
class StreamImageProvider : public QQuickImageProvider {
public:
    StreamImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

    void setFrame(const QImage& img) {
        QMutexLocker lock(&mutex_);
        frame_ = img;
    }

    void clear() {
        QMutexLocker lock(&mutex_);
        frame_ = QImage();
    }

    QImage requestImage(const QString& /*id*/, QSize* size, const QSize& requestedSize) override {
        QMutexLocker lock(&mutex_);
        if (frame_.isNull()) {
            if (size) *size = QSize(0, 0);
            return QImage();
        }
        if (size) *size = frame_.size();
        if (requestedSize.isValid() && !requestedSize.isEmpty()) {
            return frame_.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        return frame_;
    }

private:
    QMutex mutex_;
    QImage frame_;
};

} // namespace rc::qtui
