#include "datasetcheckdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

using DatasetCheck::Finding;
using DatasetCheck::Level;

namespace {

constexpr int kMostListed = 2000;   // images; more help nobody
const char kModelKey[] = "export/checkModel";
const char kGeometryKey[] = "export/checkGeometry";

// "qwen 1024": a model and an image size, as the list and the settings hold it.
QString modelKey(VlmModel model, int size)
{
    return VlmModels::id(model) + QLatin1Char(' ') + QString::number(size);
}

QString number(int n)
{
    return QLocale().toString(n);
}

// The theme's margins round an item are not taken off when a view measures how
// its text wraps, and a line that just does not fit would be cut short.
class WrappingDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem narrower = option;
        narrower.rect.setWidth(option.rect.width() - 40);
        return QStyledItemDelegate::sizeHint(narrower, index);
    }
};

QIcon dot(const QColor &color)
{
    QPixmap pixmap(32, 32);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawEllipse(6, 6, 20, 20);
    return QIcon(pixmap);
}

QString kindText(const QString &task)
{
    static const QHash<QString, QString> names{
        {"detect_all", "Find every class"}, {"detect_class", "Find one class"}, {"segment", "Outline a class"},
        {"keypoints", "Keypoints"}, {"caption", "Captions"}, {"question", "Your questions"}, {"ocr", "Text in the image"},
        {"refer", "Find by phrase"}, {"refer_segment", "Outline by phrase"}, {"region_text", "Read and locate words"},
        {"region_caption", "Name what is in a box"}, {"question_present", "Is it there?"}, {"question_count", "How many?"},
        {"question_list", "What is there?"}, {"question_side_yes_no", "Left or right, yes or no"},
        {"question_side", "On which side?"}, {"question_place", "Where in the image?"},
        {"images", "Chats about several images"}, {"chat", "Longer chats about an image"}, {"clip", "Chats about a clip"},
        {"event_when", "When does it happen?"}, {"event_what", "What happens then?"}, {"event_list", "All that happens"}};
    return names.value(task, task);
}

} // namespace

