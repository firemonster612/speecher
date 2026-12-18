// Receives video in memory from a single XDG ScreenCast portal grant.
#include "platform/LearningCapture.h"

#ifdef SPEECHER_WITH_PIPEWIRE
#include "platform/PortalRequest.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusUnixFileDescriptor>
#include <QElapsedTimer>
#include <QPointer>
#include <QSocketNotifier>
#include <QTimer>
#include <QUuid>

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <utility>
#endif

namespace speecher {

#ifdef SPEECHER_WITH_PIPEWIRE
namespace {

constexpr auto screenCastInterface = "org.freedesktop.portal.ScreenCast";
constexpr auto sessionInterface = "org.freedesktop.portal.Session";
constexpr uint monitorSource = 1;
constexpr uint windowSource = 2;
constexpr int requestTimeoutMs = 10'000;
constexpr int chooserTimeoutMs = 120'000;
constexpr int frameIntervalMs = 500;
constexpr int frameByteLimit = 64 * 1024 * 1024;
constexpr uint dimensionLimit = 8192;
constexpr int bytesPerPixel = 4;

#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
constexpr auto nativeAlpha = SPA_VIDEO_FORMAT_BGRA;
constexpr auto nativePadding = SPA_VIDEO_FORMAT_BGRx;
#else
constexpr auto nativeAlpha = SPA_VIDEO_FORMAT_ARGB;
constexpr auto nativePadding = SPA_VIDEO_FORMAT_xRGB;
#endif

struct PortalStream {
    uint nodeId = PW_ID_ANY;
    QVariantMap properties{};
};

PortalStream readStream(const QVariantMap &results)
{
    const auto streams = results.value(QStringLiteral("streams")).value<QDBusArgument>();
    if (streams.currentSignature() != QStringLiteral("a(ua{sv})")) {
        return {};
    }

    PortalStream stream;
    streams.beginArray();
    if (!streams.atEnd()) {
        streams.beginStructure();
        streams >> stream.nodeId >> stream.properties;
        streams.endStructure();
    }
    const bool single = streams.atEnd();
    streams.endArray();
    return single ? stream : PortalStream{};
}

QRect monitorGeometry(const QVariantMap &properties)
{
    const auto position = properties.value(QStringLiteral("position")).value<QDBusArgument>();
    const auto size = properties.value(QStringLiteral("size")).value<QDBusArgument>();
    if (position.currentSignature() != QStringLiteral("(ii)")
        || size.currentSignature() != QStringLiteral("(ii)")) {
        return {};
    }

    const QPoint topLeft = qdbus_cast<QPoint>(position);
    const QSize dimensions = qdbus_cast<QSize>(size);
    if (dimensions.isEmpty()
        || qint64(topLeft.x()) + dimensions.width() > std::numeric_limits<int>::max()
        || qint64(topLeft.y()) + dimensions.height() > std::numeric_limits<int>::max()) {
        return {};
    }
    return {topLeft, dimensions};
}

QDBusMessage screenCastCall(const QString &method, const QVariantList &arguments)
{
    auto call = QDBusMessage::createMethodCall(
        QString::fromLatin1(portalService), QString::fromLatin1(portalPath),
        QString::fromLatin1(screenCastInterface), method);
    call.setArguments(arguments);
    return call;
}

class PipeWireVideo {
public:
    ~PipeWireVideo()
    {
        if (stream) {
            spa_hook_remove(&streamListener);
            pw_stream_destroy(stream);
        }
        if (core) {
            spa_hook_remove(&coreListener);
            pw_core_disconnect(core);
        }
        if (context) {
            pw_context_destroy(context);
        }
        if (loop) {
            pw_loop_leave(loop);
            pw_loop_destroy(loop);
            pw_deinit();
        }
    }

