#include "platform/atspi/AtSpiFocus.h"

#ifdef SPEECHER_WITH_ATSPI

#include "platform/TargetProcess.h"

#include <QDeadlineTimer>
#include <QStringList>

#include <vector>

#include <unistd.h>

namespace speecher::atspi {
namespace {

constexpr int maximumVisitedObjects = 4000;
constexpr int maximumTreeDepth = 40;
constexpr int captureDeadlineMs = 400;
constexpr int registryCallTimeoutMs = 100;

DBusHandlerResult ignoreAtSpiEvents(DBusConnection *, DBusMessage *message, void *)
{
    if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_SIGNAL) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    const char *interface = dbus_message_get_interface(message);
    if (interface
        && (qstrcmp(interface, ATSPI_DBUS_INTERFACE_CACHE) == 0
            || qstrncmp(interface, "org.a11y.atspi.Event.", 21) == 0)) {
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

bool initializeAtSpiClient()
{
    static bool initializedWithEventFilter = false;
    if (atspi_is_initialized()) {
        return initializedWithEventFilter;
    }
    // Failed peer connections can dereference a missing application root in
    // libatspi's pending reply handler. Keep target access on the shared bus.
    qputenv("ATSPI_DISABLE_P2P", "1");
    // Speecher uses synchronous snapshots, not libatspi's process-global event cache.
    // Install first so cache events cannot materialize Speecher's own Qt bridge.
    DBusConnection *bus = atspi_get_a11y_bus();
    initializedWithEventFilter = bus
        && dbus_connection_add_filter(bus, ignoreAtSpiEvents, nullptr, nullptr)
        && atspi_init() == 0;
    return initializedWithEventFilter;
}

bool isApplicationRoot(AtspiAccessible *accessible)
{
    AtspiObject *object = accessible ? ATSPI_OBJECT(accessible) : nullptr;
    return object && object->path
        && qstrcmp(object->path, ATSPI_DBUS_PATH_ROOT) == 0;
}

} // namespace

bool ForeignProcesses::contains(const QString &busName)
{
    const auto known = m_foreign.constFind(busName);
    if (known != m_foreign.cend()) {
        return *known;
    }

    bool foreign = false;
    DBusConnection *bus = atspi_get_a11y_bus();
    DBusMessage *message = dbus_message_new_method_call(
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "GetConnectionUnixProcessID");
    const QByteArray utf8 = busName.toUtf8();
    const char *name = utf8.constData();
    if (bus && message
        && dbus_message_append_args(message,
                                    DBUS_TYPE_STRING,
                                    &name,
                                    DBUS_TYPE_INVALID)) {
        DBusError error = DBUS_ERROR_INIT;
        DBusMessage *reply = dbus_connection_send_with_reply_and_block(
            bus, message, registryCallTimeoutMs, &error);
        if (reply) {
            dbus_uint32_t value = 0;
            if (dbus_message_get_args(reply,
                                      nullptr,
                                      DBUS_TYPE_UINT32,
                                      &value,
                                      DBUS_TYPE_INVALID)
                && value > 0) {
                foreign = value != static_cast<dbus_uint32_t>(getpid());
            }
            dbus_message_unref(reply);
        }
        if (dbus_error_is_set(&error)) {
            dbus_error_free(&error);
        }
    }
    if (message) {
        dbus_message_unref(message);
    }
    m_foreign.insert(busName, foreign);
    return foreign;
}

bool ForeignProcesses::owns(AtspiAccessible *accessible)
{
    if (!accessible) {
        return false;
    }
    AtspiObject *object = ATSPI_OBJECT(accessible);
    const char *busName = object && object->app ? object->app->bus_name : nullptr;
    if (!busName || !*busName) {
        return false;
    }
    return contains(QString::fromUtf8(busName));
}

void visitUpwards(AtspiAccessible *object, ForeignProcesses &foreign,
                  const std::function<bool(AtspiAccessible *)> &visit)
{
    AtspiAccessible *current = object ? ATSPI_ACCESSIBLE(g_object_ref(object)) : nullptr;
    for (int depth = 0; current && depth < maximumTreeDepth; ++depth) {
        if (!foreign.owns(current) || isApplicationRoot(current) || visit(current)) break;
        GError *error = nullptr;
        AtspiAccessible *parent = atspi_accessible_get_parent(current, &error);
        clearError(&error);
        g_object_unref(current);
        current = parent;
    }
    if (current) g_object_unref(current);
}

namespace {

// Compositor and shell processes keep stale ACTIVE window states around (KWin
// and plasma-keyboard both do), and when the truly focused application is not
// on AT-SPI at all (Electron without accessibility, sandboxed apps), their
// leftover frames are the only ACTIVE windows in the registry. Never pick one
// as the capture fallback: a junk-but-identified target suppresses the
// blind-paste fallback and dictation silently degrades to clipboard-only.
// The focused-element path stays open for every application, so dictating
// into krunner or plasmashell search fields still works.
bool desktopShellApplication(AtspiAccessible *application)
{
    GError *error = nullptr;
    const QString name =
        takeString(atspi_accessible_get_name(application, &error)).trimmed().toLower();
    clearError(&error);
    if (name.isEmpty()) {
        return false;
    }
    static const QStringList exact{
        QStringLiteral("kwin"),
        QStringLiteral("plasmashell"),
        QStringLiteral("plasma-keyboard"),
        QStringLiteral("kaccess"),
        QStringLiteral("ksmserver"),
        QStringLiteral("xembedsniproxy"),
        QStringLiteral("gmenudbusmenuproxy"),
        QStringLiteral("org_kde_powerdevil"),
        QStringLiteral("activitymanager"),
        QStringLiteral("ksecretd"),
        QStringLiteral("mutter"),
        QStringLiteral("gnome-shell"),
    };
    static const QStringList prefixes{
        QStringLiteral("kded"),
        QStringLiteral("kwalletd"),
        QStringLiteral("polkit-kde-authentication-agent"),
        QStringLiteral("xdg-desktop-portal"),
    };
    if (exact.contains(name)) {
        return true;
    }
    for (const QString &prefix : prefixes) {
        if (name.startsWith(prefix)) {
            return true;
        }
    }
    return false;
}

std::vector<AccessibleHandle> foreignApplications(
    ForeignProcesses &foreign,
    const QDeadlineTimer &deadline)
{
    std::vector<AccessibleHandle> applications;
    DBusConnection *bus = atspi_get_a11y_bus();
    DBusMessage *message = dbus_message_new_method_call(
        "org.a11y.atspi.Registry",
        "/org/a11y/atspi/accessible/root",
        "org.a11y.atspi.Accessible",
        "GetChildren");
    if (!bus || !message) {
        if (message) dbus_message_unref(message);
        return applications;
    }

    DBusError error = DBUS_ERROR_INIT;
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(
        bus, message, registryCallTimeoutMs, &error);
    dbus_message_unref(message);
    if (!reply || qstrcmp(dbus_message_get_signature(reply), "a(so)") != 0) {
        if (reply) dbus_message_unref(reply);
        if (dbus_error_is_set(&error)) dbus_error_free(&error);
        return applications;
    }

    DBusMessageIter replyIter;
    DBusMessageIter children;
    dbus_message_iter_init(reply, &replyIter);
    dbus_message_iter_recurse(&replyIter, &children);
    while (dbus_message_iter_get_arg_type(&children) == DBUS_TYPE_STRUCT) {
        if (deadline.hasExpired()) {
            break;
        }
        DBusMessageIter child;
        dbus_message_iter_recurse(&children, &child);
        const char *busName = nullptr;
        const char *objectPath = nullptr;
        if (dbus_message_iter_get_arg_type(&child) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&child, &busName);
            dbus_message_iter_next(&child);
        }
        if (dbus_message_iter_get_arg_type(&child) == DBUS_TYPE_OBJECT_PATH) {
            dbus_message_iter_get_basic(&child, &objectPath);
        }
        if (busName && *busName && objectPath && *objectPath
            && foreign.contains(QString::fromUtf8(busName))) {
            AtspiApplication *application = _atspi_application_new(busName);
            if (application) {
                application->bus = dbus_connection_ref(bus);
                application->cache = ATSPI_CACHE_UNDEFINED;
                applications.emplace_back(_atspi_accessible_new(application, objectPath));
                g_object_unref(application);
            }
        }
        dbus_message_iter_next(&children);
    }
    dbus_message_unref(reply);
    if (dbus_error_is_set(&error)) dbus_error_free(&error);
    return applications;
}

// Qt keeps FOCUSED on the current item of every combo box's popup list and
// item view after focus moves on, and in Qt Creator over a thousand objects
// come between the first of those and the focused editor. A text field
// reports FOCUSED only while it holds keyboard focus, so another focused
// object is kept only until the search finds a focused, showing text field.
// Past it the search skips subtrees that are not showing, such as Qt
// Creator's other modes, which bring its editor within about a hundred
// objects. It looks at a bounded number of objects, and never spends the
// second half of the capture's time.
constexpr int maximumVisitsPastFocused = 1000;

struct FocusSearch {
    int visited = 0;
    // The first focused object that is not the text field sought, the visit
    // it was found on, and the first such object that is showing: the better
    // guess at the real focus when no text field has it.
    AccessibleHandle firstFocused;
    int firstFocusedVisit = 0;
    AccessibleHandle showingFocused;
};

bool searchDone(const FocusSearch &search, const QDeadlineTimer &deadline)
{
    return deadline.hasExpired() || search.visited > maximumVisitedObjects
        || (search.firstFocused
            && (search.visited - search.firstFocusedVisit > maximumVisitsPastFocused
                || deadline.remainingTime() < captureDeadlineMs / 2));
}

// The text field holding keyboard focus under object: focused, showing and
// text, with the editable interface or state. nullptr when the search found
// none; other focused objects are left in search. The interface is enough to
// end the search, since VTE terminals and browser pages carry it while they
// hold focus; whether the Target can be typed into is the state alone.
AtspiAccessible *focusedTextField(AtspiAccessible *object,
                                  int depth,
                                  FocusSearch *search,
                                  ForeignProcesses &foreign,
                                  const QDeadlineTimer &deadline)
{
    ++search->visited;
    if (!object || depth > maximumTreeDepth || searchDone(*search, deadline)
        || !foreign.owns(object)) {
        return nullptr;
    }
    AtspiStateSet *states = atspi_accessible_get_state_set(object);
    const auto has = [states](AtspiStateType state) { return states && atspi_state_set_contains(states, state); };
    const bool focused = has(ATSPI_STATE_FOCUSED);
    const bool showing = has(ATSPI_STATE_SHOWING);
    const bool editable = has(ATSPI_STATE_EDITABLE);
    if (states) g_object_unref(states);
    if (focused) {
        if (showing && atspi_accessible_is_text(object)
            && (editable || atspi_accessible_is_editable_text(object))) {
            return ATSPI_ACCESSIBLE(g_object_ref(object));
        }
        if (!search->firstFocused) {
            search->firstFocused = AccessibleHandle(ATSPI_ACCESSIBLE(g_object_ref(object)));
            search->firstFocusedVisit = search->visited;
        }
        if (showing && !search->showingFocused) {
            search->showingFocused = AccessibleHandle(ATSPI_ACCESSIBLE(g_object_ref(object)));
        }
    }
    if (search->firstFocused && !showing) {
        return nullptr;
    }
    GError *error = nullptr;
    const int childCount = atspi_accessible_get_child_count(object, &error);
    clearError(&error);
    for (int index = 0; index < childCount && !searchDone(*search, deadline); ++index) {
        AtspiAccessible *child = atspi_accessible_get_child_at_index(object, index, &error);
        clearError(&error);
        if (!child) {
            continue;
        }
        AtspiAccessible *field = focusedTextField(child, depth + 1, search, foreign, deadline);
        g_object_unref(child);
        if (field) {
            return field;
        }
    }
    return nullptr;
}

AtspiAccessible *focusedObject(AtspiAccessible *root,
                               ForeignProcesses &foreign,
                               const QDeadlineTimer &deadline)
{
    FocusSearch search;
    if (AtspiAccessible *field = focusedTextField(root, 0, &search, foreign, deadline)) {
        return field;
    }
    const AccessibleHandle &guess = search.showingFocused ? search.showingFocused : search.firstFocused;
    return guess ? ATSPI_ACCESSIBLE(g_object_ref(guess.get())) : nullptr;
}

AtspiAccessible *focusedObjectInActiveWindow(
    const std::vector<AccessibleHandle> &applications,
    AtspiAccessible **focusedApplication,
    ForeignProcesses &foreign,
    const QDeadlineTimer &deadline)
{
    AtspiAccessible *fallbackWindow = nullptr;
    AtspiAccessible *fallbackApplication = nullptr;
    int fallbackScore = -1;
    GError *error = nullptr;
    for (const AccessibleHandle &applicationHandle : applications) {
        if (deadline.hasExpired()) break;
        AtspiAccessible *application = applicationHandle.get();
        if (!foreign.owns(application)) {
            continue;
        }
        if (hasState(application, ATSPI_STATE_ACTIVE)) {
            AtspiAccessible *focused = focusedObject(application, foreign, deadline);
            if (focused) {
                if (fallbackWindow) g_object_unref(fallbackWindow);
                if (fallbackApplication) g_object_unref(fallbackApplication);
                *focusedApplication = ATSPI_ACCESSIBLE(g_object_ref(application));
                return focused;
            }
        }
        const int windowCount = atspi_accessible_get_child_count(application, &error);
        clearError(&error);
        for (int windowIndex = 0; windowIndex < windowCount; ++windowIndex) {
            if (deadline.hasExpired()) break;
            AtspiAccessible *window = atspi_accessible_get_child_at_index(application, windowIndex, &error);
            clearError(&error);
            if (!window || !foreign.owns(window)) {
                if (window) g_object_unref(window);
                continue;
            }
            if (hasState(window, ATSPI_STATE_ACTIVE)) {
                AtspiAccessible *focused = focusedObject(window, foreign, deadline);
                if (focused) {
                    if (fallbackWindow) g_object_unref(fallbackWindow);
                    if (fallbackApplication) g_object_unref(fallbackApplication);
                    g_object_unref(window);
                    *focusedApplication = ATSPI_ACCESSIBLE(g_object_ref(application));
                    return focused;
                }
                if (desktopShellApplication(application)) {
                    g_object_unref(window);
                    continue;
                }
                const QString name = takeString(atspi_accessible_get_name(window, &error)).trimmed();
                clearError(&error);
                const int score = (name.isEmpty() ? 0 : 100)
                    + (hasState(window, ATSPI_STATE_SHOWING) ? 20 : 0)
                    + (hasState(window, ATSPI_STATE_VISIBLE) ? 10 : 0);
                if (score > fallbackScore) {
                    if (fallbackWindow) g_object_unref(fallbackWindow);
                    if (fallbackApplication) g_object_unref(fallbackApplication);
                    fallbackWindow = ATSPI_ACCESSIBLE(g_object_ref(window));
                    fallbackApplication = ATSPI_ACCESSIBLE(g_object_ref(application));
                    fallbackScore = score;
                }
            }
            g_object_unref(window);
        }
    }
    *focusedApplication = fallbackApplication;
    return fallbackWindow;
}

void findBestEditableText(AtspiAccessible *object, int depth, int *visited,
                          AtspiAccessible **best, int *bestScore,
                          ForeignProcesses &foreign,
                          const QDeadlineTimer &deadline)
{
    if (!object || deadline.hasExpired()
        || depth > maximumTreeDepth || ++(*visited) > maximumVisitedObjects
        || !foreign.owns(object)) {
        return;
    }
    if (atspi_accessible_is_editable_text(object) && atspi_accessible_is_text(object)) {
        AtspiText *text = atspi_accessible_get_text(object);
        GError *error = nullptr;
        const int caret = text ? atspi_text_get_caret_offset(text, &error) : -1;
        clearError(&error);
        const int count = text ? atspi_text_get_character_count(text, &error) : -1;
        clearError(&error);
        if (caret >= 0 && count >= 0) {
            int score = 1000 + qMin(count, 500);
            if (caret > 0) score += 200;
            if (hasState(object, ATSPI_STATE_MULTI_LINE)) score += 100;
            if (hasState(object, ATSPI_STATE_FOCUSED)) score += 2000;
            if (score > *bestScore) {
                if (*best) g_object_unref(*best);
                *best = ATSPI_ACCESSIBLE(g_object_ref(object));
                *bestScore = score;
            }
        }
        if (text) g_object_unref(text);
    }
    GError *error = nullptr;
    const int childCount = atspi_accessible_get_child_count(object, &error);
    clearError(&error);
    // Each child is a synchronous round trip to the application, so the
    // limits stop the fetching itself, not only the visits it leads to.
    for (int index = 0; index < childCount && !deadline.hasExpired()
         && *visited < maximumVisitedObjects;
         ++index) {
        AtspiAccessible *child = atspi_accessible_get_child_at_index(object, index, &error);
        clearError(&error);
        if (child) {
            findBestEditableText(
                child, depth + 1, visited, best, bestScore, foreign, deadline);
            g_object_unref(child);
        }
    }
}

AccessibleHandle activeWindowAbove(AtspiAccessible *object, ForeignProcesses &foreign)
{
    AccessibleHandle window;
    visitUpwards(object, foreign, [&window](AtspiAccessible *current) {
        if (!hasState(current, ATSPI_STATE_ACTIVE)) return false;
        window = AccessibleHandle(ATSPI_ACCESSIBLE(g_object_ref(current)));
        return true;
    });
    return window;
}

AtspiAccessible *kTextEditorFallback(AtspiAccessible *focused,
                                    const QString &applicationName,
                                    const QString &process,
                                    ForeignProcesses &foreign,
                                    const QDeadlineTimer &deadline)
{
    const QString identity = applicationName + QLatin1Char(' ') + process;
    if (!focused || atspi_accessible_is_editable_text(focused)
        || (!identity.contains(QStringLiteral("kate"), Qt::CaseInsensitive)
            && !identity.contains(QStringLiteral("kwrite"), Qt::CaseInsensitive))) {
        return nullptr;
    }
    const AccessibleHandle window = activeWindowAbove(focused, foreign);
    if (!window) return nullptr;
    int visited = 0;
    int bestScore = -1;
    AtspiAccessible *best = nullptr;
    findBestEditableText(window.get(), 0, &visited, &best, &bestScore, foreign, deadline);
    return best;
}

} // namespace

std::optional<FocusedControl> findFocusedControl(ForeignProcesses &foreign)
{
    if (!initializeAtSpiClient()) return std::nullopt;
    const QDeadlineTimer deadline(captureDeadlineMs);
    const std::vector<AccessibleHandle> applications = foreignApplications(foreign, deadline);
    AtspiAccessible *application = nullptr;
    FocusedControl focused;
    focused.control = AccessibleHandle(focusedObjectInActiveWindow(applications, &application, foreign, deadline));
    focused.application = AccessibleHandle(application);
    if (!focused.control || !focused.application || deadline.hasExpired()) return std::nullopt;
    GError *error = nullptr;
    focused.applicationName = takeString(atspi_accessible_get_name(application, &error));
    clearError(&error);
    focused.processId = atspi_accessible_get_process_id(application, &error);
    clearError(&error);
    focused.processName = processName(focused.processId);
    if (AtspiAccessible *editor = kTextEditorFallback(focused.control.get(), focused.applicationName,
                                                      focused.processName, foreign, deadline)) {
        focused.control = AccessibleHandle(editor);
    }
    return focused;
}

QStringList windowTitles(qint64 processId, const QString &soundName)
{
    if (!initializeAtSpiClient()) return {};
    const QDeadlineTimer deadline(captureDeadlineMs);
    ForeignProcesses foreign;
    QStringList titles;
    for (const AccessibleHandle &application : foreignApplications(foreign, deadline)) {
        if (deadline.hasExpired()) break;
        GError *error = nullptr;
        const qint64 owner = atspi_accessible_get_process_id(application.get(), &error);
        clearError(&error);
        if (!isProcessOrAncestor(owner, processId)) {
            const QString name = takeString(atspi_accessible_get_name(application.get(), &error));
            clearError(&error);
            if (name.isEmpty() || !soundName.startsWith(name, Qt::CaseInsensitive)) continue;
        }
        const int windows = atspi_accessible_get_child_count(application.get(), &error);
        clearError(&error);
        for (int i = 0; i < windows && !deadline.hasExpired(); ++i) {
            const AccessibleHandle window(atspi_accessible_get_child_at_index(application.get(), i, &error));
            clearError(&error);
            if (!window || !foreign.owns(window.get())) continue;
            titles.append(takeString(atspi_accessible_get_name(window.get(), &error)));
            clearError(&error);
        }
    }
    return titles;
}

} // namespace speecher::atspi

#endif
