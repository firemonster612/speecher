#pragma once

#include <QByteArray>
#include <QString>

namespace speecher {

QByteArray readNativeCredential(const QByteArray &service, const QByteArray &account, QString *error);
// Whether the system takes the entry, asked before an OAuth token is rotated.
bool canWriteNativeCredential(const QByteArray &service, const QByteArray &account,
                              const QByteArray &bytes, QString *error);
// Checks that the entry still exists before updating it. This is not atomic
// with another process logging out or replacing the entry.
bool writeNativeCredential(const QByteArray &service, const QByteArray &account,
                           const QByteArray &bytes, QString *error);
// macOS only.
void removeNativeCredential(const QByteArray &service, const QByteArray &account);

} // namespace speecher
