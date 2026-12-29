#include "framelistpanel.h"

#include "actionregistry.h"

#include "../ai/predictionstore.h"
#include "../core/project.h"

#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QPainter>
#include <QPersistentModelIndex>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <functional>

namespace {

// Paints the shape count right-aligned in the row, with the name elided
// before it rather than running underneath. Green once the boxes are complete,
// when a 0 is worth showing too: it says there is nothing to find.
class FrameRowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    // As wide as the list, whatever the name: a row as wide as a long file name
    // would push the count at its end out of sight.
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        return QSize(1, QStyledItemDelegate::sizeHint(option, index).height());
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const int count = index.data(FrameListModel::ShapeCountRole).toInt();
        const bool complete = index.data(FrameListModel::BoxesCompleteRole).toBool();
        // In a classification set the class is what one looks for in the list.
        QString countText = count > 0 || complete ? QString::number(count) : QString();
        const QString classes = index.data(FrameListModel::ImageClassesRole).toString();
        if (count == 0 && !classes.isEmpty()) {
            countText = option.fontMetrics.elidedText(classes, Qt::ElideRight, option.rect.width() / 2);
        }
        const int countWidth = countText.isEmpty()
                                   ? 0
                                   : option.fontMetrics.horizontalAdvance(countText) + 10;

        // Full-width row background, then the usual item drawn in what is left.
        QStyleOptionViewItem background = option;
        initStyleOption(&background, index);
        background.text.clear();
        background.icon = QIcon();
        const QWidget *widget = option.widget;
        QStyle *style = widget ? widget->style() : QApplication::style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &background, painter, widget);

        QStyleOptionViewItem item = option;
        item.rect.adjust(0, 0, -countWidth, 0);
        QStyledItemDelegate::paint(painter, item, index);

        if (!countText.isEmpty()) {
            painter->save();
            const bool selected = option.state & QStyle::State_Selected;
            painter->setPen(selected ? option.palette.color(QPalette::HighlightedText)
                             : complete ? QColor(0x4c, 0xc2, 0x7a)
                                        : QColor(0x9a, 0xa3, 0xaf));
            painter->drawText(option.rect.adjusted(0, 0, -6, 0),
                              Qt::AlignRight | Qt::AlignVCenter, countText);
            painter->restore();
        }
    }
};

} // namespace

// ---- FrameListModel ------------------------------------------------------------

FrameListModel::FrameListModel(const Project *project, const PredictionStore *predictions,
                               QObject *parent)
    : QAbstractListModel(parent)
    , m_project(project)
    , m_predictions(predictions)
{
}

void FrameListModel::reset()
{
    beginResetModel();
    m_currentFrame = -1;
    endResetModel();
}

void FrameListModel::frameChanged(int frame)
{
    if (frame < 0 || frame >= rowCount())
        return;
    const QModelIndex row = index(frame);
    emit dataChanged(row, row);
}

void FrameListModel::allChanged()
{
    if (rowCount() > 0)
        emit dataChanged(index(0), index(rowCount() - 1));
}

void FrameListModel::setCurrentFrame(int frame)
{
    const int previous = m_currentFrame;
    m_currentFrame = frame;
    frameChanged(previous);
    frameChanged(frame);
}

int FrameListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() || !m_project ? 0 : m_project->frameCount();
}

int FrameListModel::shapeCount(int frame) const
{
    return m_project->annotationsAt(frame).shapes().size()
           + m_project->tracks().tracksOnFrame(frame).size();
}

bool FrameListModel::hasPredictions(int frame) const
{
    return m_predictions && m_predictions->visibleCount(frame) > 0;
}

bool FrameListModel::boxesComplete(int frame) const
{
    return m_project->annotationsAt(frame).boxesComplete();
}

bool FrameListModel::hasDraftText(int frame) const
{
    for (const ImageText &text : m_project->annotationsAt(frame).texts()) {
        if (!text.isEmpty() && text.origin.isDraft())
            return true;
    }
    for (const AnnoShape &shape : m_project->resolvedShapes(frame)) {
        if (!shape.text().isEmpty() && shape.text().origin.isDraft())
            return true;
    }
    return false;
}

