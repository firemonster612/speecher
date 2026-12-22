#pragma once

// Paste keys that answer as a test tells them to, and the settings, Target
// and words the delivery suites share.

#include "core/PasteKeys.h"
#include "dictation/DictationPorts.h"
#include "output/TextDelivery.h"

#include <functional>
#include <memory>
#include <utility>

namespace speecher::test {

// A backend that delivers as told; gone runs when it is destroyed.
class ScriptedBackend final : public DeliveryBackend {
public:
    using Deliver = std::function<void(const PasteGate &, std::function<void(const Outcome &)>)>;

    explicit ScriptedBackend(Deliver deliver, std::function<void()> gone = {})
        : m_deliver(std::move(deliver))
        , m_gone(std::move(gone))
    {
    }
    ~ScriptedBackend() override
    {
        if (m_gone) {
            m_gone();
        }
    }

    void deliver(const DeliveryContent &, const PasteGate &clearToInject,
                 std::function<void(const Outcome &)> done) override
    {
        m_deliver(clearToInject, std::move(done));
    }

private:
    Deliver m_deliver;
    std::function<void()> m_gone;
};

// Every backend the delivery asks for delivers as told.
inline TextDelivery::BackendFactory scripted(ScriptedBackend::Deliver deliver)
{
    return [deliver](const QString &, const OutputSettings &, PasteKeyCombo) {
        return std::make_unique<ScriptedBackend>(deliver);
    };
}

// Every backend the delivery asks for answers at once, ok or failed, and adds
// its method to attempts.
inline TextDelivery::BackendFactory recorded(QStringList &attempts, bool ok = true)
{
    return [&attempts, ok](const QString &method, const OutputSettings &, PasteKeyCombo) {
        return std::make_unique<ScriptedBackend>(
            [&attempts, ok, method](const DeliveryBackend::PasteGate &,
                                    std::function<void(const DeliveryBackend::Outcome &)> done) {
                attempts << method;
                done({ok, false, ok ? QString() : method + QStringLiteral(" failed")});
            });
    };
}

// A paste with the keys only, into an editor.
inline OutputSettings pasteOnly()
{
    OutputSettings settings;
    settings.steps.insert = false;
    settings.ydotoolEnabled = true;
    return settings;
}

inline Target editorTarget()
{
    Target target;
    target.applicationId = QStringLiteral("editor");
    return target;
}

inline DeliveryContent helloContent()
{
    return makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText);
}

// The paste keys backend TextDelivery::pressMethod names on this platform.
inline QString virtualKeyboardMethod()
{
#ifdef Q_OS_MACOS
    return QString::fromLatin1(PasteKeys::MacPaste);
#elif defined(Q_OS_WIN)
    return QString::fromLatin1(PasteKeys::WinPaste);
#else
    return QString::fromLatin1(PasteKeys::Ydotool);
#endif
}

} // namespace speecher::test
