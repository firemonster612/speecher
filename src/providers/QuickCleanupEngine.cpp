// Runs and unloads the ONNX tagger, and adapts it to TranscriptRefiner.
#include "providers/QuickCleanupEngine.h"

#include "core/LocalModelCatalog.h"
#include "core/ProviderReadiness.h"
#include "core/bindings/BindingMatcher.h"
#include "core/settings/SpokenLanguages.h"

#include <hex_cleanup.h>

#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

QString takeRustString(char *text)
{
    const std::unique_ptr<char, decltype(&hex_cleanup_free_string)> owned(text, hex_cleanup_free_string);
    return QString::fromUtf8(owned.get());
}

ProviderFailure notDownloaded()
{
    return {ProviderFailureKind::Unavailable, notDownloadedText(quickCleanupModel().name)};
}

} // namespace

const LocalModel &quickCleanupModel()
{
    static const LocalModel model = [] {
        LocalModel entry;
        entry.id = QStringLiteral("cleanup-tagger-3");
        entry.name = QStringLiteral("Quick cleanup");
        entry.fileName = entry.id + QStringLiteral(".zip");
        entry.sizeBytes = 26975342;
        entry.sha256 = QStringLiteral("e8e468e3e36b45a0c62f6aab136a49ecb0de451e43690f02bffe5303140c42ce");
        entry.downloadUrl = QStringLiteral("https://github.com/anomalyco/hex/releases/download/"
                                           "model-cleanup-tagger-3/HexCleanupTagger-3-onnx.zip");
        return entry;
    }();
    return model;
}

QString quickCleanupModelDirectory(const QString &modelsDirectory)
{
    return QDir(modelsDirectory).filePath(quickCleanupModel().id);
}

bool quickCleanupInstalled(const QString &modelDirectory)
{
    const QDir folder(modelDirectory);
    return QFileInfo(folder.filePath(QStringLiteral("cleanup_tagger_v3.int8.onnx"))).isFile()
        && QFileInfo(folder.filePath(QStringLiteral("runtime.json"))).isFile()
        && QFileInfo(folder.filePath(QStringLiteral("tokenizer.json"))).isFile();
}

QString installQuickCleanup(const QString &zipPath, const QString &modelDirectory)
{
    char *error = nullptr;
    const int status = hex_cleanup_install(zipPath.toUtf8().constData(), modelDirectory.toUtf8().constData(), &error);
    const QString message = takeRustString(error);
    return status == 0 ? QString() : (message.isEmpty() ? QStringLiteral("Could not install Quick cleanup.") : message);
}

class QuickCleanupEngine::Worker : public QObject {
public:
    explicit Worker(QString modelDirectory)
        : m_modelDirectory(std::move(modelDirectory))
        , m_idleTimer(new QTimer(this))
    {
        m_idleTimer->setSingleShot(true);
        connect(m_idleTimer, &QTimer::timeout, this, [this] { m_model.reset(); });
    }

    Result run(const QString &text, const Options &options)
    {
        if (!quickCleanupInstalled(m_modelDirectory)) {
            m_model.reset();
            return notDownloaded();
        }
        if (!m_model) {
            char *error = nullptr;
            m_model.reset(hex_cleanup_load(m_modelDirectory.toUtf8().constData(), &error));
            const QString message = takeRustString(error);
            if (!m_model) {
                return ProviderFailure{ProviderFailureKind::Unavailable, message};
            }
        }

        const int idleMs = idleUnloadMs(options.idleUnloadMinutes);
        m_idleTimer->stop();
        const Result result = clean(text, options);
        if (idleMs > 0) {
            m_idleTimer->start(idleMs);
        }
        return result;
    }

private:
    Result clean(const QString &text, const Options &options)
    {
        const auto containsNul = [](const QString &string) { return string.contains(QChar::Null); };
        if (containsNul(text) || std::any_of(options.protectedTerms.cbegin(), options.protectedTerms.cend(), containsNul)) {
            return ProviderFailure{ProviderFailureKind::Unavailable,
                                   QStringLiteral("Quick cleanup can't read text containing a null character.")};
        }

        QList<QByteArray> terms;
        terms.reserve(options.protectedTerms.size());
        for (const QString &term : options.protectedTerms) {
            terms.append(term.toUtf8());
        }
        QList<const char *> pointers;
        pointers.reserve(terms.size());
        for (const QByteArray &term : std::as_const(terms)) {
            pointers.append(term.constData());
        }
        // The 1000 ms inference deadline excludes the model load, which happens once per idle period.
        const HexCleanupOptions input{
            options.punctuated, options.removeFillers, options.writeDigits,
            pointers.constData(), static_cast<size_t>(pointers.size()), 1000,
        };
        char *error = nullptr;
        char *output = nullptr;
        const int status = hex_cleanup_run(m_model.get(), text.toUtf8().constData(), &input, &output, &error);
        const QString message = takeRustString(error);
        const QString cleaned = takeRustString(output);
        if (status != 0) {
            return ProviderFailure{ProviderFailureKind::Unavailable, message};
        }
        return cleaned;
    }

