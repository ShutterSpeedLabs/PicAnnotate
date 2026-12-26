#include "explorerwindow.h"

#include "charts.h"
#include "findingsview.h"
#include "gallery.h"
#include "progressrunner.h"
#include "recentpaths.h"
#include "scattermap.h"
#include "scorespage.h"
#include "thumbnails.h"
#include "vlmcheckpage.h"

#include "../core/project.h"
#include "../core/tsne.h"
#include "../io/qualityreport.h"
#include "filechooser.h"
#include "../core/fileio.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kMostObjects = 100000;
constexpr int kMostPoints = 12000;

enum Order { AsInFolder, MostObjects, FewestObjects, Largest, Smallest, LeastSure };
enum ColorBy { ByClass, ByTag, ByPart, ByFinding, ByState };

} // namespace

ExplorerWindow::ExplorerWindow(const Project &project, const Host &host, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_host(host)
    , m_thumbnails(new Thumbnails(project, this))
    , m_search(new QLineEdit(this))
    , m_saved(new QToolButton(this))
    , m_help(new QToolButton(this))
    , m_count(new QLabel(this))
    , m_clear(new QToolButton(this))
    , m_oldRow(new QWidget(this))
    , m_oldNote(new QLabel(m_oldRow))
    , m_pages(new QTabWidget(this))
    , m_images(new GalleryView(project, m_thumbnails, this))
    , m_objects(new GalleryView(project, m_thumbnails, this))
    , m_order(new QComboBox(this))
    , m_labels(new QCheckBox(tr("Labels"), this))
    , m_size(new QSlider(Qt::Horizontal, this))
    , m_actions(new QWidget(this))
    , m_chosen(new QLabel(this))
    , m_tag(new QPushButton(tr("Tag..."), this))
    , m_untag(new QPushButton(tr("Take Tag Off..."), this))
    , m_class(new QPushButton(this))
    , m_part(new QToolButton(this))
    , m_leaveOut(new QPushButton(tr("Leave Out"), this))
    , m_takeBack(new QPushButton(tr("Take Back In"), this))
    , m_only(new QPushButton(tr("Show in Frames"), this))
    , m_later(new QTimer(this))
{
    setWindowTitle(tr("Explore Dataset"));
    setWindowFlag(Qt::WindowMinMaxButtonsHint);
    setObjectName(QStringLiteral("explorerWindow"));

    // ---- the search ---------------------------------------------------------------------
    m_search->setObjectName(QStringLiteral("explorerSearch"));
    m_search->setClearButtonEnabled(true);
    m_search->setPlaceholderText(tr("Search: car >= 3 not person   ·   car(width < 20)   ·   tag = night   ·   like = \"a street in the rain\""));
    m_saved->setObjectName(QStringLiteral("explorerSaved"));
    m_saved->setText(tr("Saved"));
    m_saved->setPopupMode(QToolButton::InstantPopup);
    m_saved->setMenu(new QMenu(this));
    m_help->setText(QStringLiteral("?"));
    m_help->setToolTip(tr("What can be written here"));
    m_clear->setText(tr("Show All"));
    m_clear->hide();
    m_count->setObjectName(QStringLiteral("explorerCount"));
    auto *top = new QHBoxLayout;
    top->addWidget(m_search, 1);
    top->addWidget(m_saved);
    top->addWidget(m_help);
    top->addWidget(m_count);
    top->addWidget(m_clear);

    // ---- the grids ----------------------------------------------------------------------
    m_images->setObjectName(QStringLiteral("explorerImages"));
    m_objects->setObjectName(QStringLiteral("explorerObjects"));
    m_order->addItem(tr("As in the folder"), AsInFolder);
    m_order->addItem(tr("Most objects first"), MostObjects);
    m_order->addItem(tr("Fewest objects first"), FewestObjects);
    m_order->addItem(tr("Largest objects first"), Largest);
    m_order->addItem(tr("Smallest objects first"), Smallest);
    m_order->addItem(tr("Least sure objects first"), LeastSure);
    m_order->setObjectName(QStringLiteral("explorerOrder"));
    m_labels->setChecked(true);
    m_labels->setToolTip(tr("Draw the labels on the pictures"));
    m_size->setRange(60, 480);
    m_size->setValue(m_images->pictureSize());
    m_size->setMaximumWidth(140);
    m_size->setToolTip(tr("Size of the pictures; also Ctrl and the mouse wheel"));
    auto *corner = new QWidget(this);
    auto *cornerRow = new QHBoxLayout(corner);
    cornerRow->setContentsMargins(0, 0, 0, 2);
    cornerRow->addWidget(m_order);
    cornerRow->addWidget(m_labels);
    cornerRow->addWidget(m_size);

    m_pages->setObjectName(QStringLiteral("explorerPages"));
    m_pages->setDocumentMode(true);
    m_pages->addTab(m_images, tr("Images"));
    m_pages->addTab(m_objects, tr("Objects"));
    m_pages->addTab(buildMap(), tr("Map"));
    m_pages->addTab(buildStatistics(), tr("Statistics"));
    m_pages->addTab(buildQuality(), tr("Quality"));
    ScoresPage::Host scores;
    scores.searched = [this] { return m_these ? QList<int>(m_these->first.begin(), m_these->first.end()) : m_frames; };
    scores.run = m_host.scoreRun;
    scores.predictions = m_host.allPredictions;
    scores.holdStill = m_host.holdStill;
    scores.index = m_host.index;
    m_scores = new ScoresPage(m_project, scores, this);
    m_scores->setObjectName(QStringLiteral("explorerScores"));
    connect(m_scores, &ScoresPage::imagesWanted, this, &ExplorerWindow::showThese);
    connect(m_scores, &ScoresPage::workedOut, this, &ExplorerWindow::showOld);
    m_pages->addTab(m_scores, tr("Scores"));
    if (m_host.vlm) {
        m_ai = new VlmCheckPage(m_project, m_host.vlm, m_thumbnails, [this] { return m_frames; },
                                [this] {
                                    QList<int> frames = m_findingsByFrame.keys();
                                    std::sort(frames.begin(), frames.end());
                                    return frames;
                                },
                                this);
        connectFindings(m_ai->findings(), true);
        m_pages->addTab(m_ai, tr("Quality by AI"));
    }
    m_pages->setCornerWidget(corner);

    // ---- what can be done with the chosen ones -------------------------------------------
    m_tag->setObjectName(QStringLiteral("explorerTag"));
    m_untag->setObjectName(QStringLiteral("explorerUntag"));
    m_class->setObjectName(QStringLiteral("explorerClass"));
    m_leaveOut->setObjectName(QStringLiteral("explorerLeaveOut"));
    m_takeBack->setObjectName(QStringLiteral("explorerTakeBack"));
    m_only->setObjectName(QStringLiteral("explorerOnly"));
    m_leaveOut->setToolTip(tr("Exports and training skip these images. They stay in the project, and your files are not touched."));
    m_only->setToolTip(tr("The Frames panel then lists these images only, to go through them."));
    m_part->setText(tr("Part"));
    m_part->setToolTip(tr("Train on these images, or hold them out for validation or test"));
    m_part->setPopupMode(QToolButton::InstantPopup);
    auto *parts = new QMenu(this);
    for (const auto &[text, part] : {std::pair(tr("Training"), DatasetPart::Train), std::pair(tr("Validation"), DatasetPart::Val),
                                     std::pair(tr("Test"), DatasetPart::Test)}) {
        connect(parts->addAction(text), &QAction::triggered, this, [this, part = part] {
            DatasetChange change;
            change.kind = DatasetChange::Kind::SetPart;
            change.part = part;
            changeChosen(change);
        });
    }
    m_part->setMenu(parts);
    auto *actionRow = new QHBoxLayout(m_actions);
    actionRow->setContentsMargins(0, 0, 0, 0);
    actionRow->addWidget(m_chosen);
    for (QWidget *widget : {static_cast<QWidget *>(m_tag), static_cast<QWidget *>(m_untag), static_cast<QWidget *>(m_class),
                            static_cast<QWidget *>(m_part), static_cast<QWidget *>(m_leaveOut), static_cast<QWidget *>(m_takeBack)})
        actionRow->addWidget(widget);
    actionRow->addStretch();
    actionRow->addWidget(m_only);

    auto *countAgain = new QPushButton(tr("Count Again"), m_oldRow);
    countAgain->setObjectName(QStringLiteral("explorerCountAgain"));
    connect(countAgain, &QPushButton::clicked, this, &ExplorerWindow::countAgain);
    auto *oldRow = new QHBoxLayout(m_oldRow);
    oldRow->setContentsMargins(0, 0, 0, 0);
    oldRow->addWidget(m_oldNote);
    oldRow->addWidget(countAgain);
    oldRow->addStretch();
    m_oldRow->hide();

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_oldRow);
    layout->addWidget(m_pages, 1);
    layout->addWidget(m_actions);
    resize(1180, 760);

    // ---- what happens ---------------------------------------------------------------------
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        m_these.reset();
        search();
    });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (text.isEmpty()) {
            m_these.reset();
            search();
        }
    });
    connect(m_clear, &QToolButton::clicked, this, [this] {
        m_these.reset();
        m_search->clear();
        search();
    });
    connect(m_help, &QToolButton::clicked, this, [this] {
        QString rows;
        for (const auto &[words, meaning] : FrameQuery::help())
            rows += QStringLiteral("<tr><td style='padding-right:18px'><code>%1</code></td><td>%2</td></tr>").arg(words.toHtmlEscaped(), meaning.toHtmlEscaped());
        QMessageBox box(QMessageBox::NoIcon, tr("Searching"),
                        tr("<p>Rules beside each other all have to be true. Press Enter to search.</p>") + QStringLiteral("<table>") + rows + QStringLiteral("</table>"),
                        QMessageBox::Ok, this);
        box.setTextFormat(Qt::RichText);
        box.exec();
    });
    connect(m_order, &QComboBox::currentIndexChanged, this, &ExplorerWindow::showFound);
    connect(m_labels, &QCheckBox::toggled, this, [this](bool on) {
        m_images->setShowsLabels(on);
        m_objects->setShowsLabels(on);
    });
    connect(m_size, &QSlider::valueChanged, this, [this](int side) {
        m_images->setPictureSize(side);
        m_objects->setPictureSize(side);
    });
    for (GalleryView *view : {m_images, m_objects}) {
        connect(view, &GalleryView::pictureSizeChanged, m_size, &QSlider::setValue);
        connect(view, &GalleryView::chosenChanged, this, &ExplorerWindow::updateActions);
        connect(view, &GalleryView::opened, this, [this](const GalleryItem &item) { emit opened(item.frame, item.shape); });
    }
    connect(m_pages, &QTabWidget::currentChanged, this, &ExplorerWindow::refreshPage);
    connect(m_tag, &QPushButton::clicked, this, [this] {
        const QString tag = m_host.askText(tr("Tag Images"), tr("Tag, such as \"night\" or \"check with Ravi\":"), knownTags());
        if (!tag.isEmpty()) {
            DatasetChange change;
            change.kind = DatasetChange::Kind::AddTag;
            change.text = tag;
            changeChosen(change);
        }
    });
    connect(m_untag, &QPushButton::clicked, this, [this] {
        const QString tag = m_host.askText(tr("Take Tag Off"), tr("Tag to take off these images:"), knownTags());
        if (!tag.isEmpty()) {
            DatasetChange change;
            change.kind = DatasetChange::Kind::RemoveTag;
            change.text = tag;
            changeChosen(change);
        }
    });
    connect(m_class, &QPushButton::clicked, this, &ExplorerWindow::giveClass);
    connect(m_leaveOut, &QPushButton::clicked, this, [this] {
        DatasetChange change;
        change.kind = DatasetChange::Kind::LeaveOut;
        changeChosen(change);
    });
    connect(m_takeBack, &QPushButton::clicked, this, [this] {
        DatasetChange change;
        change.kind = DatasetChange::Kind::TakeBack;
        changeChosen(change);
    });
    connect(m_only, &QPushButton::clicked, this, [this] {
        emit showOnlyRequested(chosen().frames, m_these ? m_these->second : m_search->text().isEmpty() ? tr("Chosen") : m_search->text());
    });
    m_later->setSingleShot(true);
    m_later->setInterval(150);
    connect(m_later, &QTimer::timeout, this, &ExplorerWindow::refreshPage);
    fillSaved();
}

