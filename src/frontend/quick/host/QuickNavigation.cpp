#include "frontend/quick/host/QuickNavigation.h"

namespace speecher {

// Core and saved links may still name old ids; the UI's own QML names the
// new ones.
const QHash<QString, QString> &QuickNavigation::aliases()
{
    static const QHash<QString, QString> table{
        {QStringLiteral("dictation"), QStringLiteral("shortcuts")},
        {QStringLiteral("feedback"), QStringLiteral("popup")},
        {QStringLiteral("microphone"), QStringLiteral("audio")},
        {QStringLiteral("appearance"), QStringLiteral("general")},
        {QStringLiteral("updates"), QStringLiteral("about")},
        {QStringLiteral("refinement"), QStringLiteral("writing")},
        {QStringLiteral("profiles"), QStringLiteral("writing")},
        {QStringLiteral("apps"), QStringLiteral("writing")},
        {QStringLiteral("speech"), QStringLiteral("models")},
        {QStringLiteral("services"), QStringLiteral("models")},
        {QStringLiteral("recordings"), QStringLiteral("meetings")},
    };
    return table;
}

QuickNavigation::QuickNavigation(QObject *parent)
    : QObject(parent)
{
}

const QStringList &QuickNavigation::mainPages()
{
    static const QStringList pages{
        QStringLiteral("home"),       QStringLiteral("history"),  QStringLiteral("transcribe"), QStringLiteral("meetings"),
        QStringLiteral("writing"),    QStringLiteral("vocabulary"), QStringLiteral("models"),
    };
    return pages;
}

const QStringList &QuickNavigation::dialogPages()
{
    static const QStringList pages{
        QStringLiteral("general"), QStringLiteral("shortcuts"), QStringLiteral("popup"), QStringLiteral("audio"),
        QStringLiteral("pasting"), QStringLiteral("privacy"),   QStringLiteral("about"),
    };
    return pages;
}

bool QuickNavigation::isDialogPage(const QString &pageId)
{
    return dialogPages().contains(pageId);
}

QString QuickNavigation::canonicalPage(const QString &pageId)
{
    const QString id = aliases().value(pageId, pageId);
    return mainPages().contains(id) || isDialogPage(id) ? id : QStringLiteral("home");
}

QString QuickNavigation::current() const
{
    return m_current;
}

QString QuickNavigation::dialogPage() const
{
    return m_dialogPage;
}

QString QuickNavigation::pendingRow() const
{
    return m_pendingRow;
}

void QuickNavigation::setPendingRow(const QString &rowId)
{
    if (rowId == m_pendingRow) {
        return;
    }
    m_pendingRow = rowId;
    emit pendingRowChanged();
}

QString QuickNavigation::returnTo() const
{
    return m_returnTo;
}

void QuickNavigation::go(const QString &pageId)
{
    setReturnTo({});
    setPendingRow({});
    show(canonicalPage(pageId));
}

void QuickNavigation::goToRow(const QString &pageId, const QString &rowId)
{
    const QString page = canonicalPage(pageId);
    setReturnTo({});
    // Main's page stays built under the dialog.
    if (page == (isDialogPage(page) ? m_dialogPage : m_current)) {
        // The page is up already, so only this tells it to land again.
        m_pendingRow = rowId;
        emit pendingRowChanged();
    } else {
        setPendingRow(rowId);
    }
    show(page);
}

void QuickNavigation::follow(const QString &pageId, const QString &rowId, const QString &from)
{
    const QString page = canonicalPage(pageId);
    const QString origin = from.isEmpty() ? showing() : from;
    if (rowId.isEmpty()) {
        go(page);
    } else {
        goToRow(page, rowId);
    }
    // A link to the page it starts from leads nowhere to come back from, and
    // the dialog's way back is closing it, except to the setup assistant.
    const bool remembered = origin != page && (!isDialogPage(page) || origin == setupOrigin);
    setReturnTo(remembered ? origin : QString());
    if (origin == setupOrigin) {
        emit mainRequested();
    }
}

void QuickNavigation::openInMain(const QString &pageId, const QString &rowId)
{
    if (rowId.isEmpty()) {
        go(pageId);
    } else {
        goToRow(pageId, rowId);
    }
    emit mainRequested();
}

void QuickNavigation::goBack()
{
    const QString origin = m_returnTo;
    if (origin.isEmpty()) {
        return;
    }
    if (origin == setupOrigin) {
        setReturnTo({});
        emit setupRequested();
        return;
    }
    go(origin);
}

void QuickNavigation::openSettings()
{
    go(m_lastDialogPage);
}

void QuickNavigation::closeDialog()
{
    setDialogPage({});
}

void QuickNavigation::forgetReturnTo(const QString &from)
{
    if (m_returnTo == from) {
        setReturnTo({});
    }
}

QString QuickNavigation::showing() const
{
    return m_dialogPage.isEmpty() ? m_current : m_dialogPage;
}

void QuickNavigation::setDialogPage(const QString &pageId)
{
    if (pageId == m_dialogPage) {
        return;
    }
    m_dialogPage = pageId;
    emit dialogPageChanged();
}

void QuickNavigation::setReturnTo(const QString &from)
{
    if (from == m_returnTo) {
        return;
    }
    m_returnTo = from;
    emit returnToChanged();
}

void QuickNavigation::show(const QString &pageId)
{
    if (isDialogPage(pageId)) {
        m_lastDialogPage = pageId;
        setDialogPage(pageId);
    } else {
        setDialogPage({});
        if (pageId != m_current) {
            m_current = pageId;
            emit currentChanged();
        }
    }
    emit requested(pageId);
}

} // namespace speecher
