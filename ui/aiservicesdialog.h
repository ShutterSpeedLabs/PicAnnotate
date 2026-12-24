#ifndef AISERVICESDIALOG_H
#define AISERVICESDIALOG_H

#include "../ai/chatserver.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// AI > AI Services: programs on the own network, and services on the internet with the
// user's own key. The latter are off until they are switched on here.
class AiServicesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AiServicesDialog(QWidget *parent = nullptr);

    // The one that was looked at last.
    QString chosen() const;

private:
    void fill(const QString &select);
    void showService(const QString &id);
    void keep();
    void tryIt();
    void addOwn();

    ChatServer *m_server;
    AiService m_current;
    bool m_filling = false;

    QListWidget *m_list;
    QLabel *m_title;
    QLabel *m_about;
    QLineEdit *m_name;
    QLineEdit *m_url;
    QCheckBox *m_enabled;
    QCheckBox *m_agents;
    QWidget *m_keyRow;
    QLineEdit *m_key;
    QPushButton *m_saveKey;
    QPushButton *m_deleteKey;
    QLabel *m_keyState;
    QPushButton *m_try;
    QLabel *m_result;
    QPushButton *m_remove;
};

#endif // AISERVICESDIALOG_H
