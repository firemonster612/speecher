// Opens a desktop capture grant and emits frames while the caller is watching.
#pragma once

#include <QImage>
#include <QObject>
#include <QRect>

#ifdef SPEECHER_WITH_PIPEWIRE
#include <QDBusMessage>
#include <memory>
#endif

namespace speecher {

class LearningCapture final : public QObject {
    Q_OBJECT

public:
    explicit LearningCapture(QObject *parent = nullptr);
    ~LearningCapture() override;

    void connectSource(bool monitor = false);
    void disconnectSource();
    bool connected() const;
    void setWatching(bool watching);

    // The monitor's rectangle in compositor coordinates, or empty if unknown.
    QRect sourceGeometry() const;

signals:
    void ready();
    void disconnected();
    void failed(const QString &safeReason);
    void frame(const QImage &image);

#ifdef SPEECHER_WITH_PIPEWIRE
private slots:
    void handleSessionClosed(const QDBusMessage &message);

private:
    struct Session;
    std::unique_ptr<Session> m_session;

    void dispatchPipeWire();
    void fail(const QString &safeReason);
#endif
};

} // namespace speecher