    bool open(int portalFd, const PortalStream &source)
    {
        pw_init(nullptr, nullptr);
        loop = pw_loop_new(nullptr);
        if (!loop) {
            pw_deinit();
            return false;
        }
        pw_loop_enter(loop);
        context = pw_context_new(loop, nullptr, 0);
        if (!context) {
            return false;
        }

        const int fd = fcntl(portalFd, F_DUPFD_CLOEXEC, 0);
        if (fd < 0) {
            return false;
        }
        core = pw_context_connect_fd(context, fd, nullptr, 0);
        if (!core) {
            return false;
        }
        static const auto coreEvents = [] {
            pw_core_events events{};
            events.version = PW_VERSION_CORE_EVENTS;
            events.error = [](void *data, uint32_t id, int, int, const char *) {
                if (id == PW_ID_CORE) {
                    static_cast<PipeWireVideo *>(data)->lost = true;
                }
            };
            return events;
        }();
        pw_core_add_listener(core, &coreListener, &coreEvents, this);

        auto *properties = pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture",
            PW_KEY_MEDIA_ROLE, "Screen", "node.dont-fallback", "true", nullptr);
        if (!properties) {
            return false;
        }
        uint nodeId = source.nodeId;
        const auto serial = source.properties.value(QStringLiteral("pipewire-serial")).toULongLong();
        if (serial != 0) {
            if (pw_properties_set(properties, PW_KEY_TARGET_OBJECT, QByteArray::number(serial).constData()) < 0) {
                pw_properties_free(properties);
                return false;
            }
            nodeId = PW_ID_ANY;
        }
        stream = pw_stream_new(core, "Speecher learning capture", properties);
        if (!stream) {
            return false;
        }

        static const auto streamEvents = [] {
            pw_stream_events events{};
            events.version = PW_VERSION_STREAM_EVENTS;
            events.state_changed = [](void *data, pw_stream_state, pw_stream_state state, const char *) {
                auto &video = *static_cast<PipeWireVideo *>(data);
                if (state == PW_STREAM_STATE_PAUSED || state == PW_STREAM_STATE_STREAMING) {
                    video.opened = true;
                } else if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
                    video.lost = true;
                }
            };
            events.param_changed = [](void *data, uint32_t id, const spa_pod *param) {
                if (id == SPA_PARAM_Format) {
                    static_cast<PipeWireVideo *>(data)->setFormat(param);
                }
            };
            events.process = [](void *data) { static_cast<PipeWireVideo *>(data)->process(); };
            return events;
        }();
        pw_stream_add_listener(stream, &streamListener, &streamEvents, this);

        constexpr spa_rectangle preferredSize{1920, 1080};
        constexpr spa_rectangle minSize{1, 1};
        constexpr spa_rectangle maxSize{dimensionLimit, dimensionLimit};
        constexpr spa_fraction preferredRate{30, 1};
        constexpr spa_fraction preferredMaxRate{1000 / frameIntervalMs, 1};
        constexpr spa_fraction minRate{0, 1};
        constexpr spa_fraction maxRate{std::numeric_limits<int>::max(), 1};
        alignas(spa_pod) uint8_t storage[512];
        auto builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
        const spa_pod *format = static_cast<spa_pod *>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(
                5, nativePadding, nativePadding, nativeAlpha, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA),
            SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&preferredSize, &minSize, &maxSize),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&preferredRate, &minRate, &maxRate),
            SPA_FORMAT_VIDEO_maxFramerate, SPA_POD_CHOICE_RANGE_Fraction(&preferredMaxRate, &minRate, &maxRate)));

        // Without RT_PROCESS, PipeWire delivers process callbacks on the main loop.
        auto flags = PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_DONT_RECONNECT;
        if (!watching) {
            flags |= PW_STREAM_FLAG_INACTIVE;
        }
        return pw_stream_connect(stream, PW_DIRECTION_INPUT, nodeId, pw_stream_flags(flags),
                                 &format, 1) >= 0;
    }

    int descriptor() const { return pw_loop_get_fd(loop); }

    void dispatch()
    {
        const int result = pw_loop_iterate(loop, 0);
        lost = lost || (result < 0 && result != -EINTR);
    }

    bool setWatching(bool enable)
    {
        if (watching == enable) {
            return true;
        }
        pendingFrame = {};
        frameTime.invalidate();
        if (stream) {
            watching = false;
            process();
            if (pw_stream_set_active(stream, enable) < 0) {
                return false;
            }
        }
        watching = enable;
        return true;
    }

    bool opened = false;
    bool lost = false;
    QImage pendingFrame;

