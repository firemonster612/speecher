#include "platform/win/WinToastNotifier.h"

#include <QCoreApplication>
#include <QDebug>
#include <QPointer>

#include <windows.h>

#include <shobjidl_core.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/base.h>

#include <functional>
#include <map>

namespace speecher {

using winrt::Windows::Data::Xml::Dom::XmlDocument;
using winrt::Windows::UI::Notifications::ToastActivatedEventArgs;
using winrt::Windows::UI::Notifications::ToastNotification;
using winrt::Windows::UI::Notifications::ToastNotificationManager;

namespace {

// The shortcut's, in packaging/windows/speecher.iss.
constexpr wchar_t appId[] = L"io.github.firemonster612.speecher";

winrt::hstring wide(const QString &text)
{
    return winrt::hstring(text.toStdWString());
}

QString toastXml(const Notification &notification)
{
    QString actions;
    for (const NotificationButton &button : notification.buttons) {
        actions += QStringLiteral("<action content=\"%1\" arguments=\"%2\"/>")
                       .arg(button.text.toHtmlEscaped(), button.id.toHtmlEscaped());
    }
    // Long is 25 seconds.
    return QStringLiteral("<toast launch=\"\" duration=\"%1\"><visual><binding template=\"ToastGeneric\">"
                          "<text>%2</text><text>%3</text></binding></visual><actions>%4</actions></toast>")
        .arg(notification.asks ? QStringLiteral("long") : QStringLiteral("short"),
             notification.title.toHtmlEscaped(), notification.message.toHtmlEscaped(), actions);
}

} // namespace

struct WinToastNotifier::Native {
    std::map<int, ToastNotification> toasts;
};

WinToastNotifier::WinToastNotifier(QObject *parent)
    : Notifier(parent)
    , m_native(std::make_unique<Native>())
{
    SetCurrentProcessExplicitAppUserModelID(appId);
}

WinToastNotifier::~WinToastNotifier() = default;

void WinToastNotifier::show(const Notification &notification)
{
    // Windows calls back on a thread of its own.
    const auto onMainThread = [self = QPointer<WinToastNotifier>(this)](std::function<void(WinToastNotifier *)> report) {
        QMetaObject::invokeMethod(
            qApp,
            [self, report = std::move(report)] {
                if (self) {
                    report(self);
                }
            },
            Qt::QueuedConnection);
    };
    const auto fail = [notification](WinToastNotifier *self) {
        if (self->m_native->toasts.erase(notification.id)) {
            emit self->failed(notification);
        }
    };
    try {
        XmlDocument xml;
        xml.LoadXml(wide(toastXml(notification)));
        ToastNotification toast(xml);
        toast.Activated([onMainThread, id = notification.id](const auto &, const auto &arguments) {
            const QString button =
                QString::fromStdWString(std::wstring(arguments.template as<ToastActivatedEventArgs>().Arguments()));
            onMainThread([id, button](WinToastNotifier *self) { emit self->pressed(id, button); });
        });
        // Not asked beforehand whether toasts are on (ToastNotifier::Setting):
        // before the first Show, Windows throws at that.
        toast.Failed([onMainThread, fail](const auto &, const auto &) { onMainThread(fail); });
        m_native->toasts.insert_or_assign(notification.id, toast);
        ToastNotificationManager::CreateToastNotifier(appId).Show(toast);
    } catch (const winrt::hresult_error &error) {
        qWarning() << "toast failed:" << QString::fromWCharArray(error.message().c_str());
        m_native->toasts.erase(notification.id);
        emit failed(notification);
    }
}

void WinToastNotifier::withdraw(int id)
{
    const auto toast = m_native->toasts.find(id);
    if (toast == m_native->toasts.end()) {
        return;
    }
    try {
        ToastNotificationManager::CreateToastNotifier(appId).Hide(toast->second);
    } catch (const winrt::hresult_error &error) {
        qWarning() << "toast not taken back:" << QString::fromWCharArray(error.message().c_str());
    }
    m_native->toasts.erase(toast);
}

} // namespace speecher
