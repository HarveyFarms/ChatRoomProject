#include <QCoreApplication>
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QHash>
#include <QRegularExpression>
#include <QTimer>
#include <QTextStream>
#include <QStringList>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <memory>

#include <exception>

#include "Authentication.h"
#include "User.h"
#include "Channel.h"
#include "ChatArchive.h"
#include "MediaProtocol.h"
#include "ModerationManager.h"

class ChatServer : public QObject
{
  struct Upload
  {
    QString id;
    QString channel;
    QString name;
    QString caption;
    int size = 0;
    int received = 0;
    std::unique_ptr<QSaveFile> file;
  };

    QTcpServer listener;
    ChatArchive archive;
    ModerationManager moderation;
  QHash<QTcpSocket*, std::shared_ptr<Upload>> uploads;

  QHash<QTcpSocket*, QString> clients;
  Authentication authentication;
  QHash<QTcpSocket*, User*> authenticatedUsers;

  // Channel management
  QHash<QString, Channel*> channels;
  QHash<QTcpSocket*, QString> currentChannels;

  int nextChannelID = 1;

  static constexpr qint64 maxFrame = 8192;

  void log(const QString& s)
  {
    QTextStream(stdout) << s << Qt::endl;
  }

  void send(QTcpSocket* s, const QJsonObject& message)
  {
    if (s->state() != QAbstractSocket::ConnectedState)
    {
      return;
    }

    if (s->bytesToWrite() > Channel::MAX_PENDING_BYTES)
    {
      s->abort();
      return;
    }

    s->write(
        QJsonDocument(message).toJson(QJsonDocument::Compact)
        + '\n'
        );
  }

  void broadcast(const QJsonObject& message)
  {
    const auto sockets = clients.keys();

    for (auto* s : sockets)
    {
      if (!clients.value(s).isEmpty())
      {
        send(s, message);
      }
    }
  }

  void error(QTcpSocket* s, const QString& message)
  {
    send(s, {
        {"type", "error"},
        {"text", message}
        });
  }

    QJsonObject roster() const
    {
        QJsonArray usersArray;

        for (auto it = authenticatedUsers.cbegin();
             it != authenticatedUsers.cend(); ++it)
        {
            User* user = it.value();

            if (user == nullptr)
            {
                continue;
            }

            QString role;

            switch (user->getRole())
            {
                case UserRole::OWNER:
                    role = "Owner";
                    break;

                case UserRole::MODERATOR:
                    role = "Moderator";
                    break;

                case UserRole::MEMBER:
                    role = "Member";
                    break;
            }

            usersArray.append(QJsonObject{
                    {"username", QString::fromStdString(user->getUsername())},
                    {"role", role}
                });
        }

        return {
            {"type", "users"},
            {"users", usersArray}
        };
    }

  void announceRoster()
  {
    auto r = roster();
    broadcast(r);

    QStringList names;

    for (const auto& v : r["names"].toArray())
    {
      names.append(v.toString());
    }

    log(QString("Online (%1): %2")
        .arg(names.size())
        .arg(names.join(", ")));
  }

  // Find a channel using its name
  Channel* findChannel(const QString& name) const
  {
    return channels.value(name.toLower(), nullptr);
  }

  // Send available channels to a client
  void sendChannels(QTcpSocket* s)
  {
    QStringList names = channels.keys();
    names.sort(Qt::CaseInsensitive);

    QJsonArray array;

    for (const QString& name : names)
    {
      Channel* channel = channels.value(name);

      if (channel == nullptr)
      {
        continue;
      }

      array.append(QJsonObject{
          {"id", channel->getChannelID()},
          {"name", channel->getName()},
          {"members", channel->getMemberCount()}
          });
    }

    send(s, {
        {"type", "channels"},
        {"channels", array}
        });
  }

  // Remove a client from its current channel
  void leaveCurrentChannel(QTcpSocket* s)
  {
    uploads.remove(s);
    QString channelName = currentChannels.take(s);

    if (channelName.isEmpty())
    {
      return;
    }

    Channel* channel = findChannel(channelName);

    if (channel != nullptr)
    {
      channel->removeMember(s);
    }
  }

