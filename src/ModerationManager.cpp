#include "ModerationManager.h"

#include <QDateTime>

ModerationManager::ModerationManager(ChatArchive& archive)
    : archive(archive)
{
    restoreBans();
}

void ModerationManager::restoreBans()
{
    bans.clear();

    const qint64 now = QDateTime::currentSecsSinceEpoch();

    for (const ChatArchive::BanRecord& ban : archive.getBans())
    {
        // Remove expired temporary bans.
        if (ban.expiresAt != 0 && ban.expiresAt <= now)
        {
            archive.removeBan(ban.userID);
            continue;
        }

        bans.insert(ban.userID, ban);
    }
}

bool ModerationManager::canModerate(
    const User* actor,
    const User* target
) const
{
    if (actor == nullptr || target == nullptr || actor == target)
    {
        return false;
    }

    const UserRole actorRole = actor->getRole();
    const UserRole targetRole = target->getRole();

    // Nobody can moderate the owner.
    if (targetRole == UserRole::OWNER)
    {
        return false;
    }

    // Owner can moderate moderators and members.
    if (actorRole == UserRole::OWNER)
    {
        return true;
    }

    // Moderators can only moderate regular members.
    if (actorRole == UserRole::MODERATOR)
    {
        return targetRole == UserRole::MEMBER;
    }

    return false;
}

bool ModerationManager::banUser(
    User* actor,
    User* target,
    qint64 durationSeconds
)
{
    if (!canModerate(actor, target) || durationSeconds < 0)
    {
        return false;
    }

    const QString userID =
        QString::fromStdString(target->getUserID());

    const qint64 now = QDateTime::currentSecsSinceEpoch();

    ChatArchive::BanRecord ban;
    ban.userID = userID;
    ban.createdAt = now;
    ban.expiresAt = durationSeconds == 0
        ? 0
        : now + durationSeconds;

    try
    {
        archive.addBan(ban);
    }
    catch (...)
    {
        return false;
    }

    bans.insert(userID, ban);
    target->ban();

    return true;
}

bool ModerationManager::unbanUser(
    User* actor,
    User* target
)
{
    if (!canModerate(actor, target))
    {
        return false;
    }

    const QString userID =
        QString::fromStdString(target->getUserID());

    if (!bans.contains(userID))
    {
        return false;
    }

    try
    {
        archive.removeBan(userID);
    }
    catch (...)
    {
        return false;
    }

    bans.remove(userID);
    target->unban();

    return true;
}

bool ModerationManager::isBanned(const QString& userID)
{
    auto it = bans.find(userID);

    if (it == bans.end())
    {
        return false;
    }

    // Permanent ban.
    if (it->expiresAt == 0)
    {
        return true;
    }

    const qint64 now = QDateTime::currentSecsSinceEpoch();

    // Temporary ban has expired.
    if (it->expiresAt <= now)
    {
        try
        {
            archive.removeBan(userID);
        }
        catch (...)
        {
            // Keep the ban active if removal failed.
            return true;
        }

        bans.erase(it);
        return false;
    }

    return true;
}

qint64 ModerationManager::remainingBanTime(
    const QString& userID
)
{
    if (!isBanned(userID))
    {
        return 0;
    }

    const auto it = bans.constFind(userID);

    if (it == bans.cend())
    {
        return 0;
    }

    // -1 means permanent.
    if (it->expiresAt == 0)
    {
        return -1;
    }

    return qMax(
        qint64(0),
        it->expiresAt - QDateTime::currentSecsSinceEpoch()
    );
}

bool ModerationManager::promoteModerator(
    User* actor,
    User* target)
{
    if (actor == nullptr ||
        target == nullptr ||
        actor == target ||
        actor->getRole() != UserRole::OWNER ||
        target->getRole() != UserRole::MEMBER)
    {
        return false;
    }

    try
    {
        archive.updateAccountRole(
            QString::fromStdString(target->getUserID()),
            UserRole::MODERATOR
            );
    }
    catch (...)
    {
        return false;
    }

    target->setRole(UserRole::MODERATOR);
    return true;
}

bool ModerationManager::demoteModerator(
    User* actor,
    User* target)
{
    if (actor == nullptr ||
        target == nullptr ||
        actor == target ||
        actor->getRole() != UserRole::OWNER ||
        target->getRole() != UserRole::MODERATOR)
    {
        return false;
    }

    try
    {
        archive.updateAccountRole(
            QString::fromStdString(target->getUserID()),
            UserRole::MEMBER
        );
    }
    catch (...)
    {
        return false;
    }

    target->setRole(UserRole::MEMBER);
    return true;
}
