#include "shapetablepanel.h"

#include "actionregistry.h"

#include "../core/labelschema.h"

#include <QHeaderView>
#include <QItemSelectionModel>
#include <QPainter>
#include <QPixmap>
#include <QTableView>
#include <QVBoxLayout>

namespace {

QIcon swatch(const QColor &color)
{
    QPixmap pixmap(12, 12);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(0.5, 0.5, 11, 11), 3, 3);
    return QIcon(pixmap);
}

QString typeText(ShapeType type)
{
    switch (type) {
    case ShapeType::Rect:
        return QObject::tr("Box");
    case ShapeType::Polygon:
        return QObject::tr("Polygon");
    case ShapeType::Polyline:
        return QObject::tr("Polyline");
    case ShapeType::Keypoint:
        return QObject::tr("Keypoint");
    case ShapeType::Skeleton:
        return QObject::tr("Skeleton");
    case ShapeType::Ellipse:
        return QObject::tr("Ellipse");
    }
    return QObject::tr("Shape");
}

QString sourceText(const AnnoShape &shape)
{
    switch (shape.source()) {
    case ShapeSource::Manual:
        return shape.trackId() >= 0 ? QObject::tr("Keyframe") : QObject::tr("Manual");
    case ShapeSource::Tracked:
        return QObject::tr("Tracked");
    case ShapeSource::Interpolated:
        return QObject::tr("Interpolated");
    case ShapeSource::Predicted:
        return QObject::tr("Model");
    }
    return QString();
}

} // namespace

void ShapeTableModel::setRows(const QVector<Row> &rows)
{
    // Same shapes in the same order: update in place, so the view keeps its
    // selection and scroll position through an edit.
    bool sameShapes = rows.size() == m_rows.size();
    for (int i = 0; sameShapes && i < rows.size(); ++i)
        sameShapes = rows.at(i).shape.id() == m_rows.at(i).shape.id();

    if (sameShapes) {
        m_rows = rows;
        if (!m_rows.isEmpty())
            emit dataChanged(index(0, 0), index(m_rows.size() - 1, ColumnCount - 1));
        return;
    }
    beginResetModel();
    m_rows = rows;
    endResetModel();
}

int ShapeTableModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

int ShapeTableModel::columnCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant ShapeTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal)
        return QVariant();
    if (role == Qt::DisplayRole) {
        switch (section) {
        case ClassColumn:
            return tr("Class");
        case TypeColumn:
            return tr("Type");
        case SourceColumn:
            return tr("Source");
        case ConfidenceColumn:
            return tr("Conf.");
        case TextColumn:
            return tr("Text");
        default:
            return QString();
        }
    }
    if (role == Qt::ToolTipRole) {
        switch (section) {
        case VisibleColumn:
            return tr("Show or hide on the canvas (this session only)");
        case LockColumn:
            return tr("Locked shapes cannot be moved, reshaped or deleted (saved with the project)");
        case ConfidenceColumn:
            return tr("Model confidence, for shapes accepted from a model or SAM");
        default:
            return QVariant();
        }
    }
    return QVariant();
}

