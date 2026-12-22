#include "dictation/ScreenshotContext.h"

#include <QDebug>
#include <QPointer>

namespace speecher {

void ScreenshotContext::setProvider(ScreenshotContextProvider *provider)
{
    if (m_provider == provider) {
        return;
    }
    clear();
    if (m_provider) {
        disconnect(m_provider, nullptr, this, nullptr);
    }
    m_provider = provider;
    if (!m_provider) {
        return;
    }
    connect(m_provider, &ScreenshotContextProvider::captured, this,
            [this](const QByteArray &data, const QString &mediaType) {
                if (!m_wanted) {
                    return;
                }
                m_data = data;
                m_mediaType = mediaType;
                qInfo() << "screenshot context captured bytes=" << data.size();
            });
    connect(m_provider, &ScreenshotContextProvider::failed, this, [this](const QString &message) {
        if (m_wanted) {
            qInfo().noquote() << "screenshot context omitted reason=" + message;
        }
    });
}

std::function<void(RefinementContext &)> ScreenshotContext::capture()
{
    m_wanted = ++m_captures;
    const quint64 capture = m_wanted;
    m_provider->capture();
    return [screenshot = QPointer<ScreenshotContext>(this), capture](RefinementContext &context) {
        if (screenshot && screenshot->m_wanted == capture) {
            context.screenshotData = screenshot->m_data;
            context.screenshotMediaType = screenshot->m_mediaType;
        }
    };
}

void ScreenshotContext::clear()
{
    if (m_provider) {
        m_provider->cancel();
    }
    m_wanted = 0;
    m_data.clear();
    m_mediaType.clear();
}

} // namespace speecher