private:
    void setFormat(const spa_pod *param)
    {
        size = {};
        pendingFrame = {};
        if (!param) {
            return;
        }

        spa_video_info_raw video{};
        if (spa_format_video_raw_parse(param, &video) < 0
            || video.size.width == 0 || video.size.width > dimensionLimit
            || video.size.height == 0 || video.size.height > dimensionLimit
            || qint64(video.size.width) * video.size.height * bytesPerPixel > frameByteLimit) {
            lost = true;
            return;
        }
        switch (video.format) {
        case nativePadding:
        case nativeAlpha:
            pixelFormat = QImage::Format_ARGB32;
            break;
        case SPA_VIDEO_FORMAT_RGBx:
        case SPA_VIDEO_FORMAT_RGBA:
            pixelFormat = QImage::Format_RGBA8888;
            break;
        default:
            lost = true;
            return;
        }
        size = QSize(int(video.size.width), int(video.size.height));

        alignas(spa_pod) uint8_t storage[256];
        auto builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
        const int frameBytes = size.width() * size.height() * bytesPerPixel;
        const spa_pod *buffers = static_cast<spa_pod *>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
            SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 4),
            SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
            SPA_PARAM_BUFFERS_size, SPA_POD_CHOICE_RANGE_Int(frameBytes, frameBytes, frameByteLimit),
            SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(
                (1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr))));
        if (pw_stream_update_params(stream, &buffers, 1) < 0) {
            lost = true;
        }
    }

    QImage copyFrame(const spa_buffer &buffer) const
    {
        if (size.isEmpty() || buffer.n_datas != 1) {
            return {};
        }
        const spa_data &plane = buffer.datas[0];
        if (!plane.data || !plane.chunk || plane.maxsize == 0
            || (plane.type != SPA_DATA_MemFd && plane.type != SPA_DATA_MemPtr)) {
            return {};
        }
        const spa_chunk &chunk = *plane.chunk;
        if (chunk.flags & (SPA_CHUNK_FLAG_CORRUPTED | SPA_CHUNK_FLAG_EMPTY)) {
            return {};
        }
        const auto offset = chunk.offset % plane.maxsize;
        const auto available = qMin(chunk.size, plane.maxsize - offset);
        const int rowBytes = size.width() * bytesPerPixel;
        const int stride = chunk.stride == 0 ? rowBytes : chunk.stride;
        const auto frameBytes = qint64(stride) * size.height();
        const auto *pixels = static_cast<const uchar *>(plane.data) + offset;
        if (stride < rowBytes || stride % bytesPerPixel != 0
            || frameBytes > available || frameBytes > frameByteLimit
            || quintptr(pixels) % bytesPerPixel != 0) {
            return {};
        }
        const QImage view(pixels, size.width(), size.height(), stride, pixelFormat);
        return view.convertToFormat(QImage::Format_RGB32);
    }

    void process()
    {
        pw_buffer *latest = nullptr;
        while (auto *buffer = pw_stream_dequeue_buffer(stream)) {
            if (latest) {
                pw_stream_queue_buffer(stream, latest);
            }
            latest = buffer;
        }
        if (!latest) {
            return;
        }
        if (watching && !lost && pendingFrame.isNull()
            && (!frameTime.isValid() || frameTime.hasExpired(frameIntervalMs - 1))) {
            pendingFrame = copyFrame(*latest->buffer);
            if (!pendingFrame.isNull()) {
                frameTime.start();
            }
        }
        pw_stream_queue_buffer(stream, latest);
    }

    pw_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_stream *stream = nullptr;
    spa_hook coreListener{};
    spa_hook streamListener{};
    QSize size;
    QImage::Format pixelFormat = QImage::Format_Invalid;
    QElapsedTimer frameTime;
    bool watching = false;
};

} // namespace

struct LearningCapture::Session {
    Session(LearningCapture &capture, bool monitor)
        : capture(capture), sourceType(monitor ? monitorSource : windowSource)
    {
        serviceWatcher = new QDBusServiceWatcher(QString::fromLatin1(portalService),
            QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForUnregistration, &capture);
        connect(serviceWatcher, &QDBusServiceWatcher::serviceUnregistered, &capture,
                [&capture] { capture.disconnectSource(); });
    }

    ~Session()
    {
        serviceWatcher->disconnect(&capture);
        serviceWatcher->deleteLater();
        if (request) {
            request->cancel();
        }
        delete remote;
        if (notifier) {
            notifier->setEnabled(false);
            notifier->disconnect(&capture);
            notifier->deleteLater();
        }
        if (!path.isEmpty()) {
            unwatchSession();
            auto close = QDBusMessage::createMethodCall(
                QString::fromLatin1(portalService), path, QString::fromLatin1(sessionInterface),
                QStringLiteral("Close"));
            close.setAutoStartService(false);
            QDBusConnection::sessionBus().asyncCall(close);
        }
    }