  // Join a channel
  void joinChannel(QTcpSocket* s, const QString& requestedName)
  {
    QString name = requestedName.trimmed().toLower();

    Channel* channel = findChannel(name);

    if (channel == nullptr)
    {
      error(s, "That channel does not exist.");
      return;
    }

    if (currentChannels.value(s) == name)
    {
      send(s, {
          {"type", "channel_joined"},
          {"name", channel->getName()},
          {"text", "You are already in this channel."}
          });

      return;
    }

    leaveCurrentChannel(s);

    if (!channel->addMember(s))
    {
      error(s, "Could not join that channel.");
      return;
    }

    currentChannels.insert(s, name);

    send(s, {
        {"type", "channel_joined"},
        {"id", channel->getChannelID()},
        {"name", channel->getName()},
        {"text", "Joined #" + channel->getName()}
        });

    // Send recent messages
    const auto history = channel->getMessageHistory();

    for (const QJsonObject& message : history)
    {
      send(s, message);
    }

    log(clients.value(s) + " joined #" + name);
  }

  // Create a new channel
  void createChannel(
      QTcpSocket* s,
      const QString& requestedName
      )
  {
    QString name = requestedName.trimmed().toLower();

    if (!QRegularExpression(
          "^[A-Za-z0-9_-]{1,24}$"
          ).match(requestedName.trimmed()).hasMatch())
    {
      error(s,
          "Channel names must contain 1-24 letters, "
          "numbers, underscores or hyphens.");

      return;
    }

    if (channels.contains(name))
    {
      error(s, "A channel with that name already exists.");
      return;
    }

    QString id = QString::number(nextChannelID);
    try
    {
      archive.addChannel(id, name);
    }
    catch (const std::exception& e)
    {
      log(QString::fromUtf8(e.what()));
      error(s, "Could not save the new channel.");
      return;
    }
    ++nextChannelID;

    Channel* channel = new Channel(id, name);

    channels.insert(name, channel);

    send(s, {
        {"type", "channel_created"},
        {"id", id},
        {"name", name},
        {"text", "Channel #" + name + " created."}
        });

    log("CHANNEL CREATED: #" + name);

    // Automatically join the creator
    joinChannel(s, name);

    sendChannels(s);
  }

  // Handle channel commands
  bool handleChannelCommand(
      QTcpSocket* s,
      const QJsonObject& m,
      const QString& type
      )
  {
    if (type == "channels")
    {
      sendChannels(s);
      return true;
    }

    if (type == "create_channel")
    {
      createChannel(s, m["name"].toString());
      return true;
    }

    if (type == "join_channel")
    {
      joinChannel(s, m["name"].toString());
      return true;
    }

    if (type == "leave_channel")
    {
      leaveCurrentChannel(s);

      send(s, {
          {"type", "channel_left"},
          {"text", "You left the channel."}
          });

      return true;
    }

    return false;
  }

    
    void handleModeration(QTcpSocket* s, const QJsonObject& m)
    {
        User* actor = authenticatedUsers.value(s, nullptr);

        if (actor == nullptr)
        {
            error(s, "You must be logged in to use moderation.");
            return;
        }

        const QString action = m["action"].toString();
        const QString targetName = m["target"].toString().trimmed();

        if (targetName.isEmpty())
        {
            error(s, "A target username is required.");
            return;
        }

        User* target = authentication.findUserByUsername(
            targetName.toStdString()
            );

        if (target == nullptr)
        {
            error(s, "User not found.");
            return;
        }

        if (action == "ban")
        {
            qint64 duration = 0;

            if (m.contains("duration"))
            {
                const QJsonValue value = m["duration"];

                if (!value.isDouble() ||
                    value.toDouble() < 1 ||
                    value.toDouble() > 315360000 ||
                    value.toDouble() != static_cast<double>(
                        static_cast<qint64>(value.toDouble())
                        ))
                {
                    error(s, "Invalid ban duration.");
                    return;
                }

                duration = static_cast<qint64>(value.toDouble());
            }

            if (!moderation.banUser(actor, target, duration))
            {
                error(s, "Could not ban this user. Check your permissions.");
                return;
            }

            send(s, {
                    {"type", "moderation_result"},
                    {"text", duration == 0
                     ? targetName + " has been permanently banned."
                     : targetName + " has been temporarily banned."}
                });

            // Disconnect the banned user if they are online.
            for (auto it = authenticatedUsers.cbegin();
                 it != authenticatedUsers.cend(); ++it)
            {
                if (it.value() == target)
                {
                    send(it.key(), {
                            {"type", "notice"},
                            {"text", "You have been banned."}
                        });

                    it.key()->disconnectFromHost();
                }
            }

            return;
        }

        if (action == "unban")
        {
            if (!moderation.unbanUser(actor, target))
            {
                error(s, "Could not unban this user. Check your permissions.");
                return;
            }

            send(s, {
                    {"type", "moderation_result"},
                    {"text", targetName + " has been unbanned."}
                });

            return;
        }

        if (action == "promote")
        {
            if (!moderation.promoteModerator(actor, target))
            {
                error(s, "Could not promote this user. Only the owner can promote members.");
                return;
            }

            send(s, {
                    {"type", "moderation_result"},
                    {"text", targetName + " has been promoted to moderator."}
                });

            return;
        }

        if (action == "demote")
        {
            if (!moderation.demoteModerator(actor, target))
            {
                error(s, "Could not demote this user. Only the owner can demote moderators.");
                return;
            }

            send(s, {
                    {"type", "moderation_result"},
                    {"text", targetName + " has been demoted to member."}
                });

            return;
        }

        error(s, "Unknown moderation command.");
    }



