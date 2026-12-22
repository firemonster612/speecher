#include "platform/mac/MacNotifier.h"

#include <QPointer>

#include <functional>

#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>

@interface SpeecherNotificationDelegate : NSObject <UNUserNotificationCenterDelegate>
@end

@implementation SpeecherNotificationDelegate {
    std::function<void(int, QString)> _pressed;
}

- (instancetype)initWithPressed:(std::function<void(int, QString)>)pressed
{
    if ((self = [super init])) {
        _pressed = std::move(pressed);
    }
    return self;
}

// Without this macOS shows nothing while Speecher is the app in front.
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler
{
    (void)center;
    (void)notification;
    completionHandler(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler
{
    (void)center;
    const int id = response.notification.request.identifier.intValue;
    const BOOL onItself = [response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier];
    const QString button = onItself ? QString() : QString::fromNSString(response.actionIdentifier);
    const auto pressed = _pressed;
    dispatch_async(dispatch_get_main_queue(), ^{
        pressed(id, button);
        completionHandler();
    });
}

@end

namespace speecher {

struct MacNotifier::Native {
    UNUserNotificationCenter *center;
    // The center keeps only a weak reference.
    SpeecherNotificationDelegate *delegate;
    // By the ids of their buttons. The center takes them all at once.
    NSMutableDictionary<NSString *, UNNotificationCategory *> *categories;
};

MacNotifier::MacNotifier(QObject *parent)
    : Notifier(parent)
{
    if (!NSBundle.mainBundle.bundleIdentifier) {
        return;
    }
    const QPointer<MacNotifier> self(this);
    m_native = std::make_unique<Native>();
    m_native->center = UNUserNotificationCenter.currentNotificationCenter;
    m_native->delegate = [[SpeecherNotificationDelegate alloc] initWithPressed:[self](int id, const QString &button) {
        if (self) {
            emit self->pressed(id, button);
        }
    }];
    m_native->categories = [NSMutableDictionary dictionary];
    m_native->center.delegate = m_native->delegate;
    // An earlier run's, whose ids this one uses again.
    [m_native->center removeAllDeliveredNotifications];
}

MacNotifier::~MacNotifier() = default;

void MacNotifier::show(const Notification &notification)
{
    m_wanted.insert(notification.id);
    if (!m_native) {
        fail(notification);
        return;
    }
    const QPointer<MacNotifier> self(this);
    // A block keeps a reference as one, and this outlives the caller's.
    const Notification wanted = notification;
    // Asks the person only the first time.
    [m_native->center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                                    completionHandler:^(BOOL granted, NSError *) {
                                        dispatch_async(dispatch_get_main_queue(), ^{
                                            if (self) {
                                                granted ? self->send(wanted) : self->fail(wanted);
                                            }
                                        });
                                    }];
}

void MacNotifier::send(const Notification &notification)
{
    if (!m_wanted.contains(notification.id)) {
        return;
    }
    NSMutableArray<UNNotificationAction *> *actions = [NSMutableArray array];
    QStringList buttonIds;
    for (const NotificationButton &button : notification.buttons) {
        buttonIds.append(button.id + QLatin1Char(':') + button.text);
        [actions addObject:[UNNotificationAction actionWithIdentifier:button.id.toNSString()
                                                                title:button.text.toNSString()
                                                              options:button.opensWindow
                                                                          ? UNNotificationActionOptionForeground
                                                                          : UNNotificationActionOptionNone]];
    }
    NSString *categoryId = buttonIds.join(QLatin1Char(',')).toNSString();
    m_native->categories[categoryId] = [UNNotificationCategory categoryWithIdentifier:categoryId
                                                                              actions:actions
                                                                    intentIdentifiers:@[]
                                                                              options:UNNotificationCategoryOptionNone];
    [m_native->center setNotificationCategories:[NSSet setWithArray:m_native->categories.allValues]];

    UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
    content.title = notification.title.toNSString();
    content.body = notification.message.toNSString();
    content.categoryIdentifier = categoryId;
    UNNotificationRequest *request =
        [UNNotificationRequest requestWithIdentifier:QString::number(notification.id).toNSString()
                                             content:content
                                             trigger:nil];
    const QPointer<MacNotifier> self(this);
    const Notification wanted = notification;
    [m_native->center addNotificationRequest:request
                       withCompletionHandler:^(NSError *error) {
                           if (!error) {
                               return;
                           }
                           dispatch_async(dispatch_get_main_queue(), ^{
                               if (self) {
                                   self->fail(wanted);
                               }
                           });
                       }];
}

void MacNotifier::fail(const Notification &notification)
{
    if (m_wanted.remove(notification.id)) {
        emit failed(notification);
    }
}

void MacNotifier::withdraw(int id)
{
    if (m_wanted.remove(id) && m_native) {
        NSArray<NSString *> *identifiers = @[ QString::number(id).toNSString() ];
        [m_native->center removePendingNotificationRequestsWithIdentifiers:identifiers];
        [m_native->center removeDeliveredNotificationsWithIdentifiers:identifiers];
    }
}

} // namespace speecher
