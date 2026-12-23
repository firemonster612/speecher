#include "providers/LocalVoicePrinter.h"

#include "core/LocalModelCatalog.h"

#include <hex_cleanup.h>

#include <QDebug>
#include <QFuture>
#include <QPromise>
#include <QThreadPool>

#include <algorithm>
#include <mutex>
#include <utility>

namespace speecher {

// Loaded by the first print, off the main thread.
class LocalVoicePrinter::Model {
public:
    explicit Model(QString path)
        : m_path(std::move(path))
    {
    }

    std::optional<VoicePrint> print(const QByteArray &pcm)
    {
        std::call_once(m_load, [this] {
            char *error = nullptr;
            m_voices.reset(hex_voices_load(m_path.toUtf8().constData(), &error));
            if (!m_voices) {
                qWarning().noquote() << "voices can't be told apart: " + QString::fromUtf8(error);
            }
            hex_cleanup_free_string(error);
        });
        if (!m_voices) {
            return std::nullopt;
        }
        QList<float> samples(pcm.size() / 2);
        std::transform(reinterpret_cast<const qint16 *>(pcm.constData()),
                       reinterpret_cast<const qint16 *>(pcm.constData()) + samples.size(), samples.begin(),
                       [](qint16 sample) { return float(sample) / 32768.0F; });
        VoicePrint print{voiceModel().id, QList<float>(qsizetype(hex_voices_size(m_voices.get())))};
        if (hex_voices_embed(m_voices.get(), samples.constData(), size_t(samples.size()), print.values.data()) != 0) {
            return std::nullopt;
        }
        return print;
    }

private:
    const QString m_path;
    std::once_flag m_load;
    std::unique_ptr<HexVoices, decltype(&hex_voices_free)> m_voices{nullptr, hex_voices_free};
};

std::shared_ptr<LocalVoicePrinter::Model> LocalVoicePrinter::openModel(const QString &path)
{
    return std::make_shared<Model>(path);
}

LocalVoicePrinter::LocalVoicePrinter(std::shared_ptr<Model> model, QObject *parent)
    : VoicePrinter(parent)
    , m_model(std::move(model))
{
}

void LocalVoicePrinter::print(const QByteArray &pcm, std::function<void(const std::optional<VoicePrint> &)> done)
{
    const auto promise = std::make_shared<QPromise<std::optional<VoicePrint>>>();
    promise->future().then(this, std::move(done));
    promise->start();
    QThreadPool::globalInstance()->start([model = m_model, pcm, promise] {
        promise->addResult(model->print(pcm));
        promise->finish();
    });
}

} // namespace speecher
