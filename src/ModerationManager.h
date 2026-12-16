
#ifndef MODERATIONMANAGER_H
#define MODERATIONMANAGER_H

#include "User.h"
#include "ChatArchive.h"

#include <QString>
#include <QHash>
#include <QList>

class ModerationManager
{
private:
    ChatArchive& archive;

    QHash<QString, ChatArchive::BanRecord> bans;

public:
    explicit ModerationManager(ChatArchive& archive);

    void restoreBans();

    bool canModerate(
        const User* actor,
        const User* target
    ) const;

    bool banUser(
        User* actor,
        User* target,
        qint64 durationSeconds
    );

    bool unbanUser(
        User* actor,
        User* target
    );

    bool isBanned(const QString& userID);

    qint64 remainingBanTime(
        const QString& userID
    );

    bool promoteModerator(
        User* actor,
        User* target
    );

    bool demoteModerator(
        User* actor,
        User* target
    );
};

#endif
