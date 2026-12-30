// SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL
// SPDX-FileCopyrightText: 2024 Harald Sitter <sitter@kde.org>
// SPDX-FileCopyrightText: 2026 Kristen McWilliam <kristen@kde.org>

#include <QDomDocument>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTest>
#include <QtGlobal>

#include "../src/attica/atticaprovider_p.h"

using namespace KNSCore;
using namespace std::chrono_literals;

class AtticaProviderTest : public QObject
{
    Q_OBJECT
    std::unique_ptr<AtticaProvider> m_provider;

private Q_SLOTS:
    void initTestCase()
    {
    }
    void testReentrancy()
    {
        constexpr auto networkTimeout = 30s; // when this test does network IO it may be slow, in particular on the CI
        Attica::ProviderManager manager;
        {
            QSignalSpy spy(&manager, &Attica::ProviderManager::defaultProvidersLoaded);
            manager.loadDefaultProviders();
            QVERIFY(spy.wait(networkTimeout));
            QVERIFY(spy.size() > 0);
        }
        AtticaProvider provider(manager.providers().at(0), QStringList{}, QString{});

        QSignalSpy spy(&provider, &AtticaProvider::loadingDone);

        provider.loadEntries(SearchRequest(SortMode::Downloads, Filter::None, "kora"));
        provider.loadEntries(SearchRequest(SortMode::Downloads, Filter::None, "kde"));

        QVERIFY(spy.wait(networkTimeout));
        if (spy.size() != 2) {
            spy.wait(networkTimeout);
        }
        QCOMPARE(spy.size(), 2);
    }

    /*!
     * An insecure location is upgraded to HTTPS before Attica uses it.
     */
    void testInsecureLocation()
    {
        QDomDocument doc;
        QVERIFY(doc.setContent(QStringLiteral("<provider><id>test</id><location>http://example.invalid/ocs/v1/</location><name>test</name></provider>")));

        AtticaProvider provider(QStringList{}, QString{});
        QSignalSpy errorSpy(&provider, &AtticaProvider::signalErrorCode);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Using HTTPS instead of the insecure URL")));
        QVERIFY(provider.setProviderXML(doc.documentElement()));
        QCOMPARE(provider.provider()->baseUrl(), QUrl(QStringLiteral("https://example.invalid/ocs/v1/")));

        // Setting up the provider requests its categories, and that job only cleans itself up once it finished
        QVERIFY(errorSpy.wait(30s));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
};

QTEST_MAIN(AtticaProviderTest)

#include "atticaprovidertest.moc"
