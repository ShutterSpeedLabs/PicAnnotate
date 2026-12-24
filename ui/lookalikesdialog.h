#ifndef LOOKALIKESDIALOG_H
#define LOOKALIKESDIALOG_H

#include <QDialog>
#include <QImage>
#include <QRectF>
#include <QVector>

#include <functional>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;

// An object that was shown as an example, or as something that must not be taken for one.
struct LookAlike
{
    int frame = -1;
    QString shape;       // AnnoShape::ref()
    QRectF box;
    int labelId = -1;
    QString className;
    bool counter = false;
    bool operator==(const LookAlike &other) const { return frame == other.frame && shape == other.shape; }
};

// AI > Find More Like These: the selected objects are the examples, and a model finds
// others like them, here or on all images. What it finds waits as predictions.
class LookAlikesDialog : public QDialog
{
    Q_OBJECT
public:
    enum Where { ThisImage, NextImages, WithoutLabels, AllImages };

    // `picture` cuts an example out of its image.
    explicit LookAlikesDialog(const std::function<QImage(const LookAlike &)> &picture, QWidget *parent = nullptr);

    void add(const QVector<LookAlike> &examples);
    const QVector<LookAlike> &examples() const { return m_examples; }
    Where where() const;
    double likeness() const;
    void setNote(const QString &text);
    void setRunning(bool running);

signals:
    // The selected objects of the main window are wanted as examples.
    void addRequested(bool counter);
    void findRequested();

private:
    void fill();
    void updateButtons();

    std::function<QImage(const LookAlike &)> m_picture;
    QVector<LookAlike> m_examples;
    bool m_running = false;

    QListWidget *m_like;
    QListWidget *m_unlike;
    QPushButton *m_addLike;
    QPushButton *m_addUnlike;
    QPushButton *m_remove;
    QComboBox *m_where;
    QDoubleSpinBox *m_likeness;
    QPushButton *m_find;
    QLabel *m_note;
};

#endif // LOOKALIKESDIALOG_H
