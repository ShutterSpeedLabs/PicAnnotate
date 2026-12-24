#ifndef PLACESTATUS_H
#define PLACESTATUS_H

#include <QJsonObject>
#include <QLabel>
#include <QString>
#include <QToolButton>

class QAction;
class QTimer;

// A label of the status bar that gets shorter instead of making the window wider.
class ShortLabel : public QLabel
{
    Q_OBJECT
public:
    using QLabel::QLabel;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

// Always says on which computer the AI models run, at the right end of the status bar:
// "workstation · 192.168.1.20 · RTX 5090 · 6 of 32 GB", green when it is connected. A click offers
// the others.
class PlaceStatus : public QToolButton
{
    Q_OBJECT
public:
    // `manage` opens the window for computers; it is the last entry of the menu.
    explicit PlaceStatus(QAction *manage, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void refresh();
    // Without what the makers like to add: "RTX 5090", "Iris Xe".
    static QString shortCard(const QString &name);

protected:
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    static constexpr int kAround = 30;     // beside the text: the edges and the arrow
    void fillMenu();
    void askMemory();

    QAction *m_manage;
    QTimer *m_timer;
    QString m_ownName, m_ownAddress;
    QJsonObject m_card;       // what is known of its memory
    QString m_cardOf;         // of which computer
    bool m_asking = false;
};

#endif // PLACESTATUS_H
