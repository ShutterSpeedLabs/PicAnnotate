#ifndef SCREENSDIALOG_H
#define SCREENSDIALOG_H

#include "../core/screens.h"

#include <QDialog>

#include <functional>
#include <memory>

class Project;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QTabWidget;
class QTableWidget;

// Dataset > Labelling Screens: the screens of the project, which second image belongs to
// which, and questions with several answers.
class ScreensDialog : public QDialog
{
    Q_OBJECT
public:
    struct Host
    {
        Project *project = nullptr;
        std::function<void()> changed;
        // Nothing changes the project while the result lives: for work that reads it on a thread.
        std::function<std::shared_ptr<void>()> holdStill;
        std::function<void(const Screen &screen, bool tryOut)> open;
        // Closes the screen with this id when it is in use, which keeps what is just being
        // answered. True when it was.
        std::function<bool(const QString &id)> close;
    };
    enum Page { Screens, Pairs, Comparisons };
    explicit ScreensDialog(const Host &host, QWidget *parent = nullptr);

    void refresh();
    void showPage(int page);
    // Gives answers the new names of their questions, all at once: two may swap theirs.
    static void renameAnswers(ScreenBook *book, const QString &screen, const QMap<QString, QString> &renamed);

private:
    QWidget *screensPage();
    QWidget *pairsPage();
    QWidget *comparisonsPage();
    QString chosen() const;
    void design(Screen screen, bool isNew);
    void takeDesign(Screen screen, const QMap<QString, QString> &renamed);
    void saveAnswers();
    void takePairs();
    void countPairs();
    void labelsForOthers();
    void readComparisons();
    void askModels();
    void saveForTraining();
    void changed();

    Host m_host;
    QTabWidget *m_tabs;
    QTableWidget *m_table;
    QVector<QPushButton *> m_needScreen;

    QRadioButton *m_byName;
    QRadioButton *m_byTable;
    QLineEdit *m_folder;
    QLineEdit *m_replace;
    QLineEdit *m_with;
    QLineEdit *m_tableFile;
    QLabel *m_pairState;
    QPushButton *m_noCorrection;

    QLabel *m_compared;
    QPushButton *m_save;
    QPushButton *m_deleteAll;
};

#endif // SCREENSDIALOG_H
