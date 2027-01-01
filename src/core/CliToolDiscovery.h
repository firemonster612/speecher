#pragma once

#include <QString>

namespace speecher {

class CliToolDiscovery {
public:
    static QString codexExecutable();
    static QString claudeCodeExecutable();
    static QString antigravityExecutable();

    static bool isCodexInstalled();
    static bool isClaudeCodeInstalled();
    static bool isAntigravityInstalled();
};

} // namespace speecher
