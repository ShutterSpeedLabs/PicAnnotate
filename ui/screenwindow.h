#ifndef SCREENWINDOW_H
#define SCREENWINDOW_H

#include "../core/screens.h"
#include "../io/imagepairs.h"

#include <QList>
#include <QMainWindow>

#include <functional>
#include <memory>

class Project;
class ScreenView;
class QAction;
class QLabel;
class QPushButton;
class QTimer;

// Goes through images, stretches of a video or comparisons with a screen of one's own.
class ScreenWindow : public QMainWindow
{
    Q_OBJECT
public:
    struct Host
    {
        Project *project = nullptr;
        // The canvas of the main window with its tools, for screens that draw. It comes
        // back when this window closes.
        std::function<QWidget *()> lendCanvas;
        std::function<void(QWidget *)> takeCanvasBack;
        QList<QAction *> tools;
        std::function<QWidget *(QWidget *parent)> classChooser;
        std::function<void(int)> goToFrame;
        std::function<void()> changed;            // the project has to be saved
        // Choices that are also classes of the image: those that hold, of these.
        std::function<void(int frame, const QStringList &holds, const QStringList &of)> giveImageClasses;
        std::function<void(int frame, const QVector<AnnoShape> &shapes)> addShapes;
    };

    // `tryOut`: to look at a design; nothing is kept.
    ScreenWindow(const Screen &screen, const Host &host, bool tryOut, QWidget *parent = nullptr);
    ~ScreenWindow() override;

    int itemCount() const { return int(m_items.size()); }
    int current() const { return m_at; }
    void goTo(int index);
    // Keeps what was answered, and goes on. False when something that is required is missing.
    bool next();
    void previous();
    void nextOpen();
    // What is ticked goes into the project now, also when questions are still open.
    void keepNow() { keep(false); }
    // The project holds another source now: what is ticked here has no place in it.
    void forget() { m_at = -1; }
    // The project's labels have changed: draw them anew.
    void refreshShapes();
    // When the question that is shown was deleted meanwhile, so were the others: none is left
    // to answer. True then.
    bool dropDeleted();
    const Screen &screen() const { return m_screen; }

    // What answers of an image or stretch are kept under.
    static QString keyFor(const Project &project, int frame);

protected:
    void closeEvent(QCloseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    struct Item
    {
        QString key;
        int frame = -1;
        int from = -1;
        int to = -1;
        int comparison = -1;
    };
    void collect();
    void showItem(int index);
    bool keep(bool complain);
    bool isDone(const Item &item) const;
    int comparisonOf(const Item &item) const;      // where it is in the project now; -1 when it is gone
    void updatePosition();
    void giveBack();
    void copyAcross();
    void matchPoints(bool on);
    void takePoint(bool second, const QPointF &at);

    Screen m_screen;
    Host m_host;
    bool m_tryOut;
    QVector<Item> m_items;
    int m_at = -1;
    QVariantMap m_shownAnswers;
    ScreenView *m_view;
    QLabel *m_position;
    QLabel *m_problem;
    QPushButton *m_next;
    std::unique_ptr<ImagePairs> m_pairs;
    QAction *m_match = nullptr;
    QVector<QPointF> m_here, m_there;
};

#endif // SCREENWINDOW_H
