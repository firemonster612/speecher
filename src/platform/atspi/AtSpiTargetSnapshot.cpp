#include "platform/atspi/AtSpiTargetSnapshot.h"

#include "core/Apps.h"
#include "platform/TargetProcess.h"
#include "platform/atspi/AtSpiFocus.h"

#include <QCryptographicHash>

namespace speecher::atspi {

const Target &TargetSnapshot::target() const { return m_target; }

bool TargetSnapshot::valid() const
{
    return bool(m_accessible);
}

#ifdef SPEECHER_WITH_ATSPI
namespace {

// Whether the control takes typing. Qt marks a read-only field editable and
// read-only both, and it still offers the editable-text interface.
bool takesTyping(AtspiAccessible *object)
{
    return hasState(object, ATSPI_STATE_EDITABLE) && !hasState(object, ATSPI_STATE_READ_ONLY);
}

QString accessibleAttribute(AtspiAccessible *object, const QList<QByteArray> &keys)
{
    GError *error = nullptr;
    GHashTable *attributes = atspi_accessible_get_attributes(object, &error);
    clearError(&error);
    if (!attributes) return {};
    QString result;
    for (const QByteArray &key : keys) {
        if (const auto *value = static_cast<const char *>(g_hash_table_lookup(attributes, key.constData()))) {
            result = QString::fromUtf8(value).trimmed();
            if (!result.isEmpty()) break;
        }
    }
    g_hash_table_unref(attributes);
    return result;
}

void populateAncestorContext(Target *target, AtspiAccessible *focused, ForeignProcesses &foreign)
{
    visitUpwards(focused, foreign, [target](AtspiAccessible *current) {
        GError *error = nullptr;
        const QString role = takeString(atspi_accessible_get_role_name(current, &error)).toLower();
        clearError(&error);
        const QString name = takeString(atspi_accessible_get_name(current, &error)).trimmed();
        clearError(&error);
        const bool window = role.contains(QStringLiteral("frame"))
            || role.contains(QStringLiteral("window"))
            || role.contains(QStringLiteral("dialog"));
        if (target->windowTitle.isEmpty() && !name.isEmpty() && window) {
            target->windowTitle = name;
        }
        if (target->documentUrl.isEmpty()) {
            target->documentUrl = accessibleAttribute(current,
                {QByteArrayLiteral("DocURL"), QByteArrayLiteral("doc-url"),
                 QByteArrayLiteral("document-url"), QByteArrayLiteral("url"),
                 QByteArrayLiteral("uri")});
        }
        return hasState(current, ATSPI_STATE_ACTIVE) || window;
    });
}

int textOffsetLength(const Target &target, const QString &text)
{
    return target.toolkit == QStringLiteral("Qt") ? text.size() : text.toUcs4().size();
}

// Where a toolkit offset falls in `text`, as a QString index: Qt counts UTF-16
// units, other toolkits characters.
int stringIndex(const Target &target, const QString &text, int offset)
{
    if (target.toolkit == QStringLiteral("Qt")) return qMin(offset, text.size());
    int index = 0;
    for (int character = 0; character < offset && index < text.size(); ++character) {
        index += text.at(index).isHighSurrogate() ? 2 : 1;
    }
    return qMin(index, text.size());
}

void populateText(Target *target, AtspiAccessible *object)
{
    if (!atspi_accessible_is_text(object)) return;
    AtspiText *text = atspi_accessible_get_text(object);
    if (!text) return;
    GError *error = nullptr;
    const int count = atspi_text_get_character_count(text, &error);
    clearError(&error);
    const int caret = atspi_text_get_caret_offset(text, &error);
    clearError(&error);
    if (count < 0 || caret < 0) {
        g_object_unref(text);
        return;
    }
    target->caretOffset = caret;
    if (atspi_text_get_n_selections(text, &error) > 0) {
        clearError(&error);
        AtspiRange *selection = atspi_text_get_selection(text, 0, &error);
        clearError(&error);
        if (selection) {
            target->selectionStart = selection->start_offset;
            target->selectionEnd = selection->end_offset;
            if (selection->end_offset > selection->start_offset) {
                target->selectedText = takeString(atspi_text_get_text(
                    text, selection->start_offset,
                    selection->end_offset,
                    &error));
                clearError(&error);
            }
            g_free(selection);
        }
    } else {
        clearError(&error);
    }
    const bool selected = target->selectionStart >= 0 && target->selectionEnd > target->selectionStart;
    const int start = selected ? target->selectionStart : caret;
    const int end = selected ? target->selectionEnd : caret;
    const int from = qMax(0, start - nearbyTextChars);
    const QString around = takeString(atspi_text_get_text(text, from, qMin(count, end + nearbyTextChars), &error));
    // A failed read leaves the nearby text unread, not empty.
    const bool read = !error;
    clearError(&error);
    if (read) {
        target->setNearbyText(around, stringIndex(*target, around, start - from),
                              stringIndex(*target, around, end - from));
    }
    g_object_unref(text);
}

QString fingerprint(const Target &target)
{
    const QByteArray material = target.applicationId.toUtf8()
        + '\0' + QByteArray::number(target.processId)
        + '\0' + target.windowTitle.toUtf8()
        + '\0' + target.documentUrl.toUtf8()
        + '\0' + QByteArray::number(target.caretOffset)
        + '\0' + QByteArray::number(target.selectionStart)
        + '\0' + QByteArray::number(target.selectionEnd)
        + '\0' + target.nearbyTextBefore.toUtf8()
        + '\0' + target.nearbyTextAfter.toUtf8()
        + '\0' + target.selectedText.toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex());
}

} // namespace

