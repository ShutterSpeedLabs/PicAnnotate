#ifndef VERSIONSDIALOG_H
#define VERSIONSDIALOG_H

#include "../io/projectversions.h"

#include <QDialog>

class QLabel;
class QPushButton;
class QTableWidget;

// Dataset > Versions: labels, classes and settings under a name. A version can be compared
// with how things are now, brought back, and exported again.
class VersionsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit VersionsDialog(QWidget *parent = nullptr);

    void setProjectFile(const QString &path);
    // The chosen one; an empty id for none.
    ProjectVersion current() const;
    void setNote(const QString &text);

signals:
    void saveRequested();
    void compareRequested(const ProjectVersion &version);
    void restoreRequested(const ProjectVersion &version);
    void exportRequested(const ProjectVersion &version);
    void imagesRequested(const ProjectVersion &version);
    void removeRequested(const ProjectVersion &version);

private:
    void updateButtons();

    QVector<ProjectVersion> m_versions;
    QTableWidget *m_table;
    QLabel *m_note;
    QPushButton *m_compare;
    QPushButton *m_restore;
    QPushButton *m_export;
    QPushButton *m_images;
    QPushButton *m_remove;
};

#endif // VERSIONSDIALOG_H
