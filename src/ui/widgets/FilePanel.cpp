#include "FilePanel.h"
#include "FileView.h"
#include "PanelTransfer.h"
#include "PathLineEdit.h"
#include "models/LocalFsModel.h"
#include "models/ArchiveFolderModel.h"
#include "models/RootModel.h"
#include "backend/ArchiveTypes.h"
#include "backend/ArchiveWriteBack.h"
#include "backend/ProgressState.h"
#include "backend/PromptDispatcher.h"
#include "ui/Theme.h"

#include <QComboBox>
#include <QLineEdit>
#include <QToolButton>
#include <QStyle>
#include <QHeaderView>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QDesktopServices>
#include <QTableView>
#include <QUrl>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QEvent>
#include <QContextMenuEvent>
#include <QLocale>
#include <QTimer>
#include <QDirIterator>
#include <QTemporaryDir>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <algorithm>
#include <utility>

FilePanel::FilePanel(QWidget *parent) : QWidget(parent)
{
  setObjectName(QStringLiteral("filePanel"));
  setAttribute(Qt::WA_StyledBackground, true);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *top = new QHBoxLayout();
  top->setContentsMargins(6, 6, 6, 4);
  top->setSpacing(5);
  m_backButton = new QToolButton(this);
  m_backButton->setAutoRaise(true);
  m_backButton->setToolTip(FilePanel::tr("Back (Alt+Left)"));
  m_backButton->setIcon(Theme::toolbarIcon(QStringLiteral("back.svg")));
  m_backButton->setIconSize(QSize(16, 16));
  m_backButton->setEnabled(false);
  top->addWidget(m_backButton);
  m_upButton = new QToolButton(this);
  m_upButton->setAutoRaise(true);
  m_upButton->setToolTip(FilePanel::tr("Up one level (Backspace)"));
  m_upButton->setIcon(Theme::toolbarIcon(QStringLiteral("up.svg")));
  m_upButton->setIconSize(QSize(16, 16));
  top->addWidget(m_upButton);
  m_pathBar = new QComboBox(this);
  m_pathBar->setObjectName(QStringLiteral("panelPathBar"));
  m_pathBar->setLineEdit(new PathLineEdit(m_pathBar, false));
  m_pathBar->setInsertPolicy(QComboBox::NoInsert);
  m_pathBar->setToolTip(FilePanel::tr("Type a folder or an archive (Ctrl+L)"));
  m_pathBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_pathBar->setMinimumHeight(32);
  top->addWidget(m_pathBar, 1);
  m_refreshButton = new QToolButton(this);
  m_refreshButton->setAutoRaise(true);
  m_refreshButton->setToolTip(FilePanel::tr("Refresh (Ctrl+R)"));
  m_refreshButton->setIcon(Theme::toolbarIcon(QStringLiteral("refresh.svg")));
  m_refreshButton->setIconSize(QSize(16, 16));
  top->addWidget(m_refreshButton);
  layout->addLayout(top);

  m_view = new FileView(this, this);
  m_view->setObjectName(QStringLiteral("fileView"));
  m_view->setAlternatingRowColors(true);
  m_view->setSortingEnabled(true);
  m_view->setShowGrid(false);
  m_view->setFrameShape(QFrame::NoFrame);
  m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_view->setWordWrap(false);
  m_view->setIconSize(QSize(18, 18));
  m_view->horizontalHeader()->setStretchLastSection(false);
  m_view->horizontalHeader()->setHighlightSections(false);
  m_view->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  m_view->verticalHeader()->setVisible(false);
  m_view->verticalHeader()->setDefaultSectionSize(29);
  m_view->viewport()->setContextMenuPolicy(Qt::CustomContextMenu);
  m_view->installEventFilter(this);
  m_view->viewport()->installEventFilter(this);
  m_pathBar->installEventFilter(this);
  m_pathBar->lineEdit()->installEventFilter(this);
  layout->addWidget(m_view, 1);

  m_status = new QLabel(this);
  m_status->setObjectName(QStringLiteral("panelStatus"));
  m_status->setContentsMargins(4, 1, 4, 1);
  layout->addWidget(m_status);

  m_localModel = new LocalFsModel(this);
  m_archiveModel = new ArchiveFolderModel(this);
  m_rootModel = new RootModel(this);

  setMode(LocalMode);
  connect(m_pathBar->lineEdit(), &QLineEdit::returnPressed, this, &FilePanel::onPathEntered);
  connect(m_pathBar, &QComboBox::activated, this, [this](int index) { navigateTo(m_pathBar->itemText(index)); });
  connect(m_backButton, &QToolButton::clicked, this, [this] { goBack(); });
  connect(m_upButton, &QToolButton::clicked, this, [this] { goUp(); });
  connect(m_refreshButton, &QToolButton::clicked, this, &FilePanel::refresh);
  connect(m_view, &QTableView::activated, this, &FilePanel::onActivated);
  connect(m_view, &QTableView::clicked, this, &FilePanel::activeRequested);
  connect(m_localModel, &LocalFsModel::pathChanged, this, [this](const QString &p) {
    m_lastLocalPath = p;
    if (m_mode == LocalMode)
    {
      updatePathBar();
      emit pathChanged(p);
    }
  });
  connect(m_archiveModel, &ArchiveFolderModel::pathChanged, this, [this](const QString &) {
    if (m_mode == ArchiveMode)
    {
      updatePathBar();
      emit pathChanged(displayPath());
      updateStatus();
    }
  });
  connectModelSignals();

  setLocalPath(QDir::homePath());
}

void FilePanel::setMode(Mode mode)
{
  m_mode = mode;
  switch (mode)
  {
    case LocalMode:
      m_view->setModel(m_localModel);
      break;
    case ArchiveMode:
      m_view->setModel(m_archiveModel);
      break;
    case RootMode:
      m_view->setModel(m_rootModel);
      break;
  }
  auto *header = m_view->horizontalHeader();
  header->setSectionResizeMode(QHeaderView::Interactive);
  header->setSectionResizeMode(0, QHeaderView::Stretch);
  for (int i = 1; i < m_view->model()->columnCount(); ++i)
    header->setSectionResizeMode(i, QHeaderView::ResizeToContents);
  if (mode == LocalMode)
  {
    m_view->setColumnHidden(2, false);
    m_view->setColumnHidden(4, true); // permissions are in Properties
  }
  else if (mode == ArchiveMode)
  {
    for (int i = 4; i < m_view->model()->columnCount(); ++i)
      m_view->setColumnHidden(i, true);
  }
  connectSelectionModel();
  m_view->sortByColumn(0, Qt::AscendingOrder);
  updatePathBar();
  applyNameFilter();
}