  void handle(QTcpSocket* s, const QJsonObject& m)
  {
    const QString type = m["type"].toString();

    // Registration and login before authentication
    if (!authenticatedUsers.contains(s))
    {
      if (type == "register")
      {
        QString name = m["username"].toString();
        QString email = m["email"].toString();
        QString password = m["password"].toString();

        if (!QRegularExpression(
              "^[A-Za-z0-9_-]{1,24}$"
              ).match(name).hasMatch())
        {
          error(s, "Invalid username.");
          return;
        }

        if (email.trimmed().isEmpty() ||
            password.isEmpty() ||
            password.size() > 1024)
        {
          error(s, "Email and password are required.");
          return;
        }

        try
        {
          User* user = authentication.registerUser(
              name.toStdString(),
              email.toStdString(),
              password.toStdString(),
              [this, &name, &email](
                  const std::string& id,
                  const std::string& hash,
                  UserRole role)
              {
                  archive.addAccount(
                      QString::fromStdString(id),
                      name,
                      email,
                      QString::fromStdString(hash),
                      role
                      );
              }
              );

          if (user == nullptr)
          {
            error(s,
                "Username or email is already registered.");
            return;
          }

          send(s, {
              {"type", "notice"},
              {"text",
              "Registration successful. Please log in."}
              });

          log("REGISTER " + name);
        }
        catch (const std::exception& e)
        {
          log(QString("Registration failed: %1")
              .arg(e.what()));

          error(s, "Registration failed.");
        }

        return;
      }

      if (type == "login")
      {
        QString name = m["username"].toString();
        QString password = m["password"].toString();

        if (name.isEmpty() ||
            password.isEmpty() ||
            password.size() > 1024)
        {
          error(s,
              "Username and password are required.");
          return;
        }

        User* candidate =
          authentication.findUserByUsername(
              name.toStdString()
              );

        if (candidate == nullptr ||
            moderation.isBanned(
                QString::fromStdString(candidate->getUserID())
                ) ||
            !candidate->verifyPassword(password.toStdString()))
        {
            error(s, "Invalid username or password.");
            return;
        }

        // Prevent duplicate connections
        for (auto it = authenticatedUsers.cbegin();
            it != authenticatedUsers.cend(); ++it)
        {
          if (it.value() == candidate)
          {
            error(s,
                "This account is already connected.");
            return;
          }
        }

        User* user = authentication.login(
            name.toStdString(),
            password.toStdString()
            );

        if (user == nullptr)
        {
          error(s, "Invalid username or password.");
          return;
        }

        authenticatedUsers.insert(s, user);

        clients[s] =
          QString::fromStdString(user->getUsername());

        const QString loggedInName = clients.value(s);

        send(s, {
            {"type", "welcome"},
            {"name", loggedInName},
            {"text",
            "Login successful. Welcome to the lobby."}
            });

        broadcast({
            {"type", "notice"},
            {"text", loggedInName + " joined the server."}
            });

        log("LOGIN " + loggedInName +
            " from " + s->peerAddress().toString());

        // Every user starts in general
        joinChannel(s, "general");

        announceRoster();
        return;
      }

      error(s, "Please register or log in first.");
      return;
    }

    // Authenticated commands
    if (handleChannelCommand(s, m, type))
    {
      return;
    }

    if (type == "moderation")
    {
        handleModeration(s, m);
        return;
    }

    if (type == "users")
    {
      send(s, roster());
    }
    else if (type.startsWith("media_"))
    {
      handleMedia(s, m, type);
    }
    else if (type == "chat")
    {
      QString message = m["text"].toString().trimmed();

      if (message.isEmpty() ||
          message.size() > 2000 ||
          message.contains('\n') ||
          message.contains('\r'))
      {
        error(s,
            "Send a single line of 1-2000 characters.");
        return;
      }

      QString channelName = currentChannels.value(s);

      if (channelName.isEmpty())
      {
        error(s,
            "Join a channel before sending messages.");
        return;
      }

      Channel* channel = findChannel(channelName);

      if (channel == nullptr ||
          !channel->hasMember(s))
      {
        error(s,
            "You are not a member of this channel.");
        return;
      }

      if (!publish(s, channel, message))
      {
        error(s, "Could not save this message. Try a shorter message.");
      }
    }
    else
    {
      error(s, "Unknown command.");
    }
  }