DatasetCheckDialog::DatasetCheckDialog(const Runner &runner, const PathOf &pathOf, QWidget *parent)
    : QDialog(parent)
    , m_runner(runner)
    , m_pathOf(pathOf)
    , m_model(new QComboBox(this))
    , m_compare(new QCheckBox(tr("Look for images that are nearly the same"), this))
    , m_summary(new QLabel(this))
    , m_tabs(new QTabWidget(this))
    , m_findings(new QListWidget(this))
    , m_detail(new QLabel(this))
    , m_framesTitle(new QLabel(this))
    , m_frames(new QListWidget(this))
    , m_left(new QLabel(this))
    , m_right(new QLabel(this))
    , m_move(new QPushButton(tr("Move Them into Training"), this))
    , m_samples(new QTableWidget(this))
    , m_examples(new QPlainTextEdit(this))
{
    setWindowTitle(tr("Check Dataset"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);

    for (VlmModel model : VlmModels::all()) {
        for (int size : VlmModels::imageSizes(model))
            m_model->addItem(tr("%1, %2").arg(VlmModels::name(model), VlmModels::imageSizeText(model, size)),
                             modelKey(model, size));
    }
    m_model->setMaxVisibleItems(m_model->count());
    const int wanted = m_model->findData(
        QSettings().value(QLatin1String(kModelKey), modelKey(VlmModel::PaliGemma, 448)).toString());
    m_model->setCurrentIndex(std::max(0, wanted));
    m_model->setToolTip(tr("Decides which objects are too small to be seen, and how long an answer may be."));
    m_compare->setChecked(true);
    m_compare->setToolTip(tr("Finds validation images the model has as good as seen in training. Every image is read for "
                             "this, which takes the longest."));
    auto *again = new QPushButton(tr("Check"), this);
    again->setDefault(true);
    connect(again, &QPushButton::clicked, this, &DatasetCheckDialog::check);
    connect(m_model, &QComboBox::activated, this, [this] {
        QSettings().setValue(QLatin1String(kModelKey), m_model->currentData().toString());
    });
    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("For:"), this));
    top->addWidget(m_model);
    top->addSpacing(12);
    top->addWidget(m_compare);
    top->addStretch();
    top->addWidget(again);
    m_summary->setWordWrap(true);

    // ---- findings ------------------------------------------------------------------
    m_findings->setWordWrap(true);
    m_findings->setItemDelegate(new WrappingDelegate(m_findings));
    m_findings->setMinimumWidth(280);
    m_findings->setResizeMode(QListView::Adjust);   // wraps the titles anew
    m_findings->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_detail->setWordWrap(true);
    m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_detail->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_frames->setToolTip(tr("Click an image to go to it. The boxes in question are selected there."));
    auto *pictures = new QHBoxLayout;
    for (QLabel *label : {m_left, m_right}) {
        label->setAlignment(Qt::AlignCenter);
        label->setMinimumSize(200, 150);
        pictures->addWidget(label, 1);
    }
    m_move->setToolTip(tr("Trains on the held-out images of these pairs too, so that they are no longer scored. The next "
                          "export uses this; no file is changed."));
    connect(m_move, &QPushButton::clicked, this, [this] {
        if (const Finding *finding = m_result.find(QStringLiteral("shared_images")))
            emit moveToTrainingRequested(finding->pairs);
    });
    auto *about = new QWidget(this);
    auto *aboutLayout = new QVBoxLayout(about);
    aboutLayout->setContentsMargins(8, 0, 0, 0);
    aboutLayout->addWidget(m_detail);
    aboutLayout->addWidget(m_framesTitle);
    aboutLayout->addWidget(m_frames, 1);
    aboutLayout->addLayout(pictures);
    aboutLayout->addWidget(m_move, 0, Qt::AlignLeft);
    auto *split = new QSplitter(this);
    split->addWidget(m_findings);
    split->addWidget(about);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    split->setChildrenCollapsible(false);
    connect(m_findings, &QListWidget::currentRowChanged, this, &DatasetCheckDialog::showFinding);
    connect(m_frames, &QListWidget::currentRowChanged, this, &DatasetCheckDialog::showFrames);
    connect(m_frames, &QListWidget::itemClicked, this,
            [this](QListWidgetItem *item) {
                const int frame = item->data(Qt::UserRole).toInt();
                emit frameRequested(frame, m_result.findings.value(m_findings->currentRow()).shapes.value(frame));
            });

    // ---- samples -----------------------------------------------------------------------
    auto *samples = new QWidget(this);
    m_samples->setColumnCount(4);
    m_samples->setHorizontalHeaderLabels({tr("Kind of sample"), tr("Training"), tr("Validation"), tr("Test")});
    m_samples->verticalHeader()->hide();
    m_samples->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_samples->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_samples->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_samples->setSelectionMode(QAbstractItemView::SingleSelection);
    m_examples->setReadOnly(true);
    auto *samplesLayout = new QVBoxLayout(samples);
    samplesLayout->addWidget(m_samples, 3);
    samplesLayout->addWidget(new QLabel(tr("Examples, as the model gets them:"), samples));
    samplesLayout->addWidget(m_examples, 2);
    connect(m_samples, &QTableWidget::currentCellChanged, this, &DatasetCheckDialog::showSamples);

    m_tabs->addTab(split, tr("What to Look At"));
    m_tabs->addTab(samples, tr("Samples"));
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_summary);
    layout->addWidget(m_tabs, 1);
    resize(760, 620);
    showResult();
}

// At the right edge, over the panels: in the middle it would cover the very image
// that is to be corrected. After that, where the user left it.
void DatasetCheckDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (m_placed || event->spontaneous())
        return;
    m_placed = true;
    if (restoreGeometry(QSettings().value(QLatin1String(kGeometryKey)).toByteArray()))
        return;
    const QWidget *under = parentWidget() ? parentWidget()->window() : nullptr;
    while (under && under->parentWidget())
        under = under->parentWidget()->window();   // the main window, also from a dialog of it
    const QRect screen = this->screen()->availableGeometry();
    const QRect area = under ? under->frameGeometry().intersected(screen) : screen;
    const QRect frame = frameGeometry();
    move(std::max(area.left(), area.right() - frame.width() + 1),
         std::max(area.top(), area.top() + (area.height() - frame.height()) / 2));
}

