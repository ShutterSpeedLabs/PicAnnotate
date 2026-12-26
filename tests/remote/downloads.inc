// Downloads that break off, stand still, begin anew or lead elsewhere, and the way through the
// window's internet with an encryption like the true one. Everything is on this computer.

// Made for this test alone. Nobody trusts it, and it opens nothing.
static const char *const kTestCertificate =
    "MIIDajCCAlKgAwIBAgIURG9PuzCYMi3OD/ZT24XvwSdiKhQwDQYJKoZIhvcNAQELBQAwMzExMC8GA1UEAwwoUGljQW5ub3RhdGUgdGVzdCwgbm90IGEgcmVhbCBjZXJ0"
    "aWZpY2F0ZTAgFw0yNjEyMjUwNzAxMDdaGA8yMTI2MTIwMTA3MDEwN1owMzExMC8GA1UEAwwoUGljQW5ub3RhdGUgdGVzdCwgbm90IGEgcmVhbCBjZXJ0aWZpY2F0ZTCC"
    "ASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBAJ+EbUDVmmlBVCohgGOV12yFYgyXEI3ixezGbNaN6F/Aw+f/LkkAMxDFvix5B61SD1e8MomLokXmcc74iqq1sX/0"
    "g5Zn7+uydKRRqGMs1S3+u2PP9HUkqUXiKzwclfVueFzyNuveiJGxCUaUGcbgK+mQbK7tT9H5KkHe7Yh7Nnwm1WHj429sE+yErvHTgh75AdlSTltLvSCSvfOecRAn2Yqt"
    "nDBPFJrVoAghfd1xG+IMLB4mTwu+ENQdxn00TOjh9vl4sPGGLiPIsqXCrJ30mh4ZDeTN/byJ89dCzF8WT1vpLAZg5ru2FOM3ChYehu2PT3TugmMOvsdmaoCQoY0d7pEC"
    "AwEAAaN0MHIwHQYDVR0OBBYEFDWePCQU5+Tl668MbBw3OWMbsR3UMB8GA1UdIwQYMBaAFDWePCQU5+Tl668MbBw3OWMbsR3UMA8GA1UdEwEB/wQFMAMBAf8wHwYDVR0R"
    "BBgwFoIIcHlwaS5vcmeCCmdpdGh1Yi5jb20wDQYJKoZIhvcNAQELBQADggEBAEI9R0RuPEEkxXnFbJeKuyXE6MwCKeejV/IL/SojlACOdCEZ7ggBSO75CQTB7OtOpYvU"
    "irbDvoGApVPOd9dL+s7Xiwk4J5hSjDY3hkqBOMGVmTYUAdaZuxwqxu3Oz30HOjY1ux89nYckr4xn52hF9VUCcNeflIXxrwS0EXKIJtz/HH3a2injczItWZlmuj+xWUit"
    "34Uj/i6WKOiRe6igVOMaXd4/ljkWS2DdjRXBaUJBqDSwyYidI56JSvk+Sqhuwm9Md11NMSELdJcrEknaP12+etC0xj1l8t9IjsqVSA5Ui5qMhJfwKJMbOAFJIUxXCxWD"
    "7H5wl+ujDbGNUTCqvdM=";
