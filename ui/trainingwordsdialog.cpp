#include "trainingwordsdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

enum Column { ClassName, TrainingName, Plural, Synonyms, Hindi, HindiPlural, Columns };
constexpr int kFallback = Qt::UserRole + 1;   // what an empty cell stands for

// Shows in grey what is used where a cell is empty.
class FallbackDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (!option->text.isEmpty())
            return;
        option->features |= QStyleOptionViewItem::HasDisplay;
        option->text = index.data(kFallback).toString();
        const QColor grey = option->palette.color(QPalette::PlaceholderText);
        option->palette.setColor(QPalette::Text, grey);
        option->palette.setColor(QPalette::HighlightedText, grey);
    }
};

QStringList splitWords(const QString &text)
{
    QStringList words;
    for (const QString &word : text.split(QLatin1Char(','))) {
        if (!word.simplified().isEmpty())
            words.append(word.simplified());
    }
    return words;
}

} // namespace

QString TrainingWordsDialog::readable(const QString &className)
{
    static const QRegularExpression camel(QStringLiteral("([a-z])([A-Z])"));
    static const QRegularExpression separators(QStringLiteral("[_\\-./]+"));
    static const QRegularExpression numbers(QStringLiteral("(\\s|^)\\d+(?=\\s|$)|(?<=[a-z])\\d+$"));
    static const QRegularExpression acronym(QStringLiteral("^[A-Z]{2,3}$"));
    QString text = className;
    text.replace(camel, QStringLiteral("\\1 \\2")).replace(separators, QStringLiteral(" "));
    text = text.replace(numbers, QStringLiteral(" ")).simplified();
    QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (QString &word : words) {
        if (!acronym.match(word).hasMatch())
            word = word.toLower();
    }
    return words.isEmpty() ? className : words.join(QLatin1Char(' '));
}

