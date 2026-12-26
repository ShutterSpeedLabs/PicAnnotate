#ifndef IMAGECLASSPANEL_H
#define IMAGECLASSPANEL_H

#include "../core/project.h"

#include <QWidget>

class FieldsPanel;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QStringListModel;

// The "Image Classes" dock: the classes of the image as a whole, such as "night"
// or "cat", ticked for the current image, and the list of those classes itself.
//
// The panel changes nothing by itself; it says what the user wants, and the
// window does it as an undo step and shows the result here.
class ImageClassPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ImageClassPanel(QWidget *parent = nullptr);

    // The project's classes, and those of the image shown. `available` false when
    // nothing is open.
    void setContents(bool available, const ImageClassSet &classes, const QVector<int> &chosen);
    // The tags and fields of the image shown, which is number `index`; `known` are the tags
    // used in this project. What was typed for the image before is told first.
    void setSorting(int index, const FrameAnnotations &frame, const QStringList &known);

    // What is still being typed counts as entered, for the image it was typed on.
    void commitPending();
    // Nothing that is still being typed is told any more: it belongs to another project.
    void clear();

signals:
    void classToggled(int classId);
    // Another list of classes. `removed` is the class taken off, or -1; images
    // that have it lose it.
    void classesEdited(const ImageClassSet &classes, int removed, const QString &undoText);
    // `index`: the image it was entered for, which need not be the one that is shown by now.
    void tagsEdited(int index, const QStringList &tags);
    // An invalid value takes the field's value away.
    void fieldEdited(int index, const QString &field, const QVariant &value);

private:
    void addClass();
    void renameClass();
    void removeClass();
    void recolorClass();
    void editFields();
    int selectedClass() const;

    void commitTags();

    ImageClassSet m_classes;
    int m_index = -1;   // the image that the tags and fields belong to
    bool m_updating = false;

    QListWidget *m_list;
    QLineEdit *m_name;
    QPushButton *m_add;
    QPushButton *m_rename;
    QPushButton *m_color;
    QPushButton *m_remove;
    QCheckBox *m_onlyOne;
    QLabel *m_hint;
    QLineEdit *m_tags;
    QStringListModel *m_knownTags;
    FieldsPanel *m_fields;
    QPushButton *m_editFields;
};

#endif // IMAGECLASSPANEL_H
