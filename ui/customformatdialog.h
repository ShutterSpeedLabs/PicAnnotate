#ifndef CUSTOMFORMATDIALOG_H
#define CUSTOMFORMATDIALOG_H

#include "../io/customformat.h"

#include <QDialog>
#include <QImage>

#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

// One image with what a format makes of its labels.
class CustomPreview : public QWidget
{
    Q_OBJECT
public:
    explicit CustomPreview(QWidget *parent = nullptr);
    void show(const QImage &image, const CustomFormats::Shown &shown);
    void clear(const QString &why);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QImage m_image;
    CustomFormats::Shown m_shown;
    QString m_why;
};

// Says how label files of an unknown kind are to be read: a table of their fields, what
// PicAnnotate thinks each one means, and beside it the images with the labels drawn on them as
// they are read now. A wrong meaning is seen at once and put right in the table.
class CustomFormatDialog : public QDialog
{
    Q_OBJECT
public:
    // `source`: the files to begin with; with a format of its own that is shown, without one is
    // suggested.
    CustomFormatDialog(std::shared_ptr<const FolderScan> scan, const DatasetSource &source, QWidget *parent = nullptr);

    // Reads some of the files. False when none can be read, after saying so.
    bool readFirst();
    // The files with their format.
    DatasetSource source() const;

private:
    void open(const std::optional<CustomFormat> &format);
    void showFields();
    void showFit();
    void showImage(int step);
    void changed();
    void setMeaning(int row, CustomFormat::Meaning meaning);

    std::shared_ptr<const FolderScan> m_scan;
    QVector<DatasetSource> m_sources;
    int m_source = 0;
    std::shared_ptr<CustomFormats::Bench> m_bench;
    CustomFormat m_format;
    QVector<CustomFormats::Shown> m_shown;
    int m_at = 0;
    bool m_filling = false;

    QComboBox *m_files;
    QWidget *m_tableRow;
    QComboBox *m_separator;
    QCheckBox *m_heads;
    QTableWidget *m_fields;
    QWidget *m_boxRow;
    QComboBox *m_form;
    QComboBox *m_units;
    QCheckBox *m_radians;
    QLabel *m_fit;
    CustomPreview *m_preview;
    QLabel *m_name;
    QPushButton *m_before;
    QPushButton *m_next;
    QPushButton *m_again;
    QPushButton *m_ok;
};

#endif // CUSTOMFORMATDIALOG_H
