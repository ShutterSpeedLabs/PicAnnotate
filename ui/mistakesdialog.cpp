#include "mistakesdialog.h"

#include "../ai/modelmanager.h"
#include "../core/project.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>

using Kind = LabelMistake::Kind;

namespace {

const char kGeometryKey[] = "ai/mistakesGeometry";
const char kByTextKey[] = "ai/mistakesByText";
constexpr int kMostListed = 2000;

QColor colourOf(Kind kind)
{
    switch (kind) {
    case Kind::Missing:      return QColor(0xE5, 0x53, 0x4B);
    case Kind::OtherClass:   return QColor(0xF0, 0xB9, 0x5A);
    case Kind::Loose:        return QColor(0x4F, 0x8C, 0xFF);
    case Kind::NothingThere: break;
    }
    return QColor(0x9A, 0xA7, 0xB4);
}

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

QString nameOf(const Project &project, int labelId)
{
    const LabelClass *label = project.labelSchema().findClass(labelId);
    return label ? label->name : QObject::tr("no class");
}

} // namespace

MistakesDialog::MistakesDialog(const Project &project, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_intro(new QLabel(this))
    , m_how(new QWidget(this))
    , m_takeAll(new QPushButton(tr("Take All Listed"), this))
    , m_by(new QComboBox(this))
    , m_sure(new QDoubleSpinBox(this))
    , m_note(new QLabel(this))
    , m_kinds(new QComboBox(this))
    , m_list(new QListWidget(this))
    , m_about(new QLabel(this))
    , m_take(new QPushButton(this))
    , m_right(new QPushButton(tr("The Label Is Right"), this))
{
    setWindowTitle(tr("Find Label Mistakes"));
    m_intro->setText(tr("A model looks at the images that you have labelled. Where it sees something else than the label "
                        "says, one of the two is wrong. The likeliest mistakes come first."));
    m_intro->setWordWrap(true);
    m_intro->setObjectName(QStringLiteral("mistakesIntro"));
    m_takeAll->setObjectName(QStringLiteral("mistakesTakeAll"));
    m_takeAll->hide();

    const ModelSpec *detector = ModelManager::instance().selectedModel(ModelTask::Detection);
    m_by->addItem(tr("The detector (%1)").arg(detector ? detector->displayName.section(QStringLiteral(" — "), 0, 0) : tr("none")),
                  int(ModelTask::Detection));
    m_by->addItem(tr("Find by text, by the names of your classes"), int(ModelTask::TextDetection));
    m_by->setObjectName(QStringLiteral("mistakesBy"));
    // A detector that knows none of the classes has nothing to say about them.
    const QSet<int> known = LabelMistakeRun::knownClasses(project, ModelTask::Detection);
    m_by->setCurrentIndex(known.isEmpty() || QSettings().value(QLatin1String(kByTextKey)).toBool() ? 1 : 0);
    m_by->setToolTip(tr("The detector knows %1 of your %2 classes. Finding by text knows them all by their names, but is slower "
                        "and less sure.").arg(known.size()).arg(project.labelSchema().classes().size()));
    m_sure->setRange(0.2, 0.95);
    m_sure->setSingleStep(0.05);
    m_sure->setObjectName(QStringLiteral("mistakesSure"));
    m_sure->setToolTip(tr("How sure the model must be to object. Lower finds more mistakes, and more that are none."));
    const auto usual = [this] { m_sure->setValue(m_by->currentIndex() == 1 ? 0.4 : 0.6); };
    usual();
    connect(m_by, &QComboBox::activated, this, [this, usual] {
        QSettings().setValue(QLatin1String(kByTextKey), m_by->currentIndex() == 1);
        usual();
    });
    auto *look = new QPushButton(tr("Look"), this);
    look->setObjectName(QStringLiteral("mistakesLook"));
    look->setDefault(true);
    connect(look, &QPushButton::clicked, this, &MistakesDialog::lookRequested);
    auto *top = new QHBoxLayout(m_how);
    top->setContentsMargins(0, 0, 0, 0);
    top->addWidget(m_by, 1);
    top->addWidget(new QLabel(tr("Sure from:"), this));
    top->addWidget(m_sure);
    top->addWidget(look);

    m_note->setWordWrap(true);
    m_kinds->setObjectName(QStringLiteral("mistakesKinds"));
    m_list->setObjectName(QStringLiteral("mistakesList"));
    m_list->setUniformItemSizes(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setTextElideMode(Qt::ElideMiddle);
    m_about->setWordWrap(true);
    m_about->setMinimumHeight(m_about->fontMetrics().lineSpacing() * 2);
    m_about->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_take->setObjectName(QStringLiteral("mistakesTake"));
    m_right->setObjectName(QStringLiteral("mistakesRight"));
    m_right->setToolTip(tr("Takes it off the list. It does not come back until you open other images."));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_take, 1);
    buttons->addWidget(m_right, 1);
    buttons->addWidget(m_takeAll);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_intro);
    layout->addWidget(m_how);
    layout->addWidget(m_note);
    layout->addWidget(m_kinds);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_about);
    layout->addLayout(buttons);
    resize(520, 560);

    connect(m_kinds, &QComboBox::activated, this, &MistakesDialog::fill);
    connect(m_list, &QListWidget::currentItemChanged, this, [this] {
        refresh();
        if (const LabelMistake *one = current())
            emit mistakeSelected(*one);
    });
    connect(m_list, &QListWidget::itemClicked, this, [this] {
        if (const LabelMistake *one = current())
            emit mistakeSelected(*one);
    });
    connect(m_take, &QPushButton::clicked, this, [this] {
        if (const LabelMistake *one = current())
            emit takeRequested(LabelMistake(*one));
    });
    connect(m_right, &QPushButton::clicked, this, [this] {
        if (const LabelMistake *one = current())
            emit rightRequested(LabelMistake(*one));
    });
    connect(m_takeAll, &QPushButton::clicked, this, [this] {
        QVector<LabelMistake> listed;
        for (int i = 0; i < m_list->count(); ++i)
            listed.append(m_mistakes.at(m_list->item(i)->data(Qt::UserRole).toInt()));
        if (!listed.isEmpty())
            emit takeAllRequested(listed);
    });
    setMistakes({}, {});
    m_looked = false;
    const int frames = int(LabelMistakeRun::labelledFrames(project).size());
    setNote(frames > 0 ? tr("%n labelled image(s) will be looked at.", nullptr, frames)
                       : tr("There are no labels yet."));
    look->setEnabled(frames > 0);
}

