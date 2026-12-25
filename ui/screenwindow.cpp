#include "screenwindow.h"

#include "imagepane.h"
#include "screenview.h"
#include "soundstrip.h"

#include "../core/project.h"

#include <QAction>
#include <QCloseEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QStatusBar>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

QString ScreenWindow::keyFor(const Project &project, int frame)
{
    return project.isVideoSource() ? QStringLiteral("#%1").arg(frame + 1) : project.frameLabel(frame);
}

ScreenWindow::ScreenWindow(const Screen &screen, const Host &host, bool tryOut, QWidget *parent)
    : QMainWindow(parent, Qt::Window)
    , m_screen(screen)
    , m_host(host)
    , m_tryOut(tryOut)
    , m_view(new ScreenView(screen, this))
    , m_position(new QLabel(this))
    , m_problem(new QLabel(this))
    , m_next(new QPushButton(tr("Next"), this))
{
    setWindowTitle(tryOut ? tr("Try It: %1").arg(screen.name) : screen.name);
    setObjectName(QStringLiteral("screenWindow"));
    m_next->setObjectName(QStringLiteral("screenNext"));
    m_problem->setObjectName(QStringLiteral("screenProblem"));
    auto *middle = new QWidget(this);
    auto *layout = new QVBoxLayout(middle);
    layout->addWidget(m_view, 1);
    auto *back = new QPushButton(tr("Back"), this);
    auto *open = new QPushButton(tr("Next Without Answer"), this);
    open->setObjectName(QStringLiteral("screenOpen"));
    m_next->setToolTip(tr("Ctrl+Enter. The keys 1 to 9 answer the first open question."));
    m_problem->setStyleSheet(QStringLiteral("color: #f0b95a;"));
    auto *row = new QHBoxLayout;
    row->addWidget(m_position);
    row->addWidget(m_problem, 1);
    row->addWidget(back);
    row->addWidget(open);
    row->addWidget(m_next);
    layout->addLayout(row);
    setCentralWidget(middle);
    for (QPushButton *button : {back, open, m_next}) {
        button->setAutoDefault(false);
        button->setFocusPolicy(Qt::TabFocus);
    }
    if (tryOut)
        statusBar()->showMessage(tr("Only a try: nothing is kept."));

    connect(back, &QPushButton::clicked, this, &ScreenWindow::previous);
    connect(open, &QPushButton::clicked, this, &ScreenWindow::nextOpen);
    connect(m_next, &QPushButton::clicked, this, &ScreenWindow::next);
    for (const QKeySequence &keys : {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)})
        connect(new QShortcut(keys, this), &QShortcut::activated, this, &ScreenWindow::next);
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Backspace), this), &QShortcut::activated, this, &ScreenWindow::previous);
    connect(m_view, &ScreenView::changed, this, [this] {
        m_problem->clear();
        updatePosition();
    });

    const bool pairs = m_view->secondPane() != nullptr;
    if (m_view->wantsCanvas() && host.lendCanvas && !tryOut) {
        m_view->setCanvas(host.lendCanvas());
        auto *bar = addToolBar(tr("Tools"));
        bar->setObjectName(QStringLiteral("screenTools"));
        if (host.classChooser)
            bar->addWidget(host.classChooser(bar));
        for (QAction *action : host.tools) {
            if (action)
                bar->addAction(action);
            else
                bar->addSeparator();
        }
    }
    if (pairs) {
        m_pairs = std::make_unique<ImagePairs>(*host.project, std::as_const(*host.project).screens().pairs);
        auto *bar = addToolBar(tr("Pair"));
        bar->setObjectName(QStringLiteral("pairTools"));
        auto *copy = bar->addAction(tr("Copy Labels Across"), this, &ScreenWindow::copyAcross);
        copy->setObjectName(QStringLiteral("pairCopy"));
        copy->setToolTip(tr("The labels of the first image also for the second one, at the matching places"));
        m_match = bar->addAction(tr("Match Points"));
        m_match->setObjectName(QStringLiteral("pairMatch"));
        m_match->setCheckable(true);
        m_match->setToolTip(tr("For two cameras that do not see quite the same: click a spot on the first image, then the same spot on the second. After three pairs, far apart, all labels are moved to fit."));
        connect(m_match, &QAction::toggled, this, &ScreenWindow::matchPoints);
        ImagePane *first = m_view->imagePane(), *second = m_view->secondPane();
        if (first) {
            // Seen together: the same part of both.
            connect(first, &ImagePane::visibleChanged, second, [second](const QRectF &seen) { second->show(seen); });
            connect(second, &ImagePane::visibleChanged, first, [first](const QRectF &seen) { first->show(seen); });
            connect(first, &ImagePane::clicked, this, [this](const QPointF &at) { takePoint(false, at); });
        }
        connect(second, &ImagePane::clicked, this, [this](const QPointF &at) { takePoint(true, at); });
    }
    collect();
    m_view->setFocusPolicy(Qt::ClickFocus);
    resize(1200, 800);
    if (m_items.isEmpty()) {
        m_problem->setText(screen.unit == Screen::Unit::Comparisons ? tr("There are no questions with several answers yet. Dataset > Screens > Better Answers brings them in.")
                           : screen.unit == Screen::Unit::Stretches ? tr("There is no video open, nor the images of one with a rate (Clips and Chats panel).")
                                                                    : tr("There are no images."));
        updatePosition();
        return;
    }
    // Where one left off.
    int first = 0;
    for (int i = 0; i < m_items.size(); ++i) {
        if (!isDone(m_items.at(i))) {
            first = i;
            break;
        }
    }
    showItem(tryOut ? 0 : first);
}

