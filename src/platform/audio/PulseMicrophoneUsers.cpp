#include "platform/audio/PulseMicrophoneUsers.h"

#include "platform/atspi/AtSpiFocus.h"

#include <QCoreApplication>
#include <QMetaObject>

#include <pulse/pulseaudio.h>

#include <utility>

namespace speecher {
namespace {

// Within the time a call may let go of the microphone, so a sound server that
// restarts doesn't end one.
constexpr int reopenMs = 5000;

QString property(const pa_proplist *properties, const char *key)
{
    return QString::fromUtf8(pa_proplist_gets(properties, key));
}

// The program's own name first: Electron apps call themselves "Chromium".
MicrophoneUser userOf(const pa_source_output_info &output)
{
    MicrophoneUser user{property(output.proplist, PA_PROP_APPLICATION_PROCESS_BINARY),
                        property(output.proplist, PA_PROP_APPLICATION_NAME),
                        property(output.proplist, PA_PROP_APPLICATION_PROCESS_ID).toLongLong()};
    if (user.id.isEmpty()) {
        const QString applicationId = property(output.proplist, PA_PROP_APPLICATION_ID);
        user.id = applicationId.isEmpty() ? user.name : applicationId;
    }
    return user;
}

void release(pa_operation *operation)
{
    if (operation) {
        pa_operation_unref(operation);
    }
}

} // namespace

PulseMicrophoneUsers::PulseMicrophoneUsers(QObject *parent)
    : MicrophoneUsers(parent)
{
    m_reopen.setSingleShot(true);
    m_reopen.setInterval(reopenMs);
    connect(&m_reopen, &QTimer::timeout, this, &PulseMicrophoneUsers::open);
}

PulseMicrophoneUsers::~PulseMicrophoneUsers()
{
    close();
}

void PulseMicrophoneUsers::setWatching(bool watching)
{
    if (watching == (m_mainloop || m_reopen.isActive())) {
        return;
    }
    if (watching) {
        open();
        return;
    }
    m_reopen.stop();
    close();
    if (!std::exchange(m_users, {}).isEmpty()) {
        emit changed();
    }
}

QStringList PulseMicrophoneUsers::windowTitles(const MicrophoneUser &user) const
{
#ifdef SPEECHER_WITH_ATSPI
    return atspi::windowTitles(user.processId, user.name);
#else
    (void)user;
    return {};
#endif
}

void PulseMicrophoneUsers::open()
{
    m_mainloop = pa_threaded_mainloop_new();
    m_context = pa_context_new(pa_threaded_mainloop_get_api(m_mainloop), "Speecher");
    pa_context_set_state_callback(
        m_context, [](pa_context *, void *self) { static_cast<PulseMicrophoneUsers *>(self)->contextChanged(); }, this);
    pa_context_set_subscribe_callback(
        m_context,
        [](pa_context *, pa_subscription_event_type_t, uint32_t, void *self) {
            static_cast<PulseMicrophoneUsers *>(self)->query();
        },
        this);
    // Nothing waits for it: a connection that fails, now or later, says so
    // through contextChanged.
    pa_context_connect(m_context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr);
    pa_threaded_mainloop_start(m_mainloop);
}

void PulseMicrophoneUsers::close()
{
    if (!m_mainloop) {
        return;
    }
    // Once the PulseAudio thread has exited nothing below races it.
    pa_threaded_mainloop_stop(m_mainloop);
    pa_context_set_state_callback(m_context, nullptr, nullptr);
    pa_context_set_subscribe_callback(m_context, nullptr, nullptr);
    pa_context_disconnect(m_context);
    pa_context_unref(m_context);
    m_context = nullptr;
    pa_threaded_mainloop_free(m_mainloop);
    m_mainloop = nullptr;
    m_querying = false;
    ++m_generation;
}

void PulseMicrophoneUsers::contextChanged()
{
    const pa_context_state_t state = pa_context_get_state(m_context);
    if (state == PA_CONTEXT_READY) {
        // Asking after subscribing, so a change meanwhile is in the answer or
        // reported after it.
        release(pa_context_subscribe(
            m_context,
            pa_subscription_mask_t(PA_SUBSCRIPTION_MASK_SOURCE | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT), nullptr,
            nullptr));
        query();
    } else if (state == PA_CONTEXT_FAILED) {
        post([this] {
            close();
            m_reopen.start();
            if (!std::exchange(m_users, {}).isEmpty()) {
                emit changed();
            }
        });
    }
}

void PulseMicrophoneUsers::query()
{
    if (m_querying) {
        m_outdated = true;
        return;
    }
    m_querying = true;
    m_outdated = false;
    m_monitors.clear();
    m_found.clear();
    release(pa_context_get_source_info_list(
        m_context,
        [](pa_context *, const pa_source_info *source, int end, void *self) {
            auto *users = static_cast<PulseMicrophoneUsers *>(self);
            if (end) {
                users->queryOutputs();
            } else if (source->monitor_of_sink != PA_INVALID_INDEX) {
                users->m_monitors.insert(source->index);
            }
        },
        this));
}

void PulseMicrophoneUsers::queryOutputs()
{
    release(pa_context_get_source_output_info_list(
        m_context,
        [](pa_context *, const pa_source_output_info *output, int end, void *self) {
            auto *users = static_cast<PulseMicrophoneUsers *>(self);
            if (end) {
                users->queried();
                return;
            }
            // A stream the server gave no source records nothing.
            if (output->corked || output->source == PA_INVALID_INDEX || users->m_monitors.contains(output->source)) {
                return;
            }
            const MicrophoneUser user = userOf(*output);
            if (user.processId != QCoreApplication::applicationPid()) {
                users->m_found.append(user);
            }
        },
        this));
}

void PulseMicrophoneUsers::queried()
{
    post([this, found = m_found] {
        if (found != m_users) {
            m_users = found;
            emit changed();
        }
    });
    m_querying = false;
    if (m_outdated) {
        query();
    }
}

void PulseMicrophoneUsers::post(std::function<void()> report)
{
    QMetaObject::invokeMethod(
        this,
        [this, report = std::move(report), generation = m_generation] {
            if (generation == m_generation) {
                report();
            }
        },
        Qt::QueuedConnection);
}

} // namespace speecher
