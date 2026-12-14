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
      throw std::runtime_error(query.lastError().text().toStdString());
    }
  }

  QSqlQuery statement(const QSqlDatabase& db, const QString& sql)
  {
    QSqlQuery query(db);
    if (!query.prepare(sql))
    {
      throw std::runtime_error(query.lastError().text().toStdString());
    }
    return query;
  }
}

ChatArchive::ChatArchive(const QString& directory)
  : database(QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString())),
  mediaDirectory(QDir(directory).filePath("media"))
{
  try
  {
    if (!QDir().mkpath(mediaDirectory))
    {
      throw std::runtime_error("Could not create the chat data directory.");
    }
    database.setDatabaseName(QDir(directory).filePath("chat.sqlite3"));
    if (!database.open())
    {
      throw std::runtime_error(database.lastError().text().toStdString());
    }
    const QStringList schema{
      "CREATE TABLE IF NOT EXISTS channels (id TEXT PRIMARY KEY, name TEXT UNIQUE NOT NULL)",
        "CREATE TABLE IF NOT EXISTS accounts (name TEXT UNIQUE NOT NULL, email TEXT UNIQUE NOT NULL, hash TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS messages (id INTEGER PRIMARY KEY, channel TEXT NOT NULL, "
          "payload BLOB NOT NULL, attachment TEXT UNIQUE, size INTEGER)",
        "CREATE INDEX IF NOT EXISTS messages_channel ON messages (channel, id)",
        "INSERT OR IGNORE INTO channels (id, name) VALUES ('1', 'general')"
    };
    for (const auto& sql : schema)
    {
      auto query = statement(database, sql);
      execute(query);
    }
  }
  catch (...)
  {
    const QString connection = database.connectionName();
    database = {};
    QSqlDatabase::removeDatabase(connection);
    throw;
  }
}

ChatArchive::~ChatArchive()
{
  const QString connection = database.connectionName();
  database = {};
  QSqlDatabase::removeDatabase(connection);
}

void ChatArchive::restore(Authentication& authentication, QHash<QString, Channel*>& channels)
{
  auto accounts = statement(database, "SELECT name, email, hash FROM accounts ORDER BY rowid");
  execute(accounts);
  while (accounts.next())
  {
    authentication.restoreUser(accounts.value(0).toString().toStdString(),
        accounts.value(1).toString().toStdString(),
        accounts.value(2).toString().toStdString());
  }

  auto savedChannels = statement(database, "SELECT id, name FROM channels");
  execute(savedChannels);
  while (savedChannels.next())
  {
    const QString id = savedChannels.value(0).toString();
    const QString name = savedChannels.value(1).toString();
    auto* channel = new Channel(id, name);
    channels.insert(name, channel);

    auto recent = statement(database, "SELECT payload FROM messages WHERE channel = ? "
        "ORDER BY id DESC LIMIT ?");
    recent.addBindValue(id);
    recent.addBindValue(Channel::MAX_HISTORY);
    execute(recent);
    QList<QJsonObject> history;
    while (recent.next())
    {
      history.prepend(QJsonDocument::fromJson(recent.value(0).toByteArray()).object());
    }
    for (const auto& message : history)
    {
      channel->addMessage(message);
    }
  }
}

void ChatArchive::addChannel(const QString& id, const QString& name)
{
  auto query = statement(database, "INSERT INTO channels (id, name) VALUES (?, ?)");
  query.addBindValue(id);
  query.addBindValue(name);
  execute(query);
}

void ChatArchive::addAccount(const QString& name, const QString& email, const QString& hash)
{
  auto query = statement(database, "INSERT INTO accounts (name, email, hash) VALUES (?, ?, ?)");
  query.addBindValue(name);
  query.addBindValue(email);
  query.addBindValue(hash);
  execute(query);
}

void ChatArchive::addMessage(const QString& channel, const QJsonObject& message)
{
  const auto attachment = message["attachment"].toObject();
  auto query = statement(database, "INSERT INTO messages (channel, payload, attachment, size) VALUES (?, ?, ?, ?)");
  query.addBindValue(channel);
  query.addBindValue(QJsonDocument(message).toJson(QJsonDocument::Compact));
  query.addBindValue(attachment["id"].toVariant());
  query.addBindValue(attachment["size"].toVariant());
  execute(query);
}

QString ChatArchive::attachmentPath(const QString& id) const
{
  return QDir(mediaDirectory).filePath(id);
}

int ChatArchive::attachmentSize(const QString& channel, const QString& id) const
{
  auto query = statement(database, "SELECT size FROM messages WHERE channel = ? AND attachment = ?");
  query.addBindValue(channel);
  query.addBindValue(id);
  execute(query);
  return query.next() ? query.value(0).toInt() : 0;
}
