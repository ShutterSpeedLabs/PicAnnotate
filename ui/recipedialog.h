#ifndef RECIPEDIALOG_H
#define RECIPEDIALOG_H

#include "../io/datasetrecipe.h"

#include <QDialog>
#include <QList>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;

// What an export changes: classes, the size and look of the images, parts of them, and
// further training images. Shows on some images what comes of it before anything is
// written.
class RecipeDialog : public QDialog
{
    Q_OBJECT
public:
    RecipeDialog(const Project &project, const DatasetRecipe &recipe, QWidget *parent = nullptr);

    DatasetRecipe recipe() const;

private:
    void setRecipe(const DatasetRecipe &recipe);
    void preview();
    void otherImages();
    void updateState();

    const Project &m_project;
    QList<int> m_labelled;
    QList<int> m_shown;
    quint32 m_seed = 1;
    bool m_shownGrey = false;       // all of the images that are shown

    QTableWidget *m_classes;
    QComboBox *m_fit;
    QSpinBox *m_width;
    QSpinBox *m_height;
    QSpinBox *m_columns;
    QSpinBox *m_rows;
    QSpinBox *m_overlap;
    QCheckBox *m_empty;
    QCheckBox *m_grey;
    QCheckBox *m_even;
    QSpinBox *m_copies;
    QCheckBox *m_mirror;
    QCheckBox *m_upsideDown;
    QCheckBox *m_quarter;
    QSpinBox *m_turn;
    QSpinBox *m_shear;
    QSpinBox *m_crop;
    QSpinBox *m_brightness;
    QSpinBox *m_contrast;
    QSpinBox *m_colour;
    QDoubleSpinBox *m_blur;
    QSpinBox *m_noise;
    QSpinBox *m_holes;
    QSpinBox *m_mosaic;
    QSpinBox *m_least;
    QListWidget *m_pictures;
    QLabel *m_summary;
    QTimer *m_later;
};

#endif // RECIPEDIALOG_H