static const char *const kTestKey =
    "MIIEogIBAAKCAQEAn4RtQNWaaUFUKiGAY5XXbIViDJcQjeLF7MZs1o3oX8DD5/8uSQAzEMW+LHkHrVIPV7wyiYuiReZxzviKqrWxf/SDlmfv67J0pFGoYyzVLf67Y8/0"
    "dSSpReIrPByV9W54XPI2696IkbEJRpQZxuAr6ZBsru1P0fkqQd7tiHs2fCbVYePjb2wT7ISu8dOCHvkB2VJOW0u9IJK9855xECfZiq2cME8UmtWgCCF93XEb4gwsHiZP"
    "C74Q1B3GfTRM6OH2+Xiw8YYuI8iypcKsnfSaHhkN5M39vInz10LMXxZPW+ksBmDmu7YU4zcKFh6G7Y9PdO6CYw6+x2ZqgJChjR3ukQIDAQABAoH/M6j2nH8ofe3xa6CT"
    "0qMOaErwEoKOBJTGqpcmi+PRm1bzg2xelcD6yLrizbO56fEf8+/d1lhdmNPeES4XbpB8H7aswPrLvSW9jcWO7aveZ8lLh+Z3B0AfWPkHSdP4JQPyX1b1mFrAbg+p7J6Y"
    "Pz0OY+ZmtIvj/TQOgCDAdyu77/1iflVEwhgnuxhvSg6ZWoafcvsTa6FmcLid795wkZOGn+mr13K3KuCtMaCPGpor5HqSKqnczomC+tfb8TtxTNK3dvf/Nq9OgLTf5Skm"
    "BgnCX85Dz2uqhsZ8MzkRUoanI3WLf2WYhVlQtUUPfbSqALWHuYbb0wn9FCclKqG8wWQfAoGBAN4Wfuy4t9zBqM3YeWqcDmU7juATYACM/mmP6znyKTL5V9/o12GR3Riq"
    "Qm64WcgO4HOWE5b2wZvmtoZ0eAxxfBLINMmVG6mfy5v0SFWHgXQiTAA7WRNd3JSdJQdnWdTkisHNMtJVcIMgiCuAA7GzkwJWVrgrqudRIL8X8lxyX4anAoGBALfgBZOu"
    "F7E3lGgAj47WpOxnaEOV9wppAU/IucWE/Ft/Vzktif4Zm9y+/8lbQinexaakZafvJ/XgIMkSzZcNpnRQqDQbWsmVRhZhFiNmCpsEoonYLEEMZx4dzFE1JUDkPSQUw4xy"
    "reqO9R3ESSDOIhxR0qheBGl7cGDxzF5w3MAHAoGBAKZw/ZazqTgM+1GqFvTLGA7OX/mXC6/d+x1p+sRmtHG7ZRwuCJzbEHRXxYntJ3xDifuWUgAl1lvcwJZr2zyYIICD"
    "AuzAjwbE93dd0IgpEd/ThFn4IH3fLl1CmGnADxb6YPN1sczos3XSf7r6KcqX5mkuA7frIh5SMtSEQeL+5JCpAoGARSx7DJ7O/PWK2EF1wGfRrboNSHfPc1QjkS9TbBJm"
    "mcljN/iA1F4v+7DDK64wSu4q71EjiTT4lJBX5S00uOICv/lj/g5YbkPBFUQ6/uAxlzX8K91ucJ5I4NSW++oBdNMoiT1if6DY+sgDQMqKNFQ4Eu1ZUcvk3wX4NhBhMRpG"
    "gdsCgYEAqMnhdF5Wn0/TbLIzdPAFdqdAD3MScafNmfsCM5unTfX17S4nfj6jIE0k8FhJg8Bcd5/jLCjFuXP+K2LM1yJ68ebetIsRsrzCMSH5eeom/MH6fWWJQnn1M+dM"
    "OvqXKW/5UNmGnE6poaTUv1TNmTMunQQ+JIWfQjP4EcFTqvmrno4=";

static QByteArray pem(const char *name, const char *body)
{
    QByteArray out = QByteArray("-----BEGIN ") + name + "-----\n";
    for (QByteArray rest = body; !rest.isEmpty(); rest = rest.mid(64))
        out += rest.left(64) + '\n';
    return out + "-----END " + name + "-----\n";
}

class SafeServer : public QThread
{
public:
    quint16 port = 0;
    QByteArray large, small;

    SafeServer()
    {
        large.resize(22 << 20);
        QRandomGenerator(7).fillRange(reinterpret_cast<quint32 *>(large.data()), large.size() / 4);
        small = large.left(3 << 20);
        start();
        m_up.acquire();
    }
    ~SafeServer() override
    {
        quit();
        wait();
    }
    QStringList asked()       // "/path from", since the last time
    {
        QMutexLocker lock(&m_mutex);
        return std::exchange(m_asked, {});
    }

protected:
    void run() override
    {
        QSslServer server;
        QSslConfiguration how = QSslConfiguration::defaultConfiguration();
        how.setLocalCertificate(QSslCertificate(pem("CERTIFICATE", kTestCertificate)));
        how.setPrivateKey(QSslKey(pem("RSA PRIVATE KEY", kTestKey), QSsl::Rsa));
        how.setPeerVerifyMode(QSslSocket::VerifyNone);
        server.setSslConfiguration(how);
        if (server.listen(QHostAddress::LocalHost))
            port = server.serverPort();
        QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
            while (QTcpSocket *socket = server.nextPendingConnection()) {
                const auto got = std::make_shared<QByteArray>();
                const auto look = [this, socket, got] {
                    *got += socket->readAll();
                    for (qsizetype end; (end = got->indexOf("\r\n\r\n")) >= 0; got->remove(0, end + 4))
                        answer(socket, got->left(end));
                };
                QObject::connect(socket, &QTcpSocket::readyRead, socket, look);
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                look();
            }
        });
        m_up.release();
        exec();
    }

