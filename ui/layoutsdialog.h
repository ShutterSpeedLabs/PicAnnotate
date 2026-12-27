#ifndef LAYOUTSDIALOG_H
#define LAYOUTSDIALOG_H

#include "../io/datasetlayout.h"

#include <QDialog>
#include <QVector>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;

// The saved configurations for datasets (see DatasetLayout): what each one says, renaming and
// deleting them, and files to share them. They are made and changed where a folder is opened.
class LayoutsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit LayoutsDialog(QWidget *parent = nullptr);

private:
    void refresh(const QString &select = QString());
    void showCurrent();
    QString current() const;
    void rename();
    void remove();
    void saveAs();
    void load();
    void takeFile(const QString &path);
    static QString described(const DatasetLayout &layout);

    QVector<DatasetLayout> m_layouts;
    QListWidget *m_list;
    QLabel *m_about;
    QPushButton *m_rename;
    QPushButton *m_remove;
    QPushButton *m_save;
    QCheckBox *m_atOnce;
};

#endif // LAYOUTSDIALOG_H
