// Coordinates screen sharing, post-paste observation and background analysis.
#include "app/ScreenLearning.h"

#include "core/SettingsStore.h"
#include "core/VocabularyScope.h"
#include "dictation/DictationPorts.h"
#include "platform/LearningCapture.h"
#include "providers/ProviderRegistry.h"
#include "providers/RefinementChain.h"
#include "providers/ScreenCorrections.h"

#ifdef Q_OS_LINUX
#include "platform/KWinActiveWindow.h"
#endif

#include <QProcess>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

bool allowed(const AppSettings &settings, const Target &target)
{
    if (!settings.correctionLearningEnabled || !settings.screenLearning.enabled
        || target.secure || target.hasSelection() || !target.hasIdentity()) return false;
    const auto &excluded = settings.screenLearning.excludedApps;
    return std::none_of(excluded.begin(), excluded.end(), [&](const QString &limit) {
        return appLimitMatches(limit, target, settings.apps);
    });
}

// The portal gives a window stream no portable window identifier. Check
// the paste in its first frame locally before handing anything to a provider.
void verifyWindow(QObject *owner, const QByteArray &jpeg, const QString &pasted, std::function<void()> verified)
{
    auto *reader = new QProcess(owner);
    reader->setStandardErrorFile(QProcess::nullDevice());
    QObject::connect(reader, &QProcess::errorOccurred, owner, [reader] { reader->deleteLater(); });
    QObject::connect(reader, &QProcess::finished, owner, [reader, pasted, verified](int code, QProcess::ExitStatus status) {
        reader->deleteLater();
        if (status == QProcess::NormalExit && code == 0
            && LearningFrames::showsPaste(QString::fromUtf8(reader->readAllStandardOutput()), pasted)) {
            verified();
        }
    });
    QTimer::singleShot(10000, reader, &QProcess::kill);
    reader->start(QStringLiteral("tesseract"), {QStringLiteral("stdin"), QStringLiteral("stdout"),
                                               QStringLiteral("--psm"), QStringLiteral("11")});
    reader->write(jpeg);
    reader->closeWriteChannel();
}

bool destinationChanged(const AppSettings &before, const AppSettings &after)
{
    const QString &provider = after.screenLearning.provider;
    if (provider != before.screenLearning.provider) return true;
    if (provider == u"local") return before.refinement.localRunner != after.refinement.localRunner;
    if (provider == u"endpoint") return before.refinement.server.baseUrl != after.refinement.server.baseUrl;
    const auto &a = before.accounts;
    const auto &b = after.accounts;
    if (provider == u"openai") {
        return a.openAiAuthMode != b.openAiAuthMode
            || (b.openAiAuthMode == OpenAiAuthMode::Cliproxy && a.cliproxyBaseUrl != b.cliproxyBaseUrl);
    }
    return a.anthropicAuthMode != b.anthropicAuthMode
        || (b.anthropicAuthMode == AnthropicAuthMode::Cliproxy && a.cliproxyBaseUrl != b.cliproxyBaseUrl);
}

void analyze(QObject *owner, SettingsStore &store, ProviderRegistry &providers, AppSettings settings,
             const Target &target, const QString &profile, const QString &text, const QList<QByteArray> &frames)
{
    const auto &options = settings.screenLearning;
    const auto &id = options.provider;
    auto *refiner = providers.createRefinementProvider(id, owner);
    if (!refiner) return;

    auto *chain = new RefinementChain([refiner](const QString &) { return refiner; }, refiner);
    settings.refinement.enabled = true;
    settings.refinement.services.order = {id};
    settings.refinement.services.choice(id) = {id, options.model, {}, options.effort};
    RefinementContext context;
    context.learningFrames = frames;
    const QStringList vocabulary = speechVocabulary(settings.vocabulary, {profile, target, settings.apps});
    auto accounts = std::make_shared<AccountSettings>(settings.accounts);
    QObject::connect(chain, &RefinementChain::secretsResolved, refiner, [accounts](const AppSettings &resolved) {
        *accounts = resolved.accounts;
    });
    QObject::connect(chain, &RefinementChain::ready, refiner, [=, &store] {
        if (!allowed(store.dictationSnapshot(), target)) {
            refiner->deleteLater();
            return;
        }
        refiner->refine(text, vocabulary, context, chain->currentSettings(), *accounts);
    });
    const auto failed = [refiner] {
        qWarning() << "Screen learning request failed";
        refiner->deleteLater();
    };
    QObject::connect(chain, &RefinementChain::exhausted, refiner, failed);
    QObject::connect(refiner, &TranscriptRefiner::failed, refiner, failed);
    QObject::connect(refiner, &TranscriptRefiner::completed, refiner, [&store, refiner, text, target](const QString &output) {
        refiner->deleteLater();
        if (!allowed(store.dictationSnapshot(), target)) return;
        for (const auto &edit : screenCorrections(output, text)) {
            store.recordCorrectionEvidence(edit, target.applicationId);
        }
    });
    chain->begin({id});
    chain->prepare(settings, settings.refinement, context);
}

} // namespace

