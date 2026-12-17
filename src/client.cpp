#include <QApplication>
#include <QWidget>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QFileDialog>
#include <QInputDialog>
#include <QFileInfo>
#include <QDir>
#include <utility>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QPushButton>
#include <QQueue>
#include <QLineEdit>
#include <QLabel>
#include <QFontDatabase>
#include <QTcpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTimer>
#include <QFontInfo>

#include "MediaPreview.h"
#include "MediaProtocol.h"

class TerminalWindow : public QWidget
{
  QTcpSocket socket;
  QTimer timeout;

  struct PreviewRequest
  {
    QPointer<MediaPreview> preview;
    QString id;
    QString name;
    int size;
  };

  QScrollArea* output;
  QWidget* transcript;
  QVBoxLayout* rows;
  QPushButton* fileButton;
  QPushButton* linkButton;

  QNetworkAccessManager network;
  QNetworkReply* linkReply = nullptr;
  std::unique_ptr<QTemporaryFile> linkFile;
  std::unique_ptr<QFile> uploadFile;
  bool sendingUpload = false;

  QQueue<PreviewRequest> pendingPreviews;
  PreviewRequest activePreview{};
  std::unique_ptr<QTemporaryFile> downloadFile;
  QLineEdit* input;
  QLabel* status;

  QString username;
  QString currentChannel;

  bool joined = false;

  void addRow(QWidget* row)
  {
    rows->insertWidget(rows->count() - 1, row);
    if (rows->count() > 2001)
    {
      std::unique_ptr<QLayoutItem> oldest(rows->takeAt(0));
      delete oldest->widget();
    }
    scrollToEnd();
  }

  void scrollToEnd()
  {
    QTimer::singleShot(0, output, [this]
        {
        rows->activate();
        auto* bar = output->verticalScrollBar();
        bar->setValue(bar->maximum());
        });
  }

  void print(const QString& text)
  {
    auto* label = new QLabel(text, transcript);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    addRow(label);
  }

  bool send(const QJsonObject& m)
  {
    QByteArray frame = QJsonDocument(m).toJson(QJsonDocument::Compact) + '\n';
    if (frame.size() > 8192 || socket.bytesToWrite() > 128 * 1024)
    {
      print("[error] Message too large or connection backed up.");
      return false;
    }
    return socket.state() == QAbstractSocket::ConnectedState &&
      socket.write(frame) == frame.size();
  }

  static QUrl mediaUrl(const QString& text)
  {
    const QUrl url(text, QUrl::StrictMode);
    return url.isValid() && (url.scheme() == "https" || url.scheme() == "http") &&
      !url.host().isEmpty() ? url : QUrl();
  }

  bool canAttach()
  {
    if (currentChannel.isEmpty() || socket.state() != QAbstractSocket::ConnectedState)
    {
      print("[info] Join a channel before attaching media.");
      return false;
    }
    if (uploadFile || linkReply)
    {
      print("[info] An attachment is already being sent.");
      return false;
    }
    return true;
  }

  bool postFile(std::unique_ptr<QFile> file, const QString& name, const QString& caption)
  {
    if (file->size() <= 0 || file->size() > MediaProtocol::maxSize)
    {
      print("[error] Choose a media file between 1 byte and 32 MiB.");
      return false;
    }

    sendingUpload = false;
    const bool sent = send({{"type", "media_begin"}, {"name", name},
        {"size", file->size()}, {"text", caption},
        {"channel", currentChannel}});
    if (sent)
    {
      uploadFile = std::move(file);
    }
    return sent;
  }

  void chooseFile()
  {
    if (!canAttach())
    {
      return;
    }
    const QString path = QFileDialog::getOpenFileName(this, "Attach media", {},
        "Media (*.png *.jpg *.jpeg *.gif *.webp *.avif *.mp4 *.webm *.mov *.mkv "
        "*.mp3 *.wav *.ogg *.opus *.flac *.m4a);;All files (*)");
    if (!path.isEmpty() && attachPath(path, input->text().trimmed()))
    {
      input->clear();
    }
    input->setFocus();
  }

