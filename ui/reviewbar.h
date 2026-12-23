#ifndef REVIEWBAR_H
#define REVIEWBAR_H

#include "../core/frameannotations.h"

#include <QWidget>

class QLabel;
class QPushButton;

// The strip above the image for looking through what somebody has annotated: is it right,
// or what is to be fixed. It also shows, outside of a review, what was asked for on an
// image that needs fixing.
class ReviewBar : public QWidget
{
    Q_OBJECT
public:
    explicit ReviewBar(QWidget *parent = nullptr);

    struct Counts
    {
        int waiting = 0;     // done, and not checked
        int needsFix = 0;
        int checked = 0;
        bool hereWaits = false;   // the image that is shown
    };
    void setState(bool reviewing, ReviewStatus status, const QString &note, const Counts &counts);

signals:
    void checkedClicked();
    void needsFixClicked();
    void nextClicked();
    void fixedClicked();
    void closed();

private:
    QLabel *m_text;
    QPushButton *m_checked;
    QPushButton *m_needsFix;
    QPushButton *m_fixed;
    QPushButton *m_next;
    QPushButton *m_close;
};

#endif // REVIEWBAR_H
