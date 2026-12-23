#include "app/VoiceStore.h"

#include "core/SecretStore.h"

#include <monocypher.h>

#include <QCborArray>
#include <QCborMap>
#include <QCborValue>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSaveFile>

#include <algorithm>
#include <optional>
#include <utility>

namespace speecher {
namespace {

constexpr qsizetype kKeySize = 32;
constexpr qsizetype kNonceSize = 24;
constexpr qsizetype kTagSize = 16;

const uint8_t *bytes(const QByteArray &data)
{
    return reinterpret_cast<const uint8_t *>(data.constData());
}

uint8_t *bytes(QByteArray &data)
{
    return reinterpret_cast<uint8_t *>(data.data());
}

QByteArray randomBytes(qsizetype size)
{
    QByteArray random(size, Qt::Uninitialized);
    std::ranges::generate(random, [] { return char(QRandomGenerator::system()->generate()); });
    return random;
}

QByteArray sealed(const QByteArray &plain, const QByteArray &key)
{
    const QByteArray nonce = randomBytes(kNonceSize);
    QByteArray tag(kTagSize, Qt::Uninitialized);
    QByteArray cipher(plain.size(), Qt::Uninitialized);
    crypto_aead_lock(bytes(cipher), bytes(tag), bytes(key), bytes(nonce), nullptr, 0, bytes(plain), size_t(plain.size()));
    return nonce + tag + cipher;
}

std::optional<QByteArray> unsealed(const QByteArray &file, const QByteArray &key)
{
    if (key.size() != kKeySize || file.size() < kNonceSize + kTagSize) {
        return std::nullopt;
    }
    const QByteArray cipher = file.sliced(kNonceSize + kTagSize);
    QByteArray plain(cipher.size(), Qt::Uninitialized);
    if (crypto_aead_unlock(bytes(plain), bytes(file) + kNonceSize, bytes(key), bytes(file), nullptr, 0, bytes(cipher),
                           size_t(cipher.size()))
        != 0) {
        return std::nullopt;
    }
    return plain;
}

QByteArray toBytes(const VoiceMemory &memory)
{
    QCborMap people;
    for (auto person = memory.people.cbegin(); person != memory.people.cend(); ++person) {
        QCborArray all;
        for (const HeardVoice &heard : person.value()) {
            QCborArray values;
            std::ranges::copy(heard.print.values, std::back_inserter(values));
            all.append(QCborMap{{QStringLiteral("meeting"), heard.meeting},
                                {QStringLiteral("at"), heard.at.toMSecsSinceEpoch()},
                                {QStringLiteral("learned"), heard.learned},
                                {QStringLiteral("model"), heard.print.model},
                                {QStringLiteral("print"), values}});
        }
        people.insert(person.key(), all);
    }
    QCborArray guesses;
    for (const VoiceGuess &guess : memory.guesses) {
        guesses.append(QCborMap{{QStringLiteral("meeting"), guess.meeting},
                                {QStringLiteral("speaker"), guess.speaker},
                                {QStringLiteral("name"), guess.name},
                                {QStringLiteral("declined"), guess.declined}});
    }
    return QCborMap{{QStringLiteral("people"), people}, {QStringLiteral("guesses"), guesses}}.toCborValue().toCbor(
        QCborValue::UseFloat);
}

VoiceMemory fromBytes(const QByteArray &plain)
{
    const QCborMap root = QCborValue::fromCbor(plain).toMap();
    VoiceMemory memory;
    const QCborMap people = root.value(QStringLiteral("people")).toMap();
    for (const auto &[name, all] : people) {
        QList<HeardVoice> &person = memory.people[name.toString()];
        for (const QCborValue &one : all.toArray()) {
            HeardVoice heard{one[QStringLiteral("meeting")].toInteger(),
                             QDateTime::fromMSecsSinceEpoch(one[QStringLiteral("at")].toInteger()),
                             one[QStringLiteral("learned")].toBool(),
                             {one[QStringLiteral("model")].toString(), {}}};
            for (const QCborValue &value : one[QStringLiteral("print")].toArray()) {
                heard.print.values.append(float(value.toDouble()));
            }
            person.append(heard);
        }
    }
    for (const QCborValue &one : root.value(QStringLiteral("guesses")).toArray()) {
        memory.guesses.append({one[QStringLiteral("meeting")].toInteger(), one[QStringLiteral("speaker")].toString(),
                               one[QStringLiteral("name")].toString(), one[QStringLiteral("declined")].toBool()});
    }
    return memory;
}

} // namespace

VoiceStore::VoiceStore(const QString &file, SecretStore *secrets, QObject *parent)
    : QObject(parent)
    , m_file(file)
    , m_secrets(secrets)
    , m_open(file.isEmpty())
{
    connect(secrets, &SecretStore::readFinished, this, [this](SecretStore::Secret secret) {
        if (secret == SecretStore::Secret::VoicesKey && !m_open && open()) {
            emit changed();
        }
    });
}

bool VoiceStore::open()
{
    if (m_open) {
        return true;
    }
    const QByteArray key = QByteArray::fromBase64(m_secrets->secret(SecretStore::Secret::VoicesKey).toLatin1());
    if (!m_secrets->isSecretKnown(SecretStore::Secret::VoicesKey)) {
        return false;
    }
    m_open = true;
    if (QFile file(m_file); file.open(QIODevice::ReadOnly)) {
        if (const std::optional<QByteArray> plain = unsealed(file.readAll(), key)) {
            m_memory = fromBytes(*plain);
        } else {
            qWarning() << "the voices remembered can't be decrypted, so Speecher starts over";
        }
    }
    return true;
}

bool VoiceStore::edit(const std::function<void(VoiceMemory &)> &change)
{
    if (!open()) {
        return false;
    }
    VoiceMemory next = m_memory;
    change(next);
    if (next == m_memory) {
        return true;
    }
    if (!m_file.isEmpty() && !save(next)) {
        return false;
    }
    m_memory = std::move(next);
    emit changed();
    return true;
}

// Nobody left to remember leaves no file.
bool VoiceStore::save(const VoiceMemory &memory)
{
    if (memory == VoiceMemory{}) {
        return !QFile::exists(m_file) || QFile::remove(m_file);
    }
    QByteArray key = QByteArray::fromBase64(m_secrets->secret(SecretStore::Secret::VoicesKey).toLatin1());
    if (key.size() != kKeySize) {
        key = randomBytes(kKeySize);
        m_secrets->saveSecret(SecretStore::Secret::VoicesKey, QString::fromLatin1(key.toBase64()));
    }
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile file(m_file);
    if (!file.open(QIODevice::WriteOnly) || file.write(sealed(toBytes(memory), key)) < 0
        || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || !file.commit()) {
        qWarning().noquote() << "the voices remembered can't be saved: " + file.errorString();
        return false;
    }
    return true;
}

} // namespace speecher