  bool attachPath(const QString& path, const QString& caption)
  {
    if (!canAttach())
    {
      return false;
    }
    const QString absolutePath = path.startsWith("~/") ? QDir::home().filePath(path.mid(2)) : path;
    auto file = std::make_unique<QFile>(absolutePath);
    if (!file->open(QIODevice::ReadOnly))
    {
      print("[error] Could not open the attachment.");
      return false;
    }
    return postFile(std::move(file), QFileInfo(absolutePath).fileName(), caption);
  }

  void pumpUpload()
  {
    while (uploadFile && sendingUpload && socket.bytesToWrite() < 65536)
    {
      const auto data = uploadFile->read(MediaProtocol::chunkSize);
      if (data.isEmpty())
      {
        sendingUpload = false;
        if (uploadFile->error() == QFile::NoError)
        {
          if (!send({{"type", "media_finish"}}))
          {
            uploadFile.reset();
          }
        }
        else
        {
          send({{"type", "media_cancel"}});
          uploadFile.reset();
          print("[error] Could not read the attachment.");
        }
        return;
      }
      if (!send({{"type", "media_chunk"}, {"data", QString::fromLatin1(data.toBase64())}}))
      {
        uploadFile.reset();
        sendingUpload = false;
        return;
      }
    }
  }

  void cancelLink()
  {
    if (auto* reply = std::exchange(linkReply, nullptr))
    {
      reply->abort();
      reply->deleteLater();
    }
    linkFile.reset();
  }

  bool readLink()
  {
    const QByteArray data = linkReply->readAll();
    if (data.size() > MediaProtocol::maxSize - linkFile->pos() ||
        linkFile->write(data) != data.size())
    {
      print("[error] The link exceeds 32 MiB or could not be saved.");
      cancelLink();
      return false;
    }
    return true;
  }

