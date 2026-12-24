#ifndef PUBLICDATASETSDIALOG_H
#define PUBLICDATASETSDIALOG_H

#include "../io/publicdatasets.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTreeWidget;

// File > Get a Public Dataset: what there is, how large it is and under which licence.
// Nothing is fetched before the button is pressed.
class PublicDatasetsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PublicDatasetsDialog(QWidget *parent = nullptr);

    // Where the fetched one is, when the dialog was accepted.
    QString folder() const;

protected:
    void reject() override;

private:
    PublicDataset current() const;
    void showCurrent();
    void updateState();
    void fetchOrStop();

    PublicDatasetFetch *m_fetch;
    QTreeWidget *m_list;
    QLabel *m_about;
    QWidget *m_choice;
    QLineEdit *m_find;
    QListWidget *m_classes;
    QSpinBox *m_most;
    QLineEdit *m_folder;
    QLabel *m_size;
    QLabel *m_what;
    QProgressBar *m_bar;
    QPushButton *m_start;
    QString m_cache;
    bool m_folderChosen = false;
    bool m_fetching = false;
};

#endif // PUBLICDATASETSDIALOG_H
