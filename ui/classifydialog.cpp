#include "classifydialog.h"

#include "../core/project.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

ClassifyDialog::ClassifyDialog(const Project &project, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_where(new QComboBox(this))
    , m_sure(new QDoubleSpinBox(this))
    , m_run(new QPushButton(tr("Run"), this))
    , m_table(new QTableWidget(0, 3, this))
    , m_take(new QPushButton(tr("Give These Classes"), this))
    , m_note(new QLabel(this))
{
    setWindowTitle(tr("Classes of Images"));
    setObjectName(QStringLiteral("classifyDialog"));
    auto *intro = new QLabel(tr("The model you trained says what class each image is. Look at some before you take them over."), this);
    intro->setWordWrap(true);
    m_where->setObjectName(QStringLiteral("classifyWhere"));
    m_sure->setObjectName(QStringLiteral("classifySure"));
    m_run->setObjectName(QStringLiteral("classifyRun"));
    m_table->setObjectName(QStringLiteral("classifyTable"));
    m_take->setObjectName(QStringLiteral("classifyTake"));
    m_note->setObjectName(QStringLiteral("classifyNote"));
    m_where->addItem(tr("Images without a class"), WithoutClass);
    m_where->addItem(tr("All images"), AllImages);
    m_where->addItem(tr("This image"), ThisImage);
    m_sure->setRange(0.05, 0.99);
    m_sure->setSingleStep(0.05);
    m_sure->setValue(project.imageClasses().onlyOne ? 0.7 : 0.5);
    m_sure->setToolTip(tr("Images that the model is less sure of get no class"));
    m_table->setHorizontalHeaderLabels({tr("Class"), tr("Images"), tr("Agree with yours")});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setToolTip(tr("Double-click a class to see its images"));
    m_note->setWordWrap(true);
    m_note->setMinimumHeight(2 * m_note->fontMetrics().lineSpacing() + 2);

    auto *top = new QHBoxLayout;
    top->addWidget(m_where, 1);
    top->addWidget(new QLabel(tr("Sure from:"), this));
    top->addWidget(m_sure);
    top->addWidget(m_run);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(m_take);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(top);
    layout->addWidget(m_table, 1);
    layout->addWidget(m_note);
    layout->addLayout(buttons);
    resize(460, 420);

    connect(m_run, &QPushButton::clicked, this, &ClassifyDialog::runRequested);
    connect(m_sure, &QDoubleSpinBox::valueChanged, this, &ClassifyDialog::fill);
    connect(m_take, &QPushButton::clicked, this, [this] { emit takeRequested(chosen()); });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        const QString name = m_table->item(row, 0)->data(Qt::UserRole).toString();
        QVector<int> frames;
        QHash<int, QString> notes;
        const QHash<int, QStringList> wanted = chosen();
        // The least sure first: there the mistakes are.
        QVector<QPair<float, int>> sorted;
        for (const ImageClassRun::Answer &answer : std::as_const(m_answers)) {
            const bool gets = name.isEmpty() ? wanted.value(answer.frame).isEmpty() : wanted.value(answer.frame).contains(name);
            if (!gets)
                continue;
            float share = answer.classes.isEmpty() ? 0.0f : answer.classes.first().second;
            for (const auto &[one, value] : answer.classes) {
                if (one == name)
                    share = value;
            }
            sorted.append({share, answer.frame});
            notes.insert(answer.frame, answer.classes.isEmpty() ? QString() : QStringLiteral("%1 %2").arg(name.isEmpty() ? answer.classes.first().first : name).arg(double(share), 0, 'f', 2));
        }
        std::sort(sorted.begin(), sorted.end());
        for (const auto &one : std::as_const(sorted))
            frames.append(one.second);
        emit lookRequested(frames, name.isEmpty() ? tr("not sure enough") : tr("%1, says the model").arg(name), notes);
    });
    fill();
}

ClassifyDialog::Where ClassifyDialog::where() const
{
    return Where(m_where->currentData().toInt());
}

void ClassifyDialog::setNote(const QString &text)
{
    m_note->setText(text);
}

void ClassifyDialog::setAnswers(const QVector<ImageClassRun::Answer> &answers)
{
    m_answers = answers;
    fill();
}

QHash<int, QStringList> ClassifyDialog::chosen() const
{
    QHash<int, QStringList> out;
    const bool one = m_project.imageClasses().onlyOne;
    for (const ImageClassRun::Answer &answer : m_answers) {
        QStringList names;
        for (const auto &[name, share] : answer.classes) {
            if (double(share) >= m_sure->value() && !(one && !names.isEmpty()))
                names << name;
        }
        if (!names.isEmpty())
            out.insert(answer.frame, names);
    }
    return out;
}

void ClassifyDialog::fill()
{
    const QHash<int, QStringList> wanted = chosen();
    const LabelSchema &schema = m_project.imageClasses().schema;
    QMap<QString, int> counts, known, same;
    for (auto it = wanted.constBegin(); it != wanted.constEnd(); ++it) {
        const QVector<int> have = m_project.annotationsAt(it.key()).imageClasses();
        for (const QString &name : it.value()) {
            ++counts[name];
            if (have.isEmpty())
                continue;
            ++known[name];
            const LabelClass *label = schema.findClassByAnyName(name);
            same[name] += label && have.contains(label->id) ? 1 : 0;
        }
    }
    m_table->setRowCount(0);
    const auto row = [this](const QString &name, const QString &shown, int count, const QString &agree) {
        const int at = m_table->rowCount();
        m_table->insertRow(at);
        auto *first = new QTableWidgetItem(shown);
        first->setData(Qt::UserRole, name);
        m_table->setItem(at, 0, first);
        m_table->setItem(at, 1, new QTableWidgetItem(QString::number(count)));
        m_table->setItem(at, 2, new QTableWidgetItem(agree));
    };
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it) {
        const int n = known.value(it.key());
        row(it.key(), it.key(), it.value(), n > 0 ? tr("%1 of %2").arg(same.value(it.key())).arg(n) : QString());
    }
    if (const int unsure = int(m_answers.size() - wanted.size()); unsure > 0)
        row(QString(), tr("(not sure enough)"), unsure, QString());
    m_take->setEnabled(!wanted.isEmpty());
}
