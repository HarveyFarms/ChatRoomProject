#pragma once

#include <QWidget>
#include <QTemporaryFile>

#include <functional>
#include <memory>

class QLabel;
class QPushButton;
class QVBoxLayout;

class MediaPreview : public QWidget
{
  public:
    MediaPreview(const QString& name, const QString& mime,
        std::function<void(MediaPreview*)> request,
        std::function<void(MediaPreview*)> revealVideo, QWidget* parent);
    void loading();
    void unavailable(const QString& message);
    void display(std::unique_ptr<QTemporaryFile> file);

  private:
    void displayImage();
    void displayPlayer();

    const QString mime;
    const std::function<void(MediaPreview*)> revealVideo;
    QVBoxLayout* column;
    QPushButton* button;
    QLabel* status;
    std::unique_ptr<QTemporaryFile> file;
};
