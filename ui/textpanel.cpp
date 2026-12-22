#include "textpanel.h"

#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

// Offered in the language lists; any other code can be typed in.
const char *const kLanguages[] = {"en", "hi", "bn", "mr", "ta", "te", "gu", "kn", "ml", "pa", "ur",
                                  "ar", "de", "es", "fr", "it", "pt", "nl", "ru", "tr", "zh", "ja",
                                  "ko", "id", "vi", "th"};

QString kindName(ImageText::Kind kind)
{
    switch (kind) {
    case ImageText::Kind::Caption:
        return QObject::tr("Caption");
    case ImageText::Kind::Question:
        return QObject::tr("Question");
    case ImageText::Kind::Ocr:
        return QObject::tr("Text in image");
    }
    return QString();
}

QVector<ImageText> nonEmpty(const QVector<ImageText> &texts)
{
    QVector<ImageText> out;
    for (const ImageText &text : texts) {
        if (!text.isEmpty())
            out.append(text);
    }
    return out;
}

} // namespace

TextPanel::TextPanel(QWidget *parent)
    : QWidget(parent)
    , m_list(new QListWidget(this))
    , m_addCaption(new QPushButton(tr("Caption"), this))
    , m_addQuestion(new QPushButton(tr("Question"), this))
    , m_addOcr(new QPushButton(tr("Text in image"), this))
    , m_remove(new QPushButton(tr("Remove"), this))
    , m_kind(new QComboBox(this))
    , m_language(makeLanguageCombo(this))
    , m_text(new QPlainTextEdit(this))
    , m_answerLabel(new QLabel(tr("Answer:"), this))
    , m_answer(new QPlainTextEdit(this))
    , m_shapeBox(new QGroupBox(tr("Selected shape"), this))
    , m_shapeKind(new QComboBox(this))
    , m_shapeLanguage(makeLanguageCombo(this))
    , m_shapeText(new QLineEdit(this))
{
    m_addCaption->setToolTip(tr("Add a description of the whole image"));
    m_addQuestion->setToolTip(tr("Add a question about the image, with its answer"));
    m_addOcr->setToolTip(tr("Add the text that can be read in the image"));
    for (const auto kind : {ImageText::Kind::Caption, ImageText::Kind::Question, ImageText::Kind::Ocr})
        m_kind->addItem(kindName(kind), static_cast<int>(kind));

    m_list->setMinimumHeight(60);
    m_text->setPlaceholderText(tr("Text"));
    m_answer->setPlaceholderText(tr("Answer"));
    for (QPlainTextEdit *edit : {m_text, m_answer}) {
        edit->setTabChangesFocus(true);
        edit->setMaximumHeight(90);
        edit->installEventFilter(this);
    }

    m_shapeKind->addItem(tr("Describes it"), static_cast<int>(ShapeText::Kind::Description));
    m_shapeKind->addItem(tr("Words in it"), static_cast<int>(ShapeText::Kind::Words));
    m_shapeKind->setToolTip(tr("\"Describes it\": a phrase that picks this object out, such as "
                               "\"the red car on the left\". \"Words in it\": the text written "
                               "inside the shape."));
    m_shapeText->setPlaceholderText(tr("Phrase or words for the selected shape"));
    m_shapeText->setClearButtonEnabled(true);

    auto *addRow = new QHBoxLayout;
    addRow->addWidget(new QLabel(tr("Add:"), this));
    addRow->addWidget(m_addCaption);
    addRow->addWidget(m_addQuestion);
    addRow->addWidget(m_addOcr);
    addRow->addStretch();
    addRow->addWidget(m_remove);

    auto *editor = new QFormLayout;
    auto *kindRow = new QHBoxLayout;
    kindRow->addWidget(m_kind, 1);
    kindRow->addWidget(m_language, 1);
    editor->addRow(tr("Kind:"), kindRow);
    editor->addRow(tr("Text:"), m_text);
    editor->addRow(m_answerLabel, m_answer);

    auto *shapeLayout = new QFormLayout(m_shapeBox);
    auto *shapeRow = new QHBoxLayout;
    shapeRow->addWidget(m_shapeKind, 1);
    shapeRow->addWidget(m_shapeLanguage, 1);
    shapeLayout->addRow(tr("Kind:"), shapeRow);
    shapeLayout->addRow(tr("Text:"), m_shapeText);

    auto *imageBox = new QGroupBox(tr("This image"), this);
    auto *imageLayout = new QVBoxLayout(imageBox);
    imageLayout->addLayout(addRow);
    imageLayout->addWidget(m_list, 1);
    imageLayout->addLayout(editor);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(imageBox, 1);
    layout->addWidget(m_shapeBox);

    connect(m_addCaption, &QPushButton::clicked, this, [this] { addEntry(ImageText::Kind::Caption); });
    connect(m_addQuestion, &QPushButton::clicked, this, [this] { addEntry(ImageText::Kind::Question); });
    connect(m_addOcr, &QPushButton::clicked, this, [this] { addEntry(ImageText::Kind::Ocr); });
    connect(m_remove, &QPushButton::clicked, this, &TextPanel::removeEntry);
    connect(m_list, &QListWidget::currentRowChanged, this, &TextPanel::onEntrySelected);
    connect(m_kind, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating)
            return;
        const bool question = m_kind->currentData().toInt() == int(ImageText::Kind::Question);
        m_answerLabel->setVisible(question);
        m_answer->setVisible(question);
        commitEditor();
    });
    connect(m_language, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_updating)
            commitEditor();
    });
    connect(m_language->lineEdit(), &QLineEdit::editingFinished, this, [this] {
        if (!m_updating)
            commitEditor();
    });
    connect(m_shapeText, &QLineEdit::editingFinished, this, &TextPanel::commitShapeText);
    connect(m_shapeKind, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_updating)
            commitShapeText();
    });
    connect(m_shapeLanguage, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_updating)
            commitShapeText();
    });
    connect(m_shapeLanguage->lineEdit(), &QLineEdit::editingFinished, this, [this] {
        if (!m_updating)
            commitShapeText();
    });

    setShapeText(false, ShapeText());
    loadEditor();
}