void ExplorerWindow::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (m_foundOld)
        search();
}

void ExplorerWindow::showPage(Page page)
{
    const int index = std::min(int(page), m_pages->count() - 1);
    if (m_pages->currentIndex() == index)
        countAgain();   // asked for once more: what is old there is counted anew
    else
        m_pages->setCurrentIndex(index);
}

void ExplorerWindow::setNote(const QString &text)
{
    m_count->setText(text);
}

// ---- searching ------------------------------------------------------------------------------

void ExplorerWindow::setSearch(const QString &text)
{
    m_search->setText(text);
    m_these.reset();
    search();
}

void ExplorerWindow::showThese(const QVector<int> &frames, const QString &title, const QHash<int, QString> &notes)
{
    m_notes = notes;
    if (!notes.isEmpty())
        m_order->setCurrentIndex(0);    // their order says something
    m_these = {frames, title};
    m_frames = QList<int>(frames.begin(), frames.end());
    m_statisticsOld = true;             // they are of what was found
    m_foundOld = false;
    showFound();
    showPage(Images);
}

void ExplorerWindow::search()
{
    if (m_these)
        return;
    QString error;
    const std::optional<FrameQuery> query = FrameQuery::read(m_search->text(), m_project, &error);
    if (!query) {
        setNote(QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped()));
        return;
    }
    m_query = *query;
    if (m_query.asksForFindings() && !m_quality) {
        checkQuality();
        if (!m_quality)
            return;
    }
    for (const QString &phrase : m_query.likePhrases()) {
        if (m_like.contains(phrase))
            continue;
        setNote(tr("Looking for \"%1\"...").arg(phrase.toHtmlEscaped()));
        m_host.like(phrase, [this, phrase](const QSet<int> &frames, const QString &why) {
            if (!why.isEmpty()) {
                setNote(QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(why.toHtmlEscaped()));
                return;
            }
            m_like.insert(phrase, frames);
            search();   // the next phrase, or the search itself
        });
        return;
    }
    runSearch();
}

