#include "findingsview.h"

#include "actionregistry.h"
#include "gallery.h"

#include "../core/project.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>

using QualityCheck::Finding;
using QualityCheck::Item;
using QualityCheck::Level;

namespace {

QIcon iconFor(Level level)
{
    static const QIcon problem = ActionRegistry::tintedIcon(QStringLiteral("circle-dot"), QColor(0xf0, 0x5a, 0x5a));
    static const QIcon advice = ActionRegistry::tintedIcon(QStringLiteral("circle-dot"), QColor(0xf0, 0xb9, 0x5a));
    static const QIcon note = ActionRegistry::tintedIcon(QStringLiteral("circle"), QColor(0x9a, 0xa3, 0xaf));
    return level == Level::Problem ? problem : level == Level::Advice ? advice : note;
}

} // namespace

FindingsView::FindingsView(const Project &project, Thumbnails *thumbnails, QWidget *parent)
    : QWidget(parent)
    , m_project(project)
    , m_list(new QListWidget(this))
    , m_placeholder(new QLabel(this))
    , m_title(new QLabel(this))
    , m_detail(new QLabel(this))
    , m_grid(new GalleryView(project, thumbnails, this))
    , m_leaveOut(new QPushButton(tr("Leave Out"), this))
    , m_correct(new QPushButton(this))
    , m_right(new QPushButton(tr("These Are Right"), this))
    , m_tag(new QPushButton(tr("Tag..."), this))
    , m_only(new QPushButton(tr("Show in Frames"), this))
    , m_other(new QPushButton(tr("Show the Other One"), this))
    , m_side(new QWidget(this))
{
    m_list->setObjectName(QStringLiteral("findingsList"));
    m_grid->setObjectName(QStringLiteral("findingsGrid"));
    m_leaveOut->setObjectName(QStringLiteral("findingsLeaveOut"));
    m_correct->setObjectName(QStringLiteral("findingsCorrect"));
    m_right->setObjectName(QStringLiteral("findingsRight"));
    m_leaveOut->setToolTip(tr("Exports and training skip these images. They stay in the project, and your files are not touched."));
    m_right->setToolTip(tr("The project remembers it, and the check does not report them again."));
    m_only->setToolTip(tr("The Frames panel then lists these images only, to go through them."));
    m_list->setMinimumWidth(240);
    m_list->setWordWrap(true);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setWordWrap(true);
    m_placeholder->setMargin(30);
    QFont bold = font();
    bold.setBold(true);
    m_title->setFont(bold);
    m_title->setWordWrap(true);
    m_detail->setWordWrap(true);

    auto *buttons = new QHBoxLayout;
    for (QPushButton *button : {m_leaveOut, m_correct, m_right, m_tag, m_other})
        buttons->addWidget(button);
    buttons->addStretch();
    buttons->addWidget(m_only);
    auto *side = new QVBoxLayout(m_side);
    side->setContentsMargins(0, 0, 0, 0);
    side->addWidget(m_title);
    side->addWidget(m_detail);
    side->addWidget(m_grid, 1);
    side->addLayout(buttons);
    auto *splitter = new QSplitter(this);
    splitter->addWidget(m_list);
    splitter->addWidget(m_side);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({290, 700});
    splitter->setChildrenCollapsible(false);
    splitter->setObjectName(QStringLiteral("findingsSplitter"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_placeholder, 1);
    layout->addWidget(splitter, 1);

    connect(m_list, &QListWidget::currentRowChanged, this, &FindingsView::showCurrent);
    connect(m_grid, &GalleryView::chosenChanged, this, &FindingsView::updateButtons);
    connect(m_grid, &GalleryView::opened, this, [this](const GalleryItem &item) {
        if (const Finding *finding = current()) {
            for (const Item &one : finding->items) {
                if (one.frame == item.frame && one.shape == item.shape) {
                    emit opened(one);
                    return;
                }
            }
        }
    });
    connect(m_leaveOut, &QPushButton::clicked, this, [this] { emit leaveOutRequested(currentId(), chosen()); });
    connect(m_correct, &QPushButton::clicked, this, [this] { emit correctRequested(currentId(), chosen()); });
    connect(m_right, &QPushButton::clicked, this, [this] { emit rightRequested(currentId(), chosen()); });
    connect(m_tag, &QPushButton::clicked, this, [this] { emit tagRequested(currentId(), chosen()); });
    connect(m_other, &QPushButton::clicked, this, [this] {
        Item item = chosen().value(0);
        item.frame = item.other;
        item.shape.clear();
        emit opened(item);
    });
    connect(m_only, &QPushButton::clicked, this, [this] {
        QList<int> frames;
        for (const Item &item : chosen()) {
            if (!frames.contains(item.frame))
                frames.append(item.frame);
        }
        emit showOnlyRequested(frames, m_title->text());
    });
    setFindings({});
}

QString FindingsView::correctionFor(const QString &id)
{
    static const QHash<QString, const char *> kinds{
        {"outside_image", QT_TR_NOOP("Cut at the Edge")}, {"doubled_labels", QT_TR_NOOP("Remove the Second One")},
        {"no_size", QT_TR_NOOP("Remove These Labels")}, {"unfinished_outlines", QT_TR_NOOP("Remove These Labels")},
        {"tiny_labels", QT_TR_NOOP("Remove These Labels")}, {"short_tracks", QT_TR_NOOP("Remove These Tracks")},
        {"unlabelled", QT_TR_NOOP("Mark as Empty")}, {"ai_class", QT_TR_NOOP("Take the Model's Class")}};
    return kinds.contains(id) ? tr(kinds.value(id)) : QString();
}

void FindingsView::setPlaceholder(const QString &text)
{
    m_placeholder->setText(text);
}

const Finding *FindingsView::current() const
{
    const int row = m_list->currentRow();
    return row >= 0 && row < m_findings.size() ? &m_findings.at(row) : nullptr;
}

QString FindingsView::currentId() const
{
    const Finding *finding = current();
    return finding ? finding->id : QString();
}

void FindingsView::select(const QString &id)
{
    for (int i = 0; i < m_findings.size(); ++i) {
        if (m_findings.at(i).id == id)
            m_list->setCurrentRow(i);
    }
}

void FindingsView::setFindings(const QVector<Finding> &findings)
{
    const QString before = currentId();
    m_findings = findings;
    fillList();
    select(before);
    if (!current() && !m_findings.isEmpty())
        m_list->setCurrentRow(0);
    showCurrent();
}

void FindingsView::fillList()
{
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    for (const Finding &finding : std::as_const(m_findings))
        new QListWidgetItem(iconFor(finding.level), finding.title, m_list);
    const bool any = !m_findings.isEmpty();
    m_placeholder->setVisible(!any);
    m_list->parentWidget()->setVisible(any);
}

void FindingsView::showCurrent()
{
    const Finding *finding = current();
    QVector<GalleryItem> items;
    if (finding) {
        m_title->setText(finding->title);
        m_detail->setText(finding->detail);
        for (const Item &item : finding->items)
            items.append({item.frame, item.shape, item.note});
    }
    m_grid->setItems(items);
    m_grid->setVisible(!items.isEmpty());
    if (auto *layout = qobject_cast<QVBoxLayout *>(m_side->layout()))
        layout->setAlignment(m_title, items.isEmpty() ? Qt::AlignTop : Qt::Alignment());
    updateButtons();
}

QVector<Item> FindingsView::chosen() const
{
    const Finding *finding = current();
    if (!finding)
        return {};
    const QVector<GalleryItem> grid = m_grid->chosen();
    if (grid.isEmpty())
        return finding->items;
    QVector<Item> items;
    for (const Item &item : finding->items) {
        if (grid.contains(GalleryItem{item.frame, item.shape, {}}))
            items.append(item);
    }
    return items;
}

void FindingsView::updateButtons()
{
    const Finding *finding = current();
    const bool any = finding && !finding->items.isEmpty();
    const int some = int(m_grid->chosen().size());
    const QString which = some > 0 ? tr(" (%1)").arg(some) : any ? tr(" (All %1)").arg(finding->items.size()) : QString();
    const QString correction = any ? correctionFor(finding->id) : QString();
    m_leaveOut->setVisible(any);
    m_leaveOut->setText(tr("Leave Out") + which);
    m_correct->setVisible(!correction.isEmpty());
    m_correct->setText(correction + which);
    m_right->setVisible(any);
    m_right->setText(tr("These Are Right") + which);
    m_tag->setVisible(any);
    m_only->setVisible(any);
    m_other->setVisible(some == 1 && chosen().value(0).other >= 0);
}

void FindingsView::removeItems(const QString &id, const QVector<Item> &items)
{
    for (qsizetype f = 0; f < m_findings.size(); ++f) {
        Finding &finding = m_findings[f];
        if (finding.id != id)
            continue;
        finding.items.removeIf([&](const Item &item) {
            return std::any_of(items.begin(), items.end(), [&](const Item &gone) { return gone.frame == item.frame && gone.shape == item.shape; });
        });
        if (finding.items.isEmpty()) {
            m_findings.removeAt(f);
            fillList();
            if (!m_findings.isEmpty())
                m_list->setCurrentRow(int(std::min(f, m_findings.size() - 1)));
            showCurrent();
            return;
        }
        if (finding.id == currentId()) {
            QVector<GalleryItem> gone;
            for (const Item &item : items)
                gone.append({item.frame, item.shape, {}});
            m_grid->gallery()->removeItems(gone);
            updateButtons();
        }
        return;
    }
}

void FindingsView::refresh()
{
    m_grid->gallery()->refresh();
}
