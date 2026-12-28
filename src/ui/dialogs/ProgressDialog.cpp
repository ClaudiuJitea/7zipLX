#include "ProgressDialog.h"
#include "DialogLayout.h"
#include "backend/ProgressState.h"

#include <QCloseEvent>
#include <QFormLayout>
#include <QIcon>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QScrollBar>
#include <QHBoxLayout>
#include <QLocale>

ProgressDialog::ProgressDialog(ProgressState *state, const QString &title, QWidget *parent)
    : QDialog(parent), m_state(state), m_plainTitle(title)
{
  m_clock.start();
  setWindowTitle(title);
  setWindowIcon(QIcon());
  setWindowModality(Qt::ApplicationModal);
  setMinimumWidth(600);
  setSizeGripEnabled(true);
  setObjectName(QStringLiteral("progressDialog"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(24, 22, 24, 18);
  layout->setSpacing(12);

  m_title = new QLabel(title, this);
  m_title->setObjectName(QStringLiteral("dialogHeading"));
  layout->addWidget(m_title);

  m_status = new QLabel(ProgressDialog::tr("Preparing..."), this);
  m_status->setObjectName(QStringLiteral("progressStatus"));
  m_status->setWordWrap(true);
  layout->addWidget(m_status);

  m_file = new QLabel(this);
  m_file->setObjectName(QStringLiteral("progressFile"));
  m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
  // One line, shortened to fit: a wrapped path would make the window jump.
  m_file->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  layout->addWidget(m_file);

  auto *form = new QFormLayout();
  configureDialogForm(form);
  m_bytesBar = new QProgressBar(this);
  m_bytesBar->setRange(0, 1000);
  m_bytesBar->setValue(0);
  form->addRow(ProgressDialog::tr("Progress:"), m_bytesBar);
  m_filesBar = new QProgressBar(this);
  m_filesBar->setRange(0, 1000);
  m_filesBar->setValue(0);
  form->addRow(ProgressDialog::tr("Files:"), m_filesBar);
  m_stats = new QLabel(this);
  m_stats->setObjectName(QStringLiteral("progressStats"));
  form->addRow(QString(), m_stats);
  layout->addLayout(form);

  m_messages = new QPlainTextEdit(this);
  m_messages->setObjectName(QStringLiteral("progressMessages"));
  m_messages->setReadOnly(true);
  m_messages->setMaximumBlockCount(1000);
  m_messages->setMinimumHeight(110);
  m_messages->hide(); // appears with the first message
  layout->addWidget(m_messages, 1);
  alignDialogFormLabels(form);

  auto *buttons = new QHBoxLayout();
  buttons->setContentsMargins(0, 4, 0, 0);
  buttons->addStretch();
  m_pause = new QPushButton(ProgressDialog::tr("Pause"), this);
  m_pause->setAutoDefault(false);
  m_pause->setMinimumWidth(100);
  buttons->addWidget(m_pause);
  m_cancel = new QPushButton(ProgressDialog::tr("Cancel"), this);
  m_cancel->setAutoDefault(false);
  m_cancel->setMinimumWidth(100);
  buttons->addWidget(m_cancel);
  layout->addLayout(buttons);

  connect(m_cancel, &QPushButton::clicked, this, &ProgressDialog::cancelClicked);
  connect(m_pause, &QPushButton::clicked, this, &ProgressDialog::pauseClicked);
  m_timer = new QTimer(this);
  m_timer->setInterval(100);
  connect(m_timer, &QTimer::timeout, this, &ProgressDialog::updateUi);
  m_timer->start();
  updateUi();
}

void ProgressDialog::cancelClicked()
{
  if (m_state)
    m_state->cancel();
  m_cancel->setEnabled(false);
  m_pause->setEnabled(false);
  m_cancel->setText(ProgressDialog::tr("Canceling..."));
  m_status->setText(ProgressDialog::tr("Canceling..."));
}

void ProgressDialog::closeEvent(QCloseEvent *event)
{
  cancelClicked();
  event->ignore();
}

void ProgressDialog::reject()
{
  cancelClicked();
}

void ProgressDialog::pauseClicked()
{
  if (!m_state)
    return;
  const bool pause = !m_state->isPaused();
  m_state->setPaused(pause);
  m_pause->setText(pause ? ProgressDialog::tr("Resume") : ProgressDialog::tr("Pause"));
  if (pause)
  {
    m_pausedSince = m_clock.elapsed();
  }
  else
  {
    m_pausedMs += m_clock.elapsed() - m_pausedSince;
    m_pausedSince = -1;
    m_lastTick = m_clock.elapsed();
  }
  updateUi();
}

void ProgressDialog::updateSpeed(quint64 bytesDone)
{
  const qint64 now = m_clock.elapsed();
  if (bytesDone < m_lastBytes) // the next archive or phase started
  {
    m_lastBytes = bytesDone;
    m_lastTick = now;
    return;
  }
  const qint64 ms = now - m_lastTick;
  if (ms < 500)
    return;
  const double current = double(bytesDone - m_lastBytes) * 1000.0 / double(ms);
  m_speed = m_speed <= 0.0 ? current : m_speed * 0.8 + current * 0.2;
  m_lastBytes = bytesDone;
  m_lastTick = now;
}

static QString duration(qint64 ms)
{
  const qint64 seconds = ms / 1000;
  const QString minutes = QStringLiteral("%1:%2").arg(seconds / 60 % 60, seconds >= 3600 ? 2 : 1, 10, QLatin1Char('0'))
                              .arg(seconds % 60, 2, 10, QLatin1Char('0'));
  return seconds >= 3600 ? QStringLiteral("%1:%2").arg(seconds / 3600).arg(minutes) : minutes;
}

void ProgressDialog::updateUi()
{
  if (!m_state)
    return;
  const ProgressSnapshot s = m_state->snapshot();
  const bool paused = m_state->isPaused();
  if (paused)
    m_status->setText(ProgressDialog::tr("Paused"));
  else if (!s.status.isEmpty() && !s.canceled)
    m_status->setText(s.status);
  m_file->setText(m_file->fontMetrics().elidedText(s.currentFile, Qt::ElideMiddle, qMax(200, m_file->width())));
  m_file->setToolTip(s.currentFile);

  auto setBar = [](QProgressBar *bar, quint64 done, quint64 total) {
    if (total == 0)
    {
      bar->setRange(0, 0);
    }
    else
    {
      bar->setRange(0, 1000);
      const double ratio = double(done) / double(total);
      bar->setValue(int(qBound(0.0, ratio, 1.0) * 1000.0));
    }
  };
  setBar(m_bytesBar, s.bytesDone, s.bytesTotal);
  setBar(m_filesBar, s.filesDone, s.filesTotal);

  const auto size = [](quint64 bytes) {
    return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
  };
  if (!paused)
    updateSpeed(s.bytesDone);
  QStringList parts;
  if (s.bytesTotal)
    parts << ProgressDialog::tr("%1 of %2").arg(size(qMin(s.bytesDone, s.bytesTotal)), size(s.bytesTotal));
  else if (s.bytesDone)
    parts << size(s.bytesDone);
  if (s.filesTotal)
    parts << ProgressDialog::tr("%1 of %2 files").arg(s.filesDone).arg(s.filesTotal);
  else if (s.filesDone)
    parts << ProgressDialog::tr("%n file(s)", nullptr, int(s.filesDone));
  if (m_speed >= 1.0)
    parts << ProgressDialog::tr("%1/s").arg(size(quint64(m_speed)));
  if (s.inSize && s.outSize)
    parts << ProgressDialog::tr("ratio %1%").arg(qMin<quint64>(999, s.outSize * 100 / s.inSize));
  const qint64 active = (paused ? m_pausedSince : m_clock.elapsed()) - m_pausedMs;
  QString times = ProgressDialog::tr("Elapsed %1").arg(duration(active));
  if (m_speed >= 1.0 && s.bytesTotal > s.bytesDone && active > 2000)
    times += QStringLiteral("  ·  ") +
             ProgressDialog::tr("about %1 left").arg(duration(qint64(double(s.bytesTotal - s.bytesDone) * 1000.0 / m_speed)));
  const QString stats = parts.join(QStringLiteral("  ·  ")) + QLatin1Char('\n') + times;
  if (s.bytesTotal)
    setWindowTitle(QStringLiteral("%1% – %2").arg(qMin<quint64>(100, s.bytesDone * 100 / s.bytesTotal)).arg(m_plainTitle));
  m_stats->setText(stats);

  if (s.messages != m_lastMessages)
  {
    m_lastMessages = s.messages;
    m_messages->show();
    m_messages->setPlainText(s.messages.join(QLatin1Char('\n')));
    m_messages->verticalScrollBar()->setValue(m_messages->verticalScrollBar()->maximum());
  }
}
