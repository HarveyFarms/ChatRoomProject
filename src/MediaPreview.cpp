#include "MediaPreview.h"
#include "MediaProtocol.h"

#include <QAudioOutput>
#include <QGraphicsScene>
#include <QGraphicsVideoItem>
#include <QGraphicsView>
#include <QImageReader>
#include <QLabel>
#include <QMediaPlayer>
#include <QMovie>
#include <QPushButton>
#include <QSlider>
#include <QUrl>
#include <QVBoxLayout>

namespace
{
  const QSize previewSize(440, 260);

  QLabel* label(const QString& text, QWidget* parent)
  {
    auto* result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    return result;
  }
}

MediaPreview::MediaPreview(const QString& name, const QString& mime,
    std::function<void(MediaPreview*)> request,
    std::function<void(MediaPreview*)> revealVideo, QWidget* parent)
  : QWidget(parent), mime(mime), revealVideo(std::move(revealVideo))
{
  column = new QVBoxLayout(this);
  column->setContentsMargins(12, 0, 0, 6);
  column->setSpacing(4);
  column->addWidget(label(name, this));

  button = new QPushButton(MediaProtocol::category(mime) == "image"
      ? "Show image" : "Load media", this);
  column->addWidget(button, 0, Qt::AlignLeft);
  connect(button, &QPushButton::clicked, this, [this, request = std::move(request)]
      {
      request(this);
      });

  status = label({}, this);
  status->hide();
  column->addWidget(status);
}

void MediaPreview::loading()
{
  button->setEnabled(false);
  status->setText("Loading attachment…");
  status->show();
}

void MediaPreview::unavailable(const QString& message)
{
  button->setEnabled(true);
  status->setText(message);
  status->show();
}

void MediaPreview::display(std::unique_ptr<QTemporaryFile> attachment)
{
  file = std::move(attachment);
  button->hide();
  status->hide();
  if (MediaProtocol::category(mime) == "image")
  {
    displayImage();
  }
  else
  {
    displayPlayer();
  }
}

void MediaPreview::displayImage()
{
  QImageReader reader(file->fileName());
  reader.setAutoTransform(true);
  const QSize original = reader.size();
  const QSize scaled = original.scaled(previewSize, Qt::KeepAspectRatio);
  if (original.isValid() && (original.width() > scaled.width() ||
        original.height() > scaled.height()))
  {
    reader.setScaledSize(scaled);
  }

  auto* image = label({}, this);
  if (reader.supportsAnimation() && reader.imageCount() != 1)
  {
    auto* animation = new QMovie(file->fileName(), {}, image);
    animation->setScaledSize(reader.scaledSize());
    image->setMovie(animation);
    connect(animation, &QMovie::error, image, [image, animation]
        {
        image->setText(animation->lastErrorString());
        });
    animation->start();
  }
  else
  {
    const QImage decoded = reader.read();
    if (decoded.isNull())
    {
      image->setText(reader.errorString());
    }
    else
    {
      const QPixmap pixmap = QPixmap::fromImage(decoded);
      image->setPixmap(pixmap.size().boundedTo(previewSize) == pixmap.size()
          ? pixmap : pixmap.scaled(previewSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
  }
  column->addWidget(image, 0, Qt::AlignLeft);
}

void MediaPreview::displayPlayer()
{
  auto* player = new QMediaPlayer(this);
  auto* controls = new QWidget(this);
  controls->setFixedWidth(previewSize.width());
  auto* layout = new QHBoxLayout(controls);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* play = new QPushButton("Play", controls);
  auto* seek = new QSlider(Qt::Horizontal, controls);
  seek->setAccessibleName("Playback position");
  seek->setRange(0, 0);
  seek->setEnabled(false);
  layout->addWidget(play);
  layout->addWidget(seek, 1);
  column->addWidget(controls, 0, Qt::AlignLeft);

  QGraphicsView* view = nullptr;
  if (MediaProtocol::category(mime) == "video")
  {
    auto* scene = new QGraphicsScene(this);
    scene->setSceneRect(QRectF(QPointF(), QSizeF(previewSize)));
    auto* video = new QGraphicsVideoItem;
    video->setSize(QSizeF(previewSize));
    scene->addItem(video);
    player->setVideoOutput(video);

    view = new QGraphicsView(scene, this);
    view->setFrameShape(QFrame::NoFrame);
    view->setFixedSize(previewSize);
    view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view->setBackgroundBrush(QColor("#080a09"));
    column->addWidget(view, 0, Qt::AlignLeft);
    view->hide();
  }

  connect(player, &QMediaPlayer::hasAudioChanged, player, [player](bool available)
      {
      if (available && !player->audioOutput())
      {
      player->setAudioOutput(new QAudioOutput(player));
      }
      });
  connect(play, &QPushButton::clicked, player, [this, player, view]
      {
      if (player->playbackState() == QMediaPlayer::PlayingState)
      {
      player->pause();
      return;
      }
      if (player->source().isEmpty())
      {
      player->setSource(QUrl::fromLocalFile(file->fileName()));
      }
      if (view && !view->isVisible())
      {
      view->show();
      revealVideo(this);
      }
      player->play();
      });
  connect(player, &QMediaPlayer::playbackStateChanged, play, [play](auto state)
      {
      play->setText(state == QMediaPlayer::PlayingState ? "Pause" : "Play");
      });
  connect(player, &QMediaPlayer::durationChanged, seek, [seek](qint64 duration)
      {
      seek->setMaximum(static_cast<int>(duration));
      });
  connect(player, &QMediaPlayer::seekableChanged, seek, &QSlider::setEnabled);
  connect(player, &QMediaPlayer::positionChanged, seek, [seek](qint64 position)
      {
      if (!seek->isSliderDown())
      {
      seek->setValue(static_cast<int>(position));
      }
      });
  connect(seek, &QSlider::actionTriggered, player, [player, seek]
      {
      player->setPosition(seek->sliderPosition());
      });
  connect(player, &QMediaPlayer::errorOccurred, this, [this](auto, const QString& message)
      {
      status->setText("Playback failed. " + message);
      status->show();
      });
}
