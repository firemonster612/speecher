#pragma once

#include "core/ServiceOrder.h"

#include <QByteArray>
#include <QList>
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

namespace speecher {

enum class AppCategory {
    Unknown,
    General,
    Terminal,
    Browser,
    Email,
    Office,
    CodeEditor,
    AiCoding,
};

// A Writing Profile is named by its id: one of these built-ins, or the id of
// a profile the user added, which starts with kCustomIdPrefix.
namespace WritingProfile {
inline const QString Work = QStringLiteral("work");
inline const QString Email = QStringLiteral("email");
inline const QString Personal = QStringLiteral("personal");
inline const QString AiCoding = QStringLiteral("ai_coding");
// What a meeting's transcript is cleaned up with.
inline const QString Meeting = QStringLiteral("meeting");
inline const QString Other = QStringLiteral("other");
} // namespace WritingProfile

// What every id the user's own App Types, rules and profiles get starts
// with, so none matches a built-in id.
inline const QString kCustomIdPrefix = QStringLiteral("custom_");

QString appCategoryName(AppCategory category);
AppCategory appCategoryFromName(const QString &name);
bool isBuiltInWritingProfile(const QString &id);
// The profile a stored id names: a built-in, the legacy "technical" as Work,
// or a custom profile's id. Anything else reads as Other.
QString writingProfileFromName(const QString &name);

struct WritingProfileSettings {
    QString profile = WritingProfile::Other;
    // Empty follows the default Cleanup Level.
    QString cleanupStrength{};
    QString tone = QStringLiteral("none");
    // The rules this profile switched away from their default, by rule id,
    // built-in rules and the user's alike (see ruleOn). Switching never stores
    // an entry equal to the default; one comes to equal it when its rule's "On
    // in every profile" changes, and keeps this profile's choice if that
    // changes back.
    QMap<QString, bool> rules{};
    // A custom profile's name. A built-in is called by its label.
    QString name{};
    // The language refinement writes in, by name, such as "Spanish". Empty
    // writes in the language that was spoken.
    QString outputLanguage{};
    // The speech and refinement service this profile tries first, ahead of
    // its job's Service Order on Models, with the model it asks of it;
    // nullopt follows the order. An empty model
    // is the order's entry's (see planDictation).
    std::optional<ServiceChoice> speechFirst{};
    std::optional<ServiceChoice> refinementFirst{};

    bool operator==(const WritingProfileSettings &other) const = default;
};

// A built-in's label or a custom profile's name, empty for an id `profiles`
// does not hold.
QString writingProfileLabel(const QString &id, const QList<WritingProfileSettings> &profiles);
// The id when `profiles` holds it, otherwise `fallback`: what a reference to a
// deleted profile becomes.
QString offeredWritingProfile(const QString &id,
                              const QList<WritingProfileSettings> &profiles,
                              const QString &fallback = WritingProfile::Other);

QList<WritingProfileSettings> defaultWritingProfileSettings();
WritingProfileSettings writingProfileSettingsFor(const QList<WritingProfileSettings> &settings,
                                                  const QString &profile);

// The built-in tones and cleanup levels, by stored id. "none" is no tone
// override, or no cleanup.
inline const QStringList kBuiltInTones{
    QStringLiteral("none"),        QStringLiteral("formal"),  QStringLiteral("casual"),
    QStringLiteral("very_casual"), QStringLiteral("excited"), QStringLiteral("gen_z")};
inline const QStringList kBuiltInCleanupLevels{
    QStringLiteral("none"), QStringLiteral("light_cleanup"), QStringLiteral("balanced"),
    QStringLiteral("strong_polish")};
inline const QString kDefaultCleanupLevel = QStringLiteral("balanced");

// A rule the user wrote. Refinement is told `instruction`, or `name` when the
// instruction is blank.
struct RefinementRule {
    QString id;
    // Required, and unique among the user's rules.
    QString name;
    QString instruction{};
    // On unless a profile turns it off; otherwise off unless one turns it on.
    bool everyProfile = false;

