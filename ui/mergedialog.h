#ifndef MERGEDIALOG_H
#define MERGEDIALOG_H

#include "../io/datasetmerge.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

// Dataset > Merge Datasets: several datasets or projects become one. Which classes mean the
// same is suggested, and can be changed before anything is written.
class MergeDialog : public QDialog
{
    Q_OBJECT
public:
    explicit MergeDialog(QWidget *parent = nullptr);

    // Reads what is in it. False when it cannot be used, which was said then.
    bool addSource(const QString &path);
    QVector<DatasetMerge::Source> sources() const;
    DatasetMerge::Options options() const;
    QString folder() const;
    void setFolder(const QString &folder);

private:
    void fill();
    void takeNames();
    void updateState();

    QVector<DatasetMerge::Source> m_sources;
    QTableWidget *m_table;
    QTableWidget *m_classes;
    QComboBox *m_doubles;
    QCheckBox *m_onlyLabelled;
    QCheckBox *m_link;
    QLineEdit *m_folder;
    QLabel *m_note;
    QPushButton *m_merge;
    QPushButton *m_remove;
};

#endif // MERGEDIALOG_H
