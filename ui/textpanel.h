#ifndef TEXTPANEL_H
#define TEXTPANEL_H

#include <QVector>
#include <QWidget>

#include "../core/imagetext.h"

class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

// The "Text" dock: what is written about the current image (captions,
// questions with answers, text readable in the image) and about the selected
// shape (a phrase that picks it out, or the words inside it), each with a
// language. This is what the PaliGemma and Gemma 4 exports train on besides
// the shapes.
//
// Edits are reported when the user leaves a field or switches entry, so one
// typed sentence is one undo step rather than one per key.
class TextPanel : public QWidget
{
    Q_OBJECT
public:
    explicit TextPanel(QWidget *parent = nullptr);

    // The frame's texts. Ignored while the user is editing a field, so a
    // refresh caused by another edit does not wipe what is being typed.
    void setImageTexts(const QVector<ImageText> &texts);
    QVector<ImageText> imageTexts() const { return m_texts; }

    // The single selected shape's text; `available` false when no shape or
    // more than one is selected.
    void setShapeText(bool available, const ShapeText &text);

    void setEnabledForSource(bool enabled);

    // The language new entries start with (the one used last).
    QString currentLanguage() const { return m_lastLanguage; }

signals:
    void imageTextsEdited(const QVector<ImageText> &texts);
    void shapeTextEdited(const ShapeText &text);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void addEntry(ImageText::Kind kind);
    void removeEntry();
    void onEntrySelected();
    void commitEditor();
    void commitShapeText();
    void rebuildList();
    void loadEditor();
    QString entryTitle(const ImageText &text) const;

    static QComboBox *makeLanguageCombo(QWidget *parent);
    static QString comboLanguage(const QComboBox *combo);
    static void setComboLanguage(QComboBox *combo, const QString &code);

    QVector<ImageText> m_texts;
    int m_current = -1;
    QString m_lastLanguage = QStringLiteral("en");
    bool m_updating = false;

    QListWidget *m_list;
    QPushButton *m_addCaption;
    QPushButton *m_addQuestion;
    QPushButton *m_addOcr;
    QPushButton *m_remove;
    QComboBox *m_kind;
    QComboBox *m_language;
    QPlainTextEdit *m_text;
    QLabel *m_answerLabel;
    QPlainTextEdit *m_answer;

    QGroupBox *m_shapeBox;
    QComboBox *m_shapeKind;
    QComboBox *m_shapeLanguage;
    QLineEdit *m_shapeText;
    ShapeText m_shapeValue;
};

#endif // TEXTPANEL_H