void DatasetCheckDialog::hideEvent(QHideEvent *event)
{
    if (!event->spontaneous())
        QSettings().setValue(QLatin1String(kGeometryKey), saveGeometry());
    QDialog::hideEvent(event);
}

void DatasetCheckDialog::setOutdated()
{
    if (m_outdated || !m_result.ok)
        return;
    m_outdated = true;
    showSummary();
}

void DatasetCheckDialog::setExporting(const ExportOptions &exporting, const VlmFormat::Model *model)
{
    m_options.exporting = exporting;
    // The size last looked at stays, as long as it is one of this model's.
    if (model && !m_model->currentData().toString().startsWith(VlmModels::id(*model) + QLatin1Char(' ')))
        m_model->setCurrentIndex(m_model->findData(modelKey(*model, VlmModels::defaultImageSize(*model))));
}

void DatasetCheckDialog::check()
{
    const QStringList chosen = m_model->currentData().toString().split(QLatin1Char(' '));
    m_options.model = VlmModels::fromId(chosen.value(0)).value_or(VlmModel::PaliGemma);
    m_options.imageSize = chosen.value(1).toInt();
    m_options.compareImages = m_compare->isChecked();
    m_result = m_runner(m_options);
    m_outdated = false;
    showResult();
}

void DatasetCheckDialog::showSummary()
{
    int problems = 0;
    int advice = 0;
    int train = 0;
    int held = 0;
    for (const Finding &finding : std::as_const(m_result.findings)) {
        problems += finding.level == Level::Problem ? 1 : 0;
        advice += finding.level == Level::Advice ? 1 : 0;
    }
    for (const DatasetCheck::Samples &kind : std::as_const(m_result.samples)) {
        train += kind.train;
        held += kind.val + kind.test;
    }
    if (m_result.ok) {
        m_summary->setText(
            (m_result.parts > 0 ? tr("%1 images and %2 parts of them give %3 samples to train on and %4 held out.")
                                      .arg(number(m_result.images), number(m_result.parts), number(train), number(held))
                                : tr("%1 images give %2 samples to train on and %3 held out.")
                                      .arg(number(m_result.images), number(train), number(held)))
            + QLatin1Char(' ')
            + (problems + advice == 0
                   ? tr("Nothing needs your attention.")
                   : tr("%1 and %2.").arg(problems == 0   ? tr("No problems")
                                          : problems == 1 ? tr("1 problem") : tr("%1 problems").arg(problems),
                                          advice == 1 ? tr("1 thing worth a look") : tr("%1 things worth a look").arg(advice))));
    } else {
        m_summary->setText(m_result.error.isEmpty() ? tr("Press Check to look at the dataset an export would write.")
                                                    : m_result.error);
    }
    if (m_outdated)
        m_summary->setText(m_summary->text() + QStringLiteral("<br><b>")
                           + tr("The project has changed since. Press Check to look again.") + QStringLiteral("</b>"));
}

