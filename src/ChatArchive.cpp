#include "ChatArchive.h"

#include "Authentication.h"
#include "Channel.h"

#include <QDir>
#include <QJsonDocument>
#include <QSqlError>
#include <QUuid>

#include <stdexcept>

namespace
{
    void execute(QSqlQuery& query)
    {
        if (!query.exec())
        {
            throw std::runtime_error(
                query.lastError().text().toStdString()
            );
        }
    }

    QSqlQuery statement(
        const QSqlDatabase& db,
        const QString& sql)
    {
        QSqlQuery query(db);

        if (!query.prepare(sql))
        {
            throw std::runtime_error(
                query.lastError().text().toStdString()
            );
        }

        return query;
    }
}

ChatArchive::ChatArchive(const QString& directory)
    : database(
        QSqlDatabase::addDatabase(
            "QSQLITE",
            QUuid::createUuid().toString()
        )
    ),
    mediaDirectory(QDir(directory).filePath("media"))
{
    try
    {
        if (!QDir().mkpath(mediaDirectory))
        {
            throw std::runtime_error(
                "Could not create the chat data directory."
            );
        }

        database.setDatabaseName(
            QDir(directory).filePath("chat.sqlite3")
        );

        if (!database.open())
        {
            throw std::runtime_error(
                database.lastError().text().toStdString()
            );
        }

        const QStringList schema
        {
            "CREATE TABLE IF NOT EXISTS channels ("
            "id TEXT PRIMARY KEY, "
            "name TEXT UNIQUE NOT NULL)",

            "CREATE TABLE IF NOT EXISTS accounts ("
            "id TEXT UNIQUE NOT NULL, "
            "name TEXT UNIQUE NOT NULL, "
            "email TEXT UNIQUE NOT NULL, "
            "hash TEXT NOT NULL, "
            "role INTEGER NOT NULL DEFAULT 2)",

            "CREATE TABLE IF NOT EXISTS messages ("
            "id INTEGER PRIMARY KEY, "
            "channel TEXT NOT NULL, "
            "payload BLOB NOT NULL, "
            "attachment TEXT UNIQUE, "
            "size INTEGER)",

            "CREATE TABLE IF NOT EXISTS bans ("
            "user_id TEXT PRIMARY KEY, "
            "created_at INTEGER NOT NULL, "
            "expires_at INTEGER NOT NULL)",

            "CREATE INDEX IF NOT EXISTS messages_channel "
            "ON messages (channel, id)",

            "INSERT OR IGNORE INTO channels (id, name) "
            "VALUES ('1', 'general')"
        };

        for (const auto& sql : schema)
        {
            auto query = statement(database, sql);
            execute(query);
        }

        // Database migration for existing installations.
        auto migrateColumn = [this](
            const QString& table,
            const QString& column,
            const QString& definition)
        {
            auto query = statement(
                database,
                "PRAGMA table_info(" + table + ")"
            );

            execute(query);

            while (query.next())
            {
                if (query.value(1).toString() == column)
                {
                    return;
                }
            }

            auto alter = statement(
                database,
                "ALTER TABLE " + table +
                " ADD COLUMN " + column +
                " " + definition
            );

            execute(alter);
        };

        migrateColumn("accounts", "id", "TEXT");

        migrateColumn(
            "accounts",
            "role",
            "INTEGER NOT NULL DEFAULT 2"
        );

        // Generate UUIDs for accounts created before this update.
        auto missingAccounts = statement(
            database,
            "SELECT rowid FROM accounts "
            "WHERE id IS NULL OR id = ''"
        );

        execute(missingAccounts);

        QList<qint64> missingIDs;

        while (missingAccounts.next())
        {
            missingIDs.append(
                missingAccounts.value(0).toLongLong()
            );
        }

        for (qint64 rowid : missingIDs)
        {
            auto update = statement(
                database,
                "UPDATE accounts SET id = ? WHERE rowid = ?"
            );

            update.addBindValue(
                QUuid::createUuid().toString(
                    QUuid::WithoutBraces
                )
            );

            update.addBindValue(rowid);

            execute(update);
        }

        auto uniqueIDs = statement(
            database,
            "CREATE UNIQUE INDEX IF NOT EXISTS "
            "accounts_id_unique ON accounts(id)"
        );

        execute(uniqueIDs);
    }
    catch (...)
    {
        const QString connection =
            database.connectionName();

        database = {};

        QSqlDatabase::removeDatabase(connection);

        throw;
    }
}

ChatArchive::~ChatArchive()
{
    const QString connection =
        database.connectionName();

    database = {};

    QSqlDatabase::removeDatabase(connection);
}