    void start()
    {
        QString sender = QDBusConnection::sessionBus().baseService();
        if (sender.isEmpty()) {
            capture.fail(QStringLiteral("Speecher can't reach the desktop screen sharing portal."));
            return;
        }
        sender.remove(0, 1);
        sender.replace(QLatin1Char('.'), QLatin1Char('_'));
        const QString token = QStringLiteral("speecher_%1").arg(QUuid::createUuid().toString(QUuid::Id128));
        path = QStringLiteral("/org/freedesktop/portal/desktop/session/%1/%2").arg(sender, token);
        if (!watchSession()) {
            capture.fail(QStringLiteral("Speecher can't watch for the desktop ending screen sharing."));
            return;
        }

        const QVariantMap options{{QStringLiteral("session_handle_token"), token}};
        sendRequest(QStringLiteral("CreateSession"), {options}, requestTimeoutMs, &Session::selectSource);
    }

    bool watchSession()
    {
        return QDBusConnection::sessionBus().connect(
            QString::fromLatin1(portalService), path, QString::fromLatin1(sessionInterface),
            QStringLiteral("Closed"), &capture, SLOT(handleSessionClosed(QDBusMessage)));
    }

    void unwatchSession()
    {
        QDBusConnection::sessionBus().disconnect(
            QString::fromLatin1(portalService), path, QString::fromLatin1(sessionInterface),
            QStringLiteral("Closed"), &capture, SLOT(handleSessionClosed(QDBusMessage)));
    }

    void sendRequest(const QString &method, const QVariantList &arguments, int timeout,
                     void (Session::*success)(const QVariantMap &))
    {
        request = new PortalRequest(&capture);
        connect(request, &PortalRequest::answered, &capture,
                [this, success](uint response, const QVariantMap &results) {
            request = nullptr;
            if (response == 0) {
                (this->*success)(results);
            } else {
                capture.fail(response == 1
                    ? QStringLiteral("Screen sharing was cancelled.")
                    : QStringLiteral("The desktop portal couldn't share the requested source."));
            }
        });
        connect(request, &PortalRequest::failed, &capture, [this] {
            request = nullptr;
            capture.fail(QStringLiteral("The desktop screen sharing portal is unavailable."));
        });
        connect(request, &PortalRequest::timedOut, &capture, [this] {
            request = nullptr;
            capture.fail(QStringLiteral("The desktop screen sharing portal timed out."));
        });
        request->send(QString::fromLatin1(screenCastInterface), method, arguments, timeout);
    }

    void selectSource(const QVariantMap &results)
    {
        const QVariant handle = results.value(QStringLiteral("session_handle"));
        const QString sessionPath = handle.metaType() == QMetaType::fromType<QDBusObjectPath>()
            ? handle.value<QDBusObjectPath>().path() : handle.toString();
        if (!sessionPath.startsWith(QStringLiteral("/org/freedesktop/portal/desktop/session/"))) {
            capture.fail(QStringLiteral("The desktop portal didn't return a screen sharing session."));
            return;
        }
        if (path != sessionPath) {
            unwatchSession();
            path = sessionPath;
            if (!watchSession()) {
                capture.fail(QStringLiteral("Speecher can't watch for the desktop ending screen sharing."));
                return;
            }
        }

        const QVariantMap options{
            {QStringLiteral("types"), sourceType},
            {QStringLiteral("multiple"), false},
        };
        sendRequest(QStringLiteral("SelectSources"), {QVariant::fromValue(QDBusObjectPath(path)), options},
                    requestTimeoutMs, &Session::chooseSource);
    }

    void chooseSource(const QVariantMap &)
    {
        sendRequest(QStringLiteral("Start"),
                    {QVariant::fromValue(QDBusObjectPath(path)), QString(), QVariantMap{}},
                    chooserTimeoutMs, &Session::openRemote);
    }