LabelMistakeRun::Settings MistakesDialog::settings() const
{
    LabelMistakeRun::Settings settings;
    settings.task = ModelTask(m_by->currentData().toInt());
    settings.options.sure = float(m_sure->value());
    return settings;
}

void MistakesDialog::setNote(const QString &text)
{
    m_note->setText(text);
}

QString MistakesDialog::describe(const LabelMistake &mistake, const Project &project)
{
    const QString name = mistake.labelId < 0 && !mistake.found.modelClassName.isEmpty() ? mistake.found.modelClassName : nameOf(project, mistake.labelId);
    const bool compared = !mistake.theirs.points().isEmpty();
    switch (mistake.kind) {
    case Kind::Missing:
        return compared ? tr("%1, only in the other labels").arg(name) : tr("%1 without a label").arg(name);
    case Kind::OtherClass:
        return compared ? tr("%1 or %2").arg(name, mistake.found.modelClassName) : tr("%1, or is it %2?").arg(name, mistake.found.modelClassName);
    case Kind::Loose:
        return tr("%1: the box does not fit").arg(name);
    case Kind::NothingThere:
        break;
    }
    return tr("%1: nothing seen there").arg(name);
}

void MistakesDialog::setMistakes(const QVector<LabelMistake> &mistakes, const QSet<QString> &right)
{
    m_mistakes.clear();
    m_rightOnes = 0;
    for (const LabelMistake &one : mistakes) {
        if (right.contains(one.key()))
            ++m_rightOnes;
        else
            m_mistakes.append(one);
    }
    m_looked = true;
    const QVariant before = m_kinds->currentData();
    m_kinds->clear();
    m_kinds->addItem(tr("All (%1)").arg(m_mistakes.size()), -1);
    const auto add = [this](Kind kind, const QString &text) {
        const auto count = std::count_if(m_mistakes.cbegin(), m_mistakes.cend(), [kind](const LabelMistake &m) { return m.kind == kind; });
        if (count > 0)
            m_kinds->addItem(dot(colourOf(kind)), text.arg(count), int(kind));
    };
    add(Kind::Missing, tr("Objects without a label (%1)"));
    add(Kind::OtherClass, tr("Another class (%1)"));
    add(Kind::Loose, tr("Boxes that do not fit (%1)"));
    add(Kind::NothingThere, m_comparing ? tr("Only in my labels (%1)") : tr("Labels where nothing is seen (%1)"));
    m_kinds->setCurrentIndex(std::max(0, m_kinds->findData(before)));
    if (m_mistakes.isEmpty() && m_comparing)
        setNote(tr("There is no difference left."));
    else if (m_mistakes.isEmpty())
        setNote(m_rightOnes > 0 ? tr("Nothing new: you found %n place(s) right before.", nullptr, m_rightOnes)
                                : tr("The model agrees with your labels."));
    else
        setNote(QString());
    fill();
}