ScreenWindow::~ScreenWindow()
{
    giveBack();
}

void ScreenWindow::collect()
{
    const Project &project = *m_host.project;
    switch (m_screen.unit) {
    case Screen::Unit::Images:
        for (int frame = 0; frame < project.frameCount(); ++frame) {
            if (!project.annotationsAt(frame).isLeftOut())
                m_items.append({keyFor(project, frame), frame});
        }
        break;
    case Screen::Unit::Stretches: {
        const double rate = project.clipRate();
        if (rate <= 0.0)
            break;
        const int length = std::max(1, int(std::lround(rate * m_screen.seconds)));
        for (int from = 0; from < project.frameCount(); from += length) {
            const int to = std::min(from + length, project.frameCount()) - 1;
            // A crumb at the end belongs to the piece before.
            if (from > 0 && to - from + 1 < length / 4 && !m_items.isEmpty()) {
                m_items.last().to = to;
                break;
            }
            m_items.append({QStringLiteral("%1-%2").arg(from + 1).arg(from + length), from, from, to});
        }
        break;
    }
    case Screen::Unit::Comparisons: {
        QHash<QString, int> frames;
        for (int frame = 0; frame < project.frameCount(); ++frame)
            frames.insert(project.frameLabel(frame), frame);
        const QVector<Comparison> &all = project.screens().comparisons;
        for (int i = 0; i < all.size(); ++i)
            m_items.append({all.at(i).id, frames.value(all.at(i).image, -1), -1, -1, i});
        break;
    }
    }
}

int ScreenWindow::comparisonOf(const Item &item) const
{
    if (item.comparison < 0)
        return -1;
    const ScreenBook &book = std::as_const(*m_host.project).screens();
    if (item.comparison < book.comparisons.size() && book.comparisons.at(item.comparison).id == item.key)
        return item.comparison;
    return book.indexOfComparison(item.key);
}

bool ScreenWindow::dropDeleted()
{
    if (m_at < 0 || m_at >= m_items.size() || m_items.at(m_at).comparison < 0 || comparisonOf(m_items.at(m_at)) >= 0)
        return false;
    m_items.clear();
    m_at = -1;
    m_view->setItem(ScreenView::Item());
    m_shownAnswers = m_view->answers();
    updatePosition();
    m_problem->setText(tr("These questions were deleted. For others, open the screen again."));
    return true;
}

bool ScreenWindow::isDone(const Item &item) const
{
    const ScreenBook &book = std::as_const(*m_host.project).screens();
    if (const int at = comparisonOf(item); at >= 0)
        return book.comparisons.at(at).isDecided();
    const QVariantMap given = book.answers.value(m_screen.id).value(item.key);
    return !given.isEmpty() && m_screen.missing(given).isEmpty();
}

