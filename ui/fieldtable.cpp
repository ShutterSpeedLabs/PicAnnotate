#include "fieldtable.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {
enum Column { Name, Kind, Choices, Changes, OnlyWhen, Columns };
}

FieldTable::FieldTable(bool ofObjects, QWidget *parent)
    : QWidget(parent)
    , m_ofObjects(ofObjects)
    , m_table(new QTableWidget(0, Columns, this))
{
    m_table->setObjectName(QStringLiteral("classFields"));
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Kind"), tr("Choices"), tr("Changes"), tr("Only when")});
    m_table->horizontalHeaderItem(Choices)->setToolTip(tr("With commas between, such as: red, blue, white"));
    m_table->horizontalHeaderItem(Changes)->setToolTip(tr("In a video it may change on one object, such as \"braking\". What does not "
                                                          "change is said once for the whole track."));
    m_table->horizontalHeaderItem(OnlyWhen)->setToolTip(tr("Asked for only when another field has a value, such as: plate visible = yes. "
                                                           "Leave it empty to ask always."));
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(Choices, QHeaderView::Stretch);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setMinimumHeight(110);
    m_table->setMinimumWidth(540);
    m_table->setColumnWidth(Name, 110);
    m_table->setColumnWidth(Kind, 105);
    m_table->setColumnWidth(Changes, 75);
    m_table->setColumnWidth(OnlyWhen, 130);
    m_table->setColumnHidden(Changes, !ofObjects);
    m_table->verticalHeader()->setDefaultSectionSize(30);
    auto *add = new QPushButton(tr("Add Field"), this);
    auto *remove = new QPushButton(tr("Remove Field"), this);
    add->setObjectName(QStringLiteral("addField"));
    add->setAutoDefault(false);
    remove->setAutoDefault(false);
    remove->setToolTip(ofObjects ? tr("Values that shapes have already stay in the project.") : tr("Values that images have already stay in the project."));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(add);
    buttons->addWidget(remove);
    buttons->addStretch();
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_table);
    layout->addLayout(buttons);
    connect(add, &QPushButton::clicked, this, [this] {
        addRow(ClassField(), false);
        m_table->editItem(m_table->item(m_table->rowCount() - 1, Name));
        emit changed();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        m_table->removeRow(m_table->currentRow());
        emit changed();
    });
    connect(m_table, &QTableWidget::itemChanged, this, &FieldTable::changed);
}

void FieldTable::addRow(const ClassField &field, bool existing)
{
    const QSignalBlocker blocker(m_table);
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    auto *name = new QTableWidgetItem(field.name);
    if (existing) {
        // There are values under this name.
        name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        name->setToolTip(tr("The name of a field stays. Add another field for another name."));
    }
    m_table->setItem(row, Name, name);
    auto *kind = new QComboBox(m_table);
    kind->addItem(tr("Choice"), int(ClassField::Kind::Choice));
    kind->addItem(tr("Yes or no"), int(ClassField::Kind::YesNo));
    kind->addItem(tr("Number"), int(ClassField::Kind::Number));
    kind->addItem(tr("Text"), int(ClassField::Kind::Text));
    kind->setCurrentIndex(kind->findData(int(field.kind)));
    m_table->setCellWidget(row, Kind, kind);
    auto *choices = new QTableWidgetItem(field.choices.join(QStringLiteral(", ")));
    m_table->setItem(row, Choices, choices);
    auto *changes = new QTableWidgetItem;
    changes->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    changes->setCheckState(field.mayChange ? Qt::Checked : Qt::Unchecked);
    m_table->setItem(row, Changes, changes);
    m_table->setItem(row, OnlyWhen, new QTableWidgetItem(field.onlyWhen));
    const auto showKind = [this, kind, choices] {
        const QSignalBlocker quiet(m_table);
        const bool isChoice = kind->currentData().toInt() == int(ClassField::Kind::Choice);
        choices->setFlags(isChoice ? Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable : Qt::ItemIsSelectable);
    };
    showKind();
    connect(kind, &QComboBox::currentIndexChanged, this, [this, showKind] {
        showKind();
        emit changed();
    });
}

void FieldTable::setFields(const QVector<ClassField> &fields)
{
    m_table->setRowCount(0);
    for (const ClassField &field : fields)
        addRow(field, true);
}

QVector<ClassField> FieldTable::fields() const
{
    QVector<ClassField> fields;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        ClassField field;
        field.name = m_table->item(row, Name)->text().simplified();
        field.kind = ClassField::Kind(qobject_cast<QComboBox *>(m_table->cellWidget(row, Kind))->currentData().toInt());
        if (field.kind == ClassField::Kind::Choice) {
            for (const QString &choice : m_table->item(row, Choices)->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                if (!choice.simplified().isEmpty() && !field.choices.contains(choice.simplified(), Qt::CaseInsensitive))
                    field.choices.append(choice.simplified());
            }
        }
        field.mayChange = m_ofObjects && m_table->item(row, Changes)->checkState() == Qt::Checked;
        field.onlyWhen = m_table->item(row, OnlyWhen)->text().simplified();
        fields.append(field);
    }
    return fields;
}

QString FieldTable::problem() const
{
    const QVector<ClassField> all = fields();
    QStringList names;
    for (const ClassField &field : all) {
        if (field.name.isEmpty())
            return tr("A field has no name yet.");
        if (!ClassField::isGoodName(field.name))
            return tr("A field cannot be called \"%1\": shapes use that name for something else.").arg(field.name);
        if (names.contains(field.name, Qt::CaseInsensitive))
            return tr("There are two fields called \"%1\".").arg(field.name);
        if (field.kind == ClassField::Kind::Choice && field.choices.size() < 2)
            return tr("Write at least two choices for \"%1\", with a comma between.").arg(field.name);
        names.append(field.name);
    }
    for (const ClassField &field : all) {
        if (field.onlyWhen.isEmpty())
            continue;
        QString other, value;
        if (!ClassField::readCondition(field.onlyWhen, &other, &value))
            return tr("\"Only when\" of \"%1\" is written like this: other field = value").arg(field.name);
        const auto found = std::find_if(all.begin(), all.end(), [&](const ClassField &one) { return one.name.compare(other, Qt::CaseInsensitive) == 0; });
        if (found == all.end() || found->name == field.name)
            return tr("\"%1\" depends on a field \"%2\" that is not there.").arg(field.name, other);
        if (!found->accepted(value).isValid())
            return tr("\"%1\" can never be \"%2\", so \"%3\" would never be asked for.").arg(found->name, value, field.name);
    }
    return QString();
}
