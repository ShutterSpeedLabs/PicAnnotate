#ifndef CLASSPICKER_H
#define CLASSPICKER_H

#include <QDialog>
#include <QList>

#include "../core/annoshape.h"

class LabelSchema;
class QLineEdit;
class QListWidget;

// The small class list that opens at the pointer after a shape is drawn, when
// Preferences asks for it: type to filter, arrows to move, Enter to accept,
// Escape to throw the new shape away. Recently used classes come first.
class ClassPicker : public QDialog
{
    Q_OBJECT
public:
    // The chosen class id, or -1 when the user cancelled. Only classes that
    // allow `type` are offered.
    static int pick(QWidget *parent, const LabelSchema &schema, const QList<int> &recentIds,
                    ShapeType type, int currentId, const QPoint &globalPos);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    ClassPicker(QWidget *parent, const LabelSchema &schema, const QList<int> &recentIds,
                ShapeType type, int currentId);
    void applyFilter(const QString &text);
    int chosenId() const;

    QLineEdit *m_filter;
    QListWidget *m_list;
};

#endif // CLASSPICKER_H