  bool publish(QTcpSocket* s, Channel* channel, const QString& text,
      const QJsonObject& attachment = {})
  {
    QJsonObject message{
      {"type", "chat"}, {"name", clients.value(s)},
      {"text", text}, {"channel", channel->getName()}
    };
    if (!attachment.isEmpty())
    {
      message.insert("attachment", attachment);
    }
    if (QJsonDocument(message).toJson(QJsonDocument::Compact).size() >= maxFrame)
    {
      return false;
    }

    try
    {
      archive.addMessage(channel->getChannelID(), message);
    }
    catch (const std::exception& e)
    {
      log(QString::fromUtf8(e.what()));
      return false;
    }
    channel->addMessage(message);
    channel->broadcast(message);
    return true;
  }

  void mediaError(QTcpSocket* s, const QString& action, const QString& text)
  {
    send(s, {{"type", "media_error"}, {"action", action}, {"text", text}});
  }

  void beginUpload(QTcpSocket* s, Channel* channel, const QJsonObject& m)
  {
    if (uploads.contains(s))
    {
      uploads.remove(s);
      mediaError(s, "upload", "An upload is already in progress. Try again.");
      return;
    }

    auto upload = std::make_shared<Upload>();
    upload->name = m["name"].toString().trimmed();
    upload->caption = m["text"].toString().trimmed();
    upload->size = m["size"].toInt();
    static const QRegularExpression invalidName(R"([/\\\x00-\x1f\x7f])");
    if (m["channel"].toString() != channel->getName())
    {
      mediaError(s, "upload", "The active channel changed. Attach the file again.");
      return;
    }
    if (upload->size <= 0 || upload->size > MediaProtocol::maxSize ||
        upload->name.isEmpty() || upload->name.size() > MediaProtocol::maxNameLength ||
        upload->name.contains(invalidName) || upload->caption.size() > 2000 ||
        upload->caption.contains('\n') || upload->caption.contains('\r'))
    {
      mediaError(s, "upload", "Use a valid filename, a one-line caption, and media up to 32 MiB.");
      return;
    }

    upload->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    upload->channel = channel->getChannelID();
    upload->file = std::make_unique<QSaveFile>(archive.attachmentPath(upload->id));
    if (!upload->file->open(QIODevice::WriteOnly))
    {
      mediaError(s, "upload", "Could not create the attachment.");
      return;
    }
    uploads.insert(s, upload);
    send(s, {{"type", "media_ready"}});
  }