    void openRemote(const QVariantMap &results)
    {
        const PortalStream source = readStream(results);
        const auto actualType = source.properties.value(QStringLiteral("source_type"), sourceType);
        if (source.nodeId == PW_ID_ANY || actualType.toUInt() != sourceType) {
            capture.fail(QStringLiteral("The desktop portal didn't return the requested screen sharing source."));
            return;
        }
        if (sourceType == monitorSource) {
            geometry = monitorGeometry(source.properties);
        }

        const auto call = screenCastCall(QStringLiteral("OpenPipeWireRemote"),
            {QVariant::fromValue(QDBusObjectPath(path)), QVariantMap{}});
        remote = new QDBusPendingCallWatcher(
            QDBusConnection::sessionBus().asyncCall(call, requestTimeoutMs), &capture);
        connect(remote, &QDBusPendingCallWatcher::finished, &capture, [this, source] {
            const QDBusPendingReply<QDBusUnixFileDescriptor> reply = *remote;
            std::exchange(remote, nullptr)->deleteLater();
            const auto fd = reply.isError() ? QDBusUnixFileDescriptor{} : reply.value();
            if (!fd.isValid() || !video.open(fd.fileDescriptor(), source)
                || video.descriptor() < 0) {
                capture.fail(QStringLiteral("Speecher couldn't open the screen sharing video stream."));
                return;
            }
            watchVideo();
        });
    }

    void watchVideo()
    {
        notifier = new QSocketNotifier(video.descriptor(), QSocketNotifier::Read, &capture);
        connect(notifier, &QSocketNotifier::activated, &capture, &LearningCapture::dispatchPipeWire);
        QTimer::singleShot(requestTimeoutMs, notifier, [owner = &capture, watched = notifier] {
            if (owner->m_session && owner->m_session->notifier == watched && !owner->connected()) {
                owner->fail(QStringLiteral("The screen sharing video stream timed out."));
            }
        });
    }

    LearningCapture &capture;
    const uint sourceType;
    QString path;
    QRect geometry;
    PipeWireVideo video;
    QDBusServiceWatcher *serviceWatcher;
    PortalRequest *request = nullptr;
    QDBusPendingCallWatcher *remote = nullptr;
    QSocketNotifier *notifier = nullptr;
    bool ready = false;
};
#endif

LearningCapture::LearningCapture(QObject *parent)
    : QObject(parent)
{
}

LearningCapture::~LearningCapture() = default;

#ifdef SPEECHER_WITH_PIPEWIRE
void LearningCapture::connectSource(bool monitor)
{
    m_session.reset();
    m_session = std::make_unique<Session>(*this, monitor);
    m_session->start();
}

void LearningCapture::disconnectSource()
{
    if (m_session) {
        m_session.reset();
        emit disconnected();
    }
}

bool LearningCapture::connected() const
{
    return m_session && m_session->ready;
}

void LearningCapture::setWatching(bool watching)
{
    if (m_session && !m_session->video.setWatching(watching)) {
        fail(QStringLiteral("Speecher couldn't change the screen sharing video stream."));
    }
}

QRect LearningCapture::sourceGeometry() const
{
    return m_session ? m_session->geometry : QRect{};
}

void LearningCapture::handleSessionClosed(const QDBusMessage &message)
{
    if (m_session && message.path() == m_session->path) {
        m_session->unwatchSession();
        m_session->path.clear();
        disconnectSource();
    }
}

void LearningCapture::dispatchPipeWire()
{
    m_session->video.dispatch();
    if (m_session->video.lost) {
        fail(QStringLiteral("The screen sharing video stream ended."));
        return;
    }

    if (!m_session->ready && m_session->video.opened) {
        m_session->ready = true;
        const QPointer<LearningCapture> capture(this);
        const QPointer<QSocketNotifier> notifier(m_session->notifier);
        emit ready();
        if (!capture || !m_session || m_session->notifier != notifier) {
            return;
        }
    }
    const QImage image = std::exchange(m_session->video.pendingFrame, {});
    if (!image.isNull()) {
        emit frame(image);
    }
}

void LearningCapture::fail(const QString &safeReason)
{
    m_session.reset();
    emit failed(safeReason);
}
#else
void LearningCapture::connectSource(bool)
{
    emit failed(QStringLiteral("Screen sharing for learning is unavailable on this build."));
}

void LearningCapture::disconnectSource() {}
bool LearningCapture::connected() const { return false; }
void LearningCapture::setWatching(bool) {}
QRect LearningCapture::sourceGeometry() const { return {}; }
#endif

} // namespace speecher
