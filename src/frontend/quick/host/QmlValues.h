#pragma once

// Helpers the host's singletons share at the QML boundary: looking up a row
// of a table keyed by the id QML uses, an enum value's id and back, setting
// a member only when it changes, an optional number as QML's null, a
// Recording's line as QML reads it, saving an edit core may refuse with the
// refusal's name the pages word, and the one undo a window's toast offers.

#include "core/SettingsEdit.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryEntry.h"

#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <cstddef>
#include <optional>
#include <utility>

namespace speecher {

// The row whose id is id, or nullptr. Rows are any struct with a C string id.
template <typename Row, std::size_t count>
const Row *findRow(const Row (&rows)[count], const QString &id)
{
    for (const Row &row : rows) {
        if (id == QLatin1String(row.id)) {
            return &row;
        }
    }
    return nullptr;
}

// One entry of a table of the ids QML uses for an enum's values.
template <typename Value>
using IdPair = std::pair<Value, const char *>;

// The id the table gives value, or empty where it gives none.
template <typename Value, std::size_t count>
QString idOf(const IdPair<Value> (&ids)[count], Value value)
{
    for (const auto &[each, id] : ids) {
        if (each == value) {
            return QLatin1String(id);
        }
    }
    return {};
}

// The value the table gives id, or nothing for an id it lacks.
template <typename Value, std::size_t count>
std::optional<Value> valueOf(const IdPair<Value> (&ids)[count], const QString &id)
{
    for (const auto &[each, eachId] : ids) {
        if (id == QLatin1String(eachId)) {
            return each;
        }
    }
    return std::nullopt;
}

// Sets member to value; whether that changed it.
template <typename Member, typename Value>
bool assignIfChanged(Member &member, const Value &value)
{
    if (member == value) {
        return false;
    }
    member = value;
    return true;
}

// The number, or null where there is none, which QML reads as null rather
// than undefined.
template <typename Number>
QVariant optionalNumber(const std::optional<Number> &value)
{
    return value ? QVariant::fromValue(*value) : QVariant::fromValue(nullptr);
}

// A Recording's line as QML reads it: { atMs, speaker, text }.
inline QVariantMap lineRecord(const HistoryLine &line)
{
    return {{QStringLiteral("atMs"), line.atMs},
            {QStringLiteral("speaker"), line.speaker},
            {QStringLiteral("text"), line.text}};
}

// What QML reads for a record it handed over that the list can't take.
inline const QString invalidRecord = QStringLiteral("invalid");

// Each refusal as the pages' refusal wording keys it; saved has none.
inline constexpr IdPair<EditRefusal> refusalIds[]{
    {EditRefusal::Blank, "blank"},     {EditRefusal::Taken, "taken"},     {EditRefusal::Incomplete, "incomplete"},
    {EditRefusal::Missing, "missing"}, {EditRefusal::BuiltIn, "builtIn"},
};

// Saves what edit makes of the settings when it refuses nothing, and names
// the refusal as refusalIds does: empty when saved.
inline QString saveUnlessRefused(SettingsStore &settings, const std::function<EditRefusal(AppSettings &)> &edit)
{
    EditRefusal refusal = EditRefusal::None;
    settings.edit([&](AppSettings &s) { return (refusal = edit(s)) == EditRefusal::None; });
    return idOf(refusalIds, refusal);
}

// The newest removal's undo. A window has one toast, which offers only the
// newest Undo, so keeping one forgets the one before, and its token works
// once.
class UndoSlot {
public:
    // Keeps undo and returns its token, or -1, keeping nothing, for no undo.
    int keep(const SettingsEdit &undo)
    {
        if (!undo) {
            return -1;
        }
        m_undo = undo;
        return ++m_last;
    }
    // The undo kept under token, which it then forgets; empty for an older
    // token or one taken already.
    SettingsEdit take(int token) { return token == m_last ? std::exchange(m_undo, {}) : SettingsEdit(); }

private:
    SettingsEdit m_undo;
    int m_last = -1;
};

} // namespace speecher
