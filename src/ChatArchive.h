
#ifndef CHATARCHIVE_H
#define CHATARCHIVE_H

#include "User.h"

#include <QJsonObject>
#include <QHash>
#include <QSqlDatabase>
#include <QSqlQuery>

class Authentication;
class Channel;

class ChatArchive
{
public:
    explicit ChatArchive(const QString& directory);
    ~ChatArchive();

    void restore(
        Authentication& authentication,
        QHash<QString, Channel*>& channels
    );

    void addChannel(
        const QString& id,
        const QString& name
    );

    void addAccount(
        const QString& id,
        const QString& name,
        const QString& email,
        const QString& hash,
        UserRole role
    );

    void addMessage(
        const QString& channel,
        const QJsonObject& message
    );

    QString attachmentPath(const QString& id) const;

    int attachmentSize(
        const QString& channel,
        const QString& id
    ) const;

    struct BanRecord
    {
        QString userID;
        qint64 createdAt;
        qint64 expiresAt; // 0 = permanent
    };

    void addBan(const BanRecord& ban);

    void removeBan(const QString& userID);

    QList<BanRecord> getBans() const;

    void updateAccountRole(
        const QString& userID,
        UserRole role
        );

private:
    QSqlDatabase database;
    QString mediaDirectory;
};

#endif
