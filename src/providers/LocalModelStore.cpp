#include "providers/LocalModelStore.h"

#ifdef SPEECHER_WITH_LOCAL_SPEECH
#include "providers/NpuSpeechEngine.h"
#endif

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QStandardPaths>

#include <map>

namespace speecher {
namespace {

constexpr qint64 hashChunkBytes = qint64(1) << 20;
// A download that receives nothing for this long has stalled.
constexpr int transferTimeoutMs = 30000;
constexpr int rangeNotSatisfiable = 416;

QString defaultDirectory()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath(QStringLiteral("models"));
}

bool thisComputersNpu()
{
#ifdef SPEECHER_WITH_LOCAL_SPEECH
    return npuRunsSpeech();
#else
    return false;
#endif
}

QString partPath(const QString &modelPath)
{
    return modelPath + QStringLiteral(".part");
}

} // namespace

// Lives on the store's thread and does everything that touches the network
// or the disk. It reports back through the store's queued report* calls.
class LocalModelStore::Worker : public QObject {
public:
    Worker(LocalModelStore *store, QString directory, QUrl server)
        : m_store(store)
        , m_directory(std::move(directory))
        , m_server(std::move(server))
    {
    }

    void start(const LocalModel &model, Installer installer, quint64 serial);
    void stop(const QString &modelId);

private:
    struct Download {
        LocalModel model;
        Installer installer;
        quint64 serial = 0;
        QFile file;
        QNetworkReply *reply = nullptr;
        qint64 resumedFrom = 0;
        QCryptographicHash hash{QCryptographicHash::Sha256};
    };

    QString modelPath(const LocalModel &model) const
    {
        return QDir(m_directory).filePath(model.fileName);
    }
    void request(Download *download);
    void writeReceived(Download *download);
    void finishReply(Download *download);
    void verifyAndInstall(Download *download);
    void hashNextChunk(const QString &modelId, quint64 serial);
    void install(Download *download);
    void end(Download *download, const QString &error);

    LocalModelStore *m_store;
    QString m_directory;
    QUrl m_server;
    // Created on first use, so on this thread rather than the store's.
    QNetworkAccessManager *m_network = nullptr;
    std::map<QString, std::unique_ptr<Download>> m_downloads;
};

void LocalModelStore::Worker::start(const LocalModel &model, Installer installer, quint64 serial)
{
    auto owned = std::make_unique<Download>();
    Download *download = owned.get();
    download->model = model;
    download->installer = std::move(installer);
    download->serial = serial;
    download->file.setFileName(partPath(modelPath(model)));
    m_downloads[model.id] = std::move(owned);
    if (!QDir().mkpath(QFileInfo(download->file).path())
        || !download->file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        end(download, QStringLiteral("Speecher could not write to %1.").arg(m_directory));
        return;
    }
    if (download->file.size() > model.sizeBytes) {
        download->file.resize(0);
    }
    download->resumedFrom = download->file.size();
    if (download->resumedFrom == model.sizeBytes) {
        download->file.close();
        verifyAndInstall(download);
        return;
    }
    request(download);
}

void LocalModelStore::Worker::request(Download *download)
{
    const LocalModel &model = download->model;
    QUrl url(model.downloadUrl);
    if (url.isEmpty()) {
        url = m_server;
        url.setPath(QStringLiteral("/%1/resolve/%2/%3")
                        .arg(model.huggingFaceRepo, model.revision, model.fileName));
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(transferTimeoutMs);
    // Over HTTP/2, Qt 6.10 may send a request on a connection the server
    // closed while it was idle, and neither the reply nor its timeout comes.
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    if (download->resumedFrom > 0) {
        request.setRawHeader("Range", "bytes=" + QByteArray::number(download->resumedFrom) + '-');
    }
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
    }
    download->reply = m_network->get(request);
    connect(download->reply, &QNetworkReply::readyRead, this,
            [this, download] { writeReceived(download); });
    connect(download->reply, &QNetworkReply::finished, this,
            [this, download] { finishReply(download); });
}

void LocalModelStore::Worker::writeReceived(Download *download)
{
    const QByteArray data = download->reply->readAll();
    const int status = download->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // An error page is not part of the model; finished() reports the error.
    if (status != 200 && status != 206) {
        return;
    }
    // A server that ignores Range sends the whole file again.
    if (status == 200 && download->resumedFrom > 0) {
        download->file.resize(0);
        download->resumedFrom = 0;
    }
    if (download->file.write(data) != data.size()) {
        download->reply->abort();
        return;
    }
    QMetaObject::invokeMethod(m_store,
                              [store = m_store, id = download->model.id, serial = download->serial,
                               received = download->file.size(), total = download->model.sizeBytes] {
                                  store->reportProgress(id, serial, received, total);
                              },
                              Qt::QueuedConnection);
}

