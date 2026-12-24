#include "historydialog.h"

#include "../core/project.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QVBoxLayout>

namespace {

void draw(QPainter *p, const AnnoShape &shape, const QColor &color, Qt::PenStyle style, double scale)
{
    QPen pen(color, 2, style);
    pen.setCosmetic(true);
    p->setPen(pen);
    if (shape.type() == ShapeType::Keypoint || shape.type() == ShapeType::Skeleton) {
        for (const QPointF &point : shape.points())
            p->drawEllipse(point, 3 / scale, 3 / scale);
    } else if (shape.type() == ShapeType::Polyline) {
        p->drawPolyline(QPolygonF(shape.outline()));
    } else {
        p->drawPolygon(QPolygonF(shape.outline()));
    }
}

const QColor kCome(0x4c, 0xc3, 0x6b), kGone(0xe5, 0x53, 0x4b), kChanged(0xf0, 0xb9, 0x5a);

} // namespace

HistoryDialog::HistoryDialog(const Project &project, const EditHistory &history, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_history(history)
    , m_title(new QLabel(this))
    , m_list(new QListWidget(this))
    , m_picture(new QLabel(this))
    , m_about(new QLabel(this))
    , m_restore(new QPushButton(tr("Bring This State Back"), this))
{
    setWindowTitle(tr("History of This Image"));
    setObjectName(QStringLiteral("historyDialog"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    m_list->setObjectName(QStringLiteral("historyList"));
    m_restore->setObjectName(QStringLiteral("historyRestore"));
    m_picture->setMinimumSize(360, 270);
    m_picture->setAlignment(Qt::AlignCenter);
    m_about->setWordWrap(true);
    m_restore->setToolTip(tr("The image is labelled again as it was after this change. Undo takes that back."));
    m_restore->setAutoDefault(false);
    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(m_picture, 1);
    rightLayout->addWidget(m_about);
    rightLayout->addWidget(m_restore, 0, Qt::AlignRight);
    auto *split = new QSplitter(this);
    split->addWidget(m_list);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    split->setSizes({300, 520});
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_title);
    layout->addWidget(split, 1);
    resize(860, 520);
    connect(m_list, &QListWidget::currentRowChanged, this, &HistoryDialog::showEntry);
    connect(m_restore, &QPushButton::clicked, this, [this] {
        const int row = m_list->currentRow();
        if (row < 0 || row > m_entries.size())
            return;
        // The last row is how it all began.
        const bool first = row == m_entries.size();
        const EditHistory::Entry &entry = m_entries.at(first ? row - 1 : row);
        emit restoreRequested(m_frame, first ? entry.before : entry.after, entry.when);
    });
    connect(&history, &EditHistory::changed, this, [this](int frame) {
        if (frame == m_frame)
            showFrame(frame);
    });
}

void HistoryDialog::showFrame(int frame)
{
    if (frame != m_frame)
        m_image = m_project.frameAt(frame);
    m_frame = frame;
    m_entries = m_history.of(frame);
    m_title->setText(QStringLiteral("<b>%1</b>").arg(m_project.frameLabel(frame).toHtmlEscaped()));
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (const EditHistory::Entry &one : std::as_const(m_entries)) {
            const QString who = one.who == EditHistory::Who::Agent ? tr("agent") : one.who == EditHistory::Who::Model ? tr("model") : tr("by hand");
            m_list->addItem(QStringLiteral("%1  ·  %2\n%3").arg(QLocale().toString(one.when, QLocale::ShortFormat), who, one.what.isEmpty() ? EditHistory::difference(one.before, one.after).summary() : one.what));
        }
        if (!m_entries.isEmpty())
            m_list->addItem(tr("Before all of these"));
        m_list->setCurrentRow(m_entries.isEmpty() ? -1 : 0);
    }
    showEntry();
}

void HistoryDialog::showEntry()
{
    const int row = m_list->currentRow();
    m_restore->setEnabled(row >= 0 && !m_entries.isEmpty());
    if (m_image.isNull() || row < 0) {
        m_picture->setText(m_entries.isEmpty() ? tr("Nothing has been changed on this image yet.") : QString());
        m_about->clear();
        return;
    }
    const bool first = row == m_entries.size();
    const EditHistory::Entry &entry = m_entries.at(first ? row - 1 : row);
    const EditHistory::Difference what = EditHistory::difference(entry.before, entry.after);
    const FrameAnnotations &state = first ? entry.before : entry.after;
    QImage picture = m_image.scaled(m_picture->size() * devicePixelRatioF(), Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    const double scale = double(picture.width()) / m_image.width();
    QPainter p(&picture);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    QSet<QString> marked;
    if (!first) {
        for (const AnnoShape &shape : what.come + what.changed)
            marked.insert(shape.id());
    }
    for (const AnnoShape &shape : state.shapes()) {
        if (!marked.contains(shape.id()))
            draw(&p, shape, QColor(200, 205, 215, 150), Qt::SolidLine, scale);
    }
    if (!first) {
        for (const AnnoShape &shape : what.gone)
            draw(&p, shape, kGone, Qt::DashLine, scale);
        for (const AnnoShape &shape : what.changedFrom)
            draw(&p, shape, kChanged, Qt::DashLine, scale);
        for (const AnnoShape &shape : what.changed)
            draw(&p, shape, kChanged, Qt::SolidLine, scale);
        for (const AnnoShape &shape : what.come)
            draw(&p, shape, kCome, Qt::SolidLine, scale);
    }
    p.end();
    picture.setDevicePixelRatio(devicePixelRatioF());
    m_picture->setPixmap(QPixmap::fromImage(picture));
    if (first) {
        m_about->setText(tr("How the image was labelled before."));
        return;
    }
    m_about->setText(tr("%1. <span style='color:%2'>Green</span> was added, <span style='color:%3'>red</span> deleted, <span style='color:%4'>yellow</span> changed (dashed: as it was).")
                         .arg(what.summary().toHtmlEscaped(), kCome.name(), kGone.name(), kChanged.name()));
}

void HistoryDialog::resizeEvent(QResizeEvent *event)
{
    QDialog::resizeEvent(event);
    showEntry();
}
