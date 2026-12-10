// Runs the installed Quick cleanup tagger on a shared worker thread.
#pragma once

#include "providers/TranscriptRefiner.h"

#include <QThread>
#include <QUrl>

#include <functional>
#include <memory>
#include <variant>

namespace speecher {

struct LocalModel;

const LocalModel &quickCleanupModel();
QUrl quickCleanupDownloadUrl();
QString quickCleanupModelDirectory(const QString &modelsDirectory);
bool quickCleanupInstalled(const QString &modelDirectory);
QString installQuickCleanup(const QString &zipPath, const QString &modelDirectory);

class QuickCleanupRunner {
public:
    struct Options {
        bool punctuated = false;
        bool removeFillers = false;
        bool writeDigits = false;
        QStringList protectedTerms;
        int idleUnloadMinutes = LocalSpeechSettings{}.idleUnloadMinutes;
    };
    using Result = std::variant<QString, ProviderFailure>;
    using Reply = std::function<void(Result)>;

    virtual ~QuickCleanupRunner() = default;
    virtual bool isInstalled() const = 0;
    // The reply runs on the thread that called run().
    virtual void run(const QString &text, const Options &options, Reply reply) = 0;
};

class QuickCleanupEngine final : public QObject, public QuickCleanupRunner {
public:
    explicit QuickCleanupEngine(QString modelDirectory);
    ~QuickCleanupEngine() override;

    bool isInstalled() const override;
    void run(const QString &text, const Options &options, Reply reply) override;

private:
    class Worker;
    QString m_modelDirectory;
    QThread m_thread;
    Worker *m_worker = nullptr;
};

class QuickCleanupRefiner final : public TranscriptRefiner {
public:
    explicit QuickCleanupRefiner(std::shared_ptr<QuickCleanupRunner> engine, QObject *parent = nullptr);

    std::optional<ProviderFailure> prepare(const RefinementSettings &settings,
                                           const AccountSettings &accounts) override;
    std::optional<ProviderFailure> prepareForContext(const AppSettings &settings,
                                                     const RefinementSettings &refinement,
                                                     const RefinementContext &context) override;
    void refine(const QString &rawTranscript,
                const QStringList &vocabulary,
                const RefinementContext &context,
                const RefinementSettings &settings,
                const AccountSettings &accounts) override;
    void cancel() override;

private:
    std::shared_ptr<QuickCleanupRunner> m_engine;
    quint64 m_generation = 0;
    int m_idleUnloadMinutes = LocalSpeechSettings{}.idleUnloadMinutes;
};

} // namespace speecher
