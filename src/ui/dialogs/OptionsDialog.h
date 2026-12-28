#pragma once

#include <QDialog>
#include <QVector>

class QCheckBox;
class QLabel;
class QComboBox;
class QLineEdit;

class OptionsDialog : public QDialog
{
  Q_OBJECT
public:
  OptionsDialog(bool showHidden, bool showDots, bool showGrid, bool flatView,
                const QString &viewer, const QString &editor, const QString &diff,
                const QString &language, const QString &theme, QWidget *parent = nullptr);
  bool showHidden() const;
  bool showDots() const;
  bool showGrid() const;
  bool flatView() const;
  QString viewerCommand() const;
  QString editorCommand() const;
  QString diffCommand() const;
  QString language() const;
  QString theme() const;
  // Stores the choices of the Integration page.  Returns true when the file
  // manager menus have to be installed or removed.
  bool applyIntegration();

private slots:
  void setDefaultAssociation();

private:
  QCheckBox *m_hidden = nullptr;
  QCheckBox *m_dots = nullptr;
  QCheckBox *m_grid = nullptr;
  QCheckBox *m_flat = nullptr;
  QLineEdit *m_viewer = nullptr;
  QLineEdit *m_editor = nullptr;
  QLineEdit *m_diff = nullptr;
  QComboBox *m_language = nullptr;
  QComboBox *m_theme = nullptr;
  QCheckBox *m_fileManagerMenus = nullptr;
  QVector<QCheckBox *> m_managers; // one per FileManagerMenus::managers()
  QVector<bool> m_managersBefore;
  QCheckBox *m_notifications = nullptr;
  QLabel *m_associationNote = nullptr;
};
