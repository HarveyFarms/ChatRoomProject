#pragma once

#include <QJsonObject>
#include <QMimeDatabase>
#include <QRegularExpression>

namespace MediaProtocol
{
  constexpr int chunkSize = 4096; // 4 KiB
  constexpr int chunksPerBatch = 12; // 48 KiB per batch
  constexpr int maxSize = 32 * 1024 * 1024; // 32 * 1 Mib AKA 32 << 20
  constexpr int maxNameLength = 120; // str length of video file

  inline QString category(const QString& mime)
  {
    return mime.section('/', 0, 0);
  }

  inline bool supported(const QString& mime)
  {
    const QString kind = category(mime);
    return kind == "image" || kind == "video" || kind == "audio";
  }

  inline QString fileSuffix(const QString& name)
  {
    const QString suffix = name.section('.', -1).toLower();
    static const QRegularExpression valid("^[a-z0-9]{1,12}$");
    return name.contains('.') && valid.match(suffix).hasMatch()
      ? "." + suffix : QString();
  }
}
