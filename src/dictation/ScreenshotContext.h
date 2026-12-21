#pragma once

#include "dictation/DictationPorts.h"
#include "providers/TranscriptRefiner.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>

namespace speecher {

// The screenshot a Dictation Session gives refinement as context: the last one
// asked for, until it is cleared. One that arrives after that is dropped.
class ScreenshotContext : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // Where screenshots come from; none takes none.
    void setProvider(ScreenshotContextProvider *provider);
    bool available() const { return m_provider; }
    // Asks for one. The result gives it to a refinement's context, or does
    // nothing before it arrives and once it is cleared.
    std::function<void(RefinementContext &)> capture();
    void clear();
    const QByteArray &data() const { return m_data; }
    const QString &mediaType() const { return m_mediaType; }

private:
    ScreenshotContextProvider *m_provider = nullptr;
    QByteArray m_data;
    QString m_mediaType;
    // The capture whose screenshot is wanted, 0 for none.
    quint64 m_wanted = 0;
    quint64 m_captures = 0;
};

} // namespace speecher
