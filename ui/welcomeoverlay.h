#ifndef WELCOMEOVERLAY_H
#define WELCOMEOVERLAY_H

#include <QList>
#include <QWidget>

class QAction;
class QLabel;
class QPushButton;

// What the empty canvas shows before anything is open: the wordmark, the
// tagline and one button per way of starting (each triggers the menu action it
// stands for, so shortcuts, recent folders and checks all behave the same).
// It covers its host widget and follows it as it resizes.
class WelcomeOverlay : public QWidget
{
    Q_OBJECT
public:
    WelcomeOverlay(QWidget *host, const QList<QAction *> &actions);

    QList<QPushButton *> buttons() const { return m_buttons; }
    QLabel *wordmarkLabel() const { return m_wordmark; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void refreshWordmark();

    QWidget *m_host = nullptr;
    QLabel *m_wordmark = nullptr;
    QList<QPushButton *> m_buttons;
};

#endif // WELCOMEOVERLAY_H
