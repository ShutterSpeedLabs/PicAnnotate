#include "lookalikesdialog.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

LookAlikesDialog::LookAlikesDialog(const std::function<QImage(const LookAlike &)> &picture, QWidget *parent)
    : QDialog(parent)
    , m_picture(picture)
    , m_like(new QListWidget(this))
    , m_unlike(new QListWidget(this))
    , m_addLike(new QPushButton(tr("Add the Selected"), this))
    , m_addUnlike(new QPushButton(tr("Add the Selected"), this))
    , m_remove(new QPushButton(tr("Take Away"), this))
    , m_where(new QComboBox(this))
    , m_likeness(new QDoubleSpinBox(this))
    , m_find(new QPushButton(tr("Find"), this))
    , m_note(new QLabel(this))
{
    setWindowTitle(tr("Find More Like These"));
    setObjectName(QStringLiteral("lookAlikes"));
    auto *intro = new QLabel(tr("Select objects on an image to show what you look for. One large, clear example is worth more than several poor ones. "
                                "What is found waits as predictions for you to accept."), this);
    intro->setWordWrap(true);
    m_like->setObjectName(QStringLiteral("lookLike"));
    m_unlike->setObjectName(QStringLiteral("lookUnlike"));
    m_addLike->setObjectName(QStringLiteral("lookAdd"));
    m_addUnlike->setObjectName(QStringLiteral("lookAddUnlike"));
    m_remove->setObjectName(QStringLiteral("lookRemove"));
    m_where->setObjectName(QStringLiteral("lookWhere"));
    m_likeness->setObjectName(QStringLiteral("lookLikeness"));
    m_find->setObjectName(QStringLiteral("lookFind"));
    m_note->setObjectName(QStringLiteral("lookNote"));
    for (QListWidget *list : {m_like, m_unlike}) {
        list->setViewMode(QListView::IconMode);
        list->setIconSize(QSize(96, 72));
        list->setResizeMode(QListView::Adjust);
        list->setMovement(QListView::Static);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list->setMinimumHeight(118);
        connect(list, &QListWidget::itemSelectionChanged, this, &LookAlikesDialog::updateButtons);
    }
    m_unlike->setToolTip(tr("Things that look a little like it and are none: what is more like these is left out"));
    m_where->addItem(tr("on this image"), ThisImage);
    m_where->addItem(tr("on this image and the next 20"), NextImages);
    m_where->addItem(tr("on all images without labels"), WithoutLabels);
    m_where->addItem(tr("on all images"), AllImages);
    m_likeness->setRange(0.05, 0.95);
    m_likeness->setSingleStep(0.05);
    m_likeness->setValue(0.3);
    m_likeness->setToolTip(tr("1 is the example itself, 0 is what lies around it. Lower finds more, and more that is wrong."));

    const auto headed = [this](const QString &text, QPushButton *button, QListWidget *list) {
        auto *row = new QHBoxLayout;
        row->addWidget(new QLabel(QStringLiteral("<b>%1</b>").arg(text), this), 1);
        row->addWidget(button);
        auto *column = new QVBoxLayout;
        column->addLayout(row);
        column->addWidget(list);
        return column;
    };
    auto *how = new QHBoxLayout;
    how->addWidget(new QLabel(tr("Find"), this));
    how->addWidget(m_where, 1);
    how->addWidget(new QLabel(tr("alike from:"), this));
    how->addWidget(m_likeness);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_remove);
    buttons->addStretch();
    buttons->addWidget(m_find);
    m_find->setDefault(true);
    m_note->setWordWrap(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(headed(tr("Like these"), m_addLike, m_like), 3);
    layout->addLayout(headed(tr("Not like these"), m_addUnlike, m_unlike), 2);
    layout->addLayout(how);
    layout->addWidget(m_note);
    layout->addLayout(buttons);
    resize(460, 520);

    connect(m_addLike, &QPushButton::clicked, this, [this] { emit addRequested(false); });
    connect(m_addUnlike, &QPushButton::clicked, this, [this] { emit addRequested(true); });
    connect(m_find, &QPushButton::clicked, this, &LookAlikesDialog::findRequested);
    connect(m_remove, &QPushButton::clicked, this, [this] {
        QVector<LookAlike> gone;
        for (QListWidget *list : {m_like, m_unlike}) {
            for (const QListWidgetItem *item : list->selectedItems())
                gone.append(m_examples.at(item->data(Qt::UserRole).toInt()));
        }
        m_examples.removeIf([&gone](const LookAlike &one) { return gone.contains(one); });
        fill();
    });
    fill();
}

void LookAlikesDialog::add(const QVector<LookAlike> &examples)
{
    for (const LookAlike &one : examples) {
        m_examples.removeAll(one);
        m_examples.append(one);
    }
    fill();
}

LookAlikesDialog::Where LookAlikesDialog::where() const
{
    return Where(m_where->currentData().toInt());
}

double LookAlikesDialog::likeness() const
{
    return m_likeness->value();
}

void LookAlikesDialog::setNote(const QString &text)
{
    m_note->setText(text);
}

void LookAlikesDialog::setRunning(bool running)
{
    m_running = running;
    updateButtons();
}

void LookAlikesDialog::fill()
{
    m_like->clear();
    m_unlike->clear();
    for (int i = 0; i < m_examples.size(); ++i) {
        const LookAlike &one = m_examples.at(i);
        auto *item = new QListWidgetItem(QIcon(QPixmap::fromImage(m_picture(one))), one.className, one.counter ? m_unlike : m_like);
        item->setData(Qt::UserRole, i);
    }
    updateButtons();
}

void LookAlikesDialog::updateButtons()
{
    m_remove->setEnabled(!m_like->selectedItems().isEmpty() || !m_unlike->selectedItems().isEmpty());
    m_find->setEnabled(!m_running && m_like->count() > 0);
}
