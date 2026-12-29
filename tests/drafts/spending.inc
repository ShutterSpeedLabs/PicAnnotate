// The limit of what a run at a service may cost. Each answer of the pretended service costs 0.002
// dollars. At the limit everything waits for the user; nothing is lost, and nothing goes out.
#include "ai/spending.h"

static void testSpending(ChatServer &chat, const ChatServer::Settings &settings, const ChatServer::Request &request, const std::function<qsizetype()> &sent)
{
    Spending &spending = Spending::instance();
    double told = -1.0;
    int asks = 0, came = 0, stopped = 0;
    QString why;
    const auto watch = QObject::connect(&spending, &Spending::reached, [&](double spent, double) { told = spent; ++asks; });
    const auto send = [&] {
        chat.ask(settings, request, [&](const ChatServer::Answer &a) {
            a.ok() ? ++came : ++stopped;
            why = a.error;
        });
    };
    const auto until = [](const std::function<bool()> &so) { return QTest::qWaitFor(so, 10000); };
    Spending::setUsualLimit(0.005);
    CHECK(std::abs(Spending::usualLimit() - 0.005) < 1e-9);
    spending.begin(Spending::usualLimit(), {});
    const qsizetype before = sent();
    for (int i = 0; i < 3; ++i) {
        send();
        CHECK(until([&] { return came == i + 1; }));
    }
    CHECK(until([&] { return asks == 1; }) && std::abs(told - 0.006) < 1e-9 && std::abs(spending.spent() - 0.006) < 1e-9 && spending.isKnown());
    send();
    send();
    QTest::qWait(200);
    CHECK(came == 3 && sent() - before == 3 && spending.mustWait());
    spending.goOn();
    CHECK(until([&] { return came == 5; }) && asks == 1 && !spending.mustWait());
    send();
    CHECK(until([&] { return asks == 2; }) && came == 6);        // another limit's worth
    send();
    spending.stop();
    CHECK(until([&] { return stopped == 1; }) && why.contains("your limit"));
    send();
    CHECK(until([&] { return stopped == 2; }) && sent() - before == 6);

    // The next run begins at nothing. Where the service names no price, that of its list counts.
    ChatServer::Model known;
    known.id = settings.model;
    known.pricePerToken = 0.00001;
    known.pricePerTokenWritten = 0.0001;
    spending.begin(1.0, {known});
    CHECK(!spending.mustWait() && spending.spent() == 0.0);
    ChatServer::Answer silent;
    silent.tokensRead = 1000;
    silent.tokensWritten = 100;
    spending.add(silent, settings.model);
    CHECK(std::abs(spending.spent() - 0.02) < 1e-9 && spending.isKnown());
    spending.add(silent, "another");
    CHECK(!spending.isKnown() && std::abs(spending.spent() - 0.02) < 1e-9);
    spending.begin(0.0, {});                                      // no limit
    silent.cost = 500.0;
    spending.add(silent, "x");
    QTest::qWait(20);
    CHECK(asks == 2 && !spending.mustWait());
    spending.begin(0.0, {});
    QObject::disconnect(watch);
}
