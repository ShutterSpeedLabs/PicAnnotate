#include "similardialog.h"

#include "../core/project.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

using Kind = SimilarImages::Question::Kind;

namespace {

const char kKindKey[] = "ai/similarKind";
const char kWordsKey[] = "ai/similarWords";
const char kCountKey[] = "ai/similarCount";
const QSize kThumbnail(168, 126);

} // namespace

SimilarDialog::SimilarDialog(const NameOf &nameOf, const ThumbnailOf &thumbnailOf, QWidget *parent)
    : QDialog(parent)
    , m_nameOf(nameOf)
    , m_thumbnailOf(thumbnailOf)
    , m_kind(new QComboBox(this))
    , m_words(new QLineEdit(this))
    , m_count(new QSpinBox(this))
    , m_ask(new QPushButton(tr("Find"), this))
    , m_note(new QLabel(this))
    , m_list(new QListWidget(this))
    , m_only(new QPushButton(tr("Show Only These in Frames"), this))
    , m_classes(new QComboBox(this))
    , m_give(new QPushButton(tr("Give Them This Class"), this))
    , m_thumbnails(new QTimer(this))
{
    setWindowTitle(tr("Find Similar Images"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    const QSettings settings;
    m_kind->addItem(tr("Images like the one that is shown"), int(Kind::LikeFrame));
    m_kind->addItem(tr("Images that show:"), int(Kind::Words));
    m_kind->addItem(tr("Images worth labelling first"), int(Kind::MostDifferent));
    m_kind->setItemData(2, tr("Those that differ the most from what is labelled already, and from each other. Labelling them "
                              "teaches a model more than labelling neighbours in a video."), Qt::ToolTipRole);
    m_kind->setCurrentIndex(std::max(0, m_kind->findData(settings.value(QLatin1String(kKindKey), 0).toInt())));
    m_kind->setObjectName(QStringLiteral("similarKind"));
    m_words->setPlaceholderText(tr("in English, for example: a street at night in the rain"));
    m_words->setText(settings.value(QLatin1String(kWordsKey)).toString());
    m_words->setObjectName(QStringLiteral("similarWords"));
    m_count->setRange(1, 1000);
    m_count->setValue(settings.value(QLatin1String(kCountKey), 50).toInt());
    m_count->setSuffix(tr(" images"));
    m_count->setObjectName(QStringLiteral("similarCount"));
    m_ask->setDefault(true);
    m_ask->setObjectName(QStringLiteral("similarFind"));
    auto *top = new QHBoxLayout;
    top->addWidget(m_kind);
    top->addWidget(m_words, 1);
    top->addWidget(m_count);
    top->addWidget(m_ask);
    m_note->setWordWrap(true);

    m_list->setObjectName(QStringLiteral("similarList"));
    m_list->setViewMode(QListView::IconMode);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setIconSize(kThumbnail);
    m_list->setGridSize(kThumbnail + QSize(20, m_list->fontMetrics().lineSpacing() + 22));
    m_list->setTextElideMode(Qt::ElideMiddle);
    m_list->setUniformItemSizes(true);
    m_only->setObjectName(QStringLiteral("similarOnly"));
    m_only->setToolTip(tr("The Frames panel then lists these images only: to go through them and label them."));
    m_classes->setObjectName(QStringLiteral("similarClass"));
    m_give->setObjectName(QStringLiteral("similarGive"));
    m_give->setToolTip(tr("To the images that are chosen here, or to all of them when none is. One step to undo."));
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(m_only);
    bottom->addStretch();
    bottom->addWidget(m_classes);
    bottom->addWidget(m_give);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_note);
    layout->addWidget(m_list, 1);
    layout->addLayout(bottom);
    resize(820, 600);

    connect(m_kind, &QComboBox::currentIndexChanged, this, &SimilarDialog::refresh);
    connect(m_words, &QLineEdit::textChanged, this, &SimilarDialog::refresh);
    connect(m_ask, &QPushButton::clicked, this, [this] {
        QSettings settings;
        settings.setValue(QLatin1String(kKindKey), m_kind->currentData());
        settings.setValue(QLatin1String(kCountKey), m_count->value());
        if (Kind(m_kind->currentData().toInt()) == Kind::Words)
            settings.setValue(QLatin1String(kWordsKey), m_words->text());
        emit askRequested();
    });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) { emit frameRequested(item->data(Qt::UserRole).toInt()); });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) { emit frameRequested(item->data(Qt::UserRole).toInt()); });
    connect(m_list, &QListWidget::itemSelectionChanged, this, &SimilarDialog::refresh);
    connect(m_only, &QPushButton::clicked, this, [this] { emit showOnlyRequested(chosenFrames(), title()); });
    connect(m_give, &QPushButton::clicked, this, [this] { emit classRequested(chosenFrames(), m_classes->currentData().toInt()); });
    // One at a time between other things, so that the window never stands still.
    m_thumbnails->setInterval(0);
    connect(m_thumbnails, &QTimer::timeout, this, &SimilarDialog::loadThumbnail);
    refresh();
}