void ExplorerWindow::runSearch()
{
    FrameQuery::Context context;
    context.predictions = m_host.predictions;
    context.findings = [this](int frame) { return m_findingsByFrame.value(frame); };
    context.like = m_like;
    m_frames = m_query.frames(m_project, context);
    m_foundOld = false;
    m_statisticsOld = true;             // they are of what was found
    showFound();
    showOld();
}

void ExplorerWindow::showFound()
{
    if (m_foundOld)
        return;
    const auto order = Order(m_order->currentData().toInt());
    FrameQuery::Context context;
    context.predictions = m_host.predictions;
    context.findings = [this](int frame) { return m_findingsByFrame.value(frame); };
    context.like = m_like;

    if (m_pages->currentIndex() == Objects) {
        QVector<QPair<int, int>> found;
        if (m_these) {
            const QSet<int> these(m_frames.begin(), m_frames.end());
            for (const QPair<int, int> &one : FrameQuery().objects(m_project, context)) {
                if (these.contains(one.first))
                    found.append(one);
            }
        } else {
            found = m_query.objects(m_project, context, kMostObjects);
        }
        struct Placed
        {
            GalleryItem item;
            double key;
        };
        QVector<Placed> placed;
        placed.reserve(found.size());
        int frame = -1;
        QVector<AnnoShape> shapes;
        for (const auto &[f, index] : std::as_const(found)) {
            if (f != frame) {
                shapes = m_project.resolvedShapes(f);
                frame = f;
            }
            const AnnoShape &shape = shapes.at(index);
            const QRectF box = shape.boundingRect();
            const double area = box.width() * box.height();
            const double score = shape.attributes().value(QLatin1String(kConfidenceAttribute), 2.0).toDouble();
            placed.append({{f, shape.ref(), QStringLiteral("%1 x %2%3").arg(std::lround(box.width())).arg(std::lround(box.height()))
                                                .arg(score <= 1.0 ? QStringLiteral("  %1").arg(score, 0, 'f', 2) : QString())},
                           order == Largest ? -area : order == Smallest ? area : order == LeastSure ? score : 0.0});
        }
        std::stable_sort(placed.begin(), placed.end(), [](const Placed &a, const Placed &b) { return a.key < b.key; });
        QVector<GalleryItem> items;
        items.reserve(placed.size());
        for (const Placed &one : std::as_const(placed))
            items.append(one.item);
        m_objects->setItems(items);
        setNote(items.size() == kMostObjects ? tr("the first %1 objects").arg(items.size()) : tr("%n object(s)", nullptr, int(items.size())));
    } else {
        struct Placed
        {
            int frame;
            double key;
        };
        QVector<Placed> placed;
        placed.reserve(m_frames.size());
        for (int frame : std::as_const(m_frames)) {
            double key = 0.0;
            if (order != AsInFolder) {
                const QVector<AnnoShape> shapes = m_project.resolvedShapes(frame);
                if (order == MostObjects || order == FewestObjects) {
                    key = order == MostObjects ? -double(shapes.size()) : double(shapes.size());
                } else {
                    key = order == Largest ? 0.0 : 1e18;
                    for (const AnnoShape &shape : shapes) {
                        const QRectF box = shape.boundingRect();
                        const double area = box.width() * box.height();
                        const double score = shape.attributes().value(QLatin1String(kConfidenceAttribute), 2.0).toDouble();
                        key = std::min(key, order == Largest ? -area : order == Smallest ? area : score);
                    }
                }
            }
            placed.append({frame, key});
        }
        std::stable_sort(placed.begin(), placed.end(), [](const Placed &a, const Placed &b) { return a.key < b.key; });
        QVector<GalleryItem> items;
        items.reserve(placed.size());
        for (const Placed &one : std::as_const(placed)) {
            const FrameAnnotations &stored = m_project.annotationsAt(one.frame);
            const QString note = m_these ? m_notes.value(one.frame) : QString();
            items.append({one.frame, {}, note.isEmpty() ? stored.tags().join(QStringLiteral(", ")) : note});
        }
        m_images->setItems(items);
        const QString some = m_frames.size() == m_project.frameCount()
                                 ? tr("%n image(s)", nullptr, m_project.frameCount())
                                 : tr("%1 of %2 images").arg(m_frames.size()).arg(m_project.frameCount());
        setNote(m_these ? QStringLiteral("<b>%1</b>: %2").arg(m_these->second.toHtmlEscaped(), some) : some);
    }
    m_clear->setVisible(m_these.has_value() || m_frames.size() != m_project.frameCount());
    updateActions();
}

void ExplorerWindow::fillSaved()
{
    QMenu *menu = m_saved->menu();
    menu->clear();
    connect(menu->addAction(tr("Save This Search...")), &QAction::triggered, this, [this] {
        const QString text = m_search->text().trimmed();
        QString error;
        if (text.isEmpty() || !FrameQuery::read(text, m_project, &error)) {
            setNote(text.isEmpty() ? tr("Write a search first.") : error.toHtmlEscaped());
            return;
        }
        QStringList names;
        for (const auto &one : m_project.notes().searches)
            names << one.first;
        const QString name = m_host.askText(tr("Save Search"), tr("Name:"), names);
        if (name.isEmpty())
            return;
        ProjectNotes notes = m_project.notes();
        notes.setSearch(name, text);
        m_host.setNotes(notes);
        fillSaved();
    });
    if (m_project.notes().searches.isEmpty())
        return;
    menu->addSeparator();
    for (const auto &[name, search] : m_project.notes().searches) {
        QAction *action = menu->addAction(name);
        action->setToolTip(search);
        connect(action, &QAction::triggered, this, [this, search = search] { setSearch(search); });
    }
    QMenu *remove = menu->addMenu(tr("Remove"));
    for (const auto &[name, search] : m_project.notes().searches) {
        connect(remove->addAction(name), &QAction::triggered, this, [this, name = name] {
            ProjectNotes notes = m_project.notes();
            notes.setSearch(name, QString());
            m_host.setNotes(notes);
            fillSaved();
        });
    }
}