TrainingWordsDialog::TrainingWordsDialog(const LabelSchema &schema, const QuestionWordings &wordings,
                                         const QSet<int> &used, QWidget *parent)
    : QDialog(parent)
    , m_schema(schema)
    , m_wordings(wordings)
    , m_table(new QTableWidget(this))
    , m_showUnused(new QCheckBox(this))
    , m_question(new QComboBox(this))
    , m_language(new QComboBox(this))
    , m_text(new QPlainTextEdit(this))
    , m_example(new QLabel(this))
{
    setWindowTitle(tr("Names and Questions for Training"));

    // ---- names -------------------------------------------------------------------
    auto *names = new QWidget(this);
    auto *namesIntro = new QLabel(
        tr("What datasets for vision-language models call your classes. Everyday words work best, as the model knows them "
           "already. Two classes with the same name become one class there. Your own class names do not change."), names);
    namesIntro->setWordWrap(true);
    m_table->setColumnCount(Columns);
    m_table->setHorizontalHeaderLabels({tr("Class"), tr("Name in training"), tr("Several of them"),
                                        tr("Other words"), tr("Hindi name"), tr("Hindi, several")});
    m_table->horizontalHeaderItem(Plural)->setToolTip(tr("For \"How many ...?\". The same as the name for what nobody "
                                                         "counts, such as vegetation."));
    m_table->horizontalHeaderItem(Synonyms)->setToolTip(tr("Separated by commas. Some questions use them instead of the "
                                                           "name, so the model understands them too."));
    m_table->horizontalHeaderItem(Hindi)->setToolTip(tr("Questions in Hindi are made for classes that have one."));
    m_table->horizontalHeaderItem(HindiPlural)->setToolTip(
        tr("The form that goes before \"की संख्या\", as in \"कारों की संख्या\"."));
    m_table->verticalHeader()->hide();
    m_table->setItemDelegate(new FallbackDelegate(m_table));
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    const QVector<LabelClass> &classes = m_schema.classes();
    m_table->setRowCount(int(classes.size()));
    for (int row = 0; row < classes.size(); ++row) {
        const LabelClass &label = classes.at(row);
        const QStringList cells{label.name, label.words.name, label.words.plural,
                                label.words.synonyms.join(QStringLiteral(", ")),
                                label.words.translations.value(QStringLiteral("hi")),
                                label.words.translatedPlurals.value(QStringLiteral("hi"))};
        for (int column = 0; column < Columns; ++column) {
            auto *item = new QTableWidgetItem(cells.at(column));
            if (column == ClassName)
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            m_table->setItem(row, column, item);
        }
    }
    const auto showFallbacks = [this](int row) {
        const QSignalBlocker blocker(m_table);
        LabelClass label;
        label.name = m_table->item(row, ClassName)->text();
        label.words.name = m_table->item(row, TrainingName)->text().simplified();
        m_table->item(row, TrainingName)->setData(kFallback, label.name);
        m_table->item(row, Plural)->setData(kFallback, label.trainingPlural());
        label.words.translations.insert(QStringLiteral("hi"), m_table->item(row, Hindi)->text().simplified());
        m_table->item(row, HindiPlural)->setData(kFallback, label.trainingPlural(QStringLiteral("hi")));
    };
    int unused = 0;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        showFallbacks(row);
        const bool hide = !used.isEmpty() && !used.contains(classes.at(row).id);
        m_table->setRowHidden(row, hide);
        unused += hide ? 1 : 0;
    }
    m_showUnused->setText(unused == 1 ? tr("Show the class without objects")
                                      : tr("Show the %1 classes without objects").arg(unused));
    m_showUnused->setVisible(unused > 0);
    connect(m_showUnused, &QCheckBox::toggled, this, [this, used](bool on) {
        for (int row = 0; row < m_table->rowCount(); ++row)
            m_table->setRowHidden(row, !on && !used.contains(m_schema.classes().at(row).id));
    });
    connect(m_table, &QTableWidget::cellChanged, this, [showFallbacks](int row, int column) {
        if (column == TrainingName || column == Hindi)
            showFallbacks(row);
    });
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->horizontalHeader()->setMinimumSectionSize(90);

    auto *suggest = new QPushButton(tr("Suggest Names"), names);
    suggest->setToolTip(tr("Fills in a readable name where a class name looks like a code: \"traffic_light\" becomes "
                           "\"traffic light\"."));
    connect(suggest, &QPushButton::clicked, this, &TrainingWordsDialog::suggestNames);
    auto *namesLayout = new QVBoxLayout(names);
    namesLayout->addWidget(namesIntro);
    namesLayout->addWidget(m_table, 1);
    auto *namesRow = new QHBoxLayout;
    namesRow->addWidget(suggest);
    namesRow->addSpacing(12);
    namesRow->addWidget(m_showUnused);
    namesRow->addStretch();
    namesLayout->addLayout(namesRow);

    // ---- questions ------------------------------------------------------------------
    auto *questions = new QWidget(this);
    auto *questionsIntro = new QLabel(
        tr("The questions made from your boxes, one wording a line. Several of them teach the model to answer the "
           "question and not to recognise a sentence. The answers are worked out from the boxes."), questions);
    questionsIntro->setWordWrap(true);
    m_question->addItems({tr("Is it there?"), tr("How many?"), tr("What is there?"),
                          tr("Is this left of that? (yes or no)"), tr("On which side?"), tr("Where in the image?")});
    m_language->addItems({tr("English"), tr("Hindi")});
    m_text->setMinimumHeight(120);
    m_example->setWordWrap(true);
    m_example->setStyleSheet(QStringLiteral("color: gray;"));
    auto *builtIn = new QPushButton(tr("Use the Built-in Ones"), questions);
    connect(builtIn, &QPushButton::clicked, this, [this] {
        m_text->setPlainText(QuestionWordings::builtIn(QuestionWordings::all().at(m_shownQuestion),
                                                       QuestionWordings::languages().at(m_shownLanguage))
                                 .join(QLatin1Char('\n')));
    });
    const auto other = [this] {
        if (!keepQuestion()) {
            const QSignalBlocker one(m_question);
            const QSignalBlocker two(m_language);
            m_question->setCurrentIndex(m_shownQuestion);
            m_language->setCurrentIndex(m_shownLanguage);
            return;
        }
        showQuestion();
    };
    connect(m_question, &QComboBox::currentIndexChanged, this, other);
    connect(m_language, &QComboBox::currentIndexChanged, this, other);
    connect(m_text, &QPlainTextEdit::textChanged, this, &TrainingWordsDialog::showExample);
    auto *form = new QFormLayout;
    form->addRow(tr("Question:"), m_question);
    form->addRow(tr("Language:"), m_language);
    form->addRow(tr("Wordings:"), m_text);
    auto *questionsLayout = new QVBoxLayout(questions);
    questionsLayout->addWidget(questionsIntro);
    questionsLayout->addLayout(form, 1);
    questionsLayout->addWidget(m_example);
    questionsLayout->addWidget(builtIn, 0, Qt::AlignLeft);

    auto *tabs = new QTabWidget(this);
    tabs->addTab(names, tr("Class Names"));
    tabs->addTab(questions, tr("Questions"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &TrainingWordsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs, 1);
    layout->addWidget(buttons);
    showQuestion();
    resize(860, 520);
}

