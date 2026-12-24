#ifndef SERVERCHOOSER_H
#define SERVERCHOOSER_H

#include "../ai/chatserver.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;

// Which AI service, and which of its models: one line, with what is wrong below it. Those on
// the internet are in it when they are switched on.
class ServerChooser : public QWidget
{
    Q_OBJECT
public:
    explicit ServerChooser(QWidget *parent = nullptr);

    void setSettings(const ChatServer::Settings &settings);
    ChatServer::Settings settings() const;
    bool isReady() const;
    // The chosen model, with its price where the service tells it.
    ChatServer::Model model() const;
    void askForModels();
    bool hasAsked() const { return m_asked > 0; }

    // The question before images go to a service on the internet: how many go where, and
    // about how much it costs. True at once when all of them stay on the own network.
    // `images` counts an image as often as it is sent.
    struct Use
    {
        ChatServer::Settings settings;
        ChatServer::Model model;
        int images = 0;
    };
    static bool confirm(QWidget *parent, const QVector<Use> &uses);

signals:
    void changed();

protected:
    // Asks which models there are the first time that it is seen.
    void showEvent(QShowEvent *event) override;

private:
    void fillServices();
    void takeService(const QString &id);

    ChatServer *m_server;
    ChatServer::Settings m_settings;
    QVector<ChatServer::Model> m_models;
    QComboBox *m_service;
    QLineEdit *m_url;
    QComboBox *m_model;
    QToolButton *m_again;
    QLabel *m_problem;
    quint64 m_asked = 0;
};

#endif // SERVERCHOOSER_H
