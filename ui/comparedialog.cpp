#include "comparedialog.h"

#include "recentpaths.h"
#include "theme.h"
#include "filechooser.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <cmath>

namespace {

enum Filter { AnyDifference, Missed, Extra, OtherClass, EveryImage };

QString percent(double share)
{
    return QStringLiteral("%1%").arg(std::lround(share * 100.0));
}

QTableWidgetItem *cell(const QString &text, bool right = false)
{
    auto *item = new QTableWidgetItem(text);
    if (right)
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    item->setToolTip(text);
    return item;
}

void setUp(QTableWidget *table, const QStringList &headers)
{
    table->setColumnCount(int(headers.size()));
    table->setHorizontalHeaderLabels(headers);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
}

} // namespace

CompareDialog::CompareDialog(const Runner &runner, const NameOf &nameOf, QWidget *parent)
    : QDialog(parent)
    , m_runner(runner)
    , m_nameOf(nameOf)
    , m_file(new QLabel(this))
    , m_summary(new QLabel(this))
    , m_tabs(new QTabWidget(this))
    , m_classes(new QTableWidget(this))
    , m_filter(new QComboBox(this))
    , m_images(new QListWidget(this))
    , m_task(new QComboBox(this))
    , m_texts(new QTableWidget(this))
{
    setWindowTitle(tr("Compare a Trained Model with the Labels"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);

    auto *choose = new QPushButton(tr("Open Answers..."), this);
    choose->setToolTip(tr("answers_val.jsonl, which a training script leaves in the folder of the trained model"));
    choose->setAutoDefault(false);
    connect(choose, &QPushButton::clicked, this, [this] { open(); });
    auto *again = new QPushButton(tr("Compare Again"), this);
    again->setToolTip(tr("With the labels as they are now"));
    again->setAutoDefault(false);
    connect(again, &QPushButton::clicked, this, [this] {
        if (!m_path.isEmpty())
            open(m_path);
    });
    auto *top = new QHBoxLayout;
    m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    top->addWidget(m_file, 1);
    top->addWidget(choose);
    top->addWidget(again);
    m_summary->setWordWrap(true);

    // ---- objects ---------------------------------------------------------------------
    setUp(m_classes, {tr("Class"), tr("Labelled"), tr("Found"), tr("Right"), tr("Of those found, right"),
                      tr("Of those labelled, found")});
    m_classes->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_classes->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_filter->addItem(tr("Images with any difference"), AnyDifference);
    m_filter->addItem(tr("Labelled, but not found by the model"), Missed);
    m_filter->addItem(tr("Found by the model, but not labelled"), Extra);
    m_filter->addItem(tr("Named differently"), OtherClass);
    m_filter->addItem(tr("All images"), EveryImage);
    auto *hint = new QLabel(tr("Click an image to go to it. Labels the model missed are selected there; what it found "
                               "besides is drawn dashed, as a prediction. Accept one in the Predictions panel where a "
                               "label is missing."), this);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: gray;"));
    auto *objects = new QWidget(this);
    auto *objectsLayout = new QVBoxLayout(objects);
    objectsLayout->addWidget(m_classes, 2);
    objectsLayout->addWidget(m_filter);
    objectsLayout->addWidget(m_images, 3);
    objectsLayout->addWidget(hint);
    connect(m_filter, &QComboBox::currentIndexChanged, this, &CompareDialog::showImages);
    const auto go = [this](QListWidgetItem *item) {
        if (item)
            emit imageRequested(m_result.images.at(item->data(Qt::UserRole).toInt()));
    };
    connect(m_images, &QListWidget::itemClicked, this, go);
    connect(m_images, &QListWidget::itemActivated, this, go);

    // ---- texts ---------------------------------------------------------------------------
    setUp(m_texts, {tr("Image"), tr("Asked"), tr("Your answer"), tr("The model's answer")});
    m_texts->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    // Long file names must not take the room of the answers.
    m_texts->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_texts->horizontalHeader()->resizeSection(0, 220);
    m_texts->setTextElideMode(Qt::ElideMiddle);
    m_texts->setWordWrap(true);
    auto *texts = new QWidget(this);
    auto *textsLayout = new QVBoxLayout(texts);
    textsLayout->addWidget(m_task);
    textsLayout->addWidget(m_texts, 1);
    connect(m_task, &QComboBox::currentIndexChanged, this, &CompareDialog::showTexts);
    connect(m_texts, &QTableWidget::cellClicked, this, [this](int row) {
        emit frameRequested(m_texts->item(row, 0)->data(Qt::UserRole).toInt());
    });

    m_tabs->addTab(objects, tr("Objects"));
    m_tabs->addTab(texts, tr("Texts"));
    auto *close = new QPushButton(tr("Close"), this);
    close->setAutoDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_summary);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(close, 0, Qt::AlignRight);
    resize(720, 640);
    showResult();
    Theme::applyWindowChrome(this);
}

void CompareDialog::open(const QString &path)
{
    QString chosen = path;
    if (chosen.isEmpty()) {
        chosen = FileChooser::getOpenFileName(this, tr("Open a Trained Model's Answers"),
                                              m_path.isEmpty() ? RecentPaths::dir(RecentPaths::Exports)
                                                               : QFileInfo(m_path).absolutePath(),
                                              tr("Answers (answers_*.jsonl);;All files (*)"));
        if (chosen.isEmpty())
            return;
    }
    m_path = chosen;
    m_result = m_runner(chosen);
    showResult();
}