FrameListModel::Status FrameListModel::statusOf(int frame) const
{
    const ReviewStatus status = m_project->annotationsAt(frame).status();
    if (status == ReviewStatus::NeedsFix)
        return Status::NeedsFix;
    if (status == ReviewStatus::Checked)
        return Status::Checked;
    const bool done = status == ReviewStatus::Completed;
    // Text about the image and its classes count as work on it, as shapes do.
    const bool hasShapes = shapeCount(frame) > 0 || m_project->annotationsAt(frame).hasContent();
    if (done)
        return hasShapes ? Status::Done : Status::DoneEmpty;
    return hasShapes ? Status::InProgress : Status::NotStarted;
}

QString FrameListModel::imageClassNames(int frame) const
{
    QStringList names;
    for (int id : m_project->annotationsAt(frame).imageClasses()) {
        if (const LabelClass *one = m_project->imageClasses().schema.findClass(id))
            names << one->name;
    }
    return names.join(QStringLiteral(", "));
}

bool FrameListModel::frameHasClass(int frame, int labelId) const
{
    if (labelId >= kImageClasses)
        return m_project->annotationsAt(frame).imageClasses().contains(labelId - kImageClasses);
    for (const AnnoShape &shape : m_project->annotationsAt(frame).shapes()) {
        if (shape.labelId() == labelId)
            return true;
    }
    for (int trackId : m_project->tracks().tracksOnFrame(frame)) {
        const AnnoTrack *track = m_project->tracks().track(trackId);
        if (track && track->labelId() == labelId)
            return true;
    }
    return false;
}

QVariant FrameListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || !m_project)
        return QVariant();
    const int frame = index.row();

    switch (role) {
    case Qt::DisplayRole:
        return m_project->frameLabel(frame);
    case Qt::DecorationRole: {
        // Pending model proposals are what most needs attention on a frame not
        // yet done, so they take the icon over the in-progress mark.
        static const QIcon notStarted = ActionRegistry::tintedIcon(QStringLiteral("circle"), QColor(0x5b, 0x62, 0x70));
        static const QIcon inProgress = ActionRegistry::tintedIcon(QStringLiteral("circle-dot"), QColor(0xf0, 0xb9, 0x5a));
        static const QIcon done = ActionRegistry::tintedIcon(QStringLiteral("circle-check"), QColor(0x4c, 0xc2, 0x7a));
        static const QIcon doneEmpty = ActionRegistry::tintedIcon(QStringLiteral("circle-check"), QColor(0x7a, 0x8a, 0x9a));
        static const QIcon needsFix = ActionRegistry::tintedIcon(QStringLiteral("circle-dot"), QColor(0xf0, 0x5a, 0x5a));
        static const QIcon checked = ActionRegistry::tintedIcon(QStringLiteral("circle-check"), QColor(0x3a, 0xd6, 0xe8));   // not the blue of the selected row
        static const QIcon predicted = ActionRegistry::tintedIcon(QStringLiteral("sparkles"), QColor(0x4f, 0x8c, 0xff));
        const Status status = statusOf(frame);
        if (hasPredictions(frame) && (status == Status::NotStarted || status == Status::InProgress))
            return predicted;
        switch (status) {
        case Status::NotStarted:
            return notStarted;
        case Status::InProgress:
            return inProgress;
        case Status::Done:
            return done;
        case Status::DoneEmpty:
            return doneEmpty;
        case Status::NeedsFix:
            return needsFix;
        case Status::Checked:
            return checked;
        }
        return QVariant();
    }
    case Qt::ToolTipRole: {
        QString text;
        switch (statusOf(frame)) {
        case Status::NotStarted:
            text = tr("Not started");
            break;
        case Status::InProgress:
            text = tr("In progress");
            break;
        case Status::Done:
            text = tr("Done");
            break;
        case Status::DoneEmpty:
            text = tr("Done: nothing to annotate");
            break;
        case Status::NeedsFix:
            text = tr("Needs fixing");
            if (!m_project->annotationsAt(frame).reviewNote().isEmpty())
                text += QStringLiteral(": ") + m_project->annotationsAt(frame).reviewNote();
            break;
        case Status::Checked:
            text = tr("Checked");
            break;
        }
        const int count = shapeCount(frame);
        text += tr(" · %n shape(s)", nullptr, count);
        if (boxesComplete(frame))
            text += tr(" · boxes complete");
        else if (count > 0 || statusOf(frame) == Status::Done)
            text += tr(" · boxes not marked complete");
        const QString classes = imageClassNames(frame);
        if (!classes.isEmpty())
            text += QStringLiteral(" \u00b7 ") + classes;
        const FrameAnnotations &stored = m_project->annotationsAt(frame);
        if (stored.isLeftOut())
            text = (stored.leftOutWhy().isEmpty() ? tr("Left out of exports") : tr("Left out of exports: %1").arg(stored.leftOutWhy())) + QStringLiteral(" \u00b7 ") + text;
        if (!stored.tags().isEmpty())
            text += tr(" · tags: %1").arg(stored.tags().join(QStringLiteral(", ")));
        if (hasDraftText(frame))
            text += tr(" · text waiting for review");
        if (hasPredictions(frame))
            text += tr(" · predictions waiting for review");
        return QStringLiteral("%1\n%2").arg(m_project->frameLabel(frame), text);
    }
    case Qt::FontRole: {
        const bool leftOut = m_project->annotationsAt(frame).isLeftOut();
        if (frame != m_currentFrame && !leftOut)
            return QVariant();
        QFont font;
        font.setBold(frame == m_currentFrame);
        font.setStrikeOut(leftOut);
        return font;
    }
    case LeftOutRole:
        return m_project->annotationsAt(frame).isLeftOut();
    case StatusRole:
        return static_cast<int>(statusOf(frame));
    case ShapeCountRole:
        return shapeCount(frame);
    case PredictionsRole:
        return hasPredictions(frame);
    case ImageClassesRole:
        return imageClassNames(frame);
    case BoxesCompleteRole:
        return boxesComplete(frame);
    default:
        return QVariant();
    }
}