void LocalModelStore::Worker::finishReply(Download *download)
{
    QNetworkReply *reply = download->reply;
    download->reply = nullptr;
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // The server has no bytes past the partial file, so it is not a prefix of
    // this model: start over rather than ask for the same range again.
    if (status == rangeNotSatisfiable && download->resumedFrom > 0) {
        download->file.resize(0);
        download->resumedFrom = 0;
        request(download);
        return;
    }
    if (download->file.error() != QFileDevice::NoError) {
        end(download, QStringLiteral("Speecher could not save the download: %1.")
                          .arg(download->file.errorString()));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        end(download, QStringLiteral("The download stopped: %1. Download again to resume.")
                          .arg(reply->errorString()));
        return;
    }
    download->file.close();
    verifyAndInstall(download);
}

void LocalModelStore::Worker::verifyAndInstall(Download *download)
{
    if (!download->file.open(QIODevice::ReadOnly)) {
        end(download, QStringLiteral("Speecher could not read the download back from %1.")
                          .arg(download->file.fileName()));
        return;
    }
    hashNextChunk(download->model.id, download->serial);
}

// One chunk per event, so stop() and other downloads get a turn between
// chunks rather than waiting for a whole multi-gigabyte file.
void LocalModelStore::Worker::hashNextChunk(const QString &modelId, quint64 serial)
{
    const auto it = m_downloads.find(modelId);
    // stop() ended this download while the chunk waited in the queue.
    if (it == m_downloads.end() || it->second->serial != serial) {
        return;
    }
    Download *download = it->second.get();
    if (download->file.atEnd()) {
        install(download);
        return;
    }
    download->hash.addData(download->file.read(hashChunkBytes));
    QMetaObject::invokeMethod(this, [this, modelId, serial] { hashNextChunk(modelId, serial); },
                              Qt::QueuedConnection);
}

void LocalModelStore::Worker::install(Download *download)
{
    download->file.close();
    const QString path = download->file.fileName();
    if (download->hash.result().toHex() != download->model.sha256.toLatin1()) {
        QFile::remove(path);
        end(download, QStringLiteral("The downloaded file was damaged, so Speecher deleted it. Download it again."));
        return;
    }
    if (download->installer) {
        QString error = download->installer(path);
        if (error.isEmpty() && !QFile::remove(path)) {
            error = QStringLiteral("Speecher installed the model but could not delete %1.").arg(path);
        }
        end(download, error);
        return;
    }
    const QString finalPath = modelPath(download->model);
    QFile::remove(finalPath);
    if (!QFile::rename(path, finalPath)) {
        end(download, QStringLiteral("Speecher could not move the finished download into %1.")
                          .arg(m_directory));
        return;
    }
    end(download, {});
}

void LocalModelStore::Worker::end(Download *download, const QString &error)
{
    QMetaObject::invokeMethod(m_store,
                              [store = m_store, id = download->model.id, serial = download->serial,
                               error] { store->reportEnd(id, serial, error); },
                              Qt::QueuedConnection);
    m_downloads.erase(download->model.id);
}

void LocalModelStore::Worker::stop(const QString &modelId)
{
    const auto it = m_downloads.find(modelId);
    if (it == m_downloads.end()) {
        return;
    }
    if (QNetworkReply *reply = it->second->reply) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    // Destroying the download closes the partial file.
    m_downloads.erase(it);
}

LocalModelStore::LocalModelStore(QObject *parent)
    : LocalModelStore(defaultDirectory(), QUrl(QStringLiteral("https://huggingface.co")), parent, thisComputersNpu())
{
}

LocalModelStore::LocalModelStore(const QString &directory, const QUrl &server, QObject *parent, bool npu)
    : QObject(parent)
    , m_directory(directory)
    , m_npu(npu)
    , m_worker(new Worker(this, directory, server))
{
    m_thread.setObjectName(QStringLiteral("LocalModelStore"));
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();
}

LocalModelStore::~LocalModelStore()
{
    for (const QString &modelId : m_downloads.keys()) {
        cancel(modelId);
    }
    m_thread.quit();
    m_thread.wait();
}

QString LocalModelStore::directory() const
{
    return m_directory;
}

// In a folder of its own, where the engine puts the model's small files too.
QString LocalModelStore::npuPath(const LocalModel &model) const
{
    return m_npu && model.npuFile
        ? QDir(m_directory).filePath(model.id + QStringLiteral("-npu/") + model.npuFile->fileName) : QString();
}