// ---- the map ----------------------------------------------------------------------------------

QWidget *ExplorerWindow::buildMap()
{
    auto *page = new QWidget(this);
    m_map = new ScatterMap(page);
    m_mapOf = new QComboBox(page);
    m_colorBy = new QComboBox(page);
    m_draw = new QPushButton(tr("Draw"), page);
    m_legend = new QLabel(page);
    m_hovered = new QLabel(page);
    m_map->setObjectName(QStringLiteral("explorerMap"));
    m_mapOf->setObjectName(QStringLiteral("explorerMapOf"));
    m_colorBy->setObjectName(QStringLiteral("explorerColorBy"));
    m_draw->setObjectName(QStringLiteral("explorerDraw"));
    m_mapOf->addItem(tr("Images"));
    m_mapOf->addItem(tr("Objects"));
    m_colorBy->addItem(tr("Colours: classes"), ByClass);
    m_colorBy->addItem(tr("Colours: tags"), ByTag);
    m_colorBy->addItem(tr("Colours: parts"), ByPart);
    m_colorBy->addItem(tr("Colours: findings"), ByFinding);
    m_colorBy->addItem(tr("Colours: state"), ByState);
    m_legend->setTextFormat(Qt::RichText);
    m_legend->setWordWrap(true);
    m_legend->setAlignment(Qt::AlignTop);
    m_hovered->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    m_hovered->setWordWrap(true);
    m_hovered->setMinimumSize(220, 220);
    m_map->setPlaceholder(tr("Every image becomes a dot, and those that show similar things lie together. Press Draw; the first time the "
                             "built-in CLIP looks at every image.\n\nThen drag around dots to choose their images: the ones that lie apart "
                             "are often wrong, and thick clouds of one place are often too many."));
    auto *row = new QHBoxLayout;
    row->addWidget(m_mapOf);
    row->addWidget(m_draw);
    row->addWidget(m_colorBy);
    row->addStretch();
    row->addWidget(new QLabel(tr("Drag around dots to choose them; the wheel goes nearer, the right button moves."), page));
    auto *side = new QVBoxLayout;
    side->addWidget(m_hovered);
    side->addWidget(m_legend, 1);
    auto *middle = new QHBoxLayout;
    middle->addWidget(m_map, 1);
    middle->addLayout(side);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(row);
    layout->addLayout(middle, 1);
    connect(m_draw, &QPushButton::clicked, this, &ExplorerWindow::drawMap);
    connect(m_colorBy, &QComboBox::currentIndexChanged, this, &ExplorerWindow::colorMap);
    connect(m_map, &ScatterMap::chosenChanged, this, &ExplorerWindow::updateActions);
    connect(m_map, &ScatterMap::pointClicked, this, [this](int point) {
        emit opened(m_mapItems.at(point).frame, m_mapItems.at(point).shape);
    });
    const auto preview = [this](int point) {
        if (point < 0 || point >= m_mapItems.size())
            return;
        const GalleryItem &item = m_mapItems.at(point);
        QRectF part;
        for (const AnnoShape &shape : item.shape.isEmpty() ? QVector<AnnoShape>() : m_project.resolvedShapes(item.frame)) {
            if (shape.ref() == item.shape)
                part = Thumbnails::shownPart(shape.boundingRect(), m_project.annotationsAt(item.frame).imageSize());
        }
        const QImage image = m_thumbnails->get(item.frame, QSize(220, 200), part);
        m_hovered->setProperty("point", point);
        if (!image.isNull())
            m_hovered->setPixmap(QPixmap::fromImage(image));
        m_hovered->setToolTip(m_project.frameLabel(item.frame));
    };
    connect(m_map, &ScatterMap::hovered, this, preview);
    connect(m_thumbnails, &Thumbnails::ready, this, [this, preview] {
        if (m_pages->currentIndex() == Map && m_hovered->property("point").isValid())
            preview(m_hovered->property("point").toInt());
    });
    return page;
}

void ExplorerWindow::drawMap()
{
    const bool objects = m_mapOf->currentIndex() == 1;
    // What the search found takes part; of very many every so many.
    QVector<GalleryItem> items;
    QVector<SimilarImages::Object> looked;
    if (objects) {
        FrameQuery::Context context;
        context.predictions = m_host.predictions;
        context.findings = [this](int frame) { return m_findingsByFrame.value(frame); };
        context.like = m_like;
        const QSet<int> frames(m_frames.begin(), m_frames.end());
        QVector<QPair<int, int>> found = m_these ? FrameQuery().objects(m_project, context) : m_query.objects(m_project, context);
        found.removeIf([&](const QPair<int, int> &one) { return !frames.contains(one.first); });
        const int step = std::max(1, int((found.size() + kMostPoints - 1) / kMostPoints));
        for (qsizetype i = 0; i < found.size(); i += step) {
            const AnnoShape shape = m_project.resolvedShapes(found.at(i).first).at(found.at(i).second);
            const QRectF box = shape.boundingRect();
            if (box.width() < 2 || box.height() < 2)
                continue;
            items.append({found.at(i).first, shape.ref(), {}});
            looked.append({found.at(i).first, box,
                           QStringLiteral("%1|%2 %3 %4 %5").arg(m_project.frameLabel(found.at(i).first)).arg(std::lround(box.x())).arg(std::lround(box.y()))
                               .arg(std::lround(box.width())).arg(std::lround(box.height()))});
        }
    }
    m_draw->setEnabled(false);
    m_host.look(looked, [this, objects, items](const ImageIndex *index, const QString &error) mutable {
        m_draw->setEnabled(true);
        if (!error.isEmpty() || !index) {
            m_map->setPoints({});
            m_map->setPlaceholder(error);
            return;
        }
        std::vector<float> values;
        int length = 0;
        QVector<GalleryItem> placed;
        const auto take = [&](const GalleryItem &item, const QVector<float> &vector) {
            if (vector.isEmpty())
                return;
            length = int(vector.size());
            values.insert(values.end(), vector.begin(), vector.end());
            placed.append(item);
        };
        if (objects) {
            for (int i = 0; i < items.size(); ++i)
                take(items.at(i), index->vectorOf(i));
        } else {
            QList<int> frames;
            const QSet<int> found(m_frames.begin(), m_frames.end());
            for (int frame : index->frames()) {
                if (found.contains(frame))
                    frames.append(frame);
            }
            std::sort(frames.begin(), frames.end());
            const int step = std::max(1, int((frames.size() + kMostPoints - 1) / kMostPoints));
            for (qsizetype i = 0; i < frames.size(); i += step)
                take({frames.at(i), {}, {}}, index->vectorOf(frames.at(i)));
        }
        if (placed.size() < 2) {
            m_map->setPoints({});
            m_map->setPlaceholder(tr("There is too little to draw a map of."));
            return;
        }
        QVector<QPointF> points;
        const int count = int(placed.size());
        ProgressRunner::run(this, tr("Map"), tr("Laying out the dots: step %1 of %2"), [&](const ProgressRunner::Progress &progress) {
            Tsne::Options options;
            options.progress = progress;
            options.perplexity = std::clamp(count / 20.0, 5.0, 30.0);
            const int keep = std::min({50, length, count});
            points = Tsne::layOut(Tsne::mainDirections(values, count, length, keep), count, keep, options);
        });
        m_mapItems = placed;
        m_map->setPoints(points);
        colorMap();
    });
}

