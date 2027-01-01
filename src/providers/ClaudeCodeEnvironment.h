#pragma once

#include <QProcessEnvironment>

namespace speecher {

// The cleanup process uses Claude Code's own login, or the token that stands in
// for it. An API key or gateway inherited from a shell could change the bill or
// destination.
inline QProcessEnvironment claudeCodeEnvironment()
{
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const QString &name : environment.keys()) {
        if (name.startsWith(QStringLiteral("ANTHROPIC_")) || name.startsWith(QStringLiteral("CLAUDE_CODE_USE_"))
            || name.startsWith(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN_")) || name == QStringLiteral("CLAUDECODE")) {
            environment.remove(name);
        }
    }
    environment.insert(QStringLiteral("CLAUDE_CODE_DISABLE_FAST_MODE"), QStringLiteral("1"));
    return environment;
}

} // namespace speecher
