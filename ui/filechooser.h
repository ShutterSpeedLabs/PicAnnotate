#ifndef FILECHOOSER_H
#define FILECHOOSER_H

#include "../remote/remotedisk.h"

#include <QAbstractTableModel>
#include <QDialog>
#include <QFileDialog>
#include <QStringList>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QToolButton;
class QTreeView;

// What is in one folder, folders first, for the window below.
class FolderModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { Name, Size, Changed, Columns };
    using QAbstractTableModel::QAbstractTableModel;

    void setEntries(const QVector<RemoteDisk::Entry> &entries);
    // Only files whose names fit; folders always stay. `files` false: they cannot be chosen.
    void setFilter(const QStringList &patterns, bool files, bool hidden);
    const RemoteDisk::Entry &entryAt(int row) const { return m_shown.at(row); }
    int rowOf(const QString &name) const;

    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(m_shown.size()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : Columns; }
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    void sort(int column, Qt::SortOrder order) override;

private:
    void arrange();

    QVector<RemoteDisk::Entry> m_all, m_shown;
    QStringList m_patterns;
    bool m_files = true, m_hidden = false;
    int m_column = Name;
    Qt::SortOrder m_order = Qt::AscendingOrder;
};

// Opens and saves on this computer and on the user's others: a switch at the top changes
// between them. Has the functions of QFileDialog under the same names, and without another
// computer that is set up they are QFileDialog's.
//
// Files can also be copied, renamed and deleted, and folders made; what is copied on one
// computer can be put down on another.
class FileChooser : public QDialog
{
    Q_OBJECT
public:
    enum class Wanted { File, Files, NewFile, Folder };

    static QString getExistingDirectory(QWidget *parent, const QString &caption, const QString &dir = {}, QFileDialog::Options options = QFileDialog::ShowDirsOnly);
    static QString getOpenFileName(QWidget *parent, const QString &caption, const QString &dir = {}, const QString &filter = {}, QString *selectedFilter = nullptr);
    static QStringList getOpenFileNames(QWidget *parent, const QString &caption, const QString &dir = {}, const QString &filter = {}, QString *selectedFilter = nullptr);
    static QString getSaveFileName(QWidget *parent, const QString &caption, const QString &dir = {}, const QString &filter = {}, QString *selectedFilter = nullptr);

    // Before something of another computer is opened: connects where that is needed, with a
    // window that says so. True at once for a path of this computer.
    static bool connectTo(QWidget *parent, const QString &path);
    // The same, and fetches a large file, such as a video, with a window that shows how far
    // it is. False when it was not fetched; that has been said then.
    static bool bringHere(QWidget *parent, const QString &path);

    FileChooser(QWidget *parent, const QString &caption, const QString &start, const QString &filter, Wanted wanted);
    ~FileChooser() override;

    QStringList chosen() const { return m_chosen; }
    QString chosenFilter() const;
    QString folder() const { return m_folder; }
    void accept() override;

private:
    void enter(const QString &folder, bool remember = true);
    void take(int asked, const QString &folder, const std::optional<QVector<RemoteDisk::Entry>> &entries, const QString &error);
    void changePlace();
    void fillPlaces();
    void applyFilter();
    void onSelection();
    void updateButtons();
    void showMenu(const QPoint &at);
    QStringList selected() const;
    QString under(const QString &name) const;
    // What was typed: a name in this folder, or a whole path, as it is written on the computer shown.
    QString typedPath(const QString &typed) const;
    void makeFolder();
    void renameOne();
    void removeSome();
    void putDown();
    // Runs work that may take long on a thread, behind a window with a Cancel button.
    static bool runLong(QWidget *parent, const QString &title, const std::function<bool(const RemoteDisk::Progress &, QString *)> &work, QString *error);

    Wanted m_wanted;
    QString m_folder;
    QStringList m_back, m_forward;
    QStringList m_chosen;
    QString m_selectAfter;       // a name to mark once the folder is there
    int m_asked = 0;             // which question to the disk is the newest
    bool m_loading = false;      // it has no answer yet: m_folder is not the one that is wanted
    static QStringList s_copied; // paths, for putting down in another folder or on another computer

    QComboBox *m_place, *m_filter;
    QToolButton *m_goBack, *m_goOn, *m_goUp, *m_again, *m_new;
    QLineEdit *m_path, *m_name;
    QListWidget *m_shortcuts;
    QTreeView *m_view;
    FolderModel *m_model;
    QLabel *m_state;
    QPushButton *m_ok, *m_system;
};

#endif // FILECHOOSER_H