void ScreenWindow::updatePosition()
{
    int done = 0;
    for (const Item &one : std::as_const(m_items))
        done += isDone(one) ? 1 : 0;
    m_position->setText(m_items.isEmpty() ? QString() : tr("%1 of %2, %3 answered").arg(m_at + 1).arg(m_items.size()).arg(done));
    m_next->setEnabled(!m_items.isEmpty());
    m_next->setText(m_at + 1 >= m_items.size() ? tr("Finish") : tr("Next"));
}

void ScreenWindow::showItem(int index)
{
    m_at = index;
    const Item &item = m_items.at(index);
    Project &project = *m_host.project;
    const Project &stored = project;
    if (item.frame >= 0 && m_host.goToFrame && !m_tryOut)
        m_host.goToFrame(item.frame);
    ScreenView::Item shown;
    if (item.frame >= 0) {
        shown.image = project.frameAt(item.frame);
        shown.imageNote = stored.frameLabel(item.frame);
        shown.shapes = stored.resolvedShapes(item.frame);
    }
    for (const LabelClass &label : stored.labelSchema().classes())
        shown.colors.insert(label.id, label.color);
    if (m_pairs && item.frame >= 0) {
        const ImagePairs::Partner partner = m_pairs->of(item.frame);
        shown.second = m_pairs->imageOf(partner);
        shown.secondNote = partner.frame >= 0 ? stored.frameLabel(partner.frame) : !partner.path.isEmpty() ? partner.path : m_pairs->problem().isEmpty() ? tr("This image has no second one.") : m_pairs->problem();
        if (partner.frame >= 0)
            shown.secondShapes = stored.resolvedShapes(partner.frame);
        else if (!shown.second.isNull())
            shown.secondShapes = ImagePairs::moved(shown.shapes, ImagePairs::transformFor(stored.screens().pairs, shown.image.size(), shown.second.size()), shown.second.size());
    }
    if (m_screen.unit != Screen::Unit::Comparisons && item.frame >= 0) {
        shown.frameAt = [&project](int frame) { return project.frameAt(frame); };
        shown.rate = stored.clipRate();
        shown.from = item.from >= 0 ? item.from : item.frame;
        shown.to = item.to >= 0 ? item.to : std::min(stored.frameCount() - 1, item.frame + int(shown.rate * m_screen.seconds));
        if (shown.rate <= 0.0)
            shown.to = shown.from;
    }
    if (stored.isVideoSource() && item.from >= 0 && stored.frameRate() > 0.0) {
        // The video's own sound, of this piece.
        shown.sound = stored.sourcePath();
        shown.soundFrom = item.from / stored.frameRate();
        shown.soundTo = (item.to + 1) / stored.frameRate();
    } else if (item.frame >= 0 && !stored.isVideoSource()) {
        shown.sound = SoundStrip::besideImage(stored.framePath(item.frame));
    }
    const ScreenBook &book = stored.screens();
    if (const int at = comparisonOf(item); at >= 0)
        shown.comparison = &book.comparisons.at(at);
    m_view->setItem(shown);
    QVariantMap given = book.answers.value(m_screen.id).value(item.key);
    if (shown.comparison) {
        for (const ScreenPart &part : m_screen.parts) {
            const Comparison &one = *shown.comparison;
            if (part.kind == ScreenPart::Kind::Answers && one.isDecided())
                given[part.name] = one.equal ? QStringLiteral("equal") : one.allBad ? QStringLiteral("all_bad") : QString::number(one.best + 1);
        }
    }
    m_view->setAnswers(given);
    m_shownAnswers = m_view->answers();
    m_problem->clear();
    updatePosition();
    // Not in a text field, or the keys 1 to 9 would be typed there.
    m_view->setFocus();
}