void ExplorerWindow::colorMap()
{
    if (m_mapItems.isEmpty() || m_map->count() != m_mapItems.size())
        return;
    const auto by = ColorBy(m_colorBy->currentData().toInt());
    // Every kind with its colour; the colours of classes are their own.
    QVector<QString> names(m_mapItems.size());
    QHash<QString, int> counts;
    QHash<QString, QColor> own;
    static const QStringList states{tr("not started"), tr("in progress"), tr("done"), tr("skipped"), tr("needs fixing"), tr("checked")};
    static const QStringList parts{tr("training"), tr("validation"), tr("test")};
    for (int i = 0; i < m_mapItems.size(); ++i) {
        const GalleryItem &item = m_mapItems.at(i);
        const FrameAnnotations &stored = m_project.annotationsAt(item.frame);
        QString name;
        switch (by) {
        case ByClass: {
            const LabelClass *label = nullptr;
            if (!item.shape.isEmpty()) {
                for (const AnnoShape &shape : m_project.resolvedShapes(item.frame)) {
                    if (shape.ref() == item.shape)
                        label = m_project.labelSchema().findClass(shape.labelId());
                }
            } else if (!stored.imageClasses().isEmpty()) {
                label = m_project.imageClasses().schema.findClass(stored.imageClasses().first());
            } else {
                // The class that is most on it.
                QHash<int, int> here;
                int most = 0;
                for (const AnnoShape &shape : m_project.resolvedShapes(item.frame)) {
                    if (++here[shape.labelId()] > most) {
                        most = here.value(shape.labelId());
                        label = m_project.labelSchema().findClass(shape.labelId());
                    }
                }
            }
            name = label ? label->name : tr("(no class)");
            own.insert(name, label ? label->color : QColor(0x7a, 0x82, 0x8e));
            break;
        }
        case ByTag:
            name = stored.tags().isEmpty() ? tr("(no tag)") : stored.tags().first();
            break;
        case ByPart: {
            const auto &split = m_project.datasetSplit().frames;
            name = split.contains(item.frame) ? parts.at(int(split.value(item.frame))) : tr("(no part yet)");
            break;
        }
        case ByFinding: {
            QStringList ids = m_findingsByFrame.value(item.frame).values();
            ids.sort();
            name = stored.isLeftOut() ? tr("left out") : ids.isEmpty() ? tr("(nothing found)") : ids.first();
            if (m_quality && !ids.isEmpty() && !stored.isLeftOut())
                name = QString(ids.first()).replace(QLatin1Char('_'), QLatin1Char(' '));
            break;
        }
        case ByState:
            name = states.value(int(stored.status()));
            break;
        }
        names[i] = name;
        ++counts[name];
    }
    QStringList order = counts.keys();
    std::sort(order.begin(), order.end(), [&](const QString &a, const QString &b) { return counts.value(a) != counts.value(b) ? counts.value(a) > counts.value(b) : a < b; });
    QHash<QString, QColor> colors;
    int kind = 0;
    for (const QString &name : std::as_const(order)) {
        const bool none = name.startsWith(QLatin1Char('('));
        colors.insert(name, own.contains(name) ? own.value(name) : none ? QColor(0x5b, 0x62, 0x70) : ChartColors::kind(kind++));
    }
    QVector<QColor> dots;
    for (const QString &name : std::as_const(names))
        dots.append(colors.value(name));
    m_map->setColors(dots);
    QString legend;
    for (const QString &name : order.mid(0, 24))
        legend += QStringLiteral("<span style='color:%1'>&#9679;</span> %2 (%3)<br>").arg(colors.value(name).name(), name.toHtmlEscaped()).arg(counts.value(name));
    if (order.size() > 24)
        legend += tr("and %1 more").arg(order.size() - 24);
    m_legend->setText(legend);
}

// ---- statistics ---------------------------------------------------------------------------------

QWidget *ExplorerWindow::buildStatistics()
{
    auto *page = new QWidget(this);
    m_summary = new QLabel(page);
    m_summary->setObjectName(QStringLiteral("statisticsSummary"));
    m_summary->setWordWrap(true);
    auto *save = new QPushButton(tr("Save as a Table..."), page);
    save->setObjectName(QStringLiteral("statisticsSave"));
    m_charts = new QWidget(page);
    m_heatOf = new QComboBox(m_charts);
    m_heat = new HeatMap(m_charts);
    m_heatNote = new QLabel(m_charts);
    m_heatNote->setWordWrap(true);
    m_pairs = new PairTable(m_charts);
    auto *scroll = new QScrollArea(page);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(m_charts);
    auto *row = new QHBoxLayout;
    row->addWidget(m_summary, 1);
    row->addWidget(save);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(row);
    layout->addWidget(scroll, 1);
    connect(save, &QPushButton::clicked, this, [this] {
        const QString path = FileChooser::getSaveFileName(this, tr("Save Statistics"),
                                                          QDir(RecentPaths::dir(RecentPaths::Reports)).filePath(QStringLiteral("statistics.csv")),
                                                          tr("Table (*.csv)"));
        if (path.isEmpty())
            return;
        QFile file(path);
        // Excel needs the mark to read letters beyond English ones.
        if (!file.open(QIODevice::WriteOnly) || file.write("\xEF\xBB\xBF" + DatasetStatistics::toCsv(m_statistics)) < 0)
            QMessageBox::warning(this, tr("Save Statistics"), tr("Could not write %1: %2").arg(path, file.errorString()));
        else
            RecentPaths::remember(RecentPaths::Reports, path);
    });
    connect(m_heatOf, &QComboBox::currentIndexChanged, this, [this] {
        const DatasetStatistics::ClassStatistics *one = m_statistics.of(m_heatOf->currentData().toInt());
        if (!one)
            one = &m_statistics.all;
        m_heat->setHeat(one->heat, one->objects);
        m_heatNote->setText(tr("Typical size: %1 x %2 pixels, %3 % of the image").arg(std::lround(one->typicalWidth)).arg(std::lround(one->typicalHeight))
                                .arg(100.0 * one->typicalShare, 0, 'g', 2));
    });
    connect(m_pairs, &PairTable::cellClicked, this, [this](int row, int column) {
        const auto &a = m_statistics.classes.at(row);
        const auto &b = m_statistics.classes.at(column);
        QVector<int> both;
        std::set_intersection(a.frames.begin(), a.frames.end(), b.frames.begin(), b.frames.end(), std::back_inserter(both));
        showThese(both, row == column ? a.name : tr("%1 and %2").arg(a.name, b.name));
    });
    return page;
}

