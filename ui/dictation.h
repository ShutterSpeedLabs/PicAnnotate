#ifndef DICTATION_H
#define DICTATION_H

#include "../ai/speechserver.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QVector>

class QAudioSource;
class QIODevice;
class QLabel;
class QWidget;

// Speaking instead of typing, in every text field of the program: F9 begins, F9 again ends,
// and what was said is typed in. A speech server of one's own writes it down. The recording is
// only in memory, and gone when the answer is there.
class Dictation : public QObject
{
    Q_OBJECT
public:
    explicit Dictation(QWidget *window);
    ~Dictation() override;

    static bool isAvailable();
    // Begins in the field that has the keyboard, or ends.
    void toggle();
    void cancel();
    bool isListening() const { return m_listening; }

    // Puts words where the cursor is, with a space where one is missing.
    static bool type(QWidget *field, const QString &words);
    static bool isTextField(const QWidget *widget);

signals:
    void problem(const QString &text);
    void setupWanted();

protected:
    // F9 wherever the keyboard is, also in dialogs that hold up the main window.
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void complain(const QString &text);
    void begin(QWidget *field);
    void end();
    void say(const QString &text);

    QWidget *m_window;
    SpeechServer *m_server;
    QPointer<QWidget> m_field;
    QPointer<QLabel> m_note;
    QAudioSource *m_source = nullptr;
    QIODevice *m_stream = nullptr;
    QByteArray m_raw;
    int m_rate = 16000;
    int m_channels = 1;
    bool m_floats = false;
    bool m_listening = false;
    bool m_waiting = false;
    QElapsedTimer m_clock;
};

#endif // DICTATION_H