void MistakesDialog::fill()
{
    const int wanted = m_kinds->currentData().toInt();
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (int i = 0; i < m_mistakes.size() && m_list->count() < kMostListed; ++i) {
            const LabelMistake &one = m_mistakes.at(i);
            if (wanted >= 0 && int(one.kind) != wanted)
                continue;
            auto *item = new QListWidgetItem(dot(colourOf(one.kind)),
                                             QStringLiteral("%1  ·  %2").arg(describe(one, m_project), m_project.frameLabel(one.frame)),
                                             m_list);
            item->setData(Qt::UserRole, i);
        }
        m_list->setCurrentRow(-1);
    }
    refresh();
}

const LabelMistake *MistakesDialog::current() const
{
    const QListWidgetItem *item = m_list->currentItem();
    const int index = item ? item->data(Qt::UserRole).toInt() : -1;
    return index >= 0 && index < m_mistakes.size() ? &m_mistakes.at(index) : nullptr;
}

void MistakesDialog::refresh()
{
    const LabelMistake *one = current();
    m_take->setEnabled(one);
    m_right->setEnabled(one);
    m_take->setText(tr("Correct It"));
    m_take->setToolTip(QString());
    m_right->setText(one && one->kind == Kind::Missing ? tr("There Is None") : tr("The Label Is Right"));
    if (!one) {
        m_about->setText(m_mistakes.isEmpty() ? QString() : tr("Click one to see it on its image."));
        return;
    }
    if (m_comparing) {
        const bool onTrack = one->shape.startsWith(QLatin1String("track:"));
        const QString mine = nameOf(m_project, one->labelId);
        m_take->setText(tr("Take Theirs"));
        m_right->setText(tr("Keep Mine"));
        switch (one->kind) {
        case Kind::Missing:
            m_about->setText(tr("The other labels have %1 here, and yours have nothing.").arg(one->found.modelClassName));
            break;
        case Kind::OtherClass:
            m_about->setText(tr("You say %1, the other labels say %2.").arg(mine, one->found.modelClassName)
                             + (onTrack ? QLatin1Char(' ') + tr("Taking it changes the whole track.") : QString()));
            break;
        case Kind::Loose:
            m_about->setText(tr("Both say %1, but the box of the other, drawn dashed, is another one.").arg(mine));
            break;
        case Kind::NothingThere:
            m_about->setText(tr("Only you have %1 here. Taking theirs deletes it.").arg(mine));
            if (onTrack) {
                m_take->setEnabled(false);
                m_take->setToolTip(tr("It belongs to a track: end the track or mark a gap in the Tracking panel."));
            }
            break;
        }
        return;
    }
    const QString name = nameOf(m_project, one->labelId);
    const QString sure = tr("The model is %1% sure.").arg(qRound(one->found.score * 100.0));
    const bool onTrack = one->shape.startsWith(QLatin1String("track:"));
    switch (one->kind) {
    case Kind::Missing:
        m_about->setText(tr("The model sees %1 here, and there is no label.").arg(name) + QLatin1Char(' ') + sure);
        m_take->setText(tr("Add the Label"));
        break;
    case Kind::OtherClass:
        m_about->setText(tr("The label says %1; the model sees %2.").arg(name, one->found.modelClassName) + QLatin1Char(' ') + sure);
        m_take->setText(tr("Make It %1").arg(one->found.modelClassName));
        if (onTrack)
            m_take->setToolTip(tr("Changes the class of the whole track."));
        break;
    case Kind::Loose:
        m_about->setText(tr("The model's box, drawn dashed, is another one.") + QLatin1Char(' ') + sure);
        m_take->setText(tr("Take the Model's"));
        break;
    case Kind::NothingThere:
        m_about->setText(tr("The model sees no %1 here. Small and hidden objects are often missed by models.").arg(name));
        m_take->setText(tr("Delete the Label"));
        if (onTrack) {
            m_take->setEnabled(false);
            m_take->setToolTip(tr("It belongs to a track: end the track or mark a gap in the Tracking panel."));
        }
        break;
    }
}