bool ScreenWindow::keep(bool complain)
{
    if (dropDeleted() || m_at < 0 || m_at >= m_items.size())
        return true;
    const QVariantMap given = m_view->answers();
    if (complain) {
        if (const QString missing = m_screen.missing(given); !missing.isEmpty()) {
            m_problem->setText(tr("Still open: %1").arg(missing));
            return false;
        }
    }
    if (m_tryOut || given == m_shownAnswers)
        return true;
    const Item &item = m_items.at(m_at);
    const int comparison = comparisonOf(item);
    ScreenBook &book = m_host.project->screens();
    if (given.isEmpty())
        book.answers[m_screen.id].remove(item.key);
    else
        book.answers[m_screen.id].insert(item.key, given);
    for (const ScreenPart &part : m_screen.parts) {
        const QVariant value = given.value(part.name);
        if (part.kind == ScreenPart::Kind::Answers && comparison >= 0) {
            Comparison &one = book.comparisons[comparison];
            const QString said = value.toString();
            one.equal = said == QLatin1String("equal");
            one.allBad = said == QLatin1String("all_bad");
            one.best = one.equal || one.allBad ? -1 : said.toInt() - 1;
        } else if (part.kind == ScreenPart::Kind::Text && comparison >= 0 && part.name == QLatin1String("why")) {
            book.comparisons[comparison].why = value.toString();
        } else if (part.kind == ScreenPart::Kind::Choice && part.imageClass && item.frame >= 0 && m_host.giveImageClasses) {
            m_host.giveImageClasses(item.frame, value.toStringList(), part.options);
        }
    }
    m_shownAnswers = given;
    if (m_host.changed)
        m_host.changed();
    return true;
}

bool ScreenWindow::next()
{
    if (dropDeleted() || m_items.isEmpty() || !keep(true))
        return false;
    if (m_at + 1 >= m_items.size()) {
        updatePosition();
        m_problem->setText(tr("That was the last one."));
        return true;
    }
    showItem(m_at + 1);
    return true;
}

void ScreenWindow::previous()
{
    if (dropDeleted() || m_at <= 0)
        return;
    keep(false);
    showItem(m_at - 1);
}

void ScreenWindow::nextOpen()
{
    if (dropDeleted() || m_items.isEmpty())
        return;
    keep(false);
    for (int step = 1; step <= m_items.size(); ++step) {
        const int index = (m_at + step) % int(m_items.size());
        if (!isDone(m_items.at(index))) {
            showItem(index);
            return;
        }
    }
    updatePosition();
    m_problem->setText(tr("All of them are answered."));
}

void ScreenWindow::goTo(int index)
{
    if (dropDeleted() || index < 0 || index >= m_items.size())
        return;
    keep(false);
    showItem(index);
}

void ScreenWindow::refreshShapes()
{
    if (m_at < 0 || !m_view->imagePane())
        return;
    const Project &project = *m_host.project;
    const Item &item = m_items.at(m_at);
    QHash<int, QColor> colors;
    for (const LabelClass &label : project.labelSchema().classes())
        colors.insert(label.id, label.color);
    if (item.frame < 0)
        return;
    const QVector<AnnoShape> shapes = project.resolvedShapes(item.frame);
    m_view->imagePane()->setShapes(shapes, colors);
    if (ImagePane *second = m_view->secondPane(); second && m_pairs && !second->image().isNull()) {
        const ImagePairs::Partner partner = m_pairs->of(item.frame);
        second->setShapes(partner.frame >= 0 ? project.resolvedShapes(partner.frame)
                                             : ImagePairs::moved(shapes, ImagePairs::transformFor(project.screens().pairs, project.frameSize(item.frame), second->image().size()), second->image().size()),
                          colors);
    }
}