    QString m_modelDirectory;
    QTimer *m_idleTimer;
    std::unique_ptr<HexCleanup, decltype(&hex_cleanup_free)> m_model{nullptr, hex_cleanup_free};
};

QuickCleanupEngine::QuickCleanupEngine(QString modelDirectory)
    : m_modelDirectory(std::move(modelDirectory))
    , m_worker(new Worker(m_modelDirectory))
{
    m_thread.setObjectName(QStringLiteral("QuickCleanup"));
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
}

QuickCleanupEngine::~QuickCleanupEngine()
{
    m_thread.quit();
    m_thread.wait();
}

bool QuickCleanupEngine::isInstalled() const
{
    return !m_modelDirectory.isEmpty() && quickCleanupInstalled(m_modelDirectory);
}

void QuickCleanupEngine::run(const QString &text, const Options &options, Reply reply)
{
    QMetaObject::invokeMethod(m_worker, [this, text, options, reply = std::move(reply)]() mutable {
        Result result = m_worker->run(text, options);
        QMetaObject::invokeMethod(this, [reply = std::move(reply), result = std::move(result)]() mutable {
            reply(std::move(result));
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

QuickCleanupRefiner::QuickCleanupRefiner(std::shared_ptr<QuickCleanupRunner> engine, QObject *parent)
    : TranscriptRefiner(parent)
    , m_engine(std::move(engine))
{
}

std::optional<ProviderFailure> QuickCleanupRefiner::prepare(const RefinementSettings &, const AccountSettings &)
{
    return m_engine->isInstalled() ? std::nullopt : std::optional(notDownloaded());
}

std::optional<ProviderFailure> QuickCleanupRefiner::prepareForContext(const AppSettings &settings,
                                                                      const RefinementSettings &refinement,
                                                                      const RefinementContext &context)
{
    if (!context.learningFrames.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Quick cleanup cannot read screen learning images.")};
    }
    if (const auto failure = prepare(refinement, settings.accounts)) {
        return failure;
    }
    if (!quickCleanupSupportsSpokenLanguage(context.spokenLanguage)) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Quick cleanup only cleans up English.")};
    }
    if (!context.outputLanguage.isEmpty()) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Quick cleanup can't translate.")};
    }
    if (context.meeting) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Quick cleanup can't clean up meetings.")};
    }
    if (context.editSelection) {
        return ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("Quick cleanup can't edit a selection.")};
    }
    m_idleUnloadMinutes = settings.speech.local.idleUnloadMinutes;
    return std::nullopt;
}

void QuickCleanupRefiner::refine(const QString &rawTranscript,
                                 const QStringList &vocabulary,
                                 const RefinementContext &context,
                                 const RefinementSettings &,
                                 const AccountSettings &)
{
    if (!context.learningFrames.isEmpty()) {
        cancel();
        emit failed({ProviderFailureKind::Unavailable, QStringLiteral("Quick cleanup cannot read screen learning images.")});
        return;
    }
    const auto isPunctuation = [](QChar ch) { return QStringView(u".,?!").contains(ch); };
    const QuickCleanupRunner::Options options{
        .punctuated = std::any_of(rawTranscript.cbegin(), rawTranscript.cend(), isPunctuation),
        .removeFillers = context.builtInRulesOn.contains(QStringLiteral("fillers")),
        .writeDigits = context.builtInRulesOn.contains(QStringLiteral("digits")),
        .protectedTerms = vocabulary + BindingMatcher::placeholdersIn(rawTranscript),
        .idleUnloadMinutes = m_idleUnloadMinutes,
    };
    const auto generation = ++m_generation;
    m_engine->run(rawTranscript, options, [refiner = QPointer(this), generation](QuickCleanupRunner::Result result) {
        if (!refiner || refiner->m_generation != generation) {
            return;
        }
        if (const auto *failure = std::get_if<ProviderFailure>(&result)) {
            emit refiner->failed({ProviderFailureKind::Unavailable, failure->message});
        } else {
            emit refiner->completed(std::get<QString>(result));
        }
    });
}

void QuickCleanupRefiner::cancel()
{
    ++m_generation;
}

} // namespace speecher