bool LocalModelStore::hasNpuFile(const LocalModel &model) const
{
    const QString path = npuPath(model);
    return !path.isEmpty() && QFileInfo(path).size() == model.npuFile->sizeBytes;
}

QString LocalModelStore::modelPath(const LocalModel &model, const LocalRunsOn &runsOn) const
{
    if (mayRunOnNpu(runsOn) && hasNpuFile(model)) {
        return npuPath(model);
    }
    const QString path = QDir(m_directory).filePath(model.fileName);
    if (!model.earlierFile || QFileInfo(path).size() == model.sizeBytes) {
        return path;
    }
    const QString earlier = QDir(m_directory).filePath(model.earlierFile->fileName);
    return QFileInfo(earlier).size() == model.earlierFile->sizeBytes ? earlier : path;
}

bool LocalModelStore::isDownloaded(const LocalModel &model, const LocalRunsOn &runsOn) const
{
    if (mayRunOnNpu(runsOn) && hasNpuFile(model)) {
        return true;
    }
    const bool npuOnly = runsOn.backend == QStringLiteral("npu") && !npuPath(model).isEmpty();
    return !npuOnly && fileBytes(model) > 0;
}

LocalModel LocalModelStore::versionFor(const LocalModel &model, const LocalRunsOn &runsOn) const
{
    const QString path = npuPath(model);
    if (path.isEmpty() || !mayRunOnNpu(runsOn)) {
        return model;
    }
    LocalModel version = model;
    version.huggingFaceRepo = model.npuFile->huggingFaceRepo;
    version.revision = model.npuFile->revision;
    version.fileName = QDir(m_directory).relativeFilePath(path);
    version.sha256 = model.npuFile->sha256;
    version.sizeBytes = model.npuFile->sizeBytes;
    version.downloadUrl = QStringLiteral("https://huggingface.co/%1/resolve/%2/%3")
                              .arg(version.huggingFaceRepo, version.revision, model.npuFile->fileName);
    version.earlierFile.reset();
    return version;
}

qint64 LocalModelStore::fileBytes(const LocalModel &model) const
{
    const qint64 size = QFileInfo(modelPath(model, {QStringLiteral("cpu")})).size();
    return size == model.sizeBytes || (model.earlierFile && size == model.earlierFile->sizeBytes) ? size : 0;
}

qint64 LocalModelStore::downloadedBytes(const LocalModel &model) const
{
    return fileBytes(model) + (hasNpuFile(model) ? model.npuFile->sizeBytes : 0);
}

bool LocalModelStore::isDownloading(const QString &modelId) const
{
    return m_downloads.contains(modelId);
}

void LocalModelStore::download(const LocalModel &model, Installer installer)
{
    if (m_downloads.contains(model.id)) {
        return;
    }
    // An earlier file that was still downloading is no use to this one.
    if (model.earlierFile) {
        QFile::remove(partPath(QDir(m_directory).filePath(model.earlierFile->fileName)));
    }
    const quint64 serial = ++m_lastSerial;
    m_downloads.insert(model.id, serial);
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, model, installer = std::move(installer), serial]() mutable {
        worker->start(model, std::move(installer), serial);
    }, Qt::QueuedConnection);
}

void LocalModelStore::cancel(const QString &modelId)
{
    if (!m_downloads.remove(modelId)) {
        return;
    }
    // Blocking: remove() deletes the partial file next, which Windows refuses
    // while the worker still has it open. The worker hashes in chunks, so
    // this waits for at most one chunk of another download.
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, modelId] {
        worker->stop(modelId);
    }, Qt::BlockingQueuedConnection);
}

bool LocalModelStore::remove(const LocalModel &model)
{
    cancel(model.id);
    QStringList names{model.fileName};
    if (model.earlierFile) {
        names.append(model.earlierFile->fileName);
    }
    if (const QString npu = npuPath(model); !npu.isEmpty()) {
        names.append(npu);
    }
    bool gone = true;
    for (const QString &name : std::as_const(names)) {
        const QString path = QDir(m_directory).filePath(name);
        for (const QString &file : {partPath(path), path}) {
            QFile::remove(file);
            gone = gone && !QFile::exists(file);
        }
    }
    return gone;
}

void LocalModelStore::reportProgress(const QString &modelId, quint64 serial, qint64 received, qint64 total)
{
    if (m_downloads.value(modelId) == serial) {
        emit downloadProgress(modelId, received, total);
    }
}

void LocalModelStore::reportEnd(const QString &modelId, quint64 serial, const QString &error)
{
    if (m_downloads.value(modelId) != serial) {
        return;
    }
    m_downloads.remove(modelId);
    if (error.isEmpty()) {
        emit downloadFinished(modelId);
    } else {
        emit downloadFailed(modelId, error);
    }
}

} // namespace speecher