// ---- FrameFilterProxy -------------------------------------------------------------

FrameFilterProxy::FrameFilterProxy(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    setDynamicSortFilter(true);
}

void FrameFilterProxy::refilter()
{
    beginFilterChange();
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
}

void FrameFilterProxy::setNameFilter(const QString &text)
{
    m_name = text.trimmed();
    refilter();
}

void FrameFilterProxy::setStatusFilter(StatusFilter filter)
{
    m_status = filter;
    refilter();
}

void FrameFilterProxy::setListed(const QSet<int> &frames)
{
    m_listed = frames;
    refilter();
}

void FrameFilterProxy::setClassFilter(int labelId)
{
    m_classId = labelId;
    refilter();
}

bool FrameFilterProxy::isFiltering() const
{
    return !m_name.isEmpty() || m_status != StatusFilter::All || m_classId >= 0;
}

bool FrameFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex &) const
{
    auto *model = qobject_cast<FrameListModel *>(sourceModel());
    if (!model)
        return true;

    if (!m_name.isEmpty()
        && !model->data(model->index(sourceRow), Qt::DisplayRole)
                .toString()
                .contains(m_name, Qt::CaseInsensitive)) {
        return false;
    }

    using S = FrameListModel::Status;
    switch (m_status) {
    case StatusFilter::All:
        break;
    case StatusFilter::NotStarted:
        if (model->statusOf(sourceRow) != S::NotStarted)
            return false;
        break;
    case StatusFilter::InProgress:
        if (model->statusOf(sourceRow) != S::InProgress)
            return false;
        break;
    case StatusFilter::Done: {
        const S status = model->statusOf(sourceRow);
        if (status != S::Done && status != S::DoneEmpty && status != S::Checked)
            return false;
        break;
    }
    case StatusFilter::NotChecked: {
        const S status = model->statusOf(sourceRow);
        if (status != S::Done && status != S::DoneEmpty)
            return false;
        break;
    }
    case StatusFilter::NeedsFix:
        if (model->statusOf(sourceRow) != S::NeedsFix)
            return false;
        break;
    case StatusFilter::Checked:
        if (model->statusOf(sourceRow) != S::Checked)
            return false;
        break;
    case StatusFilter::HasPredictions:
        if (!model->hasPredictions(sourceRow))
            return false;
        break;
    case StatusFilter::BoxesNotComplete:
        if (model->shapeCount(sourceRow) == 0 || model->boxesComplete(sourceRow))
            return false;
        break;
    case StatusFilter::TextToReview:
        if (!model->hasDraftText(sourceRow))
            return false;
        break;
    case StatusFilter::LeftOut:
        if (!model->data(model->index(sourceRow), FrameListModel::LeftOutRole).toBool())
            return false;
        break;
    case StatusFilter::Listed:
        if (!m_listed.contains(sourceRow))
            return false;
        break;
    }

    return m_classId < 0 || model->frameHasClass(sourceRow, m_classId);
}