void CompareDialog::showResult()
{
    m_file->setText(m_path.isEmpty() ? tr("No answers opened yet.") : m_path);
    int labelled = 0, found = 0, right = 0;
    m_classes->setRowCount(int(m_result.classes.size()));
    for (int row = 0; row < m_result.classes.size(); ++row) {
        const ModelAnswers::ClassResult &one = m_result.classes.at(row);
        labelled += one.labelled;
        found += one.found;
        right += one.right;
        m_classes->setItem(row, 0, cell(one.name));
        m_classes->setItem(row, 1, cell(QString::number(one.labelled), true));
        m_classes->setItem(row, 2, cell(QString::number(one.found), true));
        m_classes->setItem(row, 3, cell(QString::number(one.right), true));
        m_classes->setItem(row, 4, cell(one.found ? percent(one.precision()) : QStringLiteral("–"), true));
        m_classes->setItem(row, 5, cell(one.labelled ? percent(one.recall()) : QStringLiteral("–"), true));
    }

    QStringList lines;
    if (!m_result.ok) {
        lines << (m_result.error.isEmpty() ? tr("Open the answers that a training script saved.") : m_result.error);
    } else {
        if (!m_result.images.isEmpty()) {
            lines << tr("%1 images with %2 labelled objects: the model found %3 of them (%4), and %5 of the %6 it named were "
                        "right (%7).")
                         .arg(m_result.images.size()).arg(labelled).arg(right).arg(percent(labelled ? double(right) / labelled : 1.0))
                         .arg(right).arg(found).arg(percent(found ? double(right) / found : 1.0));
        }
        if (!m_result.texts.isEmpty()) {
            lines << tr("%1 of %2 answers in words are the same as yours.").arg(m_result.textsRight).arg(m_result.texts.size());
        }
        if (m_result.unreadable > 0)
            lines << tr("%n answer(s) could not be read as a list of objects.", nullptr, m_result.unreadable);
        if (m_result.otherImages > 0)
            lines << tr("%n answer(s) are about images that are not in this project.", nullptr, m_result.otherImages);
    }
    m_summary->setText(lines.join(QLatin1Char('\n')));
    m_tabs->setTabEnabled(0, m_result.ok && !m_result.images.isEmpty());
    m_tabs->setTabEnabled(1, m_result.ok && !m_result.texts.isEmpty());

    {
        const QSignalBlocker quiet(m_task);
        m_task->clear();
        m_task->addItem(tr("All kinds"), QString());
        QMap<QString, QPair<int, int>> kinds;   // right, all
        for (const ModelAnswers::Text &text : std::as_const(m_result.texts)) {
            kinds[text.task].first += text.right ? 1 : 0;
            ++kinds[text.task].second;
        }
        for (auto it = kinds.constBegin(); it != kinds.constEnd(); ++it)
            m_task->addItem(tr("%1: %2 of %3 the same").arg(it.key()).arg(it->first).arg(it->second), it.key());
    }
    showImages();
    showTexts();
}

void CompareDialog::showImages()
{
    m_images->clear();
    const int filter = m_filter->currentData().toInt();
    for (int i = 0; i < m_result.images.size(); ++i) {
        const ModelAnswers::Image &image = m_result.images.at(i);
        const bool wanted = filter == EveryImage || (filter == AnyDifference && image.differences() > 0)
                            || (filter == Missed && !image.missed.isEmpty()) || (filter == Extra && !image.extra.isEmpty())
                            || (filter == OtherClass && !image.otherClass.isEmpty());
        if (!wanted)
            continue;
        QStringList parts;
        if (!image.missed.isEmpty())
            parts << tr("%n not found", nullptr, int(image.missed.size()));
        if (!image.extra.isEmpty())
            parts << tr("%n not labelled", nullptr, int(image.extra.size()));
        if (!image.otherClass.isEmpty())
            parts << tr("%n named differently", nullptr, int(image.otherClass.size()));
        if (parts.isEmpty())
            parts << tr("all the same");
        auto *item = new QListWidgetItem(QStringLiteral("%1   %2").arg(m_nameOf(image.frame), parts.join(QStringLiteral(", "))),
                                         m_images);
        item->setData(Qt::UserRole, i);
    }
}

void CompareDialog::showTexts()
{
    const QString task = m_task->currentData().toString();
    m_texts->setRowCount(0);
    for (const ModelAnswers::Text &text : std::as_const(m_result.texts)) {
        if (!task.isEmpty() && text.task != task)
            continue;
        const int row = m_texts->rowCount();
        if (row >= 2000)
            break;   // wrong ones come first, so these are the ones to look at
        m_texts->insertRow(row);
        QTableWidgetItem *image = cell(m_nameOf(text.frame));
        image->setData(Qt::UserRole, text.frame);
        m_texts->setItem(row, 0, image);
        m_texts->setItem(row, 1, cell(text.prompt));
        m_texts->setItem(row, 2, cell(text.want));
        QTableWidgetItem *got = cell(text.got);
        got->setForeground(text.right ? QColor(0x5f, 0xc0, 0x8a) : QColor(0xf0, 0xb9, 0x5a));
        m_texts->setItem(row, 3, got);
    }
    m_texts->resizeRowsToContents();
}
