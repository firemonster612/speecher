#include "frontend/quick/host/QuickPhone.h"

#include "app/ApplicationController.h"
#include "app/PhoneTransfer.h"
#include "core/SettingsStore.h"
#include "frontend/quick/host/QmlValues.h"

namespace speecher {

namespace {

constexpr IdPair<PhoneTransferState> transferStates[]{
    {PhoneTransferState::Sent, "sent"},
    {PhoneTransferState::Interrupted, "interrupted"},
    {PhoneTransferState::NoNetwork, "noNetwork"},
    {PhoneTransferState::Failed, "failed"},
    {PhoneTransferState::Waiting, "waiting"},
};

} // namespace

QuickPhone::QuickPhone(ApplicationController *controller, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
{
}

QuickPhone::~QuickPhone() = default;

QString QuickPhone::state() const
{
    return m_transfer ? idOf(transferStates, m_transfer->state()) : QString();
}

QString QuickPhone::link() const
{
    return m_transfer ? m_transfer->link() : QString();
}

void QuickPhone::start()
{
    // A new transfer before the old one goes, so the old code stops working.
    const AppSettings settings = m_controller->settings()->dictationSnapshot();
    m_transfer = std::make_unique<PhoneTransfer>(settings);
    m_bundle = {{QStringLiteral("terms"), phoneTerms(settings).size()},
                {QStringLiteral("replacements"), phoneReplacements(settings).size()},
                {QStringLiteral("profiles"), settings.refinement.writingProfiles.size()}};
    connect(m_transfer.get(), &PhoneTransfer::stateChanged, this, &QuickPhone::changed);
    emit changed();
}

void QuickPhone::stop()
{
    if (!m_transfer) {
        return;
    }
    m_transfer.reset();
    emit changed();
}

} // namespace speecher
