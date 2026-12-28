#ifndef TRAININGPLACE_H
#define TRAININGPLACE_H

#include <QObject>
#include <QString>

#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QWidget;

// The row of a training window that says with which Python is trained: one of this computer
// that can be chosen, or the one of the computer that does the work now. Where that has none
// yet it can be made from here.
class TrainingPlace : public QObject
{
    Q_OBJECT
public:
    TrainingPlace(QLineEdit *field, QPushButton *choose, QPushButton *make, QLabel *state, bool detectors, QObject *parent);

    // What TrainRun wants: a path, or what stands for the other computer.
    QString python() const;
    // Shows it anew: another computer was chosen.
    void show();
    // The list of Pythons, of this computer or of the one that does the work.
    void choose(QWidget *window);
    // What came of asking the other computer. True when there is no Python for this, and the
    // label says so.
    bool isLacking(const QString &path, const QString &system);

signals:
    void changed();       // it has to be looked at again

private:
    void make();
    void look();

    QLineEdit *m_field;
    QPushButton *m_choose, *m_make;
    QLabel *m_state;
    QTimer *m_timer;
    bool m_detectors;
    QString m_job, m_computer;     // while one is being made
    qint64 m_read = 0;
    int m_step = 0;
};

#endif // TRAININGPLACE_H