void ExplorerWindow::compute()
{
    if (!m_statisticsOld || m_counting)
        return;
    // Of what the search found, when something was searched for.
    const bool all = m_frames.size() == m_project.frameCount();
    const QVector<int> frames = all ? QVector<int>() : QVector<int>(m_frames.begin(), m_frames.end());
    if (!all && frames.isEmpty()) {
        m_summary->setText(tr("The search found nothing to count."));
        return;
    }
    const std::shared_ptr<void> still = m_host.holdStill();
    DatasetStatistics::Result counted;
    m_counting = true;
    m_statisticsOld = false;   // now, so that a change while it counts is noticed
    ProgressRunner::run(this, tr("Statistics"), tr("Counting: image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        counted = DatasetStatistics::compute(m_project, frames, false, progress);
    });
    m_counting = false;
    if (!counted.finished) {
        m_statisticsOld = true;
        return;
    }
    m_statistics = counted;
    const DatasetStatistics::Result &r = m_statistics;
    m_summary->setText((all ? QString() : tr("<b>Only of what the search found.</b> "))
                       + tr("%1 images, %2 of them labelled and %3 marked as empty. %4 objects of %5 classes, %6 tracks. %7 images are left out.")
                             .arg(r.images).arg(r.labelled).arg(r.empty).arg(r.objects).arg(r.classes.size()).arg(r.tracks).arg(r.leftOut));

    delete m_charts->layout();
    qDeleteAll(m_bars);
    m_bars.clear();
    auto *grid = new QGridLayout(m_charts);
    grid->setSpacing(10);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    // Two columns, each new chart in the shorter one.
    auto *left = new QVBoxLayout;
    auto *right = new QVBoxLayout;
    int heights[2] = {0, 260};
    const auto place = [&](QWidget *widget) {
        const int column = heights[0] <= heights[1] ? 0 : 1;
        (column == 0 ? left : right)->addWidget(widget);
        heights[column] += widget->sizeHint().height();
        widget->show();
    };
    const auto addChart = [&](const DatasetStatistics::Chart &chart) {
        auto *bars = new BarChart(m_charts);
        bars->setObjectName(QStringLiteral("chart_") + chart.id);
        bars->setChart(chart);
        connect(bars, &BarChart::barClicked, this, [this](const DatasetStatistics::Chart &clicked, int bar) {
            showThese(clicked.bars.at(bar).frames, QStringLiteral("%1: %2").arg(clicked.title, clicked.bars.at(bar).name));
        });
        m_bars.append(bars);
        place(bars);
    };
    auto *heatBox = new QVBoxLayout;
    {
        const QSignalBlocker blocker(m_heatOf);
        m_heatOf->clear();
        m_heatOf->addItem(tr("Where the objects lie: all classes"), -1000);
        for (const DatasetStatistics::ClassStatistics &one : r.classes)
            m_heatOf->addItem(tr("Where the objects lie: %1").arg(one.name), one.labelId);
        m_heatOf->setCurrentIndex(-1);
    }
    m_heatOf->setCurrentIndex(0);
    heatBox->addWidget(m_heatOf);
    heatBox->addWidget(m_heat);
    heatBox->addWidget(m_heatNote);
    right->addLayout(heatBox);
    for (const DatasetStatistics::Chart &chart : r.charts)
        addChart(chart);
    for (const DatasetStatistics::ClassStatistics &one : r.classes) {
        for (auto it = one.fields.constBegin(); it != one.fields.constEnd(); ++it)
            addChart({QStringLiteral("field_%1_%2").arg(one.name, it.key()), QStringLiteral("%1: %2").arg(one.name, it.key()), QString(), it.value(), false});
    }
    left->addStretch();
    right->addStretch();
    grid->addLayout(left, 0, 0);
    grid->addLayout(right, 0, 1);
    QStringList names;
    for (const DatasetStatistics::ClassStatistics &one : r.classes.mid(0, 30))
        names << one.name;
    m_pairs->setTable(names, names, r.together, [this](int a, int b) {
        const QString first = m_statistics.classes.at(a).name;
        const int n = m_statistics.together.at(a).at(b);
        return a == b ? tr("%1 is on %2 images").arg(first).arg(n) : tr("%1 and %2 are together on %3 images").arg(first, m_statistics.classes.at(b).name).arg(n);
    });
    m_pairs->setVisible(names.size() > 1);
    grid->addWidget(m_pairs, 1, 0, 1, 2, Qt::AlignLeft);
}

// ---- quality --------------------------------------------------------------------------------------

QWidget *ExplorerWindow::buildQuality()
{
    auto *page = new QWidget(this);
    m_ofImages = new QCheckBox(tr("Images"), page);
    m_ofLabels = new QCheckBox(tr("Labels"), page);
    m_strict = new QComboBox(page);
    m_check = new QPushButton(tr("Check"), page);
    m_report = new QPushButton(tr("Save a Report..."), page);
    m_checked = new QLabel(page);
    m_findings = new FindingsView(m_project, m_thumbnails, page);
    auto *mistakes = new QPushButton(tr("Ask a Detector..."), page);
    m_ofImages->setChecked(true);
    m_ofLabels->setChecked(true);
    m_ofImages->setObjectName(QStringLiteral("qualityImages"));
    m_ofLabels->setObjectName(QStringLiteral("qualityLabels"));
    m_strict->setObjectName(QStringLiteral("qualityStrict"));
    m_check->setObjectName(QStringLiteral("qualityCheck"));
    m_report->setObjectName(QStringLiteral("qualityReport"));
    m_findings->setObjectName(QStringLiteral("qualityFindings"));
    m_checked->setObjectName(QStringLiteral("qualityState"));
    m_ofImages->setToolTip(tr("Reads every image: blurred, dark, broken, doubled. What was measured is kept for the next time."));
    m_strict->addItem(tr("Only the clearest cases"), 0.6);
    m_strict->addItem(tr("Usual"), 1.0);
    m_strict->addItem(tr("Strict: also doubtful cases"), 1.5);
    m_strict->setCurrentIndex(1);
    m_strict->setToolTip(tr("How far an image or a label must be from what is usual in this dataset"));
    mistakes->setToolTip(tr("Find Label Mistakes: a detector looks at the labelled images and says where it disagrees"));
    m_report->setEnabled(false);
    m_findings->setPlaceholder(tr("Finds blurred, dark, broken and doubled images, and labels that cannot be right: doubled, tiny, beside the image, "
                                  "far larger than others of their class.\n\nWhat counts as blurred or dark is judged against the other images here, so "
                                  "thermal images are not all reported. Nothing is changed until you say so."));
    auto *row = new QHBoxLayout;
    row->addWidget(m_ofImages);
    row->addWidget(m_ofLabels);
    row->addWidget(m_strict);
    row->addWidget(m_check);
    row->addWidget(m_checked, 1);
    row->addWidget(mistakes);
    row->addWidget(m_report);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(row);
    layout->addWidget(m_findings, 1);
    connect(m_check, &QPushButton::clicked, this, &ExplorerWindow::checkQuality);
    connect(m_report, &QPushButton::clicked, this, &ExplorerWindow::saveReport);
    connect(mistakes, &QPushButton::clicked, this, [this] { m_host.findMistakes(); });
    connectFindings(m_findings, false);
    return page;
}

