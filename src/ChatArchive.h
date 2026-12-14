#pragma once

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

    void restore(Authentication& authentication, QHash<QString, Channel*>& channels);
    void addChannel(const QString& id, const QString& name);
    void addAccount(const QString& name, const QString& email, const QString& hash);
    void addMessage(const QString& channel, const QJsonObject& message);
    QString attachmentPath(const QString& id) const;
    int attachmentSize(const QString& channel, const QString& id) const;

  private:
    QSqlDatabase database;
    QString mediaDirectory;
};