QString MistakesDialog::summaryOf(const LabelComparison::Result &r)
{
    if (r.images == 0)
        return tr("No image is labelled in both, so there is nothing to compare.");
    QString text = tr("%n image(s) labelled in both, %1 of them the same.", nullptr, r.images).arg(r.same)
                   + (r.onlyOne > 0 ? QLatin1Char(' ') + tr("%n more only in one of the two.", nullptr, r.onlyOne) : QString())
                   + QStringLiteral("<br>") + tr("The two agree on <b>%1 %</b> of the objects; boxes of the same object cover each other by %2 %. "
                                                 "Cohen's kappa of the classes: <b>%3</b> (1 is perfect, 0 is chance).")
                         .arg(100.0 * r.agreement, 0, 'f', 1).arg(100.0 * r.fits, 0, 'f', 1).arg(r.kappa, 0, 'f', 2);
    text += QStringLiteral("<table cellspacing=6><tr><td></td>");
    for (const QString &head : {tr("both"), tr("only mine"), tr("only theirs"), tr("other class"), tr("agreement")})
        text += QStringLiteral("<td align=right><span style='color:#9aa3af'>%1</span></td>").arg(head);
    text += QStringLiteral("</tr>");
    for (const LabelComparison::ClassAgreement &one : r.classes.mid(0, 8)) {
        text += QStringLiteral("<tr><td>%1</td><td align=right>%2</td><td align=right>%3</td><td align=right>%4</td><td align=right>%5</td><td align=right>%6 %</td></tr>")
                    .arg(one.name.toHtmlEscaped()).arg(one.both).arg(one.onlyMine).arg(one.onlyTheirs).arg(one.otherClass)
                    .arg(100.0 * one.agreement(), 0, 'f', 0);
    }
    text += QStringLiteral("</table>");
    if (r.classes.size() > 8)
        text += tr("and %n more class(es)", nullptr, int(r.classes.size()) - 8);
    return text;
}

void MistakesDialog::setComparison(const LabelComparison::Result &result, const QString &name)
{
    m_comparing = true;
    setWindowTitle(tr("Differences from %1").arg(name));
    m_intro->setText(summaryOf(result));
    m_how->hide();
    m_takeAll->show();
    setMistakes(result.differences, {});
}

void MistakesDialog::removeCurrent()
{
    const QListWidgetItem *item = m_list->currentItem();
    if (!item)
        return;
    const int index = item->data(Qt::UserRole).toInt();
    const int row = m_list->currentRow();
    m_mistakes.removeAt(index);
    {
        const QSignalBlocker blocker(m_list);
        delete m_list->takeItem(row);
        for (int i = 0; i < m_list->count(); ++i) {
            const int other = m_list->item(i)->data(Qt::UserRole).toInt();
            if (other > index)
                m_list->item(i)->setData(Qt::UserRole, other - 1);
        }
        m_list->setCurrentRow(-1);
    }
    // The counts in the list of kinds are those of the run; what is left is said here.
    setNote(m_mistakes.isEmpty() ? tr("That was the last one.") : tr("%n left.", nullptr, int(m_mistakes.size())));
    if (m_list->count() > 0)
        m_list->setCurrentRow(std::min(row, m_list->count() - 1));
    else
        refresh();
}

void MistakesDialog::removeListed()
{
    QSet<int> gone;
    for (int i = 0; i < m_list->count(); ++i)
        gone.insert(m_list->item(i)->data(Qt::UserRole).toInt());
    QVector<LabelMistake> left;
    for (int i = 0; i < m_mistakes.size(); ++i) {
        if (!gone.contains(i))
            left.append(m_mistakes.at(i));
    }
    setMistakes(left, {});
}

// At the right edge, as the dataset check: the middle is where the image is.
void MistakesDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (m_placed || event->spontaneous())
        return;
    m_placed = true;
    if (restoreGeometry(QSettings().value(QLatin1String(kGeometryKey)).toByteArray()))
        return;
    const QRect screen = this->screen()->availableGeometry();
    const QRect area = parentWidget() ? parentWidget()->window()->frameGeometry().intersected(screen) : screen;
    const QRect frame = frameGeometry();
    move(std::max(area.left(), area.right() - frame.width() + 1), std::max(area.top(), area.top() + (area.height() - frame.height()) / 2));
}

void MistakesDialog::hideEvent(QHideEvent *event)
{
    if (!event->spontaneous())
        QSettings().setValue(QLatin1String(kGeometryKey), saveGeometry());
    QDialog::hideEvent(event);
}