void ScreenWindow::copyAcross()
{
    if (m_at < 0 || !m_pairs || m_tryOut)
        return;
    const Project &project = *m_host.project;
    const Item &item = m_items.at(m_at);
    const ImagePairs::Partner partner = m_pairs->of(item.frame);
    if (!partner.isValid()) {
        m_problem->setText(tr("This image has no second one."));
        return;
    }
    if (partner.frame < 0) {
        m_problem->setText(tr("The second image lies in another folder: it gets its labels with Dataset > Screens > Labels for the Second Images."));
        return;
    }
    const QSize to = project.frameSize(partner.frame);
    const QVector<AnnoShape> shapes = ImagePairs::moved(project.resolvedShapes(item.frame), ImagePairs::transformFor(project.screens().pairs, project.frameSize(item.frame), to), to);
    // What is there already stays, and is not doubled.
    QVector<AnnoShape> wanted;
    const QVector<AnnoShape> there = project.resolvedShapes(partner.frame);
    for (const AnnoShape &shape : shapes) {
        const QRectF box = shape.boundingRect();
        const bool known = std::any_of(there.cbegin(), there.cend(), [&](const AnnoShape &other) {
            const QRectF both = other.boundingRect().intersected(box);
            const double shared = both.width() * both.height(), all = box.width() * box.height() + other.boundingRect().width() * other.boundingRect().height() - shared;
            return other.labelId() == shape.labelId() && all > 0.0 && shared / all > 0.7;
        });
        if (!known)
            wanted.append(shape);
    }
    if (!wanted.isEmpty() && m_host.addShapes)
        m_host.addShapes(partner.frame, wanted);
    m_problem->setText(tr("%n label(s) copied to the second image.", nullptr, int(wanted.size())));
    refreshShapes();
}

void ScreenWindow::matchPoints(bool on)
{
    m_here.clear();
    m_there.clear();
    for (ImagePane *pane : {m_view->imagePane(), m_view->secondPane()}) {
        if (pane)
            pane->setMarks({});
    }
    if (!on)
        return;
    if (m_view->wantsCanvas() && !m_view->imagePane()->isVisible()) {
        m_problem->setText(tr("For this the first image must be one without drawing tools. Untick \"with all drawing tools\" in the design."));
        m_match->setChecked(false);
        return;
    }
    m_problem->setText(tr("Click a spot on the first image."));
}

void ScreenWindow::takePoint(bool second, const QPointF &at)
{
    if (!m_match || !m_match->isChecked() || m_at < 0)
        return;
    QVector<QPointF> &points = second ? m_there : m_here;
    // One here, one there.
    if (second != (m_here.size() > m_there.size())) {
        m_problem->setText(second ? tr("First the spot on the first image.") : tr("Now the same spot on the second image."));
        return;
    }
    points.append(at);
    m_view->imagePane()->setMarks(m_here);
    m_view->secondPane()->setMarks(m_there);
    if (!second) {
        m_problem->setText(tr("Now the same spot on the second image."));
        return;
    }
    if (m_there.size() < 3) {
        m_problem->setText(tr("%1 of 3 pairs. Another spot on the first image, far from the others.").arg(m_there.size()));
        return;
    }
    const auto parts = [](QVector<QPointF> list, const QSize &size) {
        for (QPointF &p : list)
            p = QPointF(p.x() / size.width(), p.y() / size.height());
        return list;
    };
    double off = 0.0;
    const QVector<double> correction = ImagePairs::correctionFrom(parts(m_here, m_view->imagePane()->image().size()), parts(m_there, m_view->secondPane()->image().size()), &off);
    if (correction.isEmpty()) {
        m_problem->setText(tr("These spots lie on one line. One more, away from it."));
        return;
    }
    if (!m_tryOut) {
        m_host.project->screens().pairs.correction = correction;
        m_pairs = std::make_unique<ImagePairs>(*m_host.project, std::as_const(*m_host.project).screens().pairs);
        if (m_host.changed)
            m_host.changed();
    }
    refreshShapes();
    m_problem->setText(m_there.size() == 3 ? tr("The labels are moved to fit now. More pairs make it more exact; untick Match Points when it is right.")
                                           : tr("%1 pairs; the worst is off by %2 % of the image.").arg(m_there.size()).arg(100.0 * off, 0, 'f', 1));
}

void ScreenWindow::giveBack()
{
    if (QWidget *canvas = m_view->takeCanvas(); canvas && m_host.takeCanvasBack)
        m_host.takeCanvasBack(canvas);
}

void ScreenWindow::closeEvent(QCloseEvent *event)
{
    keep(false);
    giveBack();
    QMainWindow::closeEvent(event);
}

void ScreenWindow::keyPressEvent(QKeyEvent *event)
{
    // Fields that are typed into keep their digits: those do not come here.
    if (event->modifiers() == Qt::NoModifier && event->key() >= Qt::Key_1 && event->key() <= Qt::Key_9 && m_view->pressDigit(event->key() - Qt::Key_0))
        return;
    QMainWindow::keyPressEvent(event);
}
