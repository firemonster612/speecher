#include "core/settings/CorrectionSettingsCodec.h"
#include "core/VocabularyScope.h"
#include "core/settings/AppsSettingsCodec.h"
#include "core/settings/SettingsKeys.h"
#include "core/settings/VocabularySettingsCodec.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>
#include <utility>

namespace speecher::CorrectionSettingsCodec {
namespace {

constexpr double minimumSpellingConfidence = 0.65;
constexpr double immediateSpellingConfidence = 0.9;
constexpr qsizetype maxPendingEvidence = 128;
constexpr qsizetype maxEvidenceLength = 64;
constexpr int editsToLearnSpelling = 2;
constexpr int editsToLearnReplacement = 3;

struct PendingEvidence {
    QString original;
    QString corrected;
    QString applicationId;
    int spellingCount = 0;
    int replacementCount = 0;
    qint64 lastObservedAtMs = 0;
    double confidence = 0.0;
};

QList<PendingEvidence> loadPending(const QSettings &settings)
{
    const QJsonDocument document = QJsonDocument::fromJson(
        settings.value(SettingsKeys::CorrectionEvidence, QByteArray()).toByteArray());
    QList<PendingEvidence> evidence;
    for (const QJsonValue &value : document.array()) {
        const QJsonObject object = value.toObject();
        PendingEvidence item;
        item.original = object.value(QStringLiteral("original")).toString();
        item.corrected = object.value(QStringLiteral("corrected")).toString();
        item.applicationId = object.value(QStringLiteral("applicationId")).toString();
        item.spellingCount = qBound(0, object.value(QStringLiteral("count")).toInt(), editsToLearnSpelling - 1);
        item.replacementCount = qBound(0, object.value(QStringLiteral("replacementCount")).toInt(),
                                       editsToLearnReplacement - 1);
        item.lastObservedAtMs = qint64(object.value(QStringLiteral("lastObservedAtMs")).toDouble());
        item.confidence = object.value(QStringLiteral("confidence")).toDouble();
        if (!item.original.isEmpty() && !item.corrected.isEmpty()
            && (item.spellingCount > 0 || item.replacementCount > 0)) {
            evidence.append(item);
        }
    }
    return evidence;
}

void storePending(QSettings &settings, QList<PendingEvidence> evidence)
{
    if (evidence.size() > maxPendingEvidence) {
        std::stable_sort(evidence.begin(), evidence.end(), [](const PendingEvidence &left, const PendingEvidence &right) {
            return left.lastObservedAtMs > right.lastObservedAtMs;
        });
        evidence.resize(maxPendingEvidence);
    }
    QJsonArray array;
    for (const PendingEvidence &item : evidence) {
        array.append(QJsonObject{
            {QStringLiteral("original"), item.original},
            {QStringLiteral("corrected"), item.corrected},
            {QStringLiteral("applicationId"), item.applicationId},
            {QStringLiteral("count"), item.spellingCount},
            {QStringLiteral("replacementCount"), item.replacementCount},
            {QStringLiteral("lastObservedAtMs"), double(item.lastObservedAtMs)},
            {QStringLiteral("confidence"), item.confidence},
        });
    }
    settings.setValue(SettingsKeys::CorrectionEvidence,
                      QJsonDocument(array).toJson(QJsonDocument::Compact));
}

bool sameText(const QString &left, const QString &right)
{
    return left.compare(right, Qt::CaseInsensitive) == 0;
}

QString spellingKey(const QString &term)
{
    QString key = term.normalized(QString::NormalizationForm_C).toCaseFolded();
    key.removeIf([](QChar character) { return character.isSpace(); });
    if (key.endsWith(u"'s") || key.endsWith(u"’s")) {
        key.chop(2);
    }
    return key;
}

bool oneLetterEdit(QStringView left, QStringView right)
{
    if (left.size() > right.size()) {
        std::swap(left, right);
    }
    constexpr qsizetype minTypoLength = 6;
    const auto letter = [](QChar character) { return character.isLetter(); };
    if (left.size() < minTypoLength || right.size() - left.size() > 1
        || !std::all_of(left.begin(), left.end(), letter) || !std::all_of(right.begin(), right.end(), letter)) {
        return false;
    }
    const qsizetype first = std::mismatch(left.begin(), left.end(), right.begin()).first - left.begin();
    if (left.size() != right.size()) {
        return left.sliced(first) == right.sliced(first + 1);
    }
    if (first == left.size()) {
        return false;
    }
    return left.sliced(first + 1) == right.sliced(first + 1)
        || (first + 1 < left.size() && left.at(first) == right.at(first + 1)
            && left.at(first + 1) == right.at(first) && left.sliced(first + 2) == right.sliced(first + 2));
}

bool similarSpelling(const QString &key, const QString &term)
{
    const QString otherKey = spellingKey(term);
    if (key == otherKey || oneLetterEdit(key, otherKey)) return true;

    // For short names, suppress an extra repeated letter only. A single
    // different letter can easily name a different tool or person.
    QStringView shorter(key), longer(otherKey);
    if (shorter.size() > longer.size()) std::swap(shorter, longer);
    if (shorter.size() < 3 || longer.size() != shorter.size() + 1) return false;
    const auto at = std::mismatch(shorter.begin(), shorter.end(), longer.begin()).first - shorter.begin();
    return at > 0 && longer[at].isLetter() && longer[at] == longer[at - 1]
        && shorter.sliced(at) == longer.sliced(at + 1);
}

bool mayApplyInApp(const VocabularyEntry &rule, const QString &application)
{
    return rule.apps.isEmpty() || std::any_of(rule.apps.cbegin(), rule.apps.cend(), [&](const QString &limit) {
        return limit.startsWith(u"app:") || sameText(limit, application);
    });
}

void observe(VocabularyEntry &entry, int count, double confidence, qint64 now)
{
    entry.evidenceCount += count;
    entry.confidence = std::max(entry.confidence, confidence);
    entry.lastObservedAtMs = now;
}

VocabularyEntry learnedEntry(const QString &term, qint64 now)
{
    VocabularyEntry entry{term};
    entry.source = QStringLiteral("learned");
    entry.createdAtMs = now;
    return entry;
}

QList<VocabularyEntry> learnFromPending(QSettings &settings, PendingEvidence current)
{
    QList<PendingEvidence> pending = loadPending(settings);
    const bool trackSpelling = current.spellingCount > 0;
    const bool trackReplacement = current.replacementCount > 0;
    int spellingCount = current.spellingCount;
    double spellingConfidence = current.confidence;
    bool pendingChanged = false;
    for (PendingEvidence &item : pending) {
        const bool samePhrase = sameText(item.original, current.original);
        const bool sameApp = sameText(item.applicationId, current.applicationId);
        if (samePhrase && item.spellingCount > 0 && sameText(item.corrected, current.corrected)) {
            spellingCount += item.spellingCount;
            spellingConfidence = std::max(spellingConfidence, item.confidence);
        }
        if (samePhrase && sameApp && item.replacementCount > 0) {
            if (trackReplacement && item.corrected == current.corrected) {
                current.replacementCount += item.replacementCount;
                current.confidence = std::max(current.confidence, item.confidence);
            }
            item.replacementCount = 0;
            pendingChanged = true;
        }
    }

    QList<VocabularyEntry> learnedEntries;
    const bool learnedSpelling = trackSpelling
        && (spellingConfidence >= immediateSpellingConfidence || spellingCount >= editsToLearnSpelling);
    if (learnedSpelling) {
        auto learned = learnedEntry(current.corrected, current.lastObservedAtMs);
        observe(learned, spellingCount, spellingConfidence, current.lastObservedAtMs);
        learnedEntries.prepend(learned);
    }
    if (!trackSpelling || learnedSpelling) {
        current.spellingCount = 0;
        for (PendingEvidence &item : pending) {
            if (item.spellingCount > 0 && sameText(item.corrected, current.corrected)) {
                item.spellingCount = 0;
                pendingChanged = true;
            }
        }
    }
    if (current.replacementCount >= editsToLearnReplacement) {
        auto learned = learnedEntry(current.original, current.lastObservedAtMs);
        learned.replacement = current.corrected;
        learned.apps = {current.applicationId};
        observe(learned, current.replacementCount, current.confidence, current.lastObservedAtMs);
        learnedEntries.prepend(learned);
        current.replacementCount = 0;
    }
    if (current.spellingCount > 0 || current.replacementCount > 0) {
        pending.prepend(current);
        pendingChanged = true;
    }
    if (pendingChanged) {
        pending.removeIf([](const PendingEvidence &item) {
            return item.spellingCount == 0 && item.replacementCount == 0;
        });
        storePending(settings, std::move(pending));
    }
    return learnedEntries;
}

} // namespace

bool learningEnabled(const QSettings &settings)
{
    return settings.value(SettingsKeys::CorrectionLearningEnabled, true).toBool();
}

void storeLearningEnabled(QSettings &settings, bool value)
{
    settings.setValue(SettingsKeys::CorrectionLearningEnabled, value);
}

bool recordEvidence(QSettings &settings,
                    const CorrectionEvidence &evidence,
                    const QString &applicationId)
{
    const QString original = evidence.original.simplified();
    const QString corrected = evidence.corrected.simplified();
    const QString application = applicationId.trimmed();
    if (original.isEmpty() || corrected.isEmpty() || original == corrected
        || original.size() > maxEvidenceLength || corrected.size() > maxEvidenceLength
        || !std::isfinite(evidence.confidence) || evidence.confidence > 1.0
        || evidence.confidence < minimumSpellingConfidence) {
        return false;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString phrase = BindingProcessor::normalizedPhrase(original);
    if (phrase.isEmpty() || BindingProcessor::normalizedPhrase(corrected).isEmpty()) {
        return false;
    }

    const QString key = spellingKey(corrected);
    QList<VocabularyEntry> entries = VocabularySettingsCodec::load(settings);
    VocabularyEntry *spelling = nullptr;
    bool hasLearnedReplacement = false;
    bool hasCompetingRule = false;
    bool changed = false;
    for (VocabularyEntry &entry : entries) {
        if (!entry.isReplacement()) {
            if (similarSpelling(key, entry.term) && (!spelling || sameText(entry.term, corrected))) {
                spelling = &entry;
            }
            continue;
        }
        if (entry.isLearned() && similarSpelling(key, entry.replacement)) {
            hasLearnedReplacement = true;
        }
        if (BindingProcessor::normalizedPhrase(entry.term) != phrase || !mayApplyInApp(entry, application)) {
            continue;
        }
        hasCompetingRule = true;
        if (!entry.isLearned() || !entry.enabled || !sameText(entry.replacement, corrected)) {
            continue;
        }
        Target target;
        target.applicationId = application;
        const AppsSettings apps = AppsSettingsCodec::load(settings);
        if (entry.apps.isEmpty() || std::any_of(entry.apps.cbegin(), entry.apps.cend(), [&](const QString &limit) {
                return appLimitMatches(limit, target, apps);
            })) {
            observe(entry, 1, evidence.confidence, now);
            changed = true;
        }
    }
    if (spelling && spelling->isLearned() && spelling->enabled && sameText(spelling->term, corrected)) {
        observe(*spelling, 1, evidence.confidence, now);
        changed = true;
    }

    const bool trackSpelling = !spelling && !hasLearnedReplacement;
    const bool trackReplacement = evidence.allowReplacement && !application.isEmpty()
        && !application.startsWith(u"app:") && !hasCompetingRule
        && (trackSpelling || (spelling && spelling->enabled && spelling->term == corrected))
        && oneLetterEdit(original.toCaseFolded(), corrected.toCaseFolded());
    const PendingEvidence current{original, corrected, application, trackSpelling ? 1 : 0,
                                  trackReplacement ? 1 : 0, now, evidence.confidence};
    const auto learned = learnFromPending(settings, current);
    if (!changed && learned.isEmpty()) {
        return false;
    }
    VocabularySettingsCodec::store(settings, learned + entries);
    return true;
}

} // namespace speecher::CorrectionSettingsCodec