    bool operator==(const RefinementRule &other) const = default;
};

bool isDefaultCleanupLevel(const QString &level);
QString cleanupLevelOf(const WritingProfileSettings &profile, const QString &defaultLevel);

// The cleanup level refinement runs at. Translating is refinement, so None
// with an output language refines at Light, the level that stays closest to
// what was said.
QString refinedCleanupLevel(const QString &level, const QString &outputLanguage);

// How much text either side of the caret a capture records as nearby text.
inline constexpr int nearbyTextChars = 240;

struct Target {
    QString applicationId;
    QString applicationName{};
    QString processName{};
    QString windowTitle{};
    QString documentUrl{};
    QString controlName{};
    QString role{};
    QString toolkit{};
    QString nearbyTextBefore{};
    QString nearbyTextAfter{};
    QString selectedText{};
    QString fingerprint{};
    qint64 processId = 0;
    int caretOffset = -1;
    int selectionStart = -1;
    int selectionEnd = -1;
    AppCategory category = AppCategory::Unknown;
    bool accessible = false;
    // The control's text was read, so empty nearby text means the caret is at
    // that end of the field rather than that nothing could be read.
    // setNearbyText sets it.
    bool nearbyTextRead = false;
    bool secure = false;
    // The control can be typed into. Selected text in a page or a terminal's
    // output is no selection to edit; a platform that cannot tell leaves it
    // set.
    bool editable = true;
    bool terminalHost = false;
    bool aiCodingToolActive = false;
    // The compositor named this the active window when accessibility could not
    // identify it. Delivery trusts it as the focus target without an AT-SPI
    // match, so a terminal that never reaches the a11y bus still pastes.
    bool compositorActive = false;
    // The compositor's own handle for that window, when it has one. It is what
    // tells one window of a program from another, and survives a retitle.
    QString compositorWindowId{};

    bool hasIdentity() const;
    bool hasSelection() const;
    // Sets the nearby text from the control's whole text, either side of the
    // selection [start, end), which is the caret where the two meet, and
    // records that the text was read. Call it only with text that was.
    void setNearbyText(const QString &text, int start, int end);
};

struct RefinementContext {
    Target target;
    QString writingProfile = WritingProfile::Other;
    // What the prompt calls the profile: a built-in's label or a custom
    // profile's name. Empty names it by its id.
    QString writingProfileName;
    QString tone = QStringLiteral("none");
    // The spoken phrases of the replacements that apply, which refinement
    // must leave for the replacements to find.
    QStringList bindingVocabulary;
    // The text of each of the user's rules that is on, in their order.
    QStringList userRules;
    // The prompt sentence of each built-in rule the profile switched away from
    // its level's default (RefinementRules), in the rules' order.
    QStringList changedSteps;
    // The id of each built-in rule on for the profile at its level.
    QStringList builtInRulesOn;
    // The text is a prompt for a coding agent: the codingAgent rule.
    bool codingAgent = false;
    // The text is a meeting's lines, numbered, each under its speaker.
    bool meeting = false;
    // The writing profile's output language; empty keeps the spoken one.
    QString outputLanguage;
    // What a vocabulary term means and when it applies, by term, for the
    // terms that have a context.
    QHash<QString, QString> vocabularyContext;
    // The Spoken Language the speech provider that heard the dictation
    // listened for. English, or empty, adds no rule.
    QString spokenLanguage;
    // Replaces the built-in dictation rules when not blank.
    QString customSystemPrompt;
    bool includeNearbyText = true;
    bool editSelection = false;
    QByteArray screenshotData;
    QString screenshotMediaType;
    // JPEGs from the same observation, earliest first.
    QList<QByteArray> learningFrames;

    bool hasScreenshot() const
    {
        return !screenshotData.isEmpty() && !screenshotMediaType.isEmpty();
    }
};

} // namespace speecher