SimilarImages::Question SimilarDialog::question(int shownFrame) const
{
    SimilarImages::Question question;
    question.kind = Kind(m_kind->currentData().toInt());
    question.frame = shownFrame;
    question.words = m_words->text();
    question.count = m_count->value();
    return question;
}

QString SimilarDialog::title() const
{
    switch (m_shown) {
    case Kind::Words:
        return m_shownWords;
    case Kind::MostDifferent:
        return tr("Worth labelling first");
    case Kind::LikeFrame:
        break;
    }
    return tr("Similar images");
}

void SimilarDialog::setClasses(const ImageClassSet &classes)
{
    const QVariant before = m_classes->currentData();
    m_classes->clear();
    for (const LabelClass &one : classes.schema.classes())
        m_classes->addItem(one.name, one.id);
    m_classes->setCurrentIndex(std::max(0, m_classes->findData(before)));
    refresh();
}

void SimilarDialog::setNote(const QString &text)
{
    m_note->setText(text);
}

void SimilarDialog::setMatches(const QVector<ImageIndex::Match> &matches)
{
    m_shown = Kind(m_kind->currentData().toInt());
    m_shownWords = m_words->text().trimmed();
    m_thumbnails->stop();
    m_list->clear();
    QPixmap empty(kThumbnail);
    empty.fill(palette().color(QPalette::AlternateBase));
    for (const ImageIndex::Match &match : matches) {
        auto *item = new QListWidgetItem(QIcon(empty), m_nameOf(match.frame), m_list);
        item->setData(Qt::UserRole, match.frame);
        item->setToolTip(m_shown == Kind::MostDifferent
                             ? m_nameOf(match.frame)
                             : tr("%1\nlikeness %2").arg(m_nameOf(match.frame), QString::number(double(match.likeness), 'f', 2)));
    }
    m_nextThumbnail = 0;
    if (m_list->count() > 0)
        m_thumbnails->start();
    refresh();
}

void SimilarDialog::loadThumbnail()
{
    if (m_nextThumbnail >= m_list->count() || !isVisible()) {
        m_thumbnails->stop();
        return;
    }
    QListWidgetItem *item = m_list->item(m_nextThumbnail++);
    const QImage image = m_thumbnailOf(item->data(Qt::UserRole).toInt(), kThumbnail);
    if (image.isNull())
        return;
    // All of one size, or the list would not line up.
    QPixmap framed(kThumbnail);
    framed.fill(Qt::transparent);
    const QImage fitted = image.scaled(kThumbnail, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter(&framed).drawImage((kThumbnail.width() - fitted.width()) / 2, (kThumbnail.height() - fitted.height()) / 2, fitted);
    item->setIcon(QIcon(framed));
}

QList<int> SimilarDialog::chosenFrames() const
{
    QList<int> frames;
    const bool some = !m_list->selectedItems().isEmpty();
    for (int i = 0; i < m_list->count(); ++i) {
        if (!some || m_list->item(i)->isSelected())
            frames.append(m_list->item(i)->data(Qt::UserRole).toInt());
    }
    return frames;
}

void SimilarDialog::refresh()
{
    const bool words = Kind(m_kind->currentData().toInt()) == Kind::Words;
    m_words->setVisible(words);
    m_ask->setEnabled(!words || !m_words->text().trimmed().isEmpty());
    const bool any = m_list->count() > 0;
    const int chosen = int(m_list->selectedItems().size());
    m_only->setEnabled(any);
    m_only->setText(chosen > 1 ? tr("Show Only These %1 in Frames").arg(chosen) : tr("Show Only These in Frames"));
    m_give->setEnabled(any && m_classes->count() > 0);
    m_give->setText(chosen > 0 ? tr("Give %n Image(s) This Class", nullptr, chosen) : tr("Give All This Class"));
    m_classes->setVisible(m_classes->count() > 0);
    m_give->setVisible(m_classes->count() > 0);
}