void FilePanel::setLocalPath(const QString &path)
{
  const QString previous = m_mode == LocalMode ? m_localModel->path() : QString();
  if (!m_travelling && !previous.isEmpty() && QDir::cleanPath(previous) != QDir::cleanPath(path))
  {
    m_back.append(previous);
    if (m_back.size() > 50)
      m_back.removeFirst();
    m_forward.clear();
  }
  closeArchive();
  m_lastLocalPath = path;
  setMode(LocalMode);
  m_localModel->setPath(path);
  updatePathBar();
  emit pathChanged(m_localModel->path());
  updateStatus();
}

void FilePanel::setShowHidden(bool show)
{
  m_localModel->setShowHidden(show);
}

void FilePanel::setShowDots(bool show)
{
  m_showDots = show;
  m_localModel->setShowDots(show);
  m_archiveModel->setShowParentRow(show);
  for (ArchiveFolderModel *model : m_archiveParents)
    if (model)
      model->setShowParentRow(show);
}

void FilePanel::setShowGrid(bool show)
{
  m_view->setShowGrid(show);
}

void FilePanel::updateThemeIcons()
{
  if (m_backButton)
    m_backButton->setIcon(Theme::toolbarIcon(QStringLiteral("back.svg")));
  if (m_upButton)
    m_upButton->setIcon(Theme::toolbarIcon(QStringLiteral("up.svg")));
  if (m_refreshButton)
    m_refreshButton->setIcon(Theme::toolbarIcon(QStringLiteral("refresh.svg")));
}

void FilePanel::setFlatMode(bool flat)
{
  m_flatMode = flat;
  m_localModel->setFlatMode(flat);
  if (m_mode == ArchiveMode && m_archiveModel && m_archiveModel->isOpen())
  {
    if (m_archiveModel->setFlatMode(flat))
    {
      updatePathBar();
      emit pathChanged(displayPath());
      updateStatus();
    }
  }
  else if (m_mode == LocalMode)
  {
    updateStatus();
  }
}

void FilePanel::setRootMode()
{
  closeArchive();
  setMode(RootMode);
  m_rootModel->refresh();
  updatePathBar();
  emit pathChanged(FilePanel::tr("Computer"));
  updateStatus();
}

bool FilePanel::openArchive(const QString &path, ProgressState *progress, PromptDispatcher *prompts,
                            QString *error, const QString &password, const QString &formatHint)
{
  auto session = std::make_unique<ArchiveSession>();
  if (!session->open(path, formatHint, progress, prompts, error, password))
    return false;
  showArchive(std::move(session));
  return true;
}

void FilePanel::showArchive(std::unique_ptr<ArchiveSession> session)
{
  clearNestedArchives();
  m_savedArchiveSelection.clear();
  m_savedArchivePrefix.clear();
  m_savedArchiveRoot.clear();
  m_archiveModel->setSession(std::move(session));
  m_archiveRootDisplay = m_archiveModel->path();
  setMode(ArchiveMode);
  if (m_flatMode)
    setFlatMode(true);
  updatePathBar();
  emit pathChanged(displayPath());
  updateStatus();
}

void FilePanel::clearNestedArchives()
{
  for (ArchiveFolderModel *model : m_archiveParents)
  {
    if (!model)
      continue;
    model->close();
    delete model;
  }
  m_archiveParents.clear();
  m_archiveParentRoots.clear();
  m_archiveTemps.clear();
}

// The system's temporary folder is often a RAM disk.  Use the cache folder for
// an archive that would fill it.
static QString nestedTempTemplate(quint64 expectedSize)
{
  const QString name = QStringLiteral("/7ziplx-XXXXXX");
  const QString system = QDir::tempPath();
  if (QStorageInfo(system).bytesAvailable() > qint64(expectedSize) * 2 + (qint64(256) << 20))
    return system + name;
  const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  return !cache.isEmpty() && QDir().mkpath(cache) ? cache + name : system + name;
}