ScreenLearning::ScreenLearning(SettingsStore &settings, ProviderRegistry &providers, TargetProvider &targets, QObject *parent)
    : QObject(parent), m_settings(settings), m_providers(providers), m_targets(targets),
      m_capture(new LearningCapture(this))
{
    const auto configure = [this](const AppSettings &saved) {
        m_targets.setCorrectionObservationEnabled(saved.correctionLearningEnabled && !saved.screenLearning.enabled);
    };
    configure(settings.dictationSnapshot());
    connect(&settings, &SettingsStore::snapshotApplied, this, [this, configure](const AppSettings &previous) {
        const auto saved = m_settings.dictationSnapshot();
        configure(saved);
        if (!saved.correctionLearningEnabled || !saved.screenLearning.enabled
            || destinationChanged(previous, saved)) {
            disconnectSource();
        } else if (watching() && !allowed(saved, m_target)) {
            cancel();
        }
    });
    connect(m_capture, &LearningCapture::ready, this, [this] {
        m_requests = new QObject(this);
        emit changed();
    });
    connect(m_capture, &LearningCapture::disconnected, this, &ScreenLearning::reset);
    connect(m_capture, &LearningCapture::failed, this, [this](const QString &reason) {
        qWarning().noquote() << reason;
        reset();
    });
    connect(m_capture, &LearningCapture::frame, this, [this](const QImage &frame) {
        if (!watching()) return;
        m_pending = frame;
        checkFocus();
    });
    m_focus.setInterval(500);
    m_deadline.setSingleShot(true);
    connect(&m_focus, &QTimer::timeout, this, &ScreenLearning::checkFocus);
    connect(&m_deadline, &QTimer::timeout, this, &ScreenLearning::finish);
}

bool ScreenLearning::available() const
{
#ifdef SPEECHER_WITH_PIPEWIRE
    return true;
#else
    return false;
#endif
}

bool ScreenLearning::connected() const { return m_capture->connected(); }
bool ScreenLearning::watching() const { return m_focus.isActive(); }

void ScreenLearning::connectSource(bool monitor)
{
    const auto saved = m_settings.dictationSnapshot();
    if (!available() || !saved.correctionLearningEnabled || !saved.screenLearning.enabled) return;
    disconnectSource();
    m_monitor = monitor;
    m_capture->connectSource(monitor);
}

void ScreenLearning::disconnectSource()
{
    m_capture->disconnectSource();
}

void ScreenLearning::reset()
{
    cancel();
    delete std::exchange(m_requests, nullptr);
    emit changed();
}

void ScreenLearning::observe(const Target &target, const QString &text, const QString &profile)
{
    if (!connected() || text.trimmed().isEmpty()) return;
    const auto saved = m_settings.dictationSnapshot();
    if (!allowed(saved, target)) return;
    finish();
    m_target = target;
    m_pasted = text;
    m_profile = profile;
    m_deadline.start(saved.screenLearning.seconds * 1000);
    m_focus.start();
    if (!m_monitor) {
        m_capture->setWatching(true);
    } else {
#ifdef Q_OS_LINUX
        if (!m_monitorGuard) {
            m_monitorGuard = new KWinWindowGuard(this);
            connect(m_monitorGuard, &KWinWindowGuard::armed, this, [this](const QRect &bounds) {
                if (!m_frames.confirmWindow(bounds)) {
                    cancel();
                    return;
                }
                m_monitorArmed = true;
                checkFocus();
            });
            // Keep only frames that passed their own focus check before the
            // change. finish() drops the pending frame and in-flight probe.
            connect(m_monitorGuard, &KWinWindowGuard::invalidated, this, &ScreenLearning::finish);
        }
        m_monitorGuard->start(target.compositorWindowId, target.processId);
#else
        cancel();
#endif
    }
    if (watching()) emit changed();
}

void ScreenLearning::checkFocus()
{
    if (m_checking || !watching() || (m_monitor && !m_monitorArmed)) return;
    m_checking = true;
    const QImage frame = std::exchange(m_pending, {});
    m_targets.observationFocus(m_target, this, [this, generation = m_generation, frame](bool same, QRect bounds) {
        if (generation != m_generation) return;
        m_checking = false;
        if (!same || (m_monitor && !m_frames.confirmWindow(bounds))) {
            finish();
            return;
        }
        if (m_monitor && frame.isNull()) {
            // Start the paused stream after both the guard and the focus probe.
            // Later idle probes check focus and geometry.
            m_capture->setWatching(true);
        } else if (m_monitor) {
            m_frames.sampleMonitor(frame, m_capture->sourceGeometry());
        } else if (!frame.isNull()) {
            m_frames.sample(frame);
        }
        if (!m_pending.isNull()) checkFocus();
    });
}

void ScreenLearning::finish()
{
    if (!watching()) return;
    const auto images = m_frames.take();
    const auto send = [this, images, target = m_target, profile = m_profile, text = m_pasted] {
        const auto saved = m_settings.dictationSnapshot();
        if (connected() && allowed(saved, target)) {
            analyze(m_requests, m_settings, m_providers, saved, target, profile, text, images);
        }
    };
    if (!images.isEmpty() && connected()) {
        if (m_monitor) send();
        else verifyWindow(m_requests, images.first(), m_pasted, send);
    }
    cancel();
}

void ScreenLearning::cancel()
{
    if (!watching()) return;
    ++m_generation;
    m_checking = false;
    m_focus.stop();
    m_deadline.stop();
    m_capture->setWatching(false);
#ifdef Q_OS_LINUX
    if (m_monitorGuard) m_monitorGuard->stop();
#endif
    m_monitorArmed = false;
    m_pending = {};
    m_frames = {};
    m_pasted.clear();
    m_profile.clear();
    m_target = {};
    emit changed();
}

} // namespace speecher