// ---- FrameListPanel ----------------------------------------------------------------

namespace {

// Says when the keys have put the mark on another row, or go to the one that is marked. currentChanged() would also speak when
// the program or a filter does so.
class FrameList : public QListView
{
public:
    using QListView::QListView;
    std::function<void(const QModelIndex &)> movedByKeys;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        const QPersistentModelIndex before(currentIndex());
        QListView::keyPressEvent(event);
        const QModelIndex now = currentIndex();
        // On a Mac, Enter does not say activated().
        const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
        if (now.isValid() && (now != before || enter) && movedByKeys)
            movedByKeys(now);
    }
};

} // namespace

FrameListPanel::FrameListPanel(const Project *project, const PredictionStore *predictions,
                               QWidget *parent)
    : QWidget(parent)
    , m_project(project)
    , m_model(new FrameListModel(project, predictions, this))
    , m_proxy(new FrameFilterProxy(this))
    , m_list(new FrameList(this))
    , m_nameFilter(new QLineEdit(this))
    , m_statusFilter(new QComboBox(this))
    , m_classFilter(new QComboBox(this))
{
    m_proxy->setSourceModel(m_model);
    m_list->setModel(m_proxy);
    m_list->setItemDelegate(new FrameRowDelegate(m_list));
    m_list->setUniformItemSizes(true);   // fast with tens of thousands of rows
    m_list->setTextElideMode(Qt::ElideMiddle);   // names often differ only at the end
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);

    m_nameFilter->setPlaceholderText(tr("Filter by name"));
    m_nameFilter->setClearButtonEnabled(true);

    m_statusFilter->addItem(tr("All frames"), static_cast<int>(FrameFilterProxy::StatusFilter::All));
    m_statusFilter->addItem(tr("Not started"), static_cast<int>(FrameFilterProxy::StatusFilter::NotStarted));
    m_statusFilter->addItem(tr("In progress"), static_cast<int>(FrameFilterProxy::StatusFilter::InProgress));
    m_statusFilter->addItem(tr("Done"), static_cast<int>(FrameFilterProxy::StatusFilter::Done));
    m_statusFilter->addItem(tr("Done, not checked"), static_cast<int>(FrameFilterProxy::StatusFilter::NotChecked));
    m_statusFilter->addItem(tr("Needs fixing"), static_cast<int>(FrameFilterProxy::StatusFilter::NeedsFix));
    m_statusFilter->addItem(tr("Checked"), static_cast<int>(FrameFilterProxy::StatusFilter::Checked));
    m_statusFilter->addItem(tr("With predictions"),
                            static_cast<int>(FrameFilterProxy::StatusFilter::HasPredictions));
    m_statusFilter->addItem(tr("Boxes not complete"),
                            static_cast<int>(FrameFilterProxy::StatusFilter::BoxesNotComplete));
    m_statusFilter->addItem(tr("Text to review"),
                            static_cast<int>(FrameFilterProxy::StatusFilter::TextToReview));
    m_statusFilter->addItem(tr("Left out of exports"), static_cast<int>(FrameFilterProxy::StatusFilter::LeftOut));
    m_classFilter->setToolTip(tr("Only frames showing a shape of this class"));

    auto *filters = new QHBoxLayout;
    filters->setContentsMargins(0, 0, 0, 0);
    filters->addWidget(m_statusFilter, 1);
    filters->addWidget(m_classFilter, 1);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(m_nameFilter);
    layout->addLayout(filters);
    layout->addWidget(m_list, 1);

    connect(m_nameFilter, &QLineEdit::textChanged, m_proxy, &FrameFilterProxy::setNameFilter);
    connect(m_statusFilter, &QComboBox::currentIndexChanged, this, [this] {
        m_proxy->setStatusFilter(
            static_cast<FrameFilterProxy::StatusFilter>(m_statusFilter->currentData().toInt()));
    });
    connect(m_classFilter, &QComboBox::currentIndexChanged, this, [this] {
        m_proxy->setClassFilter(m_classFilter->currentData().toInt());
    });
    connect(m_list, &QListView::clicked, this, [this](const QModelIndex &index) {
        const int frame = frameAt(index);
        if (frame >= 0)
            emit frameActivated(frame);
    });
    // The keys as well: the arrows go from image to image, and Enter to the one that is marked.
    const auto go = [this](const QModelIndex &index) {
        const int frame = frameAt(index);
        if (frame >= 0 && frame != m_model->currentFrame())
            emit frameActivated(frame);
    };
    static_cast<FrameList *>(m_list)->movedByKeys = go;
    connect(m_list, &QListView::activated, this, go);
    connect(m_list, &QListView::customContextMenuRequested, this, [this](const QPoint &pos) {
        const int frame = frameAt(m_list->indexAt(pos));
        if (frame >= 0)
            emit contextMenuRequested(frame, m_list->viewport()->mapToGlobal(pos));
    });

    // A filter that hides the current frame drops its highlight; put it back
    // when the frame is listed again.
    connect(m_proxy, &QAbstractItemModel::rowsInserted, this, [this] {
        const QModelIndex current =
            m_proxy->mapFromSource(m_model->index(m_model->currentFrame()));
        if (current.isValid() && m_list->currentIndex() != current)
            m_list->setCurrentIndex(current);
    });

    refreshClasses();
}