  bool attachLink(const QUrl& url, const QString& caption)
  {
    if (!canAttach())
    {
      return false;
    }
    if (url.isEmpty())
    {
      print("[error] Enter a direct HTTP or HTTPS media URL.");
      return false;
    }
    linkFile = std::make_unique<QTemporaryFile>();
    if (!linkFile->open())
    {
      print("[error] Could not create a temporary media file.");
      linkFile.reset();
      return false;
    }

    QNetworkRequest request(url);
    request.setTransferTimeout(30000);
    linkReply = network.get(request);
    linkReply->setReadBufferSize(64 * 1024);
    auto* reply = linkReply;
    print("[media] Downloading attachment from link…");
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]
        {
        if (reply == linkReply)
        {
        readLink();
        }
        });
    connect(reply, &QNetworkReply::finished, this, [this, reply, caption]
        {
        if (reply != linkReply)
        {
        return;
        }
        if (reply->error() != QNetworkReply::NoError)
        {
        print("[error] Media URL could not be downloaded. " + reply->errorString());
        cancelLink();
        return;
        }
        if (!readLink())
        {
        return;
        }
        QString mime = reply->header(QNetworkRequest::ContentTypeHeader)
        .toString().section(';', 0, 0).trimmed().toLower();
        QString name = reply->url().fileName();
        name.replace(QRegularExpression(R"([/\\\x00-\x1f\x7f])"), "_");
        const QString suffix = MediaProtocol::fileSuffix(name);
        if (name.isEmpty())
        {
          name = "attachment";
        }
        name = name.left(MediaProtocol::maxNameLength - suffix.size());
        if (!suffix.isEmpty() && !name.endsWith(suffix, Qt::CaseInsensitive))
        {
          name += suffix;
        }
        else if (suffix.isEmpty())
        {
          const QString extension = QMimeDatabase().mimeTypeForName(mime).preferredSuffix();
          if (!extension.isEmpty())
          {
            name = name.left(MediaProtocol::maxNameLength - 1 - extension.size()) + "." + extension;
          }
        }

        linkReply = nullptr;
        reply->deleteLater();
        auto file = std::move(linkFile);
        if (mime == "text/html" || mime == "application/xhtml+xml")
        {
          print("[error] The link returned a web page. Use a direct media URL.");
          return;
        }
        if (!file->seek(0))
        {
          print("[error] Could not read downloaded media.");
          return;
        }
        postFile(std::move(file), name, caption);
        });
    return true;
  }

  void chooseLink()
  {
    if (!canAttach())
    {
      return;
    }
    bool ok = false;
    const auto text = QInputDialog::getText(this, "Attach media link", "Direct media URL",
        QLineEdit::Normal, {}, &ok);
    if (ok && attachLink(mediaUrl(text.trimmed()), input->text().trimmed()))
    {
      input->clear();
    }
    input->setFocus();
  }

  void requestMediaBatch()
  {
    if (!send({{"type", "media_get"}, {"id", activePreview.id},
          {"offset", downloadFile->size()}}))
    {
      finishPreview("Could not request this attachment.");
    }
  }

  void startNextPreview()
  {
    if (downloadFile)
    {
      return;
    }
    while (!pendingPreviews.isEmpty())
    {
      activePreview = pendingPreviews.dequeue();
      if (!activePreview.preview)
      {
        continue;
      }
      downloadFile = std::make_unique<QTemporaryFile>("chat-media-XXXXXX" +
          MediaProtocol::fileSuffix(activePreview.name));
      downloadFile->setFileTemplate(QDir::temp().filePath(downloadFile->fileTemplate()));
      if (!downloadFile->open())
      {
        activePreview.preview->unavailable("Could not make a temporary file.");
        downloadFile.reset();
        continue;
      }
      requestMediaBatch();
      return;
    }
    activePreview = {};
  }

  void finishPreview(const QString& problem = {})
  {
    auto file = std::move(downloadFile);
    if (activePreview.preview)
    {
      if (!problem.isEmpty())
      {
        activePreview.preview->unavailable(problem);
      }
      else
      {
        auto* bar = output->verticalScrollBar();
        const bool follow = bar->value() == bar->maximum();
        file->close();
        activePreview.preview->display(std::move(file));
        if (follow)
        {
          scrollToEnd();
        }
      }
    }
    activePreview = {};
    QTimer::singleShot(0, this, [this] { startNextPreview(); });
  }

  void showAttachment(const QJsonObject& message)
  {
    const auto attachment = message["attachment"].toObject();
    const QString id = attachment["id"].toString();
    const QString name = attachment["name"].toString();
    const QString mime = attachment["mime"].toString();
    const int size = attachment["size"].toInt();
    const QString channel = message["channel"].toString();
    if (id.isEmpty() || name.isEmpty() || !MediaProtocol::supported(mime) ||
        size <= 0 || size > MediaProtocol::maxSize)
    {
      return;
    }

    auto request = [this, id, name, size, channel](MediaPreview* preview)
    {
      if (channel != currentChannel || socket.state() != QAbstractSocket::ConnectedState)
      {
        preview->unavailable("Join #" + channel + " to retrieve this attachment.");
        return;
      }
      preview->loading();
      pendingPreviews.enqueue({preview, id, name, size});
      startNextPreview();
    };
    auto revealVideo = [this](MediaPreview* preview)
    {
      QTimer::singleShot(0, preview, [this, preview]
          {
          rows->activate();
          auto* bar = output->verticalScrollBar();
          const int top = preview->mapTo(transcript, QPoint()).y();
          const int bottom = top + preview->height();
          const int lowestVisible = bar->value() + output->viewport()->height();
          if (bottom > lowestVisible)
          {
          bar->setValue(qMin(top, bar->value() + bottom - lowestVisible + 8));
          }
          });
    };
    auto* preview = new MediaPreview(name, mime, request, revealVideo, transcript);
    addRow(preview);
    if (MediaProtocol::category(mime) == "image")
    {
      request(preview);
    }
  }

  void handleMedia(const QString& type, const QJsonObject& message)
  {
    if (type == "media_ready" && uploadFile)
    {
      sendingUpload = true;
      pumpUpload();
    }
    else if (type == "media_saved")
    {
      uploadFile.reset();
      sendingUpload = false;
    }
    else if (type == "media_error")
    {
      const QString error = message["text"].toString();
      if (message["action"].toString() == "download" && downloadFile)
      {
        finishPreview(error);
      }
      else if (message["action"].toString() == "upload")
      {
        uploadFile.reset();
        sendingUpload = false;
        print("[error] " + error);
      }
    }
    else if (downloadFile && message["id"].toString() == activePreview.id)
    {
      if (type == "media_data")
      {
        const QByteArray data = QByteArray::fromBase64(message["data"].toString().toLatin1(),
            QByteArray::AbortOnBase64DecodingErrors);
        if (data.isEmpty() || data.size() > activePreview.size - downloadFile->size() ||
            downloadFile->write(data) != data.size())
        {
          finishPreview("Invalid media data or disk write failed.");
        }
      }
      else if (type == "media_batch")
      {
        if (message["offset"].toInt(-1) != downloadFile->size() || !downloadFile->flush())
        {
          finishPreview("Could not save the complete attachment.");
        }
        else if (downloadFile->size() == activePreview.size || !activePreview.preview)
        {
          finishPreview();
        }
        else
        {
          requestMediaBatch();
        }
      }
    }
  }

  void resetTransfers()
  {
    cancelLink();
    uploadFile.reset();
    sendingUpload = false;
    if (downloadFile)
    {
      finishPreview("Media transfer interrupted.");
    }
    while (!pendingPreviews.isEmpty())
    {
      const auto request = pendingPreviews.dequeue();
      if (request.preview)
      {
        request.preview->unavailable("Media transfer interrupted.");
      }
    }
  }

  void updateStatus()
  {
    fileButton->setEnabled(joined && !currentChannel.isEmpty());
    linkButton->setEnabled(joined && !currentChannel.isEmpty());
    if (!joined)
    {
      status->setText("OFFLINE");
    }
    else if (currentChannel.isEmpty())
    {
      status->setText("ONLINE / NO CHANNEL / " + username);
    }
    else
    {
      status->setText(
          "ONLINE / #" + currentChannel + " / " + username
          );
    }
  }

  void help()
  {
    print(
        "CHAT ROOM / CHANNEL EDITION\n"
        "  /connect HOST PORT NAME  - connect to a server\n"
        "  /register EMAIL PASSWORD - create an account\n"
        "  /login PASSWORD          - log in to your account\n"
        "  /users                   - list online users\n"
        "  /channels                - list available channels\n"
        "  /create-channel NAME     - create a channel\n"
        "  /join NAME               - join a channel\n"
        "  /leave                   - leave current channel\n"
        "  /attach [PATH]           - attach a local media file\n"
        "  /attach-link URL         - attach a direct media URL\n"
        "  /disconnect              - leave the server\n"
        "  /clear   /help   /quit\n\n"
        "Example:\n"
        "  /connect 127.0.0.1 5050 Ryan\n"
        "  /register ryan@example.com TestPass123\n"
        "  /login TestPass123\n"
        "  /channels\n"
        "  /create-channel gaming\n"
        "  /join gaming\n\n"
        "  /mod help               - moderation commands\n"
        "  /mod ban USER           - permanently ban a user\n"
        "  /mod ban USER SECONDS   - temporarily ban a user\n"
        "  /mod unban USER         - unban a user\n"
        "  /mod promote USER       - promote a member\n"
        "  /mod demote USER        - demote a moderator\n"
        "After joining a channel, type a message and press Enter.\n"
        );
  }

  void command()
  {
    const QString text = input->text().trimmed();
    input->clear();

    if (text.isEmpty())
    {
      return;
    }

    if (text == "/clear")
    {
      while (rows->count() > 1)
      {
        std::unique_ptr<QLayoutItem> item(rows->takeAt(0));
        delete item->widget();
      }
      return;
    }

    if (text == "/help")
    {
      help();
      return;
    }

    if (text == "/quit")
    {
      close();
      return;
    }

    if (text == "/disconnect")
    {
      timeout.stop();
      socket.abort();

      resetTransfers();
      joined = false;
      currentChannel.clear();

      updateStatus();
      return;
    }

    const auto parts =
      text.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);

    if (parts[0] == "/connect")
    {
      if (socket.state() != QAbstractSocket::UnconnectedState)
      {
        print("[info] Use /disconnect before connecting again.");
        return;
      }

      bool ok = false;

      int port = parts.size() == 4
        ? parts[2].toInt(&ok)
        : 0;

      if (!ok ||
          port < 1 ||
          port > 65535 ||
          !QRegularExpression("^[A-Za-z0-9_-]{1,24}$")
          .match(parts.value(3)).hasMatch())
      {
        print(
            "Usage: /connect HOST PORT NAME "
            "(name: 1-24 letters, digits, _ or -)"
            );
        return;
      }

      username = parts[3];

      print("[system] Connecting to " +
          parts[1] + ":" + parts[2] + " ...");

      status->setText("CONNECTING ...");
      timeout.start(10000);

      socket.connectToHost(
          parts[1],
          static_cast<quint16>(port)
          );

      return;
    }

    // Registration
    if (parts[0] == "/register")
    {
      if (socket.state() != QAbstractSocket::ConnectedState)
      {
        print("[error] Connect to a server first.");
        return;
      }

      if (joined)
      {
        print("[error] Disconnect before registering another account.");
        return;
      }

      if (parts.size() != 3)
      {
        print("Usage: /register EMAIL PASSWORD");
        return;
      }

      send({
          {"type", "register"},
          {"username", username},
          {"email", parts[1]},
          {"password", parts[2]}
          });

      print("[system] Registration request sent.");
      return;
    }

    // Login
    if (parts[0] == "/login")
    {
      if (socket.state() != QAbstractSocket::ConnectedState)
      {
        print("[error] Connect to a server first.");
        return;
      }

      if (joined)
      {
        print("[info] You are already logged in.");
        return;
      }

      if (parts.size() != 2)
      {
        print("Usage: /login PASSWORD");
        return;
      }

      send({
          {"type", "login"},
          {"username", username},
          {"password", parts[1]}
          });

      print("[system] Login request sent.");
      return;
    }

    // All commands below require authentication
    if (!joined)
    {
      print("[info] Log in first. Type /help.");
      return;
    }

    // List channels
    if (parts[0] == "/channels")
    {
      if (parts.size() != 1)
      {
        print("Usage: /channels");
        return;
      }

      send({
          {"type", "channels"}
          });

      return;
    }

    // Create a channel
    if (parts[0] == "/create-channel")
    {
      if (parts.size() != 2)
      {
        print("Usage: /create-channel NAME");
        return;
      }

      send({
          {"type", "create_channel"},
          {"name", parts[1]}
          });

      return;
    }

    // Join a channel
    if (parts[0] == "/join")
    {
      if (parts.size() != 2)
      {
        print("Usage: /join NAME");
        return;
      }

      send({
          {"type", "join_channel"},
          {"name", parts[1]}
          });

      return;
    }

    // Leave current channel
    if (parts[0] == "/leave")
    {
      if (parts.size() != 1)
      {
        print("Usage: /leave");
        return;
      }

      send({
          {"type", "leave_channel"}
          });

      return;
    }

    // List online users
    if (text == "/users")
    {
      send({
          {"type", "users"}
          });

      return;
    }

    
