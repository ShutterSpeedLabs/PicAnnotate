#ifndef FIELDTABLE_H
#define FIELDTABLE_H

#include "../core/labelclass.h"

#include <QWidget>

class QTableWidget;

// The list of fields that the objects of a class, or whole images, have: name, kind,
// choices. Where it is edited: in the class dialog and in the one for images.
class FieldTable : public QWidget
{
    Q_OBJECT
public:
    // `ofObjects`: on a track a field may change.
    explicit FieldTable(bool ofObjects, QWidget *parent = nullptr);

    void setFields(const QVector<ClassField> &fields);
    QVector<ClassField> fields() const;
    // Why it cannot be accepted yet; empty when it can.
    QString problem() const;

signals:
    void changed();

private:
    void addRow(const ClassField &field, bool existing);

    bool m_ofObjects;
    QTableWidget *m_table;
};

#endif // FIELDTABLE_H
