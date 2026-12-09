#pragma once

#include "frontend/quick/host/QmlValues.h"

#include <QObject>
#include <QQmlEngine>
#include <QUrl>
#include <QVariantList>

namespace speecher {

class ApplicationController;

// The UI's LibraryLists: the Writing Profiles, the user's rules and the
// Vocabulary, as plain values read from and written through the daemon's
// SettingsStore. The Library singleton (Library.qml) builds on it and words
// it. Edits name a list by its property and an entry by its key there (see
// update). Core's WritingProfileEdits and VocabularyEdits make them and say
// why one is refused; this converts the records.
class QuickLibrary : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(LibraryLists)
    // { id, name, builtIn, cleanup, cleanupLevel, tone, language, speech,
    // speechModel, speechSkipped, refinement, refinementModel, rules,
    // changedRules }: the built-ins, then the user's in the order added.
    // cleanup is the stored choice, empty when following the default.
    // cleanupLevel is the level that resolves to.
    // An empty service or model follows its job's Service Order on Models.
    // rules is whether each rule, built-in or the user's, is on
    // for the profile, by id (core's ruleOn); changedRules counts the
    // built-in rules it switched away from its cleanup level's defaults.
    // speechSkipped says why core's planDictation passes over the profile's
    // own speech service for the Speech to text order: "language" where it
    // can't listen for the Spoken Language, "unavailable" where this build
    // lacks it; empty while the profile's service leads.
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY listsChanged)
    // The user's rules in their order: { id, name, instruction, everyProfile }.
    Q_PROPERTY(QVariantList rules READ rules NOTIFY listsChanged)
    // The built-in rules in core's order: { id, group (cleanup, formatting or
    // more) }. Library.qml words them by id.
    Q_PROPERTY(QVariantList builtInRules READ builtInRules CONSTANT)
    // The Vocabulary, spellings in the order the speech service is sent
    // them, then replacements in the order saved: { id, kind
    // (spelling or replacement), term (a spelling's term, a replacement's
    // phrase), replacement, keyTerm, context, profiles, apps, source (manual,
    // csv, legacy, import or learned), learned, enabled, uses, and what a
    // Learned Correction was learned from: confidence, evidence (how many
    // edits), learnedAtMs }. Empty profiles or apps are every one; an app is
    // an App's id ("app:…") or the application id a correction was learned in.
    Q_PROPERTY(QVariantList vocabulary READ vocabulary NOTIFY listsChanged)
    // How many key terms a speech service takes at most, and how many terms
    // refinement reads.
    Q_PROPERTY(int keyTermLimit READ keyTermLimit CONSTANT)
    Q_PROPERTY(int refinementTermLimit READ refinementTermLimit CONSTANT)
    // Whether the chosen speech service takes key terms, and how many of the
    // key terms it receives.
    Q_PROPERTY(bool speechTakesKeyTerms READ speechTakesKeyTerms NOTIFY listsChanged)
    Q_PROPERTY(int keyTermsSent READ keyTermsSent NOTIFY listsChanged)

public:
    // While one lives, the Library QML makes reads and saves through its
    // controller. The host keeps one for as long as it loads QML, as does a
    // test that loads a page.
    class ControllerScope {
    public:
        explicit ControllerScope(ApplicationController *controller);
        ~ControllerScope();
        Q_DISABLE_COPY_MOVE(ControllerScope)
    };

    // QML makes it as Library's base, on the controller of the live
    // ControllerScope.
    explicit QuickLibrary(QObject *parent = nullptr);
    explicit QuickLibrary(ApplicationController *controller, QObject *parent = nullptr);

    QVariantList profiles() const { return m_profiles; }
    QVariantList rules() const { return m_rules; }
    QVariantList builtInRules() const;
    QVariantList vocabulary() const { return m_vocabulary; }
    int keyTermLimit() const;
    int refinementTermLimit() const;
    bool speechTakesKeyTerms() const { return m_speechTakesKeyTerms; }
    int keyTermsSent() const { return m_keyTermsSent; }

    // An id for a profile or rule to add, starting with prefix
    // (custom_profile, custom_rule).
    Q_INVOKABLE QString newId(const QString &prefix) const;
    // Adds item to the list named (profiles, rules, vocabulary), with the
    // fields its records show; a profile or rule carries its newId. Returns why it was refused,
    // as EditRefusal says: blank, taken, incomplete, missing or builtIn, or
    // invalid for a field the records lack. Empty when saved.
    // A profile's rules field (rule id to on) switches its rules as
    // setProfileRule does, after its other fields, in the same save: one
    // refused saves none of it.
    Q_INVOKABLE QString add(const QString &list, const QVariantMap &item);
    // Changes the fields patch names on the entry `key` names in the list
    // named: its id. What the record does not show
    // stays. A profile's rules field switches its rules in the same save,
    // as add's does. Returns as add does; missing once the entry is gone.
    Q_INVOKABLE QString update(const QString &list, const QString &key, const QVariantMap &patch);
    // Removes the entry key names from rules (with every profile's switch
    // for it) or vocabulary. Returns the token undo takes to put it back, or
    // -1 when nothing was removed.
    Q_INVOKABLE int remove(const QString &list, const QString &key);
    // Removes one of the user's profiles, and saving it drops what named it:
    // Apps and App Types follow the wider place instead, and terms limited
    // to it lose the limit. No undo: the page asks first.
    Q_INVOKABLE void removeProfile(const QString &id);
    // Switches a rule on or off for a profile. Returns as add does: missing
    // for a profile or rule that is gone.
    Q_INVOKABLE QString setProfileRule(const QString &profile, const QString &rule, bool on);
    // Drops the profile's switches for built-in rules, so each is as its
    // cleanup level starts it. Returns as setProfileRule does.
    Q_INVOKABLE QString resetRules(const QString &profile);
    // Forgets the newest Learned Correction; returns the undo token, or -1.
    Q_INVOKABLE int undoLastCorrection();
    // Puts back what the removal with this token took, unless an entry by
    // its name was added since. Only the newest removal's token works, once:
    // the window's one toast offers only its Undo.
    Q_INVOKABLE void undo(int token);
    // Merges the terms of a CSV file, or adds the snippets of a JSON file
    // (by its .json name) the list would take. Returns { added, error }: how
    // many are new, and why the file could not be read or parsed, empty when
    // it could.
    Q_INVOKABLE QVariantMap importVocabulary(const QUrl &file);

signals:
    void listsChanged();

private:
    // Saves what edit makes of the current settings, when it returns true.
    bool save(const std::function<bool(AppSettings &)> &edit);
    void refresh();

    ApplicationController *m_controller;
    UndoSlot m_undo;
    QVariantList m_profiles;
    QVariantList m_rules;
    QVariantList m_vocabulary;
    bool m_speechTakesKeyTerms = false;
    int m_keyTermsSent = 0;
};

} // namespace speecher