NestedArchive FilePanel::extractNestedArchive(ArchiveSession *parent, int item, const QString &formatHint,
                                              ProgressState *progress, PromptDispatcher *prompts)
{
  NestedArchive nested;
  if (!parent || !parent->isOpen() || item < 0 || item >= parent->itemCount())
  {
    nested.result.error = FilePanel::tr("No archive is open");
    return nested;
  }
  const ArchiveEntryInfo entry = parent->item(item);
  if (entry.isDir)
    return nested;
  nested.name = entry.name;
  // Compressors such as xz and zstd do not always store the original size.
  const quint64 packed = quint64(QFileInfo(parent->archivePath()).size());
  const quint64 expected = entry.size ? entry.size : packed * 5;
  nested.temp = std::make_shared<QTemporaryDir>(nestedTempTemplate(expected));
  if (!nested.temp->isValid())
  {
    nested.result.error = FilePanel::tr("Cannot create a temporary directory");
    return nested;
  }

  ExtractOptions options;
  options.outputDir = nested.temp->path();
  options.pathMode = 2; // no paths: a single file is extracted directly
  options.overwriteMode = 1;
  options.password = parent->password();
  nested.result = parent->extract({item}, options, progress, prompts);
  if (!nested.result.ok)
    return nested;

  QDirIterator it(nested.temp->path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
  if (!it.hasNext())
  {
    nested.result.ok = false;
    nested.result.error = FilePanel::tr("The extracted item is not a file");
    return nested;
  }
  auto session = std::make_unique<ArchiveSession>();
  QString error;
  if (!session->open(it.next(), formatHint, progress, prompts, &error, parent->password()))
  {
    nested.result.ok = false;
    nested.result.canceled = progress && progress->isCanceled();
    nested.result.error = error;
    return nested;
  }
  nested.session = std::move(session);
  return nested;
}

bool FilePanel::showNestedArchive(NestedArchive nested)
{
  if (!nested.session || !m_archiveModel || !m_archiveModel->session())
    return false;
  const QString parentDisplay = displayPath();
  // photos.tar.gz shows the files right away; the photos.tar in between is an
  // implementation detail that nobody wants to see.
  const bool tarball = m_archiveModel->session()->isCompressedTar();

  auto *model = new ArchiveFolderModel(this);
  model->setShowParentRow(m_showDots);
  connectArchiveModelSignals(model);
  model->setSession(std::move(nested.session));
  connect(model, &ArchiveFolderModel::pathChanged, this, [this, model](const QString &) {
    if (m_mode == ArchiveMode && m_archiveModel == model)
    {
      updatePathBar();
      emit pathChanged(displayPath());
      updateStatus();
    }
  });
  m_archiveParents.append(m_archiveModel);
  m_archiveParentRoots.append(m_archiveRootDisplay);
  m_archiveTemps.append(nested.temp);
  m_archiveModel = model;
  m_archiveRootDisplay = tarball ? parentDisplay : parentDisplay + QLatin1Char('/') + nested.name;
  setMode(ArchiveMode);
  if (m_flatMode)
    setFlatMode(true);
  updatePathBar();
  emit pathChanged(displayPath());
  updateStatus();
  return true;
}

bool FilePanel::openNestedArchive(int row, ProgressState *progress, PromptDispatcher *prompts, QString *error,
                                  const QString &formatHint)
{
  NestedArchive nested = extractNestedArchive(m_archiveModel ? m_archiveModel->session() : nullptr, row,
                                              formatHint, progress, prompts);
  if (!nested.session)
  {
    if (error)
      *error = nested.result.error;
    return false;
  }
  return showNestedArchive(std::move(nested));
}

void FilePanel::closeArchive()
{
  clearNestedArchives();
  m_archiveRootDisplay.clear();
  if (m_archiveModel->isOpen())
    m_archiveModel->close();
  if (m_mode == ArchiveMode)
  {
    setMode(LocalMode);
    m_localModel->setPath(m_lastLocalPath.isEmpty() ? QDir::homePath() : m_lastLocalPath);
    updatePathBar();
  }
}

void FilePanel::leaveArchive()
{
  if (m_mode != ArchiveMode)
    return;
  const QFileInfo archive(rootArchivePath());
  if (!archive.absoluteDir().exists())
  {
    closeArchive();
    return;
  }
  setLocalPath(archive.absolutePath());
  selectLocalPathsWhenLoaded({archive.absoluteFilePath()});
}

void FilePanel::refresh()
{
  if (m_mode == LocalMode)
    m_localModel->refresh();
  else if (m_mode == ArchiveMode)
    m_archiveModel->refresh();
  else
    m_rootModel->refresh();
  updateStatus();
}

bool FilePanel::goUp()
{
  if (m_mode == ArchiveMode)
  {
    const QString leaving = archiveRelativePath().section(QLatin1Char('/'), -1, -1, QString::SectionSkipEmpty);
    if (m_archiveModel->up())
    {
      updatePathBar();
      emit pathChanged(displayPath());
      updateStatus();
      if (!leaving.isEmpty())
        selectArchiveEntries({leaving});
      return true;
    }
    if (!m_archiveParents.isEmpty())
    {
      // Leaving a nested archive: return to the entry that contains it.
      const QString nestedName = m_archiveRootDisplay.section(QLatin1Char('/'), -1);
      delete m_archiveModel;
      m_archiveModel = m_archiveParents.takeLast();
      m_archiveRootDisplay = m_archiveParentRoots.takeLast();
      m_archiveTemps.removeLast();
      setMode(ArchiveMode);
      updatePathBar();
      emit pathChanged(displayPath());
      updateStatus();
      // A compressed tar has nothing else to show at the outer level.
      if (m_archiveModel->session() && m_archiveModel->session()->isCompressedTar())
        return goUp();
      if (!nestedName.isEmpty())
        selectArchiveEntries({nestedName});
      return true;
    }
    if (!m_archiveModel || !m_archiveModel->session())
      return false;
    leaveArchive();
    return true;
  }
  if (m_mode == LocalMode)
  {
    const QString leaving = QFileInfo(m_localModel->path()).absoluteFilePath();
    QDir dir(m_localModel->path());
    if (dir.cdUp())
    {
      setLocalPath(dir.absolutePath());
      selectLocalPathsWhenLoaded({leaving});
      return true;
    }
  }
  return false;
}

bool FilePanel::canGoBack() const
{
  return m_mode != LocalMode || !m_back.isEmpty();
}

void FilePanel::goBack()
{
  if (m_mode == ArchiveMode)
  {
    leaveArchive();
    return;
  }
  if (m_mode == RootMode)
  {
    setLocalPath(m_lastLocalPath.isEmpty() ? QDir::homePath() : m_lastLocalPath);
    return;
  }
  if (m_back.isEmpty())
    return;
  const QString leaving = m_localModel->path();
  const QString target = m_back.takeLast();
  m_forward.append(leaving);
  m_travelling = true;
  setLocalPath(target);
  m_travelling = false;
  selectLocalPathsWhenLoaded({leaving});
}

void FilePanel::goForward()
{
  if (m_forward.isEmpty() || m_mode != LocalMode)
    return;
  m_back.append(m_localModel->path());
  const QString target = m_forward.takeLast();
  m_travelling = true;
  setLocalPath(target);
  m_travelling = false;
}

void FilePanel::navigateTo(const QString &text)
{
  if (text.trimmed().isEmpty() || text == displayPath())
  {
    updatePathBar();
    focusView();
    return;
  }
  if (text == FilePanel::tr("Computer"))
  {
    setRootMode();
    return;
  }
  const QString path = resolveUserPath(text, m_localModel->path());
  const QFileInfo info(path);
  if (info.isDir())
  {
    setLocalPath(info.absoluteFilePath());
    focusView();
    return;
  }
  // The archive itself, or a path inside it from the history.
  for (QString file = path; file.size() > 1; file = QFileInfo(file).absolutePath())
  {
    if (!QFileInfo(file).isFile())
      continue;
    if (isArchive() && file == rootArchivePath())
      break;
    emit openArchiveRequested(file);
    updatePathBar();
    return;
  }
  emit statusMessage(FilePanel::tr("There is no folder or archive named %1").arg(path));
  updatePathBar();
}

void FilePanel::selectLocalPathsWhenLoaded(const QStringList &paths)
{
  if (m_mode != LocalMode || paths.isEmpty())
    return;
  m_savedLocalRoot = m_localModel->path();
  m_savedLocalSelection.clear();
  for (const QString &path : paths)
    m_savedLocalSelection.insert(QFileInfo(path).absoluteFilePath());
  m_savedLocalCurrent = QFileInfo(paths.first()).absoluteFilePath();
  if (!m_localModel->isLoading())
    scheduleLocalSelectionRestore();
}

void FilePanel::focusView()
{
  m_view->setFocus();
}

void FilePanel::focusPathBar()
{
  m_pathBar->setFocus();
  m_pathBar->lineEdit()->selectAll();
}

void FilePanel::setPanelId(int id)
{
  m_panelId = id;
}

void FilePanel::setActive(bool active)
{
  if (m_active == active)
    return;
  m_active = active;
  setProperty("active", active);
  if (m_status)
  {
    m_status->setProperty("active", active);
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
  }
  style()->unpolish(this);
  style()->polish(this);
}

void FilePanel::setDropHighlight(bool active)
{
  if (property("dropActive").toBool() == active)
    return;
  setProperty("dropActive", active);
  style()->unpolish(this);
  style()->polish(this);
}

bool FilePanel::rowMatchesFilter(int row) const
{
  if (m_nameFilter.isEmpty() || isParentRow(row))
    return true;
  QAbstractItemModel *model = m_view->model();
  if (!model)
    return true;
  const QString name = model->data(model->index(row, 0)).toString();
  if (m_nameFilter.contains(QLatin1Char('*')) || m_nameFilter.contains(QLatin1Char('?')))
  {
    // Wildcards match the whole name, like a shell glob: "a*.deb".
    const QRegularExpression re(QRegularExpression::wildcardToRegularExpression(m_nameFilter),
                                QRegularExpression::CaseInsensitiveOption);
    return re.match(name).hasMatch();
  }
  return name.contains(m_nameFilter, Qt::CaseInsensitive);
}

void FilePanel::applyNameFilter()
{
  QAbstractItemModel *model = m_view->model();
  if (!model)
    return;
  const QString location = m_mode == ArchiveMode ? displayPath() : (m_mode == LocalMode ? localPath() : QString());
  if (!m_nameFilter.isEmpty() && location != m_filterLocation)
  {
    // A new folder starts unfiltered.
    m_nameFilter.clear();
    emit nameFilterChanged(QString());
  }
  m_filterLocation = location;
  QItemSelectionModel *selection = m_view->selectionModel();
  const int rows = model->rowCount();
  for (int row = 0; row < rows; ++row)
  {
    const bool show = rowMatchesFilter(row);
    if (m_view->isRowHidden(row) == show)
      m_view->setRowHidden(row, !show);
    if (!show && selection && selection->isRowSelected(row, QModelIndex()))
      selection->select(model->index(row, 0), QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
  }
  m_view->viewport()->update();
  updateStatus();
}

void FilePanel::setNameFilter(const QString &text)
{
  const QString trimmed = text.trimmed();
  if (trimmed == m_nameFilter)
    return;
  m_nameFilter = trimmed;
  m_filterLocation = m_mode == ArchiveMode ? displayPath() : (m_mode == LocalMode ? localPath() : QString());
  applyNameFilter();
  // Keep a visible row current so the keyboard keeps working.
  QAbstractItemModel *model = m_view->model();
  const QModelIndex current = m_view->currentIndex();
  if (model && (!current.isValid() || m_view->isRowHidden(current.row())))
  {
    for (int row = 0; row < model->rowCount(); ++row)
    {
      if (!m_view->isRowHidden(row) && !isParentRow(row))
      {
        m_view->selectionModel()->setCurrentIndex(model->index(row, 0), QItemSelectionModel::NoUpdate);
        break;
      }
    }
  }
}

int FilePanel::visibleItemCount() const
{
  QAbstractItemModel *model = m_view->model();
  if (!model)
    return 0;
  int count = 0;
  for (int row = 0; row < model->rowCount(); ++row)
    if (!m_view->isRowHidden(row) && !isParentRow(row))
      ++count;
  return count;
}

QString FilePanel::emptyMessage() const
{
  if (m_mode == LocalMode && m_localModel->isLoading())
    return QString();
  if (!m_nameFilter.isEmpty())
    return FilePanel::tr("No items match \u201c%1\u201d").arg(m_nameFilter);
  if (m_mode == ArchiveMode)
    return FilePanel::tr("This folder of the archive is empty.\nDrop files here to add them.");
  if (m_mode == LocalMode)
    return FilePanel::tr("This folder is empty.");
  return QString();
}

void FilePanel::selectAllRows()
{
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection || !m_view->model())
    return;
  const int rows = m_view->model()->rowCount();
  QItemSelection all;
  int first = -1;
  for (int row = 0; row < rows; ++row)
  {
    if (isParentRow(row) || m_view->isRowHidden(row))
      continue;
    const QModelIndex left = m_view->model()->index(row, 0);
    const QModelIndex right = m_view->model()->index(row, m_view->model()->columnCount() - 1);
    if (!left.isValid())
      continue;
    all.select(left, right);
    if (first < 0)
      first = row;
  }
  selection->clearSelection();
  if (!all.isEmpty())
    selection->select(all, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  if (first >= 0)
  {
    const QModelIndex index = m_view->model()->index(first, 0);
    selection->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
    m_view->scrollTo(index);
  }
  updateStatus();
}

void FilePanel::selectLocalPaths(const QStringList &paths)
{
  if (m_mode != LocalMode || paths.isEmpty())
    return;
  QSet<QString> wanted;
  for (const QString &path : paths)
    wanted.insert(QFileInfo(path).absoluteFilePath());
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection)
    return;
  QItemSelection selected;
  QModelIndex current;
  for (int row = 0; row < m_localModel->rowCount(); ++row)
  {
    const QString key = localKeyForRow(row);
    if (!wanted.contains(key))
      continue;
    const QModelIndex left = m_localModel->index(row, 0);
    const QModelIndex right = m_localModel->index(row, m_localModel->columnCount() - 1);
    selected.select(left, right);
    if (!current.isValid())
      current = left;
  }
  selection->clearSelection();
  if (!selected.isEmpty())
    selection->select(selected, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  if (current.isValid())
  {
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    m_view->scrollTo(current);
  }
  updateStatus();
}

void FilePanel::selectArchiveEntries(const QStringList &names)
{
  if (m_mode != ArchiveMode || names.isEmpty() || !m_archiveModel)
    return;
  QSet<QString> wanted;
  for (const QString &name : names)
  {
    QString clean = name;
    while (clean.endsWith(QLatin1Char('/')))
      clean.chop(1);
    wanted.insert(clean);
  }
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection)
    return;
  QItemSelection selected;
  QModelIndex current;
  for (int item = 0; item < m_archiveModel->itemCount(); ++item)
  {
    const ArchiveEntryInfo &entry = m_archiveModel->entry(item);
    QString entryName = entry.name;
    while (entryName.endsWith(QLatin1Char('/')))
      entryName.chop(1);
    if (!wanted.contains(entryName))
      continue;
    const int row = m_archiveModel->rowForItem(item);
    const QModelIndex left = m_archiveModel->index(row, 0);
    const QModelIndex right = m_archiveModel->index(row, m_archiveModel->columnCount() - 1);
    selected.select(left, right);
    if (!current.isValid())
      current = left;
  }
  selection->clearSelection();
  if (!selected.isEmpty())
    selection->select(selected, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  if (current.isValid())
  {
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    m_view->scrollTo(current);
  }
  updateStatus();
}

void FilePanel::setDragMaterializer(DragMaterializer materializer)
{
  m_dragMaterializer = std::move(materializer);
}

void FilePanel::setDragReleaser(DragReleaser releaser)
{
  m_dragReleaser = std::move(releaser);
}

QStringList FilePanel::materializeForDrag(const PanelTransfer &transfer, QString *error) const
{
  if (!m_dragMaterializer)
  {
    if (error)
      *error = FilePanel::tr("Archive dragging is not available.");
    return {};
  }
  return m_dragMaterializer(const_cast<FilePanel *>(this), transfer, error);
}

void FilePanel::releaseDrag(const QStringList &paths) const
{
  if (m_dragReleaser)
    m_dragReleaser(const_cast<FilePanel *>(this), paths);
}

PanelTransfer FilePanel::selectionTransfer() const
{
  PanelTransfer transfer;
  transfer.sourcePanelId = m_panelId;
  if (m_mode == LocalMode)
  {
    transfer.kind = PanelTransfer::Local;
    transfer.sourceRoot = m_localModel->path();
    transfer.localPaths = selectedLocalPaths();
    for (const QString &path : transfer.localPaths)
      transfer.names << QFileInfo(path).fileName();
  }
  else if (m_mode == ArchiveMode && m_archiveModel && m_archiveModel->session())
  {
    ArchiveSession *session = m_archiveModel->session();
    transfer.kind = PanelTransfer::Archive;
    transfer.sourceRoot = session->archivePath();
    transfer.archivePrefix = session->relativePath();
    transfer.archiveRows = selectedArchiveRows();
    for (int row : transfer.archiveRows)
    {
      const ArchiveEntryInfo &entry = m_archiveModel->entry(row);
      QString name = entry.name;
      while (name.endsWith(QLatin1Char('/')))
        name.chop(1);
      transfer.names << name;
      transfer.archivePaths << (entry.path.isEmpty() ? name : entry.path);
    }
  }
  return transfer;
}

PanelDropTarget FilePanel::dropTargetForPosition(const QPoint &viewportPos) const
{
  PanelDropTarget target;
  const QModelIndex index = m_view->indexAt(viewportPos);
  if (m_mode == LocalMode)
  {
    target.localDir = m_localModel->path();
    if (index.isValid())
    {
      const QFileInfo info = m_localModel->fileInfo(index.row());
      if (info.isDir())
        target.localDir = info.absoluteFilePath();
    }
  }
  else if (m_mode == ArchiveMode && m_archiveModel && m_archiveModel->isOpen())
  {
    target.archive = true;
    target.archivePrefix = archiveRelativePath();
    const int item = index.isValid() ? m_archiveModel->itemForRow(index.row()) : -1;
    if (item >= 0)
    {
      const ArchiveEntryInfo &entry = m_archiveModel->entry(item);
      if (entry.isDir)
      {
        QString name = entry.name;
        while (name.endsWith(QLatin1Char('/')))
          name.chop(1);
        if (!name.isEmpty() && name != QLatin1String(".") && name != QLatin1String(".."))
        {
          QString prefix = target.archivePrefix;
          while (prefix.endsWith(QLatin1Char('/')))
            prefix.chop(1);
          target.archivePrefix = prefix.isEmpty() ? name : prefix + QLatin1Char('/') + name;
        }
      }
    }
  }
  return target;
}

QString FilePanel::rootArchivePath() const
{
  if (!m_archiveParents.isEmpty() && m_archiveParents.first() && m_archiveParents.first()->session())
    return m_archiveParents.first()->session()->archivePath();
  return (m_archiveModel && m_archiveModel->session()) ? m_archiveModel->session()->archivePath()
                                                       : QString();
}

QString FilePanel::archiveRelativePath() const
{
  return (m_archiveModel && m_archiveModel->session())
      ? m_archiveModel->session()->relativePath() : QString();
}

bool FilePanel::enterArchivePath(const QString &relativePath)
{
  if (m_mode != ArchiveMode || !m_archiveModel || !m_archiveModel->session())
    return false;
  if (!m_archiveModel->session()->enterPath(relativePath))
    return false;
  m_archiveModel->refresh();
  updatePathBar();
  emit pathChanged(displayPath());
  updateStatus();
  return true;
}

bool FilePanel::isArchive() const
{
  return m_mode == ArchiveMode && m_archiveModel && m_archiveModel->isOpen();
}

bool FilePanel::canCommitNestedArchive(QString *reason) const
{
  if (!isNestedArchive())
    return true;
  if (m_flatMode)
  {
    if (reason)
      *reason = QStringLiteral("Editing a nested archive is not supported in flat view. "
                               "Switch to normal view, reopen the nested archive and try again.");
    return false;
  }
  for (ArchiveFolderModel *model : m_archiveParents)
  {
    if (!model || !model->session())
    {
      if (reason) *reason = FilePanel::tr("The parent archive is no longer open.");
      return false;
    }
    const ArchiveSession *session = model->session();
    if (!canReplaceArchiveEntry(session->archivePath(), session->relativePath(),
                                session->formatName(), reason))
      return false;
  }
  return true;
}

OperationResult FilePanel::commitNestedArchive(ProgressState *progress, PromptDispatcher *prompts)
{
  OperationResult result;
  result.ok = true;
  if (!isNestedArchive())
    return result;
  if (!m_archiveModel || !m_archiveModel->session())
  {
    result.ok = false;
    result.error = FilePanel::tr("The nested archive is no longer open.");
    return result;
  }

  QString childFile = m_archiveModel->session()->archivePath();
  for (int level = m_archiveParents.size() - 1; level >= 0; --level)
  {
    ArchiveFolderModel *parentModel = m_archiveParents.at(level);
    if (!parentModel || !parentModel->session())
    {
      result.ok = false;
      result.error = FilePanel::tr("The parent archive is no longer open.");
      return result;
    }
    ArchiveSession *parent = parentModel->session();
    const QString parentFile = parent->archivePath();
    OperationResult replaced = replaceArchiveEntry(parentFile, parent->relativePath(),
                                                   childFile, parent->formatName(),
                                                   parent->password(), progress, prompts);
    if (!replaced.ok)
      return replaced;
    childFile = parentFile;
  }
  return result;
}

QVector<ArchiveWriteBackStep> FilePanel::archiveWriteBackSteps(const QString &entryPath) const
{
  QVector<ArchiveWriteBackStep> steps;
  if (!isArchive() || !m_archiveModel || !m_archiveModel->session())
    return steps;

  const ArchiveSession *current = m_archiveModel->session();
  QString subdir;
  const int slash = entryPath.lastIndexOf(QLatin1Char('/'));
  if (slash > 0)
    subdir = entryPath.left(slash);
  steps.append({current->archivePath(), subdir, current->formatName(), current->password()});

  for (int i = m_archiveParents.size() - 1; i >= 0; --i)
  {
    ArchiveFolderModel *parentModel = m_archiveParents.at(i);
    if (!parentModel || !parentModel->session())
      continue;
    const ArchiveSession *parent = parentModel->session();
    steps.append({parent->archivePath(), parent->relativePath(), parent->formatName(),
                  parent->password()});
  }
  return steps;
}

bool FilePanel::refreshNestedParents(ProgressState *progress, PromptDispatcher *prompts,
                                     QString *error)
{
  for (ArchiveFolderModel *model : m_archiveParents)
  {
    if (!model || !model->session())
      continue;
    const QString path = model->session()->archivePath();
    const QString formatHint = model->session()->formatName();
    const QString password = model->session()->password();
    const QString prefix = model->session()->relativePath();
    QString err;
    if (!model->open(path, formatHint, progress, prompts, &err, password))
    {
      if (error) *error = err;
      return false;
    }
    if (!prefix.isEmpty())
      model->session()->enterPath(prefix);
    model->refresh();
  }
  return true;
}

bool FilePanel::reloadArchive(ProgressState *progress, PromptDispatcher *prompts, QString *error)
{
  if (m_mode != ArchiveMode || !m_archiveModel || !m_archiveModel->isOpen())
    return false;
  ArchiveSession *session = m_archiveModel->session();
  if (!session)
    return false;

  const QString path = session->archivePath();
  const QString formatHint = session->formatName();
  const QString password = session->password();
  const QString prefix = session->relativePath();
  QString err;
  if (!m_archiveModel->open(path, formatHint, progress, prompts, &err, password))
  {
    if (error) *error = err;
    return false;
  }
  if (!prefix.isEmpty())
    m_archiveModel->session()->enterPath(prefix);
  if (m_flatMode)
    m_archiveModel->setFlatMode(true);
  m_archiveModel->refresh();
  updatePathBar();
  emit pathChanged(displayPath());
  updateStatus();
  return true;
}

QString FilePanel::localPath() const { return m_localModel->path(); }

QString FilePanel::displayPath() const
{
  if (m_mode == ArchiveMode)
  {
    if (!m_archiveModel)
      return m_archiveRootDisplay;
    const QString relative = m_archiveModel->session() ? m_archiveModel->session()->relativePath() : QString();
    if (relative.isEmpty())
      return m_archiveRootDisplay.isEmpty() ? m_archiveModel->path() : m_archiveRootDisplay;
    return (m_archiveRootDisplay.isEmpty() ? m_archiveModel->path() : m_archiveRootDisplay)
        + QLatin1Char('/') + relative;
  }
  if (m_mode == RootMode) return FilePanel::tr("Computer");
  return m_localModel->path();
}

QStringList FilePanel::selectedLocalPaths() const
{
  QStringList out;
  if (m_mode != LocalMode) return out;
  const auto rows = m_view->selectionModel()->selectedRows(0);
  for (const QModelIndex &idx : rows)
  {
    if (m_localModel->isParentRow(idx.row())) continue;
    const QFileInfo fi = m_localModel->fileInfo(idx.row());
    if (!fi.absoluteFilePath().isEmpty())
      out << fi.absoluteFilePath();
  }
  out.removeDuplicates();
  return out;
}

QVector<int> FilePanel::selectedArchiveRows() const
{
  QVector<int> rows;
  if (m_mode != ArchiveMode) return rows;
  const auto selected = m_view->selectionModel()->selectedRows(0);
  rows.reserve(selected.size());
  for (const QModelIndex &idx : selected)
  {
    const int item = m_archiveModel->itemForRow(idx.row());
    if (item >= 0)
      rows.append(item);
  }
  std::sort(rows.begin(), rows.end());
  rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
  return rows;
}

int FilePanel::currentRow() const
{
  const QModelIndex idx = m_view->currentIndex();
  return idx.isValid() ? idx.row() : -1;
}

int FilePanel::currentArchiveItem() const
{
  if (m_mode != ArchiveMode || !m_archiveModel)
    return -1;
  const int row = currentRow();
  return row >= 0 ? m_archiveModel->itemForRow(row) : -1;
}

bool FilePanel::isParentRow(int row) const
{
  if (m_mode == LocalMode)
    return m_localModel->isParentRow(row);
  if (m_mode == ArchiveMode)
    return m_archiveModel && m_archiveModel->isParentRow(row);
  return false;
}

void FilePanel::invertSelection()
{
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection || !m_view->model())
    return;
  const int rows = m_view->model()->rowCount();
  const int columns = m_view->model()->columnCount();
  QItemSelection inverted;
  QModelIndex current;
  for (int row = 0; row < rows; ++row)
  {
    if (isParentRow(row) || m_view->isRowHidden(row))
      continue;
    if (selection->isRowSelected(row, QModelIndex()))
      continue;
    const QModelIndex left = m_view->model()->index(row, 0);
    const QModelIndex right = m_view->model()->index(row, columns - 1);
    if (!left.isValid())
      continue;
    inverted.select(left, right);
    if (!current.isValid())
      current = left;
  }
  selection->clearSelection();
  if (!inverted.isEmpty())
    selection->select(inverted, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  if (current.isValid())
  {
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    m_view->scrollTo(current);
  }
  updateStatus();
}

void FilePanel::onCustomContextMenu(const QPoint &pos)
{
  const QModelIndex index = m_view->indexAt(pos);
  if (index.isValid())
  {
    QItemSelectionModel *selection = m_view->selectionModel();
    if (!selection->isRowSelected(index.row(), QModelIndex()))
    {
      selection->clearSelection();
      selection->select(index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
    // NoUpdate: QAbstractItemView::setCurrentIndex() would apply the view's
    // click selection command and collapse a multi-selection to this row.
    selection->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
  }
  emit activeRequested();
  emit contextMenuRequested(m_view->viewport()->mapToGlobal(pos));
}

void FilePanel::onPathEntered()
{
  navigateTo(m_pathBar->currentText());
}

void FilePanel::onActivated(const QModelIndex &index)
{
  if (!index.isValid()) return;
  if (m_mode == RootMode)
  {
    const QString path = m_rootModel->pathForRow(index.row());
    if (!path.isEmpty()) setLocalPath(path);
    return;
  }
  if (m_mode == ArchiveMode)
  {
    if (m_archiveModel->isParentRow(index.row()))
    {
      goUp();
      return;
    }
    const int item = m_archiveModel->itemForRow(index.row());
    if (item < 0)
      return;
    const ArchiveEntryInfo &e = m_archiveModel->entry(item);
    if (e.isDir)
    {
      if (m_archiveModel->enter(item))
      {
        updatePathBar();
        emit pathChanged(displayPath());
        updateStatus();
      }
    }
    else
    {
      if (isArchiveFileName(e.name))
        emit nestedArchiveRequested(item);
      else
        emit fileActivated();
    }
    return;
  }
  const QFileInfo fi = m_localModel->fileInfo(index.row());
  if (fi.isDir())
  {
    setLocalPath(fi.absoluteFilePath());
    return;
  }
  const QString path = fi.absoluteFilePath();
  emit openArchiveRequested(path);
}

void FilePanel::onSelectionChanged()
{
  updateStatus();
  if (!m_restoringSelection)
    emit activeRequested();
}

static QString panelSizeText(quint64 bytes)
{
  return QLocale().formattedDataSize(qint64(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

void FilePanel::updateStatus()
{
  const QString dot = QStringLiteral("  ·  ");
  QStringList parts;
  int total = 0;
  int selected = 0;
  quint64 selectedBytes = 0;
  if (m_mode == LocalMode)
  {
    total = m_localModel->rowCount();
    for (int row = 0; row < m_localModel->rowCount(); ++row)
      if (m_localModel->isParentRow(row))
        --total;
    const auto rows = m_view->selectionModel() ? m_view->selectionModel()->selectedRows(0) : QModelIndexList();
    for (const QModelIndex &idx : rows)
    {
      if (m_localModel->isParentRow(idx.row()))
        continue;
      ++selected;
      const QFileInfo info = m_localModel->fileInfo(idx.row());
      if (info.isFile() && !info.isSymLink())
        selectedBytes += quint64(info.size());
    }
    if (m_localModel->isLoading())
    {
      m_status->setText(FilePanel::tr("Loading…  %n item(s)", nullptr, total));
      return;
    }
  }
  else if (m_mode == ArchiveMode)
  {
    total = m_archiveModel->itemCount();
    const QVector<int> rows = selectedArchiveRows();
    selected = rows.size();
    for (int row : rows)
      selectedBytes += m_archiveModel->entry(row).size;
  }
  else
  {
    m_status->setText(FilePanel::tr("Folders and drives"));
    return;
  }

  if (!m_nameFilter.isEmpty())
    parts << FilePanel::tr("%1 of %n item(s) shown", nullptr, total).arg(visibleItemCount());
  else
    parts << FilePanel::tr("%n item(s)", nullptr, total);
  if (selected > 0)
  {
    QString sel = FilePanel::tr("%n selected", nullptr, selected);
    if (selectedBytes > 0)
      sel += QStringLiteral(" (%1)").arg(panelSizeText(selectedBytes));
    parts << sel;
  }
  if (m_mode == ArchiveMode && m_archiveModel->session())
  {
    QString format = m_archiveModel->session()->formatName();
    if (isNestedArchive())
      format = FilePanel::tr("%1, nested").arg(format);
    parts << FilePanel::tr("%1 archive").arg(format);
  }
  m_status->setText(parts.join(dot));
}

void FilePanel::updatePathBar()
{
  const QString path = displayPath();
  const QSignalBlocker blocker(m_pathBar);
  if (m_pathBar->count() == 0 || m_pathBar->itemText(0) != path)
  {
    // Most recent first, every place once.
    for (int i = m_pathBar->count() - 1; i >= 0; --i)
      if (m_pathBar->itemText(i) == path || i >= 20)
        m_pathBar->removeItem(i);
    m_pathBar->insertItem(0, path);
  }
  m_pathBar->setCurrentIndex(0);
  m_pathBar->setEditText(path);
  m_pathBar->lineEdit()->setCursorPosition(0);
  m_backButton->setEnabled(canGoBack());
  m_pathBar->setToolTip(path);
}

void FilePanel::connectSelectionModel()
{
  if (QItemSelectionModel *selection = m_view->selectionModel())
  {
    disconnect(selection, nullptr, this, nullptr);
    connect(selection, &QItemSelectionModel::selectionChanged, this,
            &FilePanel::onSelectionChanged);
    connect(selection, &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &, const QModelIndex &) { updateStatus(); });
  }
}

void FilePanel::connectModelSignals()
{
  for (QAbstractItemModel *model : {static_cast<QAbstractItemModel *>(m_localModel),
                                    static_cast<QAbstractItemModel *>(m_rootModel)})
  {
    connect(model, &QAbstractItemModel::modelReset, this, [this] { applyNameFilter(); });
    connect(model, &QAbstractItemModel::rowsInserted, this, [this] { applyNameFilter(); });
    connect(model, &QAbstractItemModel::layoutChanged, this, [this] { applyNameFilter(); });
  }
  connect(m_localModel, &QAbstractItemModel::modelAboutToBeReset, this, [this] {
    if (m_mode == LocalMode)
      saveLocalSelection();
  });
  connect(m_localModel, &QAbstractItemModel::modelReset, this, [this] {
    if (m_mode == LocalMode && !m_localModel->isLoading())
      scheduleLocalSelectionRestore();
  });
  connect(m_localModel, &LocalFsModel::loadingChanged, this, [this](bool loading) {
    if (!loading)
      scheduleLocalSelectionRestore();
    updateStatus();
  });
  connectArchiveModelSignals(m_archiveModel);
}

void FilePanel::connectArchiveModelSignals(ArchiveFolderModel *model)
{
  connect(model, &QAbstractItemModel::modelReset, this, [this, model] {
    if (m_archiveModel == model)
      applyNameFilter();
  });
  connect(model, &QAbstractItemModel::layoutChanged, this, [this, model] {
    if (m_archiveModel == model)
      applyNameFilter(); // rows moved, so hide the right ones again
  });
  // Only the model being shown keeps its selection across refreshes; a parent
  // of a nested archive can be reset in the background.
  connect(model, &QAbstractItemModel::modelAboutToBeReset, this, [this, model] {
    if (m_mode == ArchiveMode && m_archiveModel == model)
      saveArchiveSelection();
  });
  connect(model, &QAbstractItemModel::modelReset, this, [this, model] {
    if (m_mode == ArchiveMode && m_archiveModel == model)
      scheduleArchiveSelectionRestore();
  });
}

QString FilePanel::localKeyForRow(int row) const
{
  return m_localModel->fileInfo(row).absoluteFilePath();
}

QString FilePanel::archiveKeyForItem(int item) const
{
  if (item < 0)
    return QString();
  const ArchiveEntryInfo &entry = m_archiveModel->entry(item);
  if (!entry.path.isEmpty())
    return entry.path;
  QString name = entry.name;
  while (name.endsWith(QLatin1Char('/')))
    name.chop(1);
  const QString prefix = archiveRelativePath();
  return prefix.isEmpty() ? name : prefix + QLatin1Char('/') + name;
}

void FilePanel::saveLocalSelection()
{
  if (m_localModel->isLoading() && m_savedLocalRoot == m_localModel->path())
    return;
  m_savedLocalRoot = m_localModel->path();
  m_savedLocalSelection.clear();
  m_savedLocalCurrent.clear();
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection || m_mode != LocalMode)
    return;
  const auto rows = selection->selectedRows(0);
  for (const QModelIndex &index : rows)
  {
    if (m_localModel->isParentRow(index.row()))
      continue;
    const QString key = localKeyForRow(index.row());
    if (!key.isEmpty())
      m_savedLocalSelection.insert(key);
  }
  const QModelIndex current = m_view->currentIndex();
  if (current.isValid() && !m_localModel->isParentRow(current.row()))
    m_savedLocalCurrent = localKeyForRow(current.row());
}

void FilePanel::saveArchiveSelection()
{
  if (!m_archiveModel || !m_archiveModel->session())
  {
    m_savedArchiveSelection.clear();
    m_savedArchivePrefix.clear();
    m_savedArchiveRoot.clear();
    m_savedArchiveCurrent.clear();
    return;
  }
  m_savedArchiveRoot = m_archiveModel->session()->archivePath();
  m_savedArchivePrefix = archiveRelativePath();
  m_savedArchiveSelection.clear();
  m_savedArchiveCurrent.clear();
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection || m_mode != ArchiveMode)
    return;
  const auto rows = selection->selectedRows(0);
  for (const QModelIndex &index : rows)
  {
    const QString key = archiveKeyForItem(m_archiveModel->itemForRow(index.row()));
    if (!key.isEmpty())
      m_savedArchiveSelection.insert(key);
  }
  const QModelIndex current = m_view->currentIndex();
  if (current.isValid())
    m_savedArchiveCurrent = archiveKeyForItem(m_archiveModel->itemForRow(current.row()));
}

void FilePanel::scheduleLocalSelectionRestore()
{
  QTimer::singleShot(0, this, &FilePanel::restoreLocalSelection);
}

void FilePanel::scheduleArchiveSelectionRestore()
{
  QTimer::singleShot(0, this, &FilePanel::restoreArchiveSelection);
}

void FilePanel::restoreLocalSelection()
{
  if (m_mode != LocalMode || m_restoringSelection)
    return;
  if (m_localModel->isLoading())
    return;
  if (m_savedLocalRoot != m_localModel->path())
    return;
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection)
    return;

  m_restoringSelection = true;
  QItemSelection selected;
  QModelIndex current;
  for (int row = 0; row < m_localModel->rowCount(); ++row)
  {
    const QString key = localKeyForRow(row);
    if (m_savedLocalSelection.contains(key))
    {
      const QModelIndex left = m_localModel->index(row, 0);
      const QModelIndex right = m_localModel->index(row, m_localModel->columnCount() - 1);
      selected.select(left, right);
    }
    if (!m_savedLocalCurrent.isEmpty() && key == m_savedLocalCurrent)
      current = m_localModel->index(row, 0);
  }
  selection->clearSelection();
  if (!selected.isEmpty())
    selection->select(selected, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  if (current.isValid())
  {
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    m_view->scrollTo(current);
  }
  m_savedLocalSelection.clear();
  m_savedLocalCurrent.clear();
  m_savedLocalRoot.clear();
  m_restoringSelection = false;
  updateStatus();
}

void FilePanel::restoreArchiveSelection()
{
  if (m_mode != ArchiveMode || m_restoringSelection)
    return;
  if (!m_archiveModel || !m_archiveModel->session())
    return;
  if (m_savedArchiveRoot != m_archiveModel->session()->archivePath())
    return;
  if (m_savedArchivePrefix != archiveRelativePath())
    return;
  QItemSelectionModel *selection = m_view->selectionModel();
  if (!selection)
    return;

  m_restoringSelection = true;
  QItemSelection selected;
  QModelIndex current;
  for (int item = 0; item < m_archiveModel->itemCount(); ++item)
  {
    const int row = m_archiveModel->rowForItem(item);
    const QString key = archiveKeyForItem(item);
    if (m_savedArchiveSelection.contains(key))
    {
      const QModelIndex left = m_archiveModel->index(row, 0);
      const QModelIndex right = m_archiveModel->index(row, m_archiveModel->columnCount() - 1);
      selected.select(left, right);
    }
    if (!m_savedArchiveCurrent.isEmpty() && key == m_savedArchiveCurrent)
      current = m_archiveModel->index(row, 0);
  }
  selection->clearSelection();
  if (!selected.isEmpty())
    selection->select(selected, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  if (current.isValid())
  {
    selection->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
    m_view->scrollTo(current);
  }
  m_savedArchiveSelection.clear();
  m_savedArchiveCurrent.clear();
  m_savedArchiveRoot.clear();
  m_savedArchivePrefix.clear();
  m_restoringSelection = false;
  updateStatus();
}

bool FilePanel::eventFilter(QObject *watched, QEvent *event)
{
  if (event->type() == QEvent::ContextMenu && (watched == m_view || watched == m_view->viewport()))
  {
    auto *context = static_cast<QContextMenuEvent *>(event);
    const QPoint pos = watched == m_view
        ? m_view->viewport()->mapFrom(m_view, context->pos()) : context->pos();
    onCustomContextMenu(pos);
    context->accept();
    return true;
  }

  if (event->type() == QEvent::FocusIn &&
      (watched == m_view || watched == m_view->viewport() ||
       watched == m_pathBar || watched == m_pathBar->lineEdit()))
  {
    emit activeRequested();
  }

  if (event->type() == QEvent::MouseButtonPress &&
      (watched == m_view || watched == m_view->viewport()))
  {
    emit activeRequested();
    const Qt::MouseButton button = static_cast<QMouseEvent *>(event)->button();
    if (button == Qt::BackButton || button == Qt::ForwardButton)
    {
      if (button == Qt::BackButton)
        goBack();
      else
        goForward();
      return true;
    }
  }

  if (event->type() == QEvent::KeyPress && watched == m_pathBar->lineEdit() &&
      static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape)
  {
    updatePathBar();
    focusView();
    return true;
  }

  return QWidget::eventFilter(watched, event);
}