private:
    void answer(QTcpSocket *socket, const QByteArray &head)
    {
        const QByteArray path = head.split(' ').value(1);
        static const QRegularExpression range("\r\nrange: *bytes=(\\d+)-", QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch match = range.match(QString::fromLatin1(head));
        qint64 from = match.hasMatch() ? match.captured(1).toLongLong() : 0;
        {
            QMutexLocker lock(&m_mutex);
            m_asked << QString::fromLatin1(path) + ' ' + QString::number(from);
        }
        const bool first = !match.hasMatch();
        if (path == "/python" || path == "/unsafe") {
            socket->write(QByteArray("HTTP/1.1 302 Found\r\nLocation: ") + (path == "/python" ? "https" : "http") + "://github.com/large\r\nContent-Length: 9\r\n\r\nelsewhere");
        } else if (path == "/round") {
            socket->write("HTTP/1.1 302 Found\r\nLocation: /round\r\nContent-Length: 0\r\n\r\n");
        } else if (path == "/gone") {
            socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\n\r\ngone");
        } else if (path == "/never") {
            socket->disconnectFromHost();
        } else if (path == "/down") {
            socket->write("HTTP/1.1 503 Down\r\nContent-Length: 4\r\n\r\ndown");
        } else if (path.startsWith("/busy") && !first && (m_busy = !m_busy)) {      // every second time, when it is to go on
            socket->write("HTTP/1.1 " + path.mid(5) + " Busy\r\nContent-Length: 4\r\n\r\nbusy");
        } else if (path == "/later" && (m_busy = !m_busy)) {
            socket->write("HTTP/1.1 429 Busy\r\nRetry-After: 1\r\nContent-Length: 4\r\n\r\nbusy");
        } else {
            const QByteArray &whole = path == "/large" ? large : small;
            const bool anew = path == "/anew";      // knows no parts
            if (anew)
                from = 0;
            socket->write(from > 0 ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + QByteArray::number(from) + '-' + QByteArray::number(whole.size() - 1) + '/' + QByteArray::number(whole.size()) + "\r\n"
                                   : QByteArray("HTTP/1.1 200 OK\r\n"));
            socket->write("Content-Length: " + QByteArray::number(whole.size() - from) + "\r\n\r\n");
            const bool half = first && path != "/large" && path != "/later";
            socket->write(half ? whole.left(whole.size() * 2 / 5) : whole.mid(from));
            if (half && path != "/stops")
                socket->disconnectFromHost();
        }
    }

    QSemaphore m_up;
    QMutex m_mutex;
    QStringList m_asked;
    bool m_busy = false;
};