TargetSnapshot TargetSnapshot::capture()
{
    TargetSnapshot snapshot;
    ForeignProcesses foreign;
    std::optional<FocusedControl> found = findFocusedControl(foreign);
    if (!found) return snapshot;
    AtspiAccessible *application = found->application.get();
    AtspiAccessible *focused = found->control.get();
    GError *error = nullptr;
    Target &target = snapshot.m_target;
    target.applicationName = found->applicationName;
    target.applicationId = accessibleAttribute(application,
        {QByteArrayLiteral("desktop-entry"), QByteArrayLiteral("application-id"), QByteArrayLiteral("id")});
    target.processId = found->processId;
    target.processName = found->processName;
    if (target.applicationId.isEmpty()) target.applicationId = target.processName.toLower();
    target.controlName = takeString(atspi_accessible_get_name(focused, &error));
    clearError(&error);
    target.role = takeString(atspi_accessible_get_role_name(focused, &error));
    clearError(&error);
    target.toolkit = takeString(atspi_accessible_get_toolkit_name(application, &error));
    clearError(&error);
    target.secure = atspi_accessible_get_role(focused, &error) == ATSPI_ROLE_PASSWORD_TEXT;
    clearError(&error);
    target.secure = target.secure || isForeignPrivilegedProcess(target.processId);
    target.accessible = true;
    target.editable = takesTyping(focused);
    if (!target.secure) {
        populateAncestorContext(&target, focused, foreign);
        populateText(&target, focused);
    }
    target.terminalHost = isTerminalTarget(target)
        || processHasTerminalAncestor(target.processId);
    if (target.terminalHost) {
        target.aiCodingToolActive = terminalHasAiCodingTool(target);
    }
    target.fingerprint = fingerprint(target);
    snapshot.m_accessible = std::move(found->control);
    const int start = target.selectionStart >= 0 ? target.selectionStart : target.caretOffset;
    const int end = target.selectionEnd >= start ? target.selectionEnd : start;
    if (!target.secure && start >= 0 && atspi_accessible_is_text(focused)) {
        AtspiText *text = atspi_accessible_get_text(focused);
        if (text) {
            const int count = atspi_text_get_character_count(text, &error);
            if (!error && end <= count) {
                snapshot.m_insertionPrefix = takeString(atspi_text_get_text(
                    text, qMax(0, start - correctionContextChars), start, &error));
                if (!error) {
                    snapshot.m_insertionSuffix = takeString(atspi_text_get_text(
                        text, end, qMin(count, end + correctionContextChars), &error));
                    if (!error) snapshot.m_characterCount = count;
                }
            }
            clearError(&error);
            g_object_unref(text);
        }
    }
    return snapshot;
}

bool TargetSnapshot::matches(const Target &target, bool requireFocus) const
{
    if (!m_accessible || target.secure || target.fingerprint != m_target.fingerprint) return false;
    AtspiStateSet *states = atspi_accessible_get_state_set(m_accessible.get());
    const bool focused = states && atspi_state_set_contains(states, ATSPI_STATE_FOCUSED);
    const bool defunct = !states || atspi_state_set_contains(states, ATSPI_STATE_DEFUNCT);
    if (states) g_object_unref(states);
    if (defunct || (requireFocus && !focused)) return false;
    Target current = m_target;
    current.nearbyTextBefore.clear();
    current.nearbyTextAfter.clear();
    current.nearbyTextRead = false;
    current.selectedText.clear();
    current.caretOffset = current.selectionStart = current.selectionEnd = -1;
    populateText(&current, m_accessible.get());
    current.fingerprint = fingerprint(current);
    return current.fingerprint == target.fingerprint;
}

bool TargetSnapshot::canInsert(const Target &target) const
{
    return m_accessible && !target.secure && target.caretOffset >= 0
        && !(target.selectionStart >= 0 && target.selectionEnd > target.selectionStart)
        && atspi_accessible_is_editable_text(m_accessible.get())
        && takesTyping(m_accessible.get()) && matches(target, false);
}