  void finishUpload(QTcpSocket* s, Channel* channel, const Upload& upload)
  {
    if (upload.received != upload.size || !upload.file->commit())
    {
      mediaError(s, "upload", "The attachment upload did not finish.");
      return;
    }

    const QString path = archive.attachmentPath(upload.id);
    QMimeDatabase mimeDatabase;
    QString mime = mimeDatabase.mimeTypeForFile(path, QMimeDatabase::MatchContent).name();
    // ISO media containers can have the same signature for audio and video.
    const auto namedMime = mimeDatabase.mimeTypeForFile(upload.name, QMimeDatabase::MatchExtension).name();
    if (mime == "video/mp4" && namedMime == "audio/mp4")
    {
      mime = namedMime;
    }
    if (!MediaProtocol::supported(mime))
    {
      QFile::remove(path);
      mediaError(s, "upload", "This file is not a recognized image, video, or audio format.");
      return;
    }

    const QJsonObject attachment{
      {"id", upload.id}, {"name", upload.name}, {"mime", mime}, {"size", upload.size}
    };
    if (!publish(s, channel, upload.caption, attachment))
    {
      QFile::remove(path);
      mediaError(s, "upload", "Could not save the attachment message.");
      return;
    }
    send(s, {{"type", "media_saved"}});
  }

  void sendMediaBatch(QTcpSocket* s, Channel* channel, const QJsonObject& m)
  {
    const QString id = m["id"].toString();
    const int offset = m["offset"].toInt(-1);
    int size = 0;
    try
    {
      size = archive.attachmentSize(channel->getChannelID(), id);
    }
    catch (const std::exception& e)
    {
      log(QString::fromUtf8(e.what()));
    }

    QFile file(archive.attachmentPath(id));
    if (size <= 0 || offset < 0 || offset >= size || !file.open(QIODevice::ReadOnly) ||
        file.size() != size || !file.seek(offset))
    {
      mediaError(s, "download", "That attachment is unavailable in this channel.");
      return;
    }

    const int end = std::min(size, offset + MediaProtocol::chunkSize * MediaProtocol::chunksPerBatch);
    while (file.pos() < end && s->state() == QAbstractSocket::ConnectedState)
    {
      const auto length = std::min<qint64>(MediaProtocol::chunkSize, end - file.pos());
      const QByteArray data = file.read(length);
      if (data.size() != length)
      {
        mediaError(s, "download", "Could not read the attachment.");
        return;
      }
      send(s, {{"type", "media_data"}, {"id", id}, {"data", QString::fromLatin1(data.toBase64())}});
    }
    send(s, {{"type", "media_batch"}, {"id", id}, {"offset", end}});
  }

