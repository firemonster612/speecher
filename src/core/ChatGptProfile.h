#pragma once

// Where Speecher's own ChatGPT sign-in lives: the private Codex home its
// helper keeps the browser login in.

#include <QStandardPaths>
#include <QString>

namespace speecher::ChatGptProfile {

// Empty when the platform has no config location.
inline QString path()
{
    const QString config = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return config.isEmpty() ? QString{} : config + QStringLiteral("/astra-speech");
}

} // namespace speecher::ChatGptProfile
