#include "platform/audio/PipeWireAudioMuffler.h"

#include <QByteArray>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QSocketNotifier>
#include <QTimer>

#include <pipewire/extensions/metadata.h>
#include <pipewire/impl-module.h>
#include <pipewire/pipewire.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include <unistd.h>

namespace speecher {

namespace {

constexpr auto kTargetKey = "target.object";
constexpr auto kTargetNodeKey = "target.node";
constexpr auto kPlaybackClass = "Stream/Output/Audio";
constexpr double kMuffleCutoffHz = 500.0;
constexpr double kMuffleGain = 0.5;
// How the filter's sink is named: "speecher_muffle.<pid>.<n>", n counting
// the filters this process loaded.
constexpr auto kSinkName = "speecher_muffle";

// Two biquads make a 24 dB per octave slope, steep enough that the words of
// a song blur and only its body comes through; the gain takes it down a bit
// more. Stereo, so the graph runs once per channel.
QByteArray filterArguments(const QByteArray &sink)
{
    const QByteArray cutoff = QByteArray::number(kMuffleCutoffHz);
    const QByteArray gain = QByteArray::number(kMuffleGain);
    return "{ node.description = \"Speecher (muffled while dictating)\" media.name = \"Speecher muffle\""
           " filter.graph = { nodes = ["
           " { type = builtin name = low1 label = bq_lowpass control = { \"Freq\" = " + cutoff + " \"Q\" = 0.707 } }"
           " { type = builtin name = low2 label = bq_lowpass control = { \"Freq\" = " + cutoff + " \"Q\" = 0.707 } }"
           " { type = builtin name = gain label = linear control = { \"Mult\" = " + gain + " } } ]"
           " links = [ { output = \"low1:Out\" input = \"low2:In\" } { output = \"low2:Out\" input = \"gain:In\" } ] }"
           " audio.channels = 2 audio.position = [ FL FR ]"
           // Never a default output WirePlumber would pick on its own.
           " capture.props = { node.name = \"" + sink + "\" media.class = Audio/Sink"
           " priority.session = 0 priority.driver = 0 node.virtual = true }"
           " playback.props = { node.name = \"" + sink + ".output\" node.passive = true } }";
}

qint64 processId(const spa_dict *props)
{
    for (const char *key : {PW_KEY_APP_PROCESS_ID, PW_KEY_SEC_PID}) {
        if (const char *value = spa_dict_lookup(props, key)) {
            return QByteArray(value).toLongLong();
        }
    }
    return 0;
}

// The key WirePlumber files a stream's saved output under, as its
// state-stream script's formKey makes it: "Output/Audio:media.role:Music".
QByteArray restoreKey(const spa_dict *props)
{
    for (const char *key : {PW_KEY_MEDIA_ROLE, PW_KEY_APP_ID, PW_KEY_APP_NAME, PW_KEY_MEDIA_NAME, PW_KEY_NODE_NAME}) {
        if (const char *value = spa_dict_lookup(props, key)) {
            return QByteArray("Output/Audio:") + key + ':' + value;
        }
    }
    return {};
}

// The restore keys WirePlumber has an output saved for, from its state
// file, where a key's spaces read "\s". Writing a stream's target, then
// deleting it, would make WirePlumber forget that output for every app
// under the key; it is saved only while the device is unplugged, since
// otherwise WirePlumber has restored it as the stream's target.
QSet<QByteArray> keysWithSavedOutput()
{
    // Where WirePlumber keeps it, by the XDG rule it follows.
    const QString stateHome = qEnvironmentVariable("XDG_STATE_HOME", QDir::homePath() + QStringLiteral("/.local/state"));
    QFile state(QDir(stateHome).filePath(QStringLiteral("wireplumber/stream-properties")));
    QSet<QByteArray> keys;
    if (!state.open(QIODevice::ReadOnly)) {
        return keys;
    }
    while (!state.atEnd()) {
        const QByteArray line = state.readLine().trimmed();
        const qsizetype equals = line.indexOf('=');
        if (!line.startsWith("Output/Audio:") || equals < 0) {
            continue;
        }
        const QJsonObject saved = QJsonDocument::fromJson(line.mid(equals + 1)).object();
        if (!saved.value(QStringLiteral("target")).toString().isEmpty()) {
            keys.insert(line.left(equals).replace("\\s", " "));
        }
    }
    return keys;
}

} // namespace

struct PipeWireAudioMuffler::Connection {
    // A playback stream, bound to read its full properties.
    struct Stream {
        Connection *owner = nullptr;
        uint32_t id = 0;
        pw_proxy *proxy = nullptr;
        spa_hook listener{};
        // Known once its info arrives: whether the muffle may move it.
        bool movable = false;
        QByteArray restoreKey{};
    };