void ChatArchive::restore(
    Authentication& authentication,
    QHash<QString, Channel*>& channels)
{
    auto accounts = statement(
        database,
        "SELECT id, name, email, hash, role "
        "FROM accounts ORDER BY rowid"
    );

    execute(accounts);

    while (accounts.next())
    {
        QString id = accounts.value(0).toString();
        QString name = accounts.value(1).toString();
        QString email = accounts.value(2).toString();
        QString hash = accounts.value(3).toString();

        int roleValue = accounts.value(4).toInt();

        UserRole role = UserRole::MEMBER;

        if (roleValue >= 0 && roleValue <= 2)
        {
            role = static_cast<UserRole>(roleValue);
        }

        authentication.restoreUser(
            id.toStdString(),
            name.toStdString(),
            email.toStdString(),
            hash.toStdString(),
            role
        );
    }

    auto savedChannels = statement(
        database,
        "SELECT id, name FROM channels"
    );

    execute(savedChannels);

    while (savedChannels.next())
    {
        const QString id =
            savedChannels.value(0).toString();

        const QString name =
            savedChannels.value(1).toString();

        auto* channel = new Channel(id, name);

        channels.insert(name, channel);

        auto recent = statement(
            database,
            "SELECT payload FROM messages "
            "WHERE channel = ? "
            "ORDER BY id DESC LIMIT ?"
        );

        recent.addBindValue(id);
        recent.addBindValue(Channel::MAX_HISTORY);

        execute(recent);

        QList<QJsonObject> history;

        while (recent.next())
        {
            history.prepend(
                QJsonDocument::fromJson(
                    recent.value(0).toByteArray()
                ).object()
            );
        }

        for (const auto& message : history)
        {
            channel->addMessage(message);
        }
    }
}

void ChatArchive::addChannel(
    const QString& id,
    const QString& name)
{
    auto query = statement(
        database,
        "INSERT INTO channels (id, name) VALUES (?, ?)"
    );

    query.addBindValue(id);
    query.addBindValue(name);

    execute(query);
}

void ChatArchive::addAccount(
    const QString& id,
    const QString& name,
    const QString& email,
    const QString& hash,
    UserRole role)
{
    auto query = statement(
        database,
        "INSERT INTO accounts "
        "(id, name, email, hash, role) "
        "VALUES (?, ?, ?, ?, ?)"
    );

    query.addBindValue(id);
    query.addBindValue(name);
    query.addBindValue(email);
    query.addBindValue(hash);
    query.addBindValue(static_cast<int>(role));

    execute(query);
}

void ChatArchive::addMessage(
    const QString& channel,
    const QJsonObject& message)
{
    const auto attachment =
        message["attachment"].toObject();

    auto query = statement(
        database,
        "INSERT INTO messages "
        "(channel, payload, attachment, size) "
        "VALUES (?, ?, ?, ?)"
    );

    query.addBindValue(channel);

    query.addBindValue(
        QJsonDocument(message).toJson(
            QJsonDocument::Compact
        )
    );

    query.addBindValue(
        attachment["id"].toVariant()
    );

    query.addBindValue(
        attachment["size"].toVariant()
    );

    execute(query);
}

QString ChatArchive::attachmentPath(
    const QString& id) const
{
    return QDir(mediaDirectory).filePath(id);
}

int ChatArchive::attachmentSize(
    const QString& channel,
    const QString& id) const
{
    auto query = statement(
        database,
        "SELECT size FROM messages "
        "WHERE channel = ? AND attachment = ?"
    );

    query.addBindValue(channel);
    query.addBindValue(id);

    execute(query);

    return query.next()
        ? query.value(0).toInt()
        : 0;
}

void ChatArchive::addBan(const BanRecord& ban)
{
    auto query = statement(
        database,
        "INSERT OR REPLACE INTO bans "
        "(user_id, created_at, expires_at) "
        "VALUES (?, ?, ?)"
    );

    query.addBindValue(ban.userID);
    query.addBindValue(ban.createdAt);
    query.addBindValue(ban.expiresAt);

    execute(query);
}

void ChatArchive::removeBan(const QString& userID)
{
    auto query = statement(
        database,
        "DELETE FROM bans WHERE user_id = ?"
    );

    query.addBindValue(userID);

    execute(query);
}

QList<ChatArchive::BanRecord> ChatArchive::getBans() const
{
    QList<ChatArchive::BanRecord> result;

    auto query = statement(
        database,
        "SELECT user_id, created_at, expires_at FROM bans"
    );

    execute(query);

    while (query.next())
    {
        result.append({
            query.value(0).toString(),
            query.value(1).toLongLong(),
            query.value(2).toLongLong()
        });
    }
    return result;
}

void ChatArchive::updateAccountRole(
    const QString& userID,
    UserRole role)
{
    auto query = statement(
        database,
        "UPDATE accounts SET role = ? WHERE id = ?"
    );

    query.addBindValue(static_cast<int>(role));
    query.addBindValue(userID);

    execute(query);

    if (query.numRowsAffected() != 1)
    {
        throw std::runtime_error(
            "Could not update account role."
        );
    }
}
