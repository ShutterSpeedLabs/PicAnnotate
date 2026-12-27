#ifndef LABELPANEL_H
#define LABELPANEL_H

#include <QSet>
#include <QWidget>

#include "../core/labelschema.h"

class QListWidget;
class QListWidgetItem;
class QPushButton;

class LabelPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LabelPanel(QWidget *parent = nullptr);

    void setLabelSchema(LabelSchema *schema);
    void refresh();

    int currentLabelId() const;

    // Makes the class with this id the current one (and emits
    // currentLabelChanged). Unknown ids are ignored.
    void setCurrentLabelId(int id) { selectClass(id); }

    // Classes whose checkbox is cleared: the canvas does not draw them.
    QSet<int> hiddenClassIds() const { return m_hiddenClassIds; }
    // For another project: its classes may have the same ids.
    void showAllClasses() { m_hiddenClassIds.clear(); }

signals:
    // A class was added.
    void labelsChanged();
    // An edit is a request as well: it goes through the undo stack.
    void editClassRequested(const LabelClass &wanted);
    void hiddenClassesChanged(const QSet<int> &hiddenIds);
    void currentLabelChanged(int labelId);

    // Removal is a request, not something this panel performs. Deleting a class
    // also deletes every shape and track using it, which has to be confirmed and
    // has to go through the undo stack.
    void removeClassRequested(int labelId);

private slots:
    void onAddClicked();
    void onEditClicked();
    void onRemoveClicked();
    void onSelectionChanged();
    void onItemDoubleClicked(QListWidgetItem *item);

private:
    // Selects the row for `id` after a refresh, so the class just added or
    // edited stays the current one.
    void selectClass(int id);
    void updateButtonState();

    LabelSchema *m_schema = nullptr;
    QSet<int> m_hiddenClassIds;
    bool m_refreshing = false;
    QListWidget *m_listWidget;
    QPushButton *m_editButton;
    QPushButton *m_removeButton;
};

#endif // LABELPANEL_H