QVariant ShapeTableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return QVariant();
    const Row &row = m_rows.at(index.row());
    const AnnoShape &shape = row.shape;

    static const QIcon eye = ActionRegistry::tintedIcon(QStringLiteral("eye"), QColor(0xd7, 0xdc, 0xe3));
    static const QIcon eyeOff = ActionRegistry::tintedIcon(QStringLiteral("eye-off"), QColor(0x5b, 0x62, 0x70));
    static const QIcon lock = ActionRegistry::tintedIcon(QStringLiteral("lock"), QColor(0xf0, 0xb9, 0x5a));
    static const QIcon unlock = ActionRegistry::tintedIcon(QStringLiteral("lock-open"), QColor(0x5b, 0x62, 0x70));

    switch (index.column()) {
    case VisibleColumn:
        if (role == Qt::DecorationRole)
            return row.hidden ? eyeOff : eye;
        if (role == Qt::ToolTipRole)
            return row.hidden ? tr("Hidden — click to show") : tr("Click to hide");
        break;
    case LockColumn:
        if (role == Qt::DecorationRole)
            return shape.isLocked() ? lock : unlock;
        if (role == Qt::ToolTipRole)
            return shape.isLocked() ? tr("Locked — click to unlock") : tr("Click to lock");
        break;
    case ClassColumn:
        if (role == Qt::DisplayRole) {
            return shape.trackId() >= 0 ? QStringLiteral("%1 #%2").arg(row.className).arg(shape.trackId())
                                        : row.className;
        }
        if (role == Qt::DecorationRole)
            return swatch(row.color);
        break;
    case TypeColumn:
        if (role == Qt::DisplayRole)
            return typeText(shape.type());
        break;
    case SourceColumn:
        if (role == Qt::DisplayRole)
            return sourceText(shape);
        break;
    case ConfidenceColumn:
        if (role == Qt::DisplayRole) {
            const QVariantMap attributes = shape.attributes();
            const QVariant value = attributes.value(QLatin1String(kConfidenceAttribute),
                                                    attributes.value(QStringLiteral("clipConfidence")));
            return value.isValid() ? QString::number(value.toDouble(), 'f', 2) : QString();
        }
        if (role == Qt::TextAlignmentRole)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        break;
    case TextColumn:
        if (role == Qt::DisplayRole)
            return shape.text().text.simplified();
        if (role == Qt::ToolTipRole && !shape.text().isEmpty()) {
            return QStringLiteral("%1 [%2]: %3")
                .arg(shape.text().kind == ShapeText::Kind::Words ? tr("Words in it")
                                                                  : tr("Describes it"),
                     shape.text().language, shape.text().text);
        }
        break;
    default:
        break;
    }

    if (role == Qt::ForegroundRole && row.hidden && index.column() >= ClassColumn)
        return QColor(0x5b, 0x62, 0x70);
    return QVariant();
}

ShapeTablePanel::ShapeTablePanel(QWidget *parent)
    : QWidget(parent)
    , m_model(new ShapeTableModel(this))
    , m_view(new QTableView(this))
{
    m_view->setModel(m_model);
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setShowGrid(false);
    m_view->setWordWrap(false);
    m_view->verticalHeader()->hide();
    m_view->verticalHeader()->setDefaultSectionSize(22);
    QHeaderView *header = m_view->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ShapeTableModel::ClassColumn, QHeaderView::Stretch);
    header->setSectionResizeMode(ShapeTableModel::TextColumn, QHeaderView::Interactive);
    header->setHighlightSections(false);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_view);

    connect(m_view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        if (!m_settingSelection)
            emit selectionChanged(selectedRows());
    });
    connect(m_view, &QTableView::clicked, this, [this](const QModelIndex &index) {
        if (index.column() == ShapeTableModel::VisibleColumn)
            emit visibilityToggled(index.row());
        else if (index.column() == ShapeTableModel::LockColumn)
            emit lockToggled(index.row());
    });
    connect(m_view, &QTableView::doubleClicked, this, [this](const QModelIndex &index) {
        if (index.column() >= ShapeTableModel::ClassColumn)
            emit editRequested(index.row());
    });
}

void ShapeTablePanel::setShapes(const QVector<AnnoShape> &shapes, const LabelSchema &schema,
                                const QSet<int> &hiddenRows)
{
    QVector<ShapeTableModel::Row> rows;
    rows.reserve(shapes.size());
    for (int i = 0; i < shapes.size(); ++i) {
        ShapeTableModel::Row row;
        row.shape = shapes.at(i);
        const LabelClass *label = schema.findClass(row.shape.labelId());
        row.className = label ? label->name : tr("Unlabeled");
        row.color = label ? label->color : QColor(Qt::yellow);
        row.hidden = hiddenRows.contains(i);
        rows.append(row);
    }
    const QVector<int> selected = selectedRows();
    m_settingSelection = true;
    m_model->setRows(rows);
    m_settingSelection = false;
    // A reset drops the selection; the canvas still has it, so put it back.
    if (selectedRows() != selected)
        setSelectedRows(selected);
}

QVector<int> ShapeTablePanel::selectedRows() const
{
    QVector<int> rows;
    for (const QModelIndex &index : m_view->selectionModel()->selectedRows())
        rows.append(index.row());
    std::sort(rows.begin(), rows.end());
    return rows;
}

void ShapeTablePanel::setSelectedRows(const QVector<int> &rows)
{
    m_settingSelection = true;
    QItemSelection selection;
    for (int row : rows) {
        if (row >= 0 && row < m_model->rowCount())
            selection.select(m_model->index(row, 0), m_model->index(row, ShapeTableModel::ColumnCount - 1));
    }
    m_view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
    if (!rows.isEmpty() && rows.first() < m_model->rowCount())
        m_view->scrollTo(m_model->index(rows.first(), ShapeTableModel::ClassColumn));
    m_settingSelection = false;
}
