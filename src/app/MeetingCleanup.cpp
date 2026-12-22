#include "app/MeetingCleanup.h"

#include "core/ProviderChain.h"
#include "core/RefinementRules.h"
#include "core/SettingsStore.h"
#include "providers/ProviderRegistry.h"
#include "providers/RefinementChain.h"
#include "recording/RecordingPresentation.h"

#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

// What a service takes at once: enough of the conversation to tell a misheard
// word by, and little enough for a slow model to answer in time.
constexpr qsizetype kMostChars = 4000;

QStringList wordsOf(const QString &text)
{
    static const QRegularExpression between(QStringLiteral("\\W+"), QRegularExpression::UseUnicodePropertiesOption);
    return text.toLower().split(between, Qt::SkipEmptyParts);
}

// Whether cleaned can be said's words cleaned up, and not an answer to them, a
// summary, or another line's. Too few words, or a language written without
// spaces, say nothing.
bool isStill(const QString &said, const QString &cleaned)
{
    const QStringList before = wordsOf(said);
    const QStringList after = wordsOf(cleaned);
    if (before.size() < 4) {
        return after.size() <= 2 * before.size() + 2;
    }
    const qsizetype kept = std::ranges::count_if(after, [&before](const QString &word) { return before.contains(word); });
    return 2 * kept >= after.size() && 4 * after.size() >= before.size();
}

} // namespace

MeetingCleanup::MeetingCleanup(SettingsStore &settings, ProviderRegistry &providers, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_providers(providers)
    , m_chain(new RefinementChain(providers, RefinementChain::Refiners::Fresh, this))
{
    connect(m_chain, &RefinementChain::attemptFailed, this,
            [this](const QString &, ProviderAttemptIssue::Stage, const ProviderFailure &failure) {
                m_lastFailure = failure.message;
            });
    connect(m_chain, &RefinementChain::completed, this, [this](const std::optional<QString> &reply) {
        m_chain->releaseRefiner();
        take(reply.value_or(QString()));
    });
    connect(m_chain, &RefinementChain::exhausted, this, [this] {
        m_chain->releaseRefiner();
        emit failed(m_lastFailure);
    });
}

void MeetingCleanup::start(const QList<HistoryLine> &lines)
{
    m_lines = lines;
    for (const HistoryLine &line : lines) {
        m_texts.append(line.text);
    }
    const AppSettings saved = m_settings.dictationSnapshot();
    DictationPlan plan = planRefinement(saved, recordingWritingProfile(saved));
    plan.profile.rules.removeIf([](const auto &rule) { return !ruleFitsMeetings(rule.key()); });
    m_plan = plan.settings;
    m_pipeline = TranscriptPipeline::prepare({}, plan, Target{}, plan.settings.speech.language);
    // Replacements are for what someone dictates, not for what others say.
    m_pipeline.activeBindingRules.clear();
    m_pipeline.refinementContext.bindingVocabulary.clear();
    m_pipeline.refinementContext.meeting = true;
    const QStringList chain = serviceChain(m_plan.refinement);
    if (chain.isEmpty()) {
        emit failed(QStringLiteral("No cleanup service is set up. Add one on Models."));
        return;
    }
    if (m_pipeline.refinementSettings.style == QStringLiteral("none")) {
        emit failed(QStringLiteral("The %1 profile's cleanup is None.").arg(m_pipeline.refinementContext.writingProfileName));
        return;
    }
    m_chain->begin(chain);
    next();
}

double MeetingCleanup::progress() const
{
    return m_lines.isEmpty() ? 0 : double(m_from) / double(m_lines.size());
}

void MeetingCleanup::next()
{
    m_from = m_to;
    QStringList numbered;
    for (qsizetype chars = 0; m_to < m_lines.size() && (numbered.isEmpty() || chars < kMostChars); ++m_to) {
        const HistoryLine &line = m_lines.at(m_to);
        if (line.text != recordingDictatingText()) {
            numbered.append(QStringLiteral("[%1] %2: %3").arg(m_to + 1).arg(line.speaker, line.text));
            chars += line.text.size();
        }
    }
    emit progressChanged();
    if (numbered.isEmpty()) {
        if (m_anyCame || !m_asked) {
            emit finished(m_texts);
        } else {
            emit failed(QStringLiteral("The cleanup service didn't answer with the meeting's lines."));
        }
        return;
    }
    m_asked = true;
    m_pipeline.refinementInput = numbered.join(QLatin1Char('\n'));
    m_chain->run(m_plan, m_pipeline);
}

void MeetingCleanup::take(const QString &reply)
{
    static const QRegularExpression numbered(QStringLiteral(R"(^\s*\[(\d+)\]\s*(.*)$)"));
    QMap<qsizetype, QString> came;
    qsizetype at = -1;
    for (const QString &text : reply.split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch match = numbered.match(text);
        at = match.hasMatch() ? match.captured(1).toLongLong() - 1 : at;
        came[at] += QLatin1Char(' ') + (match.hasMatch() ? match.captured(2) : text);
    }
    for (auto line = came.cbegin(); line != came.cend(); ++line) {
        if (line.key() < m_from || line.key() >= m_to) {
            continue;
        }
        const HistoryLine &said = m_lines.at(line.key());
        QString text = line.value().simplified();
        if (const QString name = said.speaker + QStringLiteral(": "); text.startsWith(name)) {
            text.remove(0, name.size());
        }
        const bool translates = !m_pipeline.refinementContext.outputLanguage.isEmpty();
        if (!text.isEmpty() && (translates || isStill(said.text, text))) {
            m_texts[line.key()] = text;
            m_anyCame = true;
        }
    }
    // Not from inside the chain's own signal.
    QMetaObject::invokeMethod(this, &MeetingCleanup::next, Qt::QueuedConnection);
}

} // namespace speecher