    struct Targets {
        QByteArray object{};
        QByteArray node{};
    };

    ~Connection()
    {
        for (Stream *stream : std::as_const(streams)) {
            dropStream(stream);
        }
        dropMetadata();
        if (registry) {
            spa_hook_remove(&registryListener);
            pw_proxy_destroy(reinterpret_cast<pw_proxy *>(registry));
        }
        destroyFilter();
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

    bool open()
    {
        pw_init(nullptr, nullptr);
        loop = pw_loop_new(nullptr);
        if (!loop) {
            pw_deinit();
            return false;
        }
        pw_loop_enter(loop);
        context = pw_context_new(loop, nullptr, 0);
        core = context ? pw_context_connect(context, nullptr, 0) : nullptr;
        if (!core) {
            return false;
        }
        static const pw_core_events coreEvents = [] {
            pw_core_events events{};
            events.version = PW_VERSION_CORE_EVENTS;
            events.done = [](void *data, uint32_t id, int sequence) {
                if (id != PW_ID_CORE) {
                    return;
                }
                auto *connection = static_cast<Connection *>(data);
                if (sequence == connection->syncSequence) {
                    connection->synced = true;
                }
                if (connection->metadata && !connection->metadataReady && sequence == connection->metadataSequence) {
                    connection->metadataReady = true;
                    connection->routeAll();
                }
            };
            events.error = [](void *data, uint32_t id, int, int res, const char *message) {
                if (id == PW_ID_CORE && res == -EPIPE) {
                    static_cast<Connection *>(data)->lost = true;
                }
                qWarning().noquote() << "PipeWire muffle error:" << message;
            };
            return events;
        }();
        pw_core_add_listener(core, &coreListener, &coreEvents, this);

        static const pw_registry_events registryEvents = [] {
            pw_registry_events events{};
            events.version = PW_VERSION_REGISTRY_EVENTS;
            events.global = [](void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props) {
                static_cast<Connection *>(data)->added(id, type, props);
            };
            events.global_remove = [](void *data, uint32_t id) { static_cast<Connection *>(data)->removed(id); };
            return events;
        }();
        registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        pw_registry_add_listener(registry, &registryListener, &registryEvents, this);
        return true;
    }

    void added(uint32_t id, const char *type, const spa_dict *props)
    {
        if (!props) {
            return;
        }
        if (std::strcmp(type, PW_TYPE_INTERFACE_Client) == 0) {
            clientProcesses.insert(id, processId(props));
        } else if (std::strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
            const char *name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
            if (!metadata && name && std::strcmp(name, "default") == 0) {
                bindMetadata(id);
            }
        } else if (std::strcmp(type, PW_TYPE_INTERFACE_Link) == 0) {
            const char *output = spa_dict_lookup(props, PW_KEY_LINK_OUTPUT_NODE);
            const char *input = spa_dict_lookup(props, PW_KEY_LINK_INPUT_NODE);
            if (output && input) {
                const Link link{QByteArray(output).toUInt(), QByteArray(input).toUInt()};
                links.insert(id, link);
                if (link.input == sinkId) {
                    fed.insert(link.output);
                }
                unloadWhenFree();
            }
        } else if (std::strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
            const QByteArray name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
            const char *mediaClass = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
            if (filter && name == sinkName) {
                sinkId = id;
                routeAll();
            } else if (!name.startsWith(kSinkName) && mediaClass && std::strcmp(mediaClass, kPlaybackClass) == 0) {
                bindStream(id);
            }
        }
    }

    void removed(uint32_t id)
    {
        if (id == metadataId) {
            dropMetadata();
        }
        if (Stream *stream = streams.take(id)) {
            dropStream(stream);
        }
        clientProcesses.remove(id);
        fed.remove(id);
        if (links.remove(id) || releasing.remove(id)) {
            unloadWhenFree();
        }
        chosenTargets.remove(id);
        routed.remove(id);
        clearing.remove(id);
        if (id == sinkId) {
            sinkId = SPA_ID_INVALID;
        }
    }

    void bindStream(uint32_t id)
    {
        auto *stream = new Stream{this, id};
        stream->proxy = static_cast<pw_proxy *>(
            pw_registry_bind(registry, id, PW_TYPE_INTERFACE_Node, PW_VERSION_NODE, 0));
        if (!stream->proxy) {
            delete stream;
            return;
        }
        static const pw_node_events nodeEvents = [] {
            pw_node_events events{};
            events.version = PW_VERSION_NODE_EVENTS;
            events.info = [](void *data, const pw_node_info *info) {
                auto *stream = static_cast<Stream *>(data);
                if (info->change_mask & PW_NODE_CHANGE_MASK_PROPS) {
                    stream->movable = stream->owner->movable(info->props);
                    stream->restoreKey = restoreKey(info->props);
                    stream->owner->route(stream->id);
                }
            };
            return events;
        }();
        pw_proxy_add_object_listener(stream->proxy, &stream->listener, &nodeEvents, stream);
        streams.insert(id, stream);
    }

    static void dropStream(Stream *stream)
    {
        spa_hook_remove(&stream->listener);
        pw_proxy_destroy(stream->proxy);
        delete stream;
    }

    // Follows the default output, and isn't this process's own: Speecher's
    // sounds stay clear, and the filter's output never loops into itself.
    bool movable(const spa_dict *props) const
    {
        if (!props || spa_dict_lookup(props, PW_KEY_TARGET_OBJECT) || spa_dict_lookup(props, PW_KEY_NODE_TARGET)) {
            return false;
        }
        const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
        if (name && QByteArray(name).startsWith(kSinkName)) {
            return false;
        }
        qint64 process = processId(props);
        if (!process) {
            const char *client = spa_dict_lookup(props, PW_KEY_CLIENT_ID);
            process = clientProcesses.value(client ? QByteArray(client).toUInt() : 0);
        }
        return process != getpid();
    }

    void bindMetadata(uint32_t id)
    {
        metadata = static_cast<pw_metadata *>(
            pw_registry_bind(registry, id, PW_TYPE_INTERFACE_Metadata, PW_VERSION_METADATA, 0));
        if (!metadata) {
            return;
        }
        static const pw_metadata_events metadataEvents = [] {
            pw_metadata_events events{};
            events.version = PW_VERSION_METADATA_EVENTS;
            events.property = [](void *data, uint32_t subject, const char *key, const char *, const char *value) {
                static_cast<Connection *>(data)->targetChanged(subject, key, value);
                return 0;
            };
            return events;
        }();
        metadataId = id;
        pw_metadata_add_listener(metadata, &metadataListener, &metadataEvents, this);
        metadataSequence = pw_core_sync(core, PW_ID_CORE, 0);
    }

    void dropMetadata()
    {
        if (!metadata) {
            return;
        }
        spa_hook_remove(&metadataListener);
        pw_proxy_destroy(reinterpret_cast<pw_proxy *>(metadata));
        metadata = nullptr;
        metadataId = SPA_ID_INVALID;
        metadataReady = false;
        routed.clear();
        clearing.clear();
        chosenTargets.clear();
    }

    // A muffle names its sink in the metadata, so a target naming any
    // speecher_muffle sink, a crashed one's included, is the muffle's own.
    static bool mufflesTarget(const QByteArray &target)
    {
        static const QRegularExpression muffleSink(QStringLiteral("^%1\\.\\d+\\.\\d+$").arg(QLatin1String(kSinkName)));
        return muffleSink.match(QString::fromUtf8(target)).hasMatch();
    }

    // A target someone else set, by moving the stream in a sound mixer, is
    // theirs, even to a device unplugged since: the muffle neither moves the
    // stream nor clears it, and WirePlumber keeps remembering it for the app.
    void targetChanged(uint32_t subject, const char *key, const char *value)
    {
        // PipeWire clears all properties for a subject when it sends a null key.
        if (!key) {
            routed.remove(subject);
            chosenTargets.remove(subject);
            return;
        }
        const bool objectKey = std::strcmp(key, kTargetKey) == 0;
        if (!objectKey && std::strcmp(key, kTargetNodeKey) != 0) {
            return;
        }
        const QByteArray target = value;
        // The echo of a clear this muffle sent, perhaps after a new dictation
        // has routed the stream again: the stream is still the muffle's.
        if (objectKey && target.isEmpty() && clearing.value(subject) > 0) {
            if (--clearing[subject] == 0) {
                clearing.remove(subject);
            }
            chosenTargets[subject].object.clear();
            return;
        }
        if (objectKey && !mufflesTarget(target)) {
            routed.remove(subject);
        }
        Targets &targets = chosenTargets[subject];
        (objectKey ? targets.object : targets.node) = target;
        if (targets.object.isEmpty() && targets.node.isEmpty()) {
            chosenTargets.remove(subject);
        }
    }

    // "-1" asks for the default output, as no target does.
    bool chosen(uint32_t id) const
    {
        const Targets targets = chosenTargets.value(id);
        const auto set = [](const QByteArray &target) { return !target.isEmpty() && target != "-1"; };
        return (set(targets.object) && !mufflesTarget(targets.object)) || set(targets.node);
    }

    void route(uint32_t id)
    {
        const Stream *stream = streams.value(id);
        if (!muffled || !metadataReady || sinkId == SPA_ID_INVALID || !stream || !stream->movable
            || routed.contains(id) || chosen(id) || savedOutputs.contains(stream->restoreKey)) {
            return;
        }
        routed.insert(id);
        pw_metadata_set_property(metadata, id, kTargetKey, "Spa:String", sinkName.constData());
    }

    void routeAll()
    {
        for (const uint32_t id : streams.keys()) {
            route(id);
        }
    }

    void muffle()
    {
        muffled = true;
        savedOutputs = keysWithSavedOutput();
        // Still loaded from the last dictation: the streams go back to it.
        if (filter) {
            releasing.clear();
            routeAll();
            return;
        }
        // Unique among processes too, so a crashed Speecher's leftover
        // targets never name a live filter.
        sinkName = QByteArray(kSinkName) + '.' + QByteArray::number(getpid()) + '.' + QByteArray::number(++filterLoads);
        filter = pw_context_load_module(context, "libpipewire-module-filter-chain", filterArguments(sinkName).constData(),
                                        nullptr);
        if (!filter) {
            qWarning().noquote() << "PipeWire muffle filter failed to load:" << std::strerror(errno);
            return;
        }
        static const pw_impl_module_events filterEvents = [] {
            pw_impl_module_events events{};
            events.version = PW_VERSION_IMPL_MODULE_EVENTS;
            events.destroy = [](void *data) { static_cast<Connection *>(data)->detachFilter(); };
            return events;
        }();
        pw_impl_module_add_listener(filter, &filterListener, &filterEvents, this);
    }

    void detachFilter()
    {
        spa_hook_remove(&filterListener);
        filter = nullptr;
        sinkId = SPA_ID_INVALID;
        releasing.clear();
        fed.clear();
    }

    // Whether a stream still plays into the filter, or one released from it
    // is yet to be linked anywhere else: WirePlumber unlinks a stream before
    // it links it to its new output.
    bool filterInUse() const
    {
        if (sinkId == SPA_ID_INVALID) {
            return false;
        }
        QSet<uint32_t> landed;
        for (const Link &link : links) {
            if (link.input == sinkId) {
                return true;
            }
            landed.insert(link.output);
        }
        return std::any_of(releasing.cbegin(), releasing.cend(), [&landed](uint32_t id) { return !landed.contains(id); });
    }

    // Unmuffled, the filter goes once its streams have left it.
    void unloadWhenFree()
    {
        if (!muffled && filter && !filterInUse()) {
            destroyFilter();
        }
    }

    void destroyFilter()
    {
        if (pw_impl_module *module = filter) {
            detachFilter();
            pw_impl_module_destroy(module);
        }
    }

    // Whether the filter is left waiting for its streams to leave.
    bool unmuffle()
    {
        if (!std::exchange(muffled, false)) {
            return false;
        }
        for (const uint32_t id : std::as_const(routed)) {
            pw_metadata_set_property(metadata, id, kTargetKey, nullptr, nullptr);
            ++clearing[id];
        }
        // Every stream still routed, and every one that has played into the
        // filter: one moved off it in a mixer may be unlinked and not yet
        // linked again.
        releasing = routed | fed;
        routed.clear();
        // The filter goes once WirePlumber has moved every stream off it. A
        // sink that vanishes under a stream reads to an app as its output
        // being unplugged, and Spotify pauses for that.
        unloadWhenFree();
        return filter != nullptr;
    }

    // Waits, briefly, until the server has taken every request sent so far.
    void flush()
    {
        constexpr int timeoutMs = 200;
        synced = false;
        const int sequence = pw_core_sync(core, PW_ID_CORE, 0);
        syncSequence = sequence;
        QElapsedTimer waited;
        waited.start();
        while (!synced && !lost && waited.elapsed() < timeoutMs) {
            if (pw_loop_iterate(loop, timeoutMs - int(waited.elapsed())) < 0) {
                return;
            }
        }
    }

    pw_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    spa_hook coreListener{};
    pw_registry *registry = nullptr;
    spa_hook registryListener{};
    pw_metadata *metadata = nullptr;
    spa_hook metadataListener{};
    uint32_t metadataId = SPA_ID_INVALID;
    int metadataSequence = 0;
    bool metadataReady = false;
    pw_impl_module *filter = nullptr;
    spa_hook filterListener{};
    uint64_t filterLoads = 0;
    bool muffled = false;
    bool lost = false;
    int syncSequence = 0;
    bool synced = false;

    QHash<uint32_t, Stream *> streams;
    QHash<uint32_t, qint64> clientProcesses;
    // Every link's two nodes: which streams still feed the filter, and where
    // those that left it have landed.
    struct Link {
        uint32_t output = 0;
        uint32_t input = 0;
    };
    QHash<uint32_t, Link> links;
    // Streams the last unmuffle let go of, until each is linked elsewhere.
    QSet<uint32_t> releasing;
    // Streams that have played into the loaded filter.
    QSet<uint32_t> fed;
    // Clears of each stream's target this muffle sent, until they come back.
    QHash<uint32_t, int> clearing;
    QHash<uint32_t, Targets> chosenTargets;
    // Streams this muffle pointed at the filter.
    QSet<uint32_t> routed;
    // Restore keys WirePlumber has an output saved for, read at each muffle.
    QSet<QByteArray> savedOutputs;
    // The filter's sink, once the registry shows it.
    uint32_t sinkId = SPA_ID_INVALID;
    QByteArray sinkName;
};

PipeWireAudioMuffler::PipeWireAudioMuffler(QObject *parent)
    : AudioMuffler(parent)
{
    m_unloadBackstop.setSingleShot(true);
    m_unloadBackstop.setInterval(kUnloadBackstopMs);
    connect(&m_unloadBackstop, &QTimer::timeout, this, [this] {
        m_pipewire->destroyFilter();
        dispatch();
    });
}

PipeWireAudioMuffler::~PipeWireAudioMuffler()
{
    // Quitting mid-dictation clears the targets before the connection goes,
    // so no stream is left pointing at a filter that no longer exists.
    if (m_pipewire) {
        if (m_pipewire->muffled) {
            m_pipewire->unmuffle();
        }
        m_pipewire->flush();
    }
    disconnectPipeWire();
}

void PipeWireAudioMuffler::muffle()
{
    m_unloadBackstop.stop();
    if (!m_pipewire) {
        auto pipewire = std::make_unique<Connection>();
        if (!pipewire->open()) {
            qWarning() << "PipeWire muffle: no PipeWire server to connect to";
            return;
        }
        m_pipewire = std::move(pipewire);
        m_notifier = new QSocketNotifier(pw_loop_get_fd(m_pipewire->loop), QSocketNotifier::Read, this);
        connect(m_notifier, &QSocketNotifier::activated, this, &PipeWireAudioMuffler::dispatch);
    }
    m_pipewire->muffle();
    dispatch();
}

void PipeWireAudioMuffler::unmuffle()
{
    if (!m_pipewire) {
        return;
    }
    // A stream WirePlumber never moves off the filter would keep it forever.
    // Started first: dispatch() may find the connection lost, which stops it.
    if (m_pipewire->unmuffle()) {
        m_unloadBackstop.start();
    }
    dispatch();
}

void PipeWireAudioMuffler::dispatch()
{
    if (!m_pipewire) {
        return;
    }
    const int result = pw_loop_iterate(m_pipewire->loop, 0);
    if (m_pipewire->lost || (result < 0 && result != -EINTR)) {
        qWarning() << "PipeWire muffle: lost the PipeWire connection";
        disconnectPipeWire();
    }
}

void PipeWireAudioMuffler::disconnectPipeWire()
{
    m_unloadBackstop.stop();
    delete m_notifier;
    m_notifier = nullptr;
    m_pipewire.reset();
}

} // namespace speecher