// Moderation commands
    if (parts[0] == "/mod")
    {
        if (parts.size() == 2 && parts[1] == "help")
        {
            print(
                "MODERATION COMMANDS\n"
                "/mod ban USER\n"
                "/mod ban USER SECONDS\n"
                "/mod unban USER\n"
                "/mod promote USER\n"
                "/mod demote USER\n"
                );
            return;
        }

        if (parts.size() < 3 || parts.size() > 4)
        {
            print("Usage: /mod ban|unban|promote|demote USER [SECONDS]");
            return;
        }

        const QString action = parts[1].toLower();

        if (action != "ban" &&
            action != "unban" &&
            action != "promote" &&
            action != "demote")
        {
            print("[error] Unknown moderation action.");
            return;
        }

        if (action != "ban" && parts.size() != 3)
        {
            print("[error] This command does not accept a duration.");
            return;
        }

        QJsonObject request{
            {"type", "moderation"},
            {"action", action},
            {"target", parts[2]}
        };

        if (parts.size() == 4)
        {
            bool ok = false;

            qint64 duration = parts[3].toLongLong(&ok);

            if (!ok || duration <= 0 || duration > 315360000)
            {
                print("[error] Duration must be between 1 and 315360000 seconds.");
                return;
            }

            request.insert("duration", static_cast<double>(duration));
        }

        send(request);
        return;
    }


    if (parts[0] == "/attach")
    {
      if (parts.size() == 1)
      {
        chooseFile();
        return;
      }
      static const QRegularExpression arguments(R"args(^\s*(?:"([^"]+)"|([^"\s]+))(?:\s+(.*))?$)args");
      const auto match = arguments.match(text.mid(QString("/attach").size()));
      if (!match.hasMatch())
      {
        print("Usage: /attach \"path to file\" [caption]");
        return;
      }
      const QString path = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
      attachPath(path, match.captured(3));
      return;
    }

    if (parts[0] == "/attach-link")
    {
      if (parts.size() < 2)
      {
        chooseLink();
      }
      else
      {
        attachLink(mediaUrl(parts[1]), parts.mid(2).join(' '));
      }
      return;
    }

    if (const auto url = mediaUrl(text); !url.isEmpty())
    {
      attachLink(url, {});
      return;
    }

    // Unknown commands
    if (text.startsWith('/'))
    {
      print("Unknown command. Type /help.");
      return;
    }

    // Send a chat message
    if (currentChannel.isEmpty())
    {
      print("[info] Join a channel before sending messages.");
      return;
    }

    send({
        {"type", "chat"},
        {"text", text}
        });
  }


  void receive()
  {
    while (socket.canReadLine())
    {
      auto line = socket.readLine(8193);

      if (line.size() > 8192 || !line.endsWith('\n'))
      {
        print("[error] Invalid server frame.");
        socket.abort();
        return;
      }

      QJsonParseError parse;

      auto doc = QJsonDocument::fromJson(line, &parse);

      if (parse.error != QJsonParseError::NoError ||
          !doc.isObject())
      {
        print("[error] Invalid server response.");
        socket.abort();
        return;
      }

      auto m = doc.object();
      QString type = m["type"].toString();

      // Successful login
      if (type == "welcome")
      {
        joined = true;
        currentChannel.clear();

        timeout.stop();

        updateStatus();

        print("[connected] " + m["text"].toString());
      }

      // Online users
      else if (type == "users")
      {
          QJsonArray usersArray = m["users"].toArray();

          print("----- ONLINE USERS -----");

          for (const auto& value : usersArray)
          {
              QJsonObject user = value.toObject();

              print(
                  user["username"].toString()
                  + " | Role: "
                  + user["role"].toString()
                  );
          }

          print("------------------------");

          print("Online users: " + QString::number(usersArray.size()));
      }

      // Available channels
      else if (type == "channels")
      {
        QJsonArray channels = m["channels"].toArray();

        print("----- AVAILABLE CHANNELS -----");

        if (channels.isEmpty())
        {
          print("No channels available.");
        }

        for (const auto& value : channels)
        {
          QJsonObject channel = value.toObject();

          print(
              "#" + channel["name"].toString()
              + " | Members: "
              + QString::number(channel["members"].toInt())
              );
        }

        print("------------------------------");
      }

      // Channel successfully created
      else if (type == "channel_created")
      {
        print("[channel] " + m["text"].toString());
      }

      // Successfully joined a channel
      else if (type == "channel_joined")
      {
        if (currentChannel != m["name"].toString())
        {
          resetTransfers();
          currentChannel = m["name"].toString();
        }

        updateStatus();

        print("[channel] " + m["text"].toString());
      }

      // Left a channel
      else if (type == "channel_left")
      {
        resetTransfers();
        currentChannel.clear();

        updateStatus();

        print("[channel] " + m["text"].toString());
      }

      // Chat messages
      else if (type == "chat")
      {
        QString channel = m["channel"].toString();

        print(
            "[" + channel + "] "
            + m["name"].toString()
            + "> "
            + m["text"].toString()
            );
        showAttachment(m);
      }
      else if (type.startsWith("media_"))
      {
        handleMedia(type, m);
      }

      // Notices, errors and moderation responses
      else if (type == "notice" ||
               type == "error" ||
               type == "moderation_result")
      {
          print("[" + type + "] " + m["text"].toString());
      }
    }

    // Only an incomplete frame remains after draining all complete lines.
    if (socket.bytesAvailable() >= 8192)
    {
      print("[error] Server frame too large.");
      socket.abort();
    }
  }
  public:

  TerminalWindow()
  {
    setWindowTitle("Chat Room — Terminal");
    resize(860, 560);
    setMinimumSize(520, 320);

    const auto family = QFontInfo(QFontDatabase::systemFont(QFontDatabase::FixedFont)).family();
    setStyleSheet(QString(
          "QWidget {background:#080a09;color:#b8efc5;font-size:14px;font-family:'%1';}"
          "QScrollArea {border:1px solid #243a2b;}"
          "QLineEdit,QPushButton {border:1px solid #31563c;padding:8px;"
          "background:#0d120f;}"
          "QPushButton:disabled {color:#6a8270;}"
          "QPushButton:hover {background:#1a2c20;}"
          "QLabel#status {color:#73ac82;padding:6px;}"
          ).arg(family));

    auto* layout = new QVBoxLayout(this);

    status = new QLabel("OFFLINE", this);

    status->setObjectName("status");

    output = new QScrollArea(this);
    output->setWidgetResizable(true);
    output->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    transcript = new QWidget(output);
    rows = new QVBoxLayout(transcript);
    rows->setSizeConstraint(QLayout::SetMinimumSize);
    rows->setContentsMargins(10, 10, 10, 10);
    rows->setSpacing(5);
    rows->addStretch();
    output->setWidget(transcript);

    input = new QLineEdit(this);
    input->setMaxLength(2000);

    input->setPlaceholderText(
        "> Type /help or /connect 127.0.0.1 5050 Ryan"
        );

    layout->addWidget(status);
    layout->addWidget(output, 1);
    fileButton = new QPushButton("Attach file…", this);
    linkButton = new QPushButton("Attach link…", this);
    connect(fileButton, &QPushButton::clicked, this, [this] { chooseFile(); });
    connect(linkButton, &QPushButton::clicked, this, [this] { chooseLink(); });
    auto* composer = new QHBoxLayout;
    composer->addWidget(input, 1);
    composer->addWidget(fileButton);
    composer->addWidget(linkButton);
    layout->addLayout(composer);
    updateStatus();

    connect(&socket, &QTcpSocket::bytesWritten, this, [this] { pumpUpload(); });

    timeout.setSingleShot(true);
    socket.setReadBufferSize(16384);

    // Input handling
    connect(input, &QLineEdit::returnPressed,
        this, [this]
        {
        command();
        });

    // TCP connected
    connect(&socket, &QTcpSocket::connected,
        this, [this]
        {
        print("[system] TCP connected. Please log in or register.");

        timeout.stop();

        status->setText("CONNECTED / NOT AUTHENTICATED");
        });

    // Incoming messages
    connect(&socket, &QTcpSocket::readyRead,
        this, [this]
        {
        receive();
        });

    // Disconnection
    connect(&socket, &QTcpSocket::disconnected,
        this, [this]
        {
        resetTransfers();
        joined = false;
        currentChannel.clear();

        timeout.stop();

        updateStatus();

        print("[system] Disconnected from server.");
        });

    // Connection errors
    connect(&socket, &QTcpSocket::errorOccurred,
        this, [this](QAbstractSocket::SocketError)
        {
        timeout.stop();

        resetTransfers();
        joined = false;
        currentChannel.clear();

        updateStatus();

        print("[error] " + socket.errorString());

        socket.abort();
        });

    // Connection timeout
    connect(&timeout, &QTimer::timeout,
        this, [this]
        {
        print("[error] Connection timed out.");

        socket.abort();

        resetTransfers();
        joined = false;
        currentChannel.clear();

        updateStatus();
        });

    help();

    input->setFocus();
  }

  ~TerminalWindow() override
  {
    socket.disconnect(this);
    cancelLink();
  }
};

int main(int argc, char** argv)
{
  QApplication app(argc, argv);

  TerminalWindow window;
  window.show();

  return app.exec();
}
