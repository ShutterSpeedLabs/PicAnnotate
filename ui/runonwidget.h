#ifndef RUNONWIDGET_H
#define RUNONWIDGET_H

#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;

// Where models run: by itself, on the processor or on a graphics card. Says which
// cards there are and what came of trying them. In Preferences and in the Model
// Manager.
class RunOnWidget : public QWidget
{
    Q_OBJECT

public:
    explicit RunOnWidget(QWidget *parent = nullptr);

    QString choice() const;
    void setChoice(const QString &choice);

signals:
    void chosen(const QString &choice);   // by the user

private:
    void showState();
    void tryCard();
    void getCuda();

    QComboBox *m_choice;
    QPushButton *m_try;
    QPushButton *m_cuda;      // only where it is of use
    QLabel *m_note;
    QString m_cudaState;      // what is being done, or why it failed
};

#endif // RUNONWIDGET_H
