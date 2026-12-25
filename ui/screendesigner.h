#ifndef SCREENDESIGNER_H
#define SCREENDESIGNER_H

#include "../core/screens.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QFormLayout;

// The grid on which parts are moved and made larger with the mouse.
class DesignCanvas : public QWidget
{
    Q_OBJECT
public:
    explicit DesignCanvas(Screen *screen, QWidget *parent = nullptr);
    int selected() const { return m_selected; }
    void select(int index);
    QSize sizeHint() const override { return {720, 520}; }
    QSize minimumSizeHint() const override { return {480, 300}; }

signals:
    void selectionChanged(int index);
    void changed();
    void deleteRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    int rows() const;
    QSizeF cell() const;
    QRectF place(const QRect &cells) const;
    int partAt(const QPointF &at) const;

    Screen *m_screen;
    int m_selected = -1;
    bool m_sizing = false;
    bool m_moving = false;
    QPointF m_grab;
    QRect m_before;
};

// Dataset > Screens > Design: parts on a grid, their questions and conditions.
class ScreenDesigner : public QDialog
{
    Q_OBJECT
public:
    explicit ScreenDesigner(const Screen &screen, QWidget *parent = nullptr);
    const Screen &screen() const { return m_screen; }
    // Answers that are called otherwise now: from the name at the beginning to the new one.
    QMap<QString, QString> renamed() const;

signals:
    void tryRequested(const Screen &screen);

private:
    void add(ScreenPart::Kind kind);
    void showPart();
    void takePart();
    void updateProblems();

    Screen m_screen;
    QStringList m_namesBefore;      // one for each part; empty for a new one
    DesignCanvas *m_canvas;
    QLineEdit *m_name;
    QComboBox *m_unit;
    QDoubleSpinBox *m_seconds;
    QWidget *m_properties;
    QFormLayout *m_form;
    QLabel *m_kind;
    QPlainTextEdit *m_title;
    QLineEdit *m_partName;
    QPlainTextEdit *m_options;
    QCheckBox *m_several;
    QCheckBox *m_imageClass;
    QCheckBox *m_required;
    QCheckBox *m_tools;
    QDoubleSpinBox *m_least;
    QDoubleSpinBox *m_most;
    QSpinBox *m_lines;
    QLineEdit *m_onlyWhen;
    QLabel *m_problems;
    QPushButton *m_ok;
    bool m_filling = false;
};

#endif // SCREENDESIGNER_H