void TrainingWordsDialog::suggestNames()
{
    m_table->setCurrentItem(nullptr);   // ends an edit that is under way
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const QString name = m_table->item(row, ClassName)->text();
        if (!m_table->isRowHidden(row) && m_table->item(row, TrainingName)->text().trimmed().isEmpty()
            && readable(name) != name)
            m_table->item(row, TrainingName)->setText(readable(name));
    }
}

QMap<int, ClassWords> TrainingWordsDialog::classWords() const
{
    QMap<int, ClassWords> all;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const LabelClass &label = m_schema.classes().at(row);
        ClassWords words = label.words;   // keeps other languages an agent may have set
        words.name = m_table->item(row, TrainingName)->text().simplified();
        if (words.name == label.name)
            words.name.clear();
        words.plural = m_table->item(row, Plural)->text().simplified();
        words.synonyms = splitWords(m_table->item(row, Synonyms)->text());
        const QString hindi = m_table->item(row, Hindi)->text().simplified();
        if (hindi.isEmpty())
            words.translations.remove(QStringLiteral("hi"));
        else
            words.translations.insert(QStringLiteral("hi"), hindi);
        const QString hindiPlural = m_table->item(row, HindiPlural)->text().simplified();
        if (hindiPlural.isEmpty() || hindi.isEmpty())
            words.translatedPlurals.remove(QStringLiteral("hi"));
        else
            words.translatedPlurals.insert(QStringLiteral("hi"), hindiPlural);
        all.insert(label.id, words);
    }
    return all;
}

void TrainingWordsDialog::showQuestion()
{
    m_shownQuestion = m_question->currentIndex();
    m_shownLanguage = m_language->currentIndex();
    m_text->setPlainText(m_wordings.of(QuestionWordings::all().at(m_shownQuestion),
                                       QuestionWordings::languages().at(m_shownLanguage))
                             .join(QLatin1Char('\n')));
    showExample();
}

bool TrainingWordsDialog::keepQuestion()
{
    const BoxQuestion question = QuestionWordings::all().at(m_shownQuestion);
    QStringList wordings;
    for (const QString &line : m_text->toPlainText().split(QLatin1Char('\n'))) {
        const QString wording = line.simplified();
        if (wording.isEmpty())
            continue;
        const QString problem = QuestionWordings::problemWith(question, wording);
        if (!problem.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), problem);
            m_text->setFocus();
            return false;
        }
        wordings.append(wording);
    }
    m_wordings.set(question, QuestionWordings::languages().at(m_shownLanguage), wordings);
    return true;
}

void TrainingWordsDialog::showExample()
{
    const BoxQuestion question = QuestionWordings::all().at(m_shownQuestion);
    const bool hindi = m_shownLanguage == 1;
    QStringList needed;
    for (const QStringList &group : QuestionWordings::needed(question))
        needed.append(group.join(tr(" or ")));
    QString example = m_text->toPlainText().section(QLatin1Char('\n'), 0, 0).simplified();
    const QString car = hindi ? QStringLiteral("कार") : QStringLiteral("car");
    const QString bus = hindi ? QStringLiteral("बस") : QStringLiteral("bus");
    example.replace(QLatin1String("{classes}"), hindi ? QStringLiteral("कारों") : QStringLiteral("cars"));
    example.replace(QLatin1String("{class}"), car);
    example.replace(QLatin1String("{a}"), hindi ? car : QStringLiteral("a car"));
    example.replace(QLatin1String("{first}"), car);
    example.replace(QLatin1String("{second}"), bus);
    example.replace(QLatin1String("{side}"), hindi ? QStringLiteral("बाईं") : QStringLiteral("left"));
    m_example->setText((needed.isEmpty() ? QString()
                                         : tr("Each must hold %1.").arg(needed.join(tr(" and "))) + QLatin1Char('\n'))
                       + tr("The first one reads: %1").arg(example));
}

void TrainingWordsDialog::accept()
{
    if (!keepQuestion())
        return;
    QDialog::accept();
}