static void testDownloads(const QString &root)
{
    Part part("downloads that break off");
    // As in a program that is installed on a Mac without a keychain of its own.
    qputenv("QT_SSL_USE_TEMPORARY_KEYCHAIN", "1");
    SafeServer server;
    CHECK(server.port > 0);
    std::printf("     encrypted by %s\n", qPrintable(QSslSocket::activeBackend()));
    QNetworkAccessManager network;
    network.setProxy(QNetworkProxy::NoProxy);
    bool anotherName = false;
    QObject::connect(&network, &QNetworkAccessManager::sslErrors, &network, [&anotherName](QNetworkReply *reply, const QList<QSslError> &errors) {
        for (const QSslError &one : errors)
            anotherName = anotherName || one.error() == QSslError::HostNameMismatch;
        reply->ignoreSslErrors();
    });
    ModelDownload::s_quietMs = 1500;
    ModelDownload::s_pauseMs = 50;
    ModelDownload::Way way;
    qint64 most = 0;
    // Its error; empty when the file is there and right.
    const auto fetched = [&](const QString &url, const QByteArray &whole) {
        ModelSpec spec;
        spec.id = "test";
        spec.downloadUrl = url;
        spec.downloadBytes = whole.size();
        spec.sha256 = QString::fromLatin1(QCryptographicHash::hash(whole, QCryptographicHash::Sha256).toHex());
        const QString path = root + "/downloads/file";
        QFile::remove(path);
        ModelDownload download(spec, path, &network);
        download.setWay(way);
        QEventLoop loop;
        QString problem = "not in time";
        QObject::connect(&download, &ModelDownload::progress, &loop, [&most](qint64 received, qint64) { most = std::max(most, received); });
        QObject::connect(&download, &ModelDownload::finished, &loop, [&](bool ok, const QString &error) {
            problem = ok ? QString() : error.isEmpty() ? QString("no reason") : error;
            loop.quit();
        });
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        // It may be over before the loop begins.
        QTimer::singleShot(0, &download, &ModelDownload::start);
        loop.exec();
        CHECK(problem.isEmpty() ? contentOf(path) == whole : !QFileInfo::exists(path));
        return problem;
    };
    const auto at = [&server](const char *path) { return QString("https://127.0.0.1:%1%2").arg(server.port).arg(QLatin1String(path)); };
    const auto is = [](const QString &problem) {
        if (!problem.isEmpty())
            std::printf("     %s\n", qPrintable(problem));
        return problem.isEmpty();
    };
    CHECK(is(fetched(at("/large"), server.large)) && server.asked() == QStringList{"/large 0"});
    // Broken off, and nothing more without a break: it goes on from there.
    for (const char *path : {"/breaks", "/stops"}) {
        most = 0;
        CHECK(is(fetched(at(path), server.small)));
        const QStringList asked = server.asked();
        CHECK(asked.size() == 2 && asked.value(0).endsWith(" 0") && !asked.value(1).endsWith(" 0") && most == server.small.size());
    }
    CHECK(is(fetched(at("/anew"), server.small)) && server.asked().size() == 2);
    // Broken off, and then the server is busy for a moment: nothing of what is there is lost.
    for (const char *path : {"/busy503", "/busy429", "/busy500", "/busy502"}) {
        CHECK(is(fetched(at(path), server.small)));
        const QStringList asked = server.asked();
        CHECK(asked.size() == 3 && asked.value(0).endsWith(" 0") && !asked.value(1).endsWith(" 0") && asked.value(1) == asked.value(2));
    }
    // Busy at once, and it says when to come back.
    QElapsedTimer waited;
    waited.start();
    CHECK(is(fetched(at("/later"), server.small)) && server.asked().size() == 2 && waited.elapsed() > 900);
    // What does not get better is not tried for ever.
    CHECK(!fetched(at("/down"), server.small).isEmpty() && server.asked().size() == 3);
    CHECK(!fetched(at("/gone"), server.small).isEmpty() && server.asked().size() == 1);
    CHECK(!fetched(at("/never"), server.small).isEmpty() && server.asked().size() <= 6);
    CHECK(fetched(at("/unsafe"), server.small).contains("not safe") && server.asked().size() == 1);
    CHECK(!fetched(at("/round"), server.small).isEmpty() && server.asked().size() == 11);

    // The same through the window. With Qt's own way through a proxy, every third of these stopped on Windows.
    CHECK(waitFor([] { theLink()->connectNow(); return theLink()->state() == RemoteLink::State::Ready; }, 30000));
    RemoteWeb::s_instead = [&server](const QString &) { return std::pair<QString, quint16>("127.0.0.1", server.port); };
    RemoteWeb::allow(theLink(), true);
    way = [](const QUrl &url, QString *error) {
        quint16 port = 0;
        bool here = false;
        theLink()->ask({{"op", "parts.web"}, {"url", url.toString()}}, {}, qApp, [&](const RemoteAnswer &answer) {
            port = quint16(answer.data["port"].toInt());
            *error = answer.ok ? answer.data["why"].toString() : answer.error;
            here = true;
        });
        CHECK(waitFor([&here] { return here; }, 10000));
        return port;
    };
    anotherName = false;
    QElapsedTimer clock;
    clock.start();
    const qint64 before = RemoteWeb::s_sent;
    int whole = 0;
    for (int i = 0; i < 8; ++i)
        whole += is(fetched("https://pypi.org/python", server.large)) ? 1 : 0;
    std::printf("     %d of 8 times 22 MB through the window, %.0f MB/s\n", whole, double(RemoteWeb::s_sent - before) / 1e3 / double(std::max<qint64>(1, clock.elapsed())));
    const QStringList asked = server.asked();
    CHECK(whole == 8 && asked.count("/python 0") == 8 && asked.count("/large 0") == 8 && asked.size() == 16);
    CHECK(is(fetched("https://github.com/breaks", server.small)) && server.asked().size() == 2);
    // The certificate is looked at under the name of the place, not of the way to it.
    CHECK(!anotherName);
    // Where the window does not lead to, and what it says to that.
    const QString refused = fetched("https://example.com/large", server.large);
    CHECK(refused.contains("does not lead to") && server.asked().isEmpty());
    std::printf("     %s\n", qPrintable(refused));
    RemoteWeb::allow(theLink(), false);
    RemoteWeb::s_instead = nullptr;
    ModelDownload::s_quietMs = 30000;
    ModelDownload::s_pauseMs = 2000;
}
