#include "core/history/HistorySql.h"

#include <QDebug>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

namespace speecher::historysql {

bool run(const QString &connection, const QString &statement)
{
    QSqlQuery query(QSqlDatabase::database(connection));
    if (!query.exec(statement)) {
        qWarning().noquote() << "history store statement failed:" << statement.left(80) << query.lastError().text();
        return false;
    }
    return true;
}

void Where::add(const QString &condition, const QVariantList &conditionValues)
{
    conditions.append(condition);
    values.append(conditionValues);
}

void Where::addRange(const QDateTime &from, const QDateTime &to)
{
    if (from.isValid()) {
        add(QStringLiteral("entries.finished_at >= ?"), {from.toMSecsSinceEpoch()});
    }
    if (to.isValid()) {
        add(QStringLiteral("entries.finished_at < ?"), {to.toMSecsSinceEpoch()});
    }
}

QString Where::sql() const
{
    return conditions.join(QStringLiteral(" AND "));
}

QString Where::from() const
{
    return joinsIndex ? QStringLiteral("entries_fts JOIN entries ON entries.id = entries_fts.rowid")
                      : QStringLiteral("entries");
}

QString Where::newestFirst() const
{
    return joinsIndex ? QStringLiteral("entries_fts.rowid DESC") : QStringLiteral("entries.id DESC");
}

} // namespace speecher::historysql