int FrameListPanel::frameAt(const QModelIndex &proxyIndex) const
{
    if (!proxyIndex.isValid())
        return -1;
    return m_proxy->mapToSource(proxyIndex).row();
}

void FrameListPanel::showOnly(const QList<int> &frames, const QString &title)
{
    m_proxy->setListed(QSet<int>(frames.cbegin(), frames.cend()));
    const int listed = static_cast<int>(FrameFilterProxy::StatusFilter::Listed);
    const QString text = tr("%1 (%2)").arg(title).arg(frames.size());
    int index = m_statusFilter->findData(listed);
    if (index < 0) {
        m_statusFilter->addItem(text, listed);
        index = m_statusFilter->count() - 1;
    } else {
        m_statusFilter->setItemText(index, text);
    }
    m_nameFilter->clear();
    m_classFilter->setCurrentIndex(0);
    m_statusFilter->setCurrentIndex(index);
}

void FrameListPanel::resetSource()
{
    // A list of frames of the source before means nothing now.
    const int listed = m_statusFilter->findData(static_cast<int>(FrameFilterProxy::StatusFilter::Listed));
    if (listed >= 0) {
        if (m_statusFilter->currentIndex() == listed)
            m_statusFilter->setCurrentIndex(0);
        m_statusFilter->removeItem(listed);
    }
    m_model->reset();
    refreshClasses();
}

void FrameListPanel::frameChanged(int frame)
{
    m_model->frameChanged(frame);
}

void FrameListPanel::allFramesChanged()
{
    m_model->allChanged();
}

void FrameListPanel::refreshClasses()
{
    const int selected = m_classFilter->currentData().isValid() ? m_classFilter->currentData().toInt()
                                                                 : -1;
    const QSignalBlocker blocker(m_classFilter);
    m_classFilter->clear();
    m_classFilter->addItem(tr("Any class"), -1);
    if (m_project) {
        for (const LabelClass &label : m_project->labelSchema().classes())
            m_classFilter->addItem(label.name, label.id);
        for (const LabelClass &one : m_project->imageClasses().schema.classes())
            m_classFilter->addItem(tr("Image: %1").arg(one.name), FrameListModel::kImageClasses + one.id);
    }
    const int index = m_classFilter->findData(selected);
    m_classFilter->setCurrentIndex(index >= 0 ? index : 0);
    if (index < 0 && selected >= 0)
        m_proxy->setClassFilter(-1);   // the class it filtered by is gone
}

int FrameListPanel::shownFrameFrom(int frame, int step) const
{
    const int count = m_model->rowCount();
    for (int next = frame + (step > 0 ? 1 : -1); next >= 0 && next < count; next += step > 0 ? 1 : -1) {
        if (m_proxy->mapFromSource(m_model->index(next)).isValid())
            return next;
    }
    return -1;
}

void FrameListPanel::setCurrentFrame(int frame)
{
    m_model->setCurrentFrame(frame);
    const QModelIndex proxyIndex = m_proxy->mapFromSource(m_model->index(frame));
    if (proxyIndex.isValid()) {
        m_list->setCurrentIndex(proxyIndex);
        m_list->scrollTo(proxyIndex);
    } else {
        m_list->clearSelection();
    }
}
