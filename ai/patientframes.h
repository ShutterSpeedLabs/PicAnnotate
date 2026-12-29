#ifndef PATIENTFRAMES_H
#define PATIENTFRAMES_H

#include <QImage>
#include <QObject>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

class Project;
class QTimer;

// The images of a run over many of them.
//
// They may lie on another computer. On the window's thread a file there fails at once while
// the line is down, and a run that takes this for a damaged image has skipped all the others
// within moments. So the line is waited for here, without holding up the window, and only an
// image that is there and cannot be read is left out and counted.
class PatientFrames : public QObject
{
    Q_OBJECT
public:
    explicit PatientFrames(Project *project, QObject *parent = nullptr);

    // At the start of a run. `again` is called when an image that could not be had should be
    // asked for once more.
    void begin(const std::function<void()> &again);
    // The run is over, `again` is not called any more. The count stays.
    void end();

    // The image; a null one cannot be read and is counted. Nothing at all: the computer that it
    // is on does not answer. Then `again` comes by itself, or problem() says why it is over.
    std::optional<QImage> read(int frame);
    QString problem() const { return m_problem; }

    // What a model on the computer of the image answers when it cannot read it there: an error
    // that begins with "unreadable:". It is about this one image, and no reason to end a run.
    static QString unreadable(const QString &path);
    static bool isUnreadable(const QString &error);
    void leaveOut(int frame) { m_leftOut.insert(frame); }
    int leftOut() const { return int(m_leftOut.size()); }
    QList<int> leftOutFrames() const { return QList<int>(m_leftOut.cbegin(), m_leftOut.cend()); }
    // How many, for the end of the run; empty when there were none.
    QString said() const;

private:
    Project *m_project;
    std::function<void()> m_again;
    QTimer *m_timer;
    QString m_problem;
    int m_waitedMs = 0;     // since the last image; the time a laptop sleeps does not count
    QSet<int> m_leftOut;
};

#endif // PATIENTFRAMES_H