void ExplorerWindow::checkQuality()
{
    if (!m_project.hasSource())
        return;
    QualityCheck::Options options;
    options.images = m_ofImages->isChecked();
    options.labels = m_ofLabels->isChecked();
    options.strictness = m_strict->currentData().toDouble();
    if (!options.images && !options.labels)
        return;
    const std::shared_ptr<void> still = m_host.holdStill();
    QualityCheck::Result result;
    ProgressRunner::run(this, tr("Quality Check"), tr("Measuring image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        options.progress = progress;
        const QHash<int, QualityCheck::Measures> known = options.images ? QualityCheck::Cache::load(m_project) : QHash<int, QualityCheck::Measures>();
        result = QualityCheck::run(m_project, options, known);
        if (options.images && result.measures.size() != known.size())
            QualityCheck::Cache::save(m_project, result.measures);
    });
    if (!result.finished) {
        m_checked->setText(tr("Stopped. What was measured is kept; press Check to go on."));
        return;
    }
    m_quality = result;
    m_findingsByFrame = result.byFrame();
    m_findings->setFindings(result.findings);
    m_report->setEnabled(true);
    int found = 0;
    for (const QualityCheck::Finding &finding : result.findings)
        found += int(finding.items.size());
    QStringList looked;
    if (options.images)
        looked << tr("%n image(s)", nullptr, result.images);
    if (options.labels)
        looked << tr("%n label(s)", nullptr, result.labels);
    m_checked->setText(tr("%1 looked at, %2 things to look at").arg(looked.join(tr(" and "))).arg(found));
    if (result.findings.isEmpty())
        m_findings->setPlaceholder(tr("Nothing needs your attention."));
    colorMap();
}

void ExplorerWindow::saveReport()
{
    if (!m_quality)
        return;
    const QString path = FileChooser::getSaveFileName(this, tr("Save a Report"),
                                                      QDir(RecentPaths::dir(RecentPaths::Reports)).filePath(QStringLiteral("quality.html")),
                                                      tr("Web page (*.html);;Table (*.csv)"));
    if (path.isEmpty())
        return;
    QVector<QualityCheck::Finding> findings = m_findings->findings();
    if (m_ai)
        findings += m_ai->findings()->findings();
    const bool table = path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive);
    const std::shared_ptr<void> still = m_host.holdStill();
    QByteArray content;
    ProgressRunner::run(this, tr("Save a Report"), tr("Picture %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        content = table ? QualityReport::toCsv(m_project, findings) : QualityReport::toHtml(m_project, findings, progress);
    });
    QFile file(path);
    if (content.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) {
        if (!content.isEmpty())
            QMessageBox::warning(this, tr("Save a Report"), tr("Could not write %1: %2").arg(path, file.errorString()));
        return;
    }
    file.close();
    RecentPaths::remember(RecentPaths::Reports, path);
    if (!table)
        QDesktopServices::openUrl(QUrl::fromLocalFile(FileIO::localPath(path)));
}

void ExplorerWindow::connectFindings(FindingsView *view, bool ofModels)
{
    using QualityCheck::Item;
    connect(view, &FindingsView::opened, this, [this](const Item &item) { emit opened(item.frame, item.shape); });
    connect(view, &FindingsView::showOnlyRequested, this, &ExplorerWindow::showOnlyRequested);
    const auto judged = [this, ofModels](int right, int wrong) {
        if (ofModels && m_ai)
            m_ai->noteJudgement(right, wrong);
    };
    const auto framesOf = [](const QVector<Item> &items) {
        QList<int> frames;
        for (const Item &item : items) {
            if (!frames.contains(item.frame))
                frames.append(item.frame);
        }
        return frames;
    };
    connect(view, &FindingsView::leaveOutRequested, this, [this, view, judged, framesOf](const QString &id, const QVector<Item> &items) {
        DatasetChange change;
        change.kind = DatasetChange::Kind::LeaveOut;
        change.frames = framesOf(items);
        change.text = QString(id).replace(QLatin1Char('_'), QLatin1Char(' '));
        apply(change);
        view->removeItems(id, items);
        judged(int(items.size()), 0);
    });
    connect(view, &FindingsView::tagRequested, this, [this, framesOf](const QString &id, const QVector<Item> &items) {
        const QString tag = m_host.askText(tr("Tag Images"), tr("Tag:"), QStringList{QString(id).replace(QLatin1Char('_'), QLatin1Char(' '))} + knownTags());
        if (tag.isEmpty())
            return;
        DatasetChange change;
        change.kind = DatasetChange::Kind::AddTag;
        change.text = tag;
        change.frames = framesOf(items);
        apply(change);
    });
    connect(view, &FindingsView::rightRequested, this, [this, view, judged](const QString &id, const QVector<Item> &items) {
        ProjectNotes notes = m_project.notes();
        for (const Item &item : items)
            notes.settled.insert(QualityCheck::keyOf(m_project, id, item));
        m_host.setNotes(notes);
        view->removeItems(id, items);
        judged(0, int(items.size()));
    });
    connect(view, &FindingsView::correctRequested, this, [this, view, judged, framesOf](const QString &id, const QVector<Item> &items) {
        DatasetChange change;
        for (const Item &item : items) {
            if (!item.shape.isEmpty())
                change.objects.append({item.frame, item.shape});
        }
        int done = 0;
        if (id == QLatin1String("ai_class")) {
            // Each to the class that the model saw.
            QMap<int, QVector<QPair<int, QString>>> byClass;
            for (const Item &item : items) {
                if (item.label >= 0)
                    byClass[item.label].append({item.frame, item.shape});
            }
            change.kind = DatasetChange::Kind::SetClass;
            for (auto it = byClass.constBegin(); it != byClass.constEnd(); ++it) {
                change.label = it.key();
                change.objects = it.value();
                done += apply(change);
            }
        } else {
            change.kind = id == QLatin1String("outside_image")  ? DatasetChange::Kind::CutAtEdge
                          : id == QLatin1String("short_tracks") ? DatasetChange::Kind::RemoveTracks
                          : id == QLatin1String("unlabelled")   ? DatasetChange::Kind::MarkEmpty
                                                                : DatasetChange::Kind::Remove;
            change.frames = framesOf(items);
            done = apply(change);
        }
        view->removeItems(id, items);
        judged(int(items.size()), 0);
        setNote(tr("%n corrected; Undo takes it back.", nullptr, done));
    });
}

