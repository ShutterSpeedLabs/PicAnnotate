#ifndef SOUNDWINDOW_H
#define SOUNDWINDOW_H

#include "../ai/transcriber.h"
#include "../core/soundproject.h"
#include "../io/soundsamples.h"

#include <QHash>
#include <QMainWindow>

class QAction;
class QAudioOutput;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QListWidget;
class QMediaPlayer;
class QPlainTextEdit;
class QTableWidget;
class QTimer;
class QUndoStack;
class SoundView;

// Labelling recordings: a window and a project of its own, beside those of images.
class SoundWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit SoundWindow(QWidget *parent = nullptr);
    ~SoundWindow() override;

    bool openFolder(const QString &folder);
    bool openFile(const QString &file);        // one recording, or the sound of a video
    bool openProject(const QString &file);
    bool save(const QString &file = QString());

    // As if it had been opened here, for agents: nothing is asked.
    void take(const SoundProject &project, const QString &file);
    QString projectFile() const { return m_file; }
    bool hasUnsaved() const { return unsaved(); }
    // One step to undo. Classes that the marks need are there already.
    void setRecording(int index, const SoundFile &after, const QString &what) { changeAt(index, after, what); }
    SoundProject &project() { return m_project; }

    const SoundProject &project() const { return m_project; }
    void goTo(int index);
    int current() const { return m_at; }

    static void editServer(QWidget *parent);

signals:
    void closed();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void setupActions();
    void opened(const SoundProject &project, const QString &file);
    void fillFiles();
    void refresh();                 // everything about the recording that is shown
    void showMark();
    void takeMark();
    void change(const SoundFile &after, const QString &what);
    void changeAt(int index, const SoundFile &after, const QString &what);
    void changeClass(const LabelClass &wanted);
    void addMark(double from, double to, int lane);
    void removeMark();
    void selectMark(const QString &wanted);
    void stepMark(int by);
    void split();
    void editClasses();
    void cutLoudParts();
    void writeAll(bool everyFile);
    void writeNextFile();
    void dropWriting();             // stops, and takes nothing more of what is still coming
    void takeWritten(const QVector<SoundMark> &marks, const QString &error);
    void play(double from, double to);
    void stopPlaying();
    void exportLabels();
    void importLabels();
    bool mayClose();
    bool unsaved() const;
    void say(const QString &text);
    const SoundMark *mark() const;

    SoundProject m_project;
    QString m_file;                 // of the project
    int m_at = -1;
    QUndoStack *m_undo;
    bool m_classesChanged = false;
    bool m_filling = false;

    SoundLoader *m_loader;
    SoundSamples m_samples;
    SoundView *m_view;
    QListWidget *m_files;
    QTableWidget *m_marks;
    QWidget *m_editor;
    QFormLayout *m_form;
    QComboBox *m_class;
    QComboBox *m_speaker;
    QPlainTextEdit *m_text;
    QCheckBox *m_checked;
    QVector<QWidget *> m_fieldWidgets;       // for m_fields, in the same order
    QVector<ClassField> m_fields;
    QListWidget *m_recordingClasses;
    QCheckBox *m_done;
    QLabel *m_state;

    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_output = nullptr;
    QTimer *m_playing;
    double m_playTo = -1.0;
    QAction *m_play = nullptr;
    QAction *m_write = nullptr;

    Transcriber *m_transcriber;
    QList<int> m_toWrite;
    int m_writing = -1;             // which recording is being written down
    SoundLoader *m_writeLoader;
    int m_partAt = -1;              // the recording and the mark whose text alone was asked for
    QString m_partMark;
};

#endif // SOUNDWINDOW_H