bool TargetSnapshot::insert(const Target &target, const QString &plainText, QString *error) const
{
    if (plainText.isEmpty() || !canInsert(target)) {
        if (error) *error = QStringLiteral("The saved accessible target is no longer safe to edit");
        return false;
    }
    AtspiEditableText *editable = atspi_accessible_get_editable_text(m_accessible.get());
    if (!editable) {
        if (error) *error = QStringLiteral("The saved target does not expose editable text");
        return false;
    }
    const int position = target.selectionStart >= 0 ? target.selectionStart : target.caretOffset;
    const QByteArray utf8 = plainText.toUtf8();
    GError *atspiError = nullptr;
    // Qt resizes the decoded QString to this length; the protocol itself asks
    // for a UTF-8 byte length. Avoid padding Qt insertions with null characters.
    const int length = target.toolkit == QStringLiteral("Qt") ? plainText.size() : utf8.size();
    const bool inserted = atspi_editable_text_insert_text(editable, position, utf8.constData(), length, &atspiError);
    if (!inserted && error) {
        *error = atspiError && atspiError->message ? QString::fromUtf8(atspiError->message)
                                                   : QStringLiteral("The target rejected direct text insertion");
    }
    clearError(&atspiError);
    g_object_unref(editable);
    return inserted;
}

std::optional<CorrectionWindow> TargetSnapshot::verifiedInsertion(const QString &plainText) const
{
    if (m_characterCount < 0 || plainText.isEmpty() || plainText == m_target.selectedText) {
        return std::nullopt;
    }
    const int start = m_target.selectionStart >= 0 ? m_target.selectionStart : m_target.caretOffset;
    const int end = m_target.selectionEnd >= start ? m_target.selectionEnd : start;
    const int insertedCharacters = textOffsetLength(m_target, plainText);
    AtspiText *text = atspi_accessible_get_text(m_accessible.get());
    if (!text) return std::nullopt;
    GError *error = nullptr;
    const int count = atspi_text_get_character_count(text, &error);
    bool matches = !error && count == m_characterCount + insertedCharacters - (end - start);
    clearError(&error);
    if (matches) {
        const QString value = takeString(atspi_text_get_text(
            text, qMax(0, start - correctionContextChars),
            qMin(count, start + insertedCharacters + correctionContextChars), &error));
        matches = !error && value == m_insertionPrefix + plainText + m_insertionSuffix;
        clearError(&error);
    }
    g_object_unref(text);
    if (matches) {
        return CorrectionWindow{m_target, plainText, m_insertionPrefix, m_insertionSuffix};
    }
    return std::nullopt;
}

QString TargetSnapshot::correctionWindow(const CorrectionWindow &window) const
{
    const auto &[target, original, prefix, suffix] = window;
    const int insertionOffset = target.selectionStart >= 0 ? target.selectionStart : target.caretOffset;
    if (!m_accessible || insertionOffset < 0 || !isFocusedText()) return {};
    AtspiText *text = atspi_accessible_get_text(m_accessible.get());
    if (!text) return {};
    GError *error = nullptr;
    const int count = atspi_text_get_character_count(text, &error);
    clearError(&error);
    if (count < 0) {
        g_object_unref(text);
        return {};
    }
    // Room for the longest edit CorrectionTracker learns from, and for edits
    // nearby that shift the window a little. No more: the wider the read, the
    // likelier its context repeats and the observation is abandoned.
    constexpr int shiftChars = 16;
    const QString value = takeString(atspi_text_get_text(
        text, qMax(0, insertionOffset - textOffsetLength(target, prefix) - shiftChars),
        qMin(count, insertionOffset + textOffsetLength(target, original) + correctionMaxEditedChars
                        + textOffsetLength(target, suffix) + shiftChars),
        &error));
    clearError(&error);
    g_object_unref(text);
    return value;
}

bool TargetSnapshot::isFocusedText() const
{
    return m_accessible && hasState(m_accessible.get(), ATSPI_STATE_FOCUSED)
        && atspi_accessible_is_text(m_accessible.get());
}

#else

TargetSnapshot TargetSnapshot::capture() { return {}; }
bool TargetSnapshot::matches(const Target &, bool) const { return false; }
bool TargetSnapshot::canInsert(const Target &) const { return false; }

bool TargetSnapshot::insert(const Target &, const QString &, QString *error) const
{
    if (error) *error = QStringLiteral("AT-SPI support is not available in this build");
    return false;
}

std::optional<CorrectionWindow> TargetSnapshot::verifiedInsertion(const QString &) const
{
    return std::nullopt;
}

QString TargetSnapshot::correctionWindow(const CorrectionWindow &) const { return {}; }
bool TargetSnapshot::isFocusedText() const { return false; }

#endif

} // namespace speecher::atspi