  void handleMedia(QTcpSocket* s, const QJsonObject& m, const QString& type)
  {
    if (type == "media_cancel")
    {
      uploads.remove(s);
      return;
    }

    auto* channel = findChannel(currentChannels.value(s));
    if (channel == nullptr)
    {
      if (type == "media_begin" || type == "media_get")
      {
        mediaError(s, type == "media_get" ? "download" : "upload",
            "Join a channel before transferring media.");
      }
      return;
    }

    if (type == "media_begin")
    {
      beginUpload(s, channel, m);
    }
    else if (type == "media_get")
    {
      sendMediaBatch(s, channel, m);
    }
    else if (type == "media_chunk" || type == "media_finish")
    {
      const auto upload = uploads.value(s);
      if (!upload || upload->channel != channel->getChannelID())
      {
        return;
      }
      if (type == "media_finish")
      {
        uploads.remove(s);
        finishUpload(s, channel, *upload);
        return;
      }

      const auto data = QByteArray::fromBase64(
          m["data"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
      if (data.isEmpty() || data.size() > MediaProtocol::chunkSize ||
          data.size() > upload->size - upload->received ||
          upload->file->write(data) != data.size())
      {
        uploads.remove(s);
        mediaError(s, "upload", "Invalid attachment data or disk write failed.");
        return;
      }
      upload->received += static_cast<int>(data.size());
    }
    else
    {
      error(s, "Unknown command.");
    }
  }

  void receive(QTcpSocket* s)
  {
    while (s->canReadLine())
    {
      QByteArray line = s->readLine(maxFrame + 1);

      if (!line.endsWith('\n') ||
          line.size() > maxFrame)
      {
        error(s, "Message too large.");
        s->disconnectFromHost();
        return;
      }

      QJsonParseError parse;

      auto doc = QJsonDocument::fromJson(line, &parse);

      if (parse.error != QJsonParseError::NoError ||
          !doc.isObject())
      {
        error(s, "Expected a JSON object.");
        continue;
      }

      handle(s, doc.object());

      if (s->state() != QAbstractSocket::ConnectedState)
      {
        return;
      }
    }

    if (s->bytesAvailable() >= maxFrame)
    {
      error(s, "Message too large.");
      s->disconnectFromHost();
    }
  }


  void acceptClient(QTcpSocket* s)
  {
    if (clients.size() >= 100)
    {
      s->disconnectFromHost();
      s->deleteLater();
      return;
    }

    clients.insert(s, QString());
    s->setReadBufferSize(16384);

    connect(s, &QTcpSocket::readyRead,
        this, [this, s]
        {
        receive(s);
        });

    connect(s, &QTcpSocket::disconnected,
        this, [this, s]
        {
        // Remove from channel
        leaveCurrentChannel(s);

        User* user = authenticatedUsers.take(s);

        if (user != nullptr)
        {
        authentication.logout(user);
        }

        const QString name = clients.take(s);

        if (!name.isEmpty())
        {
        log("LEAVE " + name);

        broadcast({
            {"type", "notice"},
            {"text", name + " left the server."}
            });

        announceRoster();
        }

        s->deleteLater();
        });

    // Require login within 30 seconds
    QTimer::singleShot(30000, s, [this, s]
        {
        if (clients.contains(s) &&
            clients.value(s).isEmpty())
        {
        s->disconnectFromHost();
        }
        });
  }

  public:

    explicit ChatServer(const QString& directory)
      : archive(directory),
      moderation(archive)
  {
    try
    {
      archive.restore(authentication, channels);
    }
    catch (...)
    {
      qDeleteAll(channels);
      throw;
    }
    for (const auto* channel : channels)
    {
      nextChannelID = std::max(nextChannelID, channel->getChannelID().toInt() + 1);
    }

    connect(&listener, &QTcpServer::newConnection,
        this, [this]
        {
        while (listener.hasPendingConnections())
        {
        acceptClient(listener.nextPendingConnection());
        }
        });
  }

  ~ChatServer() override
  {
    for (auto* socket : clients.keys())
    {
      socket->disconnect(this);
    }
    qDeleteAll(channels);
    channels.clear();
  }

  bool start(const QHostAddress& host, quint16 port)
  {
    if (!listener.listen(host, port))
    {
      log("Cannot listen: " + listener.errorString());
      return false;
    }

    log(QString("Listening on %1:%2")
        .arg(host.toString())
        .arg(listener.serverPort()));

    log("Online (0). Ctrl+C stops the server.");

    return true;
  }
};

int main(int argc, char** argv)
{
  QCoreApplication app(argc, argv);

  const auto args = app.arguments();

  bool ok = true;

  int port = args.size() > 1
    ? args[1].toInt(&ok)
    : 5050;

  QHostAddress host(
      args.size() > 2 ? args[2] : "127.0.0.1"
      );

  if (!ok ||
      port < 1 ||
      port > 65535 ||
      host.isNull() ||
      args.size() > 4)
  {
    QTextStream(stderr)
      << "Usage: chat_server [port=5050] "
      "[bind-address=127.0.0.1] [data-directory]\n";

    return 1;
  }

  app.setApplicationName("ChatRoomProject");
  const QString directory = args.size() > 3 ? args[3]
    : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  try
  {
    ChatServer server(directory);
    if (!server.start(host, static_cast<quint16>(port)))
    {
      return 1;
    }
    return app.exec();
  }
  catch (const std::exception& e)
  {
    QTextStream(stderr) << "Could not open chat archive: " << e.what() << Qt::endl;
    return 1;
  }
}
