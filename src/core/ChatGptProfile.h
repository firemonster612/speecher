#pragma once

// Where Speecher's own ChatGPT sign-in lives: the private Codex home its
// helper keeps the browser login in, and the marker a confirmed sign-in
// leaves there.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>

namespace speecher::ChatGptProfile {

// Empty when the platform has no config location.
inline QString path()
{
    const QString config = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return config.isEmpty() ? QString{} : config + QStringLiteral("/astra-speech");
}

// Written once ChatGPT confirms a sign-in by any method, and kept after
// sign-out, so OpenAI's Automatic billing stays on the plan.
inline QString planMarker()
{
    const QString profile = path();
    return profile.isEmpty() ? QString{} : profile + QStringLiteral("/speecher-plan");
}

inline bool hasUsedPlan()
{
    return QFileInfo(planMarker()).isFile();
}

// Leaves the marker; whether it is there now.
inline bool recordPlanUse()
{
    if (hasUsedPlan()) return true;
    QDir().mkpath(path());
    QFile marker(planMarker());
    return marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) || hasUsedPlan();
}

} // namespace speecher::ChatGptProfile
