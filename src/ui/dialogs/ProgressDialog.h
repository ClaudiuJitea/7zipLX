#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QStringList>

class ProgressState;
class QLabel;
class QProgressBar;
class QPlainTextEdit;
class QPushButton;
class QTimer;

class ProgressDialog : public QDialog
{
  Q_OBJECT
public:
  explicit ProgressDialog(ProgressState *state, const QString &title, QWidget *parent = nullptr);

public slots:
  // Escape and the close button ask the operation to stop.  The dialog stays
  // until it has, because the worker is still using the archive.
  void reject() override;

protected:
  void closeEvent(QCloseEvent *event) override;

private slots:
  void updateUi();
  void cancelClicked();
  void pauseClicked();

private:
  void updateSpeed(quint64 bytesDone);

  ProgressState *m_state = nullptr;
  QLabel *m_title = nullptr;
  QLabel *m_status = nullptr;
  QLabel *m_file = nullptr;
  QLabel *m_stats = nullptr;
  QProgressBar *m_bytesBar = nullptr;
  QProgressBar *m_filesBar = nullptr;
  QPlainTextEdit *m_messages = nullptr;
  QPushButton *m_pause = nullptr;
  QPushButton *m_cancel = nullptr;
  QTimer *m_timer = nullptr;
  QStringList m_lastMessages;
  QString m_plainTitle;
  QElapsedTimer m_clock;
  qint64 m_pausedMs = 0;    // time spent paused so far
  qint64 m_pausedSince = -1;
  qint64 m_lastTick = 0;
  quint64 m_lastBytes = 0;
  double m_speed = 0.0;     // smoothed, bytes per second
};