void DatasetCheckDialog::showResult()
{
    showSummary();
    {
        const QSignalBlocker blocker(m_findings);
        const QString before = m_findings->currentItem() ? m_findings->currentItem()->data(Qt::UserRole).toString() : QString();
        m_findings->clear();
        for (const Finding &finding : std::as_const(m_result.findings)) {
            const QColor color = finding.level == Level::Problem ? QColor(0xE5, 0x53, 0x4B)
                                 : finding.level == Level::Advice ? QColor(0xF0, 0xB9, 0x5A) : QColor(0x7A, 0x8A, 0x99);
            auto *item = new QListWidgetItem(dot(color), finding.title, m_findings);
            item->setData(Qt::UserRole, finding.id);
            item->setToolTip((finding.level == Level::Problem ? tr("Problem: %1")
                              : finding.level == Level::Advice ? tr("Worth a look: %1") : tr("Good to know: %1"))
                                 .arg(finding.title));
            if (finding.id == before)
                m_findings->setCurrentItem(item);
        }
        if (!m_findings->currentItem() && m_findings->count() > 0)
            m_findings->setCurrentRow(0);
    }
    showFinding();

    {
        const QSignalBlocker blocker(m_samples);
        m_samples->setRowCount(int(m_result.samples.size()));
        for (int row = 0; row < m_result.samples.size(); ++row) {
            const DatasetCheck::Samples &kind = m_result.samples.at(row);
            m_samples->setItem(row, 0, new QTableWidgetItem(kindText(kind.task)));
            const int counts[] = {kind.train, kind.val, kind.test};
            for (int column = 0; column < 3; ++column) {
                auto *item = new QTableWidgetItem(number(counts[column]));
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                m_samples->setItem(row, column + 1, item);
            }
        }
        m_samples->setCurrentCell(m_result.samples.isEmpty() ? -1 : 0, 0);
    }
    showSamples();
}

void DatasetCheckDialog::showFinding()
{
    const int row = m_findings->currentRow();
    const Finding finding = m_result.findings.value(row);
    m_detail->setText(finding.detail);
    const QSignalBlocker blocker(m_frames);
    m_frames->clear();
    const bool paired = !finding.pairs.isEmpty();
    const int all = paired ? int(finding.pairs.size()) : int(finding.frames.size());
    for (int i = 0; i < std::min(all, kMostListed); ++i) {
        const int frame = paired ? finding.pairs.at(i).second : finding.frames.at(i);
        auto *item = new QListWidgetItem(
            paired ? tr("%1  ·  like %2").arg(nameOf(frame), nameOf(finding.pairs.at(i).first)) : nameOf(frame), m_frames);
        item->setData(Qt::UserRole, frame);
        item->setData(Qt::UserRole + 1, paired ? finding.pairs.at(i).first : -1);
    }
    m_framesTitle->setText(all > kMostListed ? tr("The first %1 of %2 images:").arg(number(kMostListed), number(all))
                           : isModal() ? tr("Images. Close the export window to correct them:") : tr("Images:"));
    m_framesTitle->setVisible(all > 0);
    m_frames->setVisible(all > 0);
    m_move->setVisible(finding.id == QLatin1String("shared_images"));
    m_left->setVisible(all > 0);
    m_right->setVisible(paired);
    if (all > 0)
        m_frames->setCurrentRow(0);
    showFrames();
}

void DatasetCheckDialog::showFrames()
{
    const QListWidgetItem *item = m_frames->currentItem();
    const int twin = item ? item->data(Qt::UserRole + 1).toInt() : -1;
    preview(m_left, item ? item->data(Qt::UserRole).toInt() : -1);
    preview(m_right, twin);
}

void DatasetCheckDialog::preview(QLabel *label, int frame)
{
    QPixmap pixmap;
    const QString path = frame >= 0 ? m_pathOf(frame) : QString();
    if (!path.isEmpty()) {
        QImageReader reader(path);
        const QSize size = reader.size();
        if (size.isValid())
            reader.setScaledSize(size.scaled(QSize(260, 180), Qt::KeepAspectRatio));
        pixmap = QPixmap::fromImage(reader.read());
    }
    label->setPixmap(pixmap);
}

void DatasetCheckDialog::showSamples()
{
    QStringList lines;
    for (const DatasetCheck::Example &example : m_result.samples.value(m_samples->currentRow()).examples) {
        const QString answer = example.answer.size() > 600 ? example.answer.left(600) + QStringLiteral(" …") : example.answer;
        lines << tr("%1\n  asked: %2\n  answer: %3")
                     .arg(nameOf(example.frame), example.prompt, answer.isEmpty() ? tr("(nothing)") : answer);
    }
    m_examples->setPlainText(lines.join(QStringLiteral("\n\n")));
}

QString DatasetCheckDialog::nameOf(int frame) const
{
    const QString path = m_pathOf(frame);
    return path.isEmpty() ? tr("Frame %1").arg(frame + 1) : QFileInfo(path).fileName();
}