// ---- what is chosen -------------------------------------------------------------------------------

ExplorerWindow::Chosen ExplorerWindow::chosen() const
{
    Chosen out;
    QVector<GalleryItem> items;
    switch (m_pages->currentIndex()) {
    case Images:
        items = m_images->chosen();
        break;
    case Objects:
        items = m_objects->chosen();
        break;
    case Map: {
        QList<int> points = m_map->chosen().values();
        std::sort(points.begin(), points.end());
        for (int point : points)
            items.append(m_mapItems.at(point));
        break;
    }
    default:
        break;
    }
    QSet<int> seen;
    for (const GalleryItem &item : std::as_const(items)) {
        if (!seen.contains(item.frame)) {
            seen.insert(item.frame);
            out.frames.append(item.frame);
        }
        if (!item.shape.isEmpty())
            out.objects.append({item.frame, item.shape});
    }
    return out;
}

void ExplorerWindow::updateActions()
{
    const int page = m_pages->currentIndex();
    const bool grids = page == Images || page == Objects || page == Map;
    m_actions->setVisible(grids);
    const bool objects = page == Objects || (page == Map && !m_mapItems.isEmpty() && !m_mapItems.first().shape.isEmpty());
    m_order->setVisible(page == Images || page == Objects);
    m_labels->setVisible(page == Images || page == Objects);
    m_size->setVisible(page == Images || page == Objects);
    if (!grids)
        return;
    const Chosen now = chosen();
    const bool any = !now.frames.isEmpty();
    bool leftOut = false;
    bool kept = false;
    bool tagged = false;
    for (int frame : now.frames) {
        const FrameAnnotations &stored = m_project.annotationsAt(frame);
        (stored.isLeftOut() ? leftOut : kept) = true;
        tagged = tagged || !stored.tags().isEmpty();
    }
    m_chosen->setText(!any ? tr("Choose some: click, Shift or Ctrl and click, Ctrl+A")
                      : objects ? tr("%1 objects on %2 images chosen").arg(now.objects.size()).arg(now.frames.size())
                                : tr("%n image(s) chosen", nullptr, int(now.frames.size())));
    m_class->setText(objects ? tr("Change Class...") : tr("Give Image Class..."));
    m_class->setEnabled(any);
    m_tag->setEnabled(any);
    m_untag->setEnabled(tagged);
    m_part->setEnabled(any);
    m_leaveOut->setEnabled(kept);
    m_takeBack->setVisible(leftOut);
    m_only->setEnabled(any);
}

int ExplorerWindow::apply(const DatasetChange &change)
{
    const int changed = m_host.change(change);
    projectChanged();
    return changed;
}

void ExplorerWindow::changeChosen(DatasetChange change)
{
    const Chosen now = chosen();
    change.frames = now.frames;
    change.objects = now.objects;
    const int changed = apply(change);
    setNote(change.kind == DatasetChange::Kind::SetPart ? tr("%n image(s) changed.", nullptr, changed)
                                                        : tr("%n changed; Undo takes it back.", nullptr, changed));
    updateActions();
}

void ExplorerWindow::giveClass()
{
    const bool objects = !chosen().objects.isEmpty();
    const LabelSchema &schema = objects ? m_project.labelSchema() : m_project.imageClasses().schema;
    if (schema.classes().isEmpty()) {
        setNote(objects ? tr("There are no classes yet.") : tr("Add classes for whole images in the Image Classes panel first."));
        return;
    }
    QMenu menu(this);
    for (const LabelClass &label : schema.classes()) {
        QPixmap swatch(12, 12);
        swatch.fill(label.color);
        menu.addAction(QIcon(swatch), label.name)->setData(label.id);
    }
    if (const QAction *action = menu.exec(m_class->mapToGlobal(QPoint(0, -menu.sizeHint().height())))) {
        DatasetChange change;
        change.kind = objects ? DatasetChange::Kind::SetClass : DatasetChange::Kind::GiveImageClass;
        change.label = action->data().toInt();
        changeChosen(change);
    }
}

QStringList ExplorerWindow::knownTags() const
{
    QStringList tags;
    const QMap<int, FrameAnnotations> &stored = m_project.storedFrames();
    for (const FrameAnnotations &frame : stored) {
        for (const QString &tag : frame.tags()) {
            if (!tags.contains(tag, Qt::CaseInsensitive))
                tags << tag;
        }
    }
    tags.sort(Qt::CaseInsensitive);
    return tags;
}

void ExplorerWindow::projectChanged()
{
    m_statisticsOld = true;
    m_scores->projectChanged();
    showOld();
    if (isVisible())
        m_later->start();
}

void ExplorerWindow::showOld()
{
    const int page = m_pages->currentIndex();
    const bool nothingToCount = m_frames.isEmpty() && m_project.frameCount() > 0;
    const bool old = (page == Statistics && m_statisticsOld && !nothingToCount) || (page == Scores && m_scores->isOld());
    m_oldNote->setText(page == Statistics && !m_statistics.finished ? tr("This is not counted yet.")
                                                                    : tr("The labels have changed since this was counted."));
    m_oldRow->setVisible(old);
}

void ExplorerWindow::countAgain()
{
    if (m_pages->currentIndex() == Statistics)
        compute();
    else if (m_pages->currentIndex() == Scores)
        m_scores->refresh();
    showOld();
}

void ExplorerWindow::refreshPage()
{
    // Somebody opened the page. Otherwise the project has changed under it.
    const bool opened = sender() != m_later;
    if (m_foundOld && isVisible())
        search();
    switch (m_pages->currentIndex()) {
    case Images:
        // The search is not run again: what was just changed would vanish under the pointer.
        // Coming from another page, the number of objects may still stand at the top.
        if (sender() == m_pages || m_images->gallery()->items().size() != m_frames.size())
            showFound();
        m_images->gallery()->refresh();
        break;
    case Objects:
        if (sender() == m_pages || m_objects->gallery()->items().isEmpty())
            showFound();
        m_objects->gallery()->refresh();
        break;
    case Map:
        colorMap();
        break;
    case Statistics:
        if (opened)
            compute();
        break;
    case Quality:
        m_findings->refresh();
        break;
    case Scores:
        if (opened)
            m_scores->refresh();
        break;
    default:
        if (m_ai)
            m_ai->findings()->refresh();
        break;
    }
    showOld();
    updateActions();
}
