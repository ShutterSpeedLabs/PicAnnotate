#ifndef MEDIAPANEL_H
#define MEDIAPANEL_H

#include "../core/mediatexts.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;

// The "Clips" dock: chats about a stretch of video, about several images or with many
// questions, and events with their beginning and end. For training Qwen, Gemma 4 and
// InternVL, which take more than one image at a time.
//
// The panel says what the user wants; the window does it as an undo step and shows
// the result here.
class MediaPanel : public QWidget
{
    Q_OBJECT
public:
    explicit MediaPanel(QWidget *parent = nullptr);

    struct Source
    {
        int frames = 0;            // 0 when nothing is open
        bool video = false;        // a video file, which has its own rate
        double rate = 0.0;         // frames per second, 0 when time means nothing
        int current = -1;
    };
    void setContents(const Source &source, const MediaTexts &media);
    void setCurrentFrame(int frame);

    // Stores what is still being typed.
    void commitPending();

signals:
    void mediaEdited(const MediaTexts &media, const QString &undoText);
    void frameRequested(int frame);
    void typingStarted(QWidget *field);   // something was added and is to be filled in there

private:
    struct Entry
    {
        bool isEvent = false;
        int index = -1;            // in m_media's conversations or events
    };

    void rebuildList(const QString &selectId = QString());
    void showEntry();
    void addChat(bool clip);
    void addEvent();
    void writeIn(int row, int column);
    void removeEntry();
    void changeSpan();
    void changeImages(bool add);
    void changeTurns();
    void changeText();
    void changeLanguage();
    void accept();
    void change(const QString &undoText);
    Entry current() const;
    QString titleOf(const Conversation &c) const;
    QString titleOf(const TimedEvent &event) const;
    QString timeOf(int frame) const;

    Source m_source;
    MediaTexts m_media;
    bool m_updating = false;

    QListWidget *m_list;
    QPushButton *m_addClip;
    QPushButton *m_addImages;
    QPushButton *m_addEvent;
    QPushButton *m_remove;
    QWidget *m_editor;
    QWidget *m_spanRow;
    QSpinBox *m_from;
    QSpinBox *m_to;
    QPushButton *m_fromHere;
    QPushButton *m_toHere;
    QLabel *m_spanTime;
    QWidget *m_imagesRow;
    QLabel *m_images;
    QPushButton *m_addThis;
    QPushButton *m_dropLast;
    QTableWidget *m_turns;
    QPushButton *m_addTurn;
    QPushButton *m_removeTurn;
    QWidget *m_turnButtons;
    QLineEdit *m_text;
    QComboBox *m_language;
    QLabel *m_origin;
    QPushButton *m_accept;
    QCheckBox *m_eventsComplete;
    QWidget *m_rateRow;
    QDoubleSpinBox *m_rate;
    QLabel *m_hint;
};

#endif // MEDIAPANEL_H