QComboBox *TextPanel::makeLanguageCombo(QWidget *parent)
{
    auto *combo = new QComboBox(parent);
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->setToolTip(tr("Language code used in the training prompt (\"caption hi\"). Pick one "
                         "or type another code."));
    for (const char *code : kLanguages) {
        const QString c = QString::fromLatin1(code);
        combo->addItem(QStringLiteral("%1 \u2014 %2").arg(c, languageDisplayName(c)), c);
    }
    return combo;
}

QString TextPanel::comboLanguage(const QComboBox *combo)
{
    const QString shown = combo->currentText().trimmed();
    const int index = combo->findText(shown);
    if (index >= 0)
        return combo->itemData(index).toString();
    // A typed code, possibly with a " — name" tail copied from an item.
    const QString code = shown.section(QChar(0x2014), 0, 0).trimmed();
    return code.isEmpty() ? QStringLiteral("en") : code;
}

void TextPanel::setComboLanguage(QComboBox *combo, const QString &code)
{
    const int index = combo->findData(code);
    if (index >= 0)
        combo->setCurrentIndex(index);
    else
        combo->setEditText(code);
}

QString TextPanel::entryTitle(const ImageText &text) const
{
    QString body = text.text.simplified();
    if (body.isEmpty())
        body = tr("(empty)");
    if (body.size() > 48)
        body = body.left(47) + QChar(0x2026);
    if (text.kind == ImageText::Kind::Question && !text.answer.trimmed().isEmpty())
        body += QStringLiteral(" \u2192 ") + text.answer.simplified().left(24);
    return QStringLiteral("%1 [%2]  %3").arg(kindName(text.kind), text.language, body);
}

void TextPanel::rebuildList()
{
    m_updating = true;
    m_list->clear();
    for (const ImageText &text : std::as_const(m_texts))
        m_list->addItem(entryTitle(text));
    if (m_current >= m_texts.size())
        m_current = m_texts.size() - 1;
    m_list->setCurrentRow(m_current);
    m_updating = false;
    loadEditor();
}

void TextPanel::loadEditor()
{
    m_updating = true;
    const bool has = m_current >= 0 && m_current < m_texts.size();
    for (QWidget *w : {static_cast<QWidget *>(m_kind), static_cast<QWidget *>(m_language),
                       static_cast<QWidget *>(m_text), static_cast<QWidget *>(m_answer),
                       static_cast<QWidget *>(m_remove)}) {
        w->setEnabled(has);
    }
    if (has) {
        const ImageText &text = m_texts.at(m_current);
        m_kind->setCurrentIndex(m_kind->findData(static_cast<int>(text.kind)));
        setComboLanguage(m_language, text.language);
        m_text->setPlainText(text.text);
        m_answer->setPlainText(text.answer);
    } else {
        m_text->clear();
        m_answer->clear();
    }
    const bool question = has && m_texts.at(m_current).kind == ImageText::Kind::Question;
    m_answerLabel->setVisible(question);
    m_answer->setVisible(question);
    m_updating = false;
}

void TextPanel::commitPending()
{
    commitEditor();
    commitShapeText();
}

void TextPanel::clear()
{
    m_frame = -1;
    m_texts.clear();
    m_current = -1;
    rebuildList();
    m_shapeBox->setEnabled(false);   // so nothing typed for the old shape is reported
    setShapeText(false, ShapeText());
}

