#ifndef IMAGECLASSPANEL_H
#define IMAGECLASSPANEL_H

#include "../core/project.h"

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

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

signals:
    void classToggled(int classId);
    // Another list of classes. `removed` is the class taken off, or -1; images
    // that have it lose it.
    void classesEdited(const ImageClassSet &classes, int removed, const QString &undoText);

private:
    void addClass();
    void renameClass();
    void removeClass();
    void recolorClass();
    int selectedClass() const;

    ImageClassSet m_classes;
    bool m_updating = false;

    QListWidget *m_list;
    QLineEdit *m_name;
    QPushButton *m_add;
    QPushButton *m_rename;
    QPushButton *m_color;
    QPushButton *m_remove;
    QCheckBox *m_onlyOne;
    QLabel *m_hint;
};

#endif // IMAGECLASSPANEL_H
