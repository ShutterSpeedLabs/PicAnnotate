#ifndef COMPAREDIALOG_H
#define COMPAREDIALOG_H

#include "../io/modelanswers.h"

#include <QDialog>

#include <functional>

class QComboBox;
class QLabel;
class QListWidget;
class QTableWidget;
class QTabWidget;

// AI > Compare a Trained Model: where its answers differ from the labels. Stays open
// beside the main window, to go through the images one after another.
class CompareDialog : public QDialog
{
    Q_OBJECT
public:
    using Runner = std::function<ModelAnswers::Result(const QString &path)>;
    using NameOf = std::function<QString(int frame)>;
    CompareDialog(const Runner &runner, const NameOf &nameOf, QWidget *parent = nullptr);

    // Reads the answers and compares them. Without a path it asks for one.
    void open(const QString &path = QString());
    const ModelAnswers::Result &result() const { return m_result; }

signals:
    // The image, with what differs on it.
    void imageRequested(const ModelAnswers::Image &image);
    void frameRequested(int frame);

private:
    void showResult();
    void showImages();
    void showTexts();

    Runner m_runner;
    NameOf m_nameOf;
    QString m_path;
    ModelAnswers::Result m_result;

    QLabel *m_file;
    QLabel *m_summary;
    QTabWidget *m_tabs;
    QTableWidget *m_classes;
    QComboBox *m_filter;
    QListWidget *m_images;
    QComboBox *m_task;
    QTableWidget *m_texts;
};

#endif // COMPAREDIALOG_H