void TextPanel::setImageTexts(int frame, const QVector<ImageText> &texts)
{
    if (frame != m_frame) {
        commitEditor();   // still reported for m_frame
        m_frame = frame;
        m_texts = texts;
        m_current = m_texts.isEmpty() ? -1 : 0;
        rebuildList();
        return;
    }
    // Leave a field being typed in alone; it is committed when the user leaves it.
    QWidget *focus = QApplication::focusWidget();
    const bool editing = focus && isAncestorOf(focus)
                         && (focus == m_text || focus == m_answer || focus == m_language->lineEdit());
    if (editing)
        return;
    // Entries added but not yet written in exist only here; keep them while
    // the project's texts are what this panel last reported.
    if (texts == nonEmpty(m_texts))
        return;
    m_texts = texts;
    m_current = m_texts.isEmpty() ? -1 : std::clamp(m_current, 0, int(m_texts.size()) - 1);
    rebuildList();
}

void TextPanel::addEntry(ImageText::Kind kind)
{
    commitEditor();
    ImageText entry;
    entry.kind = kind;
    entry.language = m_lastLanguage;
    m_texts.append(entry);
    m_current = m_texts.size() - 1;
    rebuildList();
    m_text->setFocus();
}

void TextPanel::removeEntry()
{
    if (m_current < 0 || m_current >= m_texts.size())
        return;
    const bool wasStored = !m_texts.at(m_current).isEmpty();
    m_texts.removeAt(m_current);
    if (m_current >= m_texts.size())
        m_current = m_texts.size() - 1;
    rebuildList();
    if (wasStored)
        emit imageTextsEdited(m_frame, nonEmpty(m_texts));
}

void TextPanel::onEntrySelected()
{
    if (m_updating)
        return;
    commitEditor();
    m_current = m_list->currentRow();
    loadEditor();
}

void TextPanel::commitEditor()
{
    if (m_updating || m_current < 0 || m_current >= m_texts.size())
        return;
    ImageText edited = m_texts.at(m_current);
    edited.kind = static_cast<ImageText::Kind>(m_kind->currentData().toInt());
    edited.language = comboLanguage(m_language);
    edited.text = m_text->toPlainText().trimmed();
    edited.answer = edited.kind == ImageText::Kind::Question ? m_answer->toPlainText().trimmed()
                                                             : QString();
    if (edited == m_texts.at(m_current))
        return;

    const QVector<ImageText> before = nonEmpty(m_texts);
    m_texts[m_current] = edited;
    m_lastLanguage = edited.language;
    if (QListWidgetItem *item = m_list->item(m_current))
        item->setText(entryTitle(edited));

    const QVector<ImageText> after = nonEmpty(m_texts);
    if (after != before)
        emit imageTextsEdited(m_frame, after);
}

void TextPanel::setShapeText(bool available, const ShapeText &text, int frame,
                             const QString &shapeId)
{
    const bool sameShape = available && frame == m_shapeFrame && shapeId == m_shapeId;
    if (!sameShape)
        commitShapeText();   // still reported for the shape it was typed for
    else if (m_shapeText->hasFocus())
        return;              // being typed in
    m_shapeFrame = available ? frame : -1;
    m_shapeId = available ? shapeId : QString();
    m_shapeBox->setEnabled(available);
    m_updating = true;
    m_shapeValue = available ? text : ShapeText();
    m_shapeKind->setCurrentIndex(m_shapeKind->findData(static_cast<int>(m_shapeValue.kind)));
    setComboLanguage(m_shapeLanguage, available && !text.isEmpty() ? text.language : m_lastLanguage);
    m_shapeText->setText(m_shapeValue.text);
    m_shapeText->setPlaceholderText(available ? tr("Phrase or words for the selected shape")
                                              : tr("Select one shape to give it text"));
    m_updating = false;
}

void TextPanel::commitShapeText()
{
    if (m_updating || !m_shapeBox->isEnabled())
        return;
    ShapeText edited;
    edited.kind = static_cast<ShapeText::Kind>(m_shapeKind->currentData().toInt());
    edited.language = comboLanguage(m_shapeLanguage);
    edited.text = m_shapeText->text().trimmed();
    if (edited == m_shapeValue)
        return;
    // Kind or language on a shape with no text yet is not an edit worth an
    // undo step; it is remembered once text is typed.
    if (edited.isEmpty() && m_shapeValue.isEmpty())
        return;
    m_shapeValue = edited;
    if (!edited.isEmpty())
        m_lastLanguage = edited.language;
    emit shapeTextEdited(m_shapeFrame, m_shapeId, edited);
}

void TextPanel::setEnabledForSource(bool enabled)
{
    setEnabled(enabled);
}

bool TextPanel::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == m_text || watched == m_answer) && event->type() == QEvent::FocusOut)
        commitEditor();
    return QWidget::eventFilter(watched, event);
}
