/*
    This file is part of KNewStuff3
    SPDX-FileCopyrightText: 2021 Alexander Lohnau <alexander.lohnau@gmx.de>
    SPDX-FileCopyrightText: 2026 Kristen McWilliam <kristen@kde.org>

    SPDX-License-Identifier: LGPL-2.1-or-later
*/

#include <KSharedConfig>
#include <QDir>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QtGlobal>

#include "enginebase.h"
#include "entry.h"
#include "installation_p.h"
#include "question.h"
#include "questionmanager.h"
#include "resultsstream.h"
#include "searchrequest.h"
#include "urlsecurity_p.h"

using namespace KNSCore;

/*!
 * Records what is requested from the network, and rejects all of it.
 */
class RecordingProxy
{
public:
    RecordingProxy()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this] {
            QTcpSocket *socket = m_server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                m_requests << socket->readLine().trimmed();
                socket->readAll();
                socket->write("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                socket->disconnectFromHost();
            });
        });
    }

    ~RecordingProxy()
    {
        QNetworkProxy::setApplicationProxy(m_previousProxy);
    }

    bool start()
    {
        if (!m_server.listen(QHostAddress::LocalHost)) {
            return false;
        }
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), m_server.serverPort()));
        return true;
    }

    void verifyOnlySecureRequests() const
    {
        QVERIFY(!m_requests.isEmpty());
        for (const QByteArray &request : m_requests) {
            // Secure connections are tunneled, whereas insecure ones would request the URL directly
            QVERIFY2(request.startsWith("CONNECT example.invalid:443 "), request.constData());
        }
    }

private:
    const QNetworkProxy m_previousProxy = QNetworkProxy::applicationProxy();
    QTcpServer m_server;
    QList<QByteArray> m_requests;
};

class InstallationTest : public QObject
{
    Q_OBJECT
public:
    Installation *installation = nullptr;
    const QString dataDir = QStringLiteral(DATA_DIR);

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void testConfigFileReading();
    void testInstallCommand();
    void testInstallCommandArchive();
    void testInstallCommandTopLevelFilesInArchive();
    void testUninstallCommand();
    void testUninstallCommandDirectory();
    void testCopyError();

    void testSecureUrl_data();
    /*!
     * Only unencrypted, non-loopback URLs are upgraded to HTTPS.
     */
    void testSecureUrl();

    /*!
     * Payloads with an insecure URL are requested over HTTPS, without falling back to HTTP.
     */
    void testInsecurePayload();

    void testInsecureProvider_data();
    /*!
     * Provider files and feeds with an insecure URL are requested over HTTPS, and failures are reported.
     */
    void testInsecureProvider();
};

void InstallationTest::initTestCase()
{
    // Just in case a previous test crashed
    cleanupTestCase();
    qRegisterMetaType<Entry>();
    QStandardPaths::setTestModeEnabled(true);
    installation = new Installation(this);
    KConfigGroup grp = KSharedConfig::openConfig(dataDir + QLatin1String("installationtest.knsrc"))->group(QStringLiteral("KNewStuff"));
    QString err;
    QVERIFY(installation->readConfig(grp, err));
    connect(KNSCore::QuestionManager::instance(), &KNSCore::QuestionManager::askQuestion, this, [](KNSCore::Question *q) {
        q->setResponse(KNSCore::Question::YesResponse);
    });
}

void InstallationTest::cleanupTestCase()
{
    QFile::remove(QStringLiteral("installed.txt"));
    QFile::remove(QStringLiteral("uninstalled.txt"));
    const QString dataPath = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("demo/"), QStandardPaths::LocateDirectory);
    if (!dataPath.isEmpty()) {
        QDir(dataPath).removeRecursively();
    }
}

void InstallationTest::testConfigFileReading()
{
    QCOMPARE(installation->uncompressionSetting(), Installation::UncompressIntoSubdirIfArchive);
    const QString actualPath = installation->targetInstallationPath();
    const QString expectedPath = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/demo/");
    QCOMPARE(actualPath, expectedPath);
}

void InstallationTest::testInstallCommand()
{
    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    entry.setName(QStringLiteral("testInstallCommand"));
    entry.setPayload(QUrl::fromLocalFile(QFINDTESTDATA("data/testfile.txt")).toString());
    QSignalSpy spy(installation, &Installation::signalEntryChanged);
    installation->install(entry);
    QVERIFY(spy.wait());
    QCOMPARE(entry.status(), KNSCore::Entry::Installed);
    QVERIFY(QFileInfo::exists(QStringLiteral("installed.txt")));
}

void InstallationTest::testUninstallCommand()
{
    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    QFile file(QStringLiteral("testFile.txt"));
    file.open(QIODevice::WriteOnly);
    file.close();
    entry.setStatus(KNSCore::Entry::Installed);
    entry.setInstalledFiles(QStringList(file.fileName()));
    QVERIFY(QFileInfo(file).exists());
    QVERIFY(!QFileInfo::exists(QStringLiteral("uninstalled.txt")));

    installation->uninstall(entry);
    QSignalSpy spy(installation, &Installation::signalEntryChanged);
    QVERIFY(spy.wait());
    QCOMPARE(entry.status(), KNSCore::Entry::Deleted);
    QVERIFY(!QFileInfo(file).exists());
    QVERIFY(QFileInfo::exists(QStringLiteral("uninstalled.txt")));
}

void InstallationTest::testUninstallCommandDirectory()
{
    static const QLatin1String testDir{"testDirectory"};

    // This will be left over from the previous test, so clean it up first
    QFile::remove(QStringLiteral("uninstalled.txt"));

    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    QDir().mkdir(testDir);
    entry.setStatus(KNSCore::Entry::Installed);
    entry.setInstalledFiles(QStringList(testDir));
    QVERIFY(QFileInfo::exists(testDir));
    QVERIFY(!QFileInfo::exists(QStringLiteral("uninstalled.txt")));

    installation->uninstall(entry);
    QSignalSpy spy(installation, &Installation::signalEntryChanged);
    QVERIFY(spy.wait());
    QCOMPARE(entry.status(), KNSCore::Entry::Deleted);
    QVERIFY(!QFileInfo::exists(testDir));
    QVERIFY(QFileInfo::exists(QStringLiteral("uninstalled.txt")));
}

void InstallationTest::testInstallCommandArchive()
{
    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    entry.setStatus(KNSCore::Entry::Downloadable);
    entry.setPayload(QUrl::fromLocalFile(QFINDTESTDATA("data/archive_dir.tar.gz")).toString());

    installation->install(entry);
    QSignalSpy spy(installation, &Installation::signalEntryChanged);
    QVERIFY(spy.wait());

    QCOMPARE(entry.installedFiles().count(), 1);
    const QString file = entry.installedFiles().constFirst();
    const QFileInfo fileInfo(QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("demo/data"), QStandardPaths::LocateDirectory));
    QCOMPARE(file, fileInfo.absoluteFilePath() + QLatin1String("/*"));
    QVERIFY(fileInfo.exists());
    QVERIFY(fileInfo.isDir());

    // Check if the files that are in the archive exist
    const QStringList files = QDir(fileInfo.absoluteFilePath()).entryList(QDir::Filter::Files | QDir::Filter::NoDotAndDotDot);
    QCOMPARE(files, QStringList({QStringLiteral("test1.txt"), QStringLiteral("test2.txt")}));
}

void InstallationTest::testInstallCommandTopLevelFilesInArchive()
{
    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    entry.setStatus(KNSCore::Entry::Downloadable);
    entry.setPayload(QUrl::fromLocalFile(QFINDTESTDATA("data/archive_toplevel_files.tar.gz")).toString());

    installation->install(entry);
    QSignalSpy spy(installation, &Installation::signalEntryChanged);
    QVERIFY(spy.wait());

    QCOMPARE(entry.installedFiles().count(), 1);
    const QString file = entry.installedFiles().constFirst();
    QVERIFY(file.endsWith(QLatin1String("/*")));

    // The file is given a random name, so we can't easily check that
    const QFileInfo fileOnDisk(file.left(file.size() - 2));
    QVERIFY(fileOnDisk.exists());
    QVERIFY(fileOnDisk.isDir());
    // The by checking the parent dir we can check if it is properly in a subdir uncompressed
    QCOMPARE(fileOnDisk.absoluteDir().path(),
             QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("demo"), QStandardPaths::LocateDirectory));
    // Check if the files that are in the archive exist
    const QStringList files = QDir(fileOnDisk.absoluteFilePath()).entryList(QDir::Filter::Files | QDir::Filter::NoDotAndDotDot);
    QCOMPARE(files, QStringList({QStringLiteral("test1.txt"), QStringLiteral("test2.txt")}));
}

void InstallationTest::testCopyError()
{
    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    entry.setPayload(QUrl::fromLocalFile(QStringLiteral("data/does_not_exist.txt")).toString());
    QSignalSpy spy(installation, &Installation::signalEntryChanged);
    QSignalSpy errorSpy(installation, &Installation::signalInstallationFailed);
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Download of .* failed, error: Could not open data/does_not_exist.txt for reading")));
    installation->install(entry);
    QVERIFY(errorSpy.wait());
    QCOMPARE(spy.count(), 0);
    QCOMPARE(int(entry.status()), int(KNSCore::Entry::Invalid));
}

void InstallationTest::testSecureUrl_data()
{
    QTest::addColumn<QUrl>("url");
    QTest::addColumn<QUrl>("expected");

    const auto unchanged = [](const char *name, const QString &url) {
        QTest::newRow(name) << QUrl(url) << QUrl(url);
    };
    unchanged("https", QStringLiteral("https://example.com/a"));
    unchanged("local file", QStringLiteral("file:///tmp/a"));
    unchanged("http localhost", QStringLiteral("http://localhost:8080/a"));
    unchanged("http ipv4 loopback", QStringLiteral("http://127.0.0.1/a"));
    unchanged("http ipv6 loopback", QStringLiteral("http://[::1]/a"));

    const auto upgraded = [](const char *name, const QString &url, const QString &expected) {
        QTest::newRow(name) << QUrl(url) << QUrl(expected);
    };
    upgraded("http", QStringLiteral("http://example.com/a?b=c%20d&e=f"), QStringLiteral("https://example.com/a?b=c%20d&e=f"));
    upgraded("uppercase http", QStringLiteral("HTTP://example.com/a"), QStringLiteral("https://example.com/a"));
    upgraded("default port", QStringLiteral("http://example.com:80/a"), QStringLiteral("https://example.com/a"));
    upgraded("custom port", QStringLiteral("http://example.com:8080/a"), QStringLiteral("https://example.com:8080/a"));
    upgraded("localhost lookalike", QStringLiteral("http://localhost.example.com/a"), QStringLiteral("https://localhost.example.com/a"));
    upgraded("loopback lookalike", QStringLiteral("http://127.0.0.1.example.com/a"), QStringLiteral("https://127.0.0.1.example.com/a"));
}

void InstallationTest::testSecureUrl()
{
    QFETCH(QUrl, url);
    QFETCH(QUrl, expected);
    QCOMPARE(secureUrl(url), expected);
}

void InstallationTest::testInsecurePayload()
{
    RecordingProxy proxy;
    QVERIFY(proxy.start());

    Entry entry;
    entry.setUniqueId(QStringLiteral("0"));
    entry.setPayload(QStringLiteral("http://example.invalid/payload.tar.gz"));
    QSignalSpy errorSpy(installation, &Installation::signalInstallationFailed);
    QSignalSpy loadedSpy(installation, &Installation::signalPayloadLoaded);
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Using HTTPS instead of the insecure URL")));
    installation->install(entry);
    QVERIFY(errorSpy.wait());
    QCOMPARE(loadedSpy.count(), 0);
    proxy.verifyOnlySecureRequests();
}

void InstallationTest::testInsecureProvider_data()
{
    QTest::addColumn<QByteArray>("providersKey");
    QTest::addColumn<QByteArray>("providersFile");
    QTest::addColumn<bool>("search"); // Whether the URL is only used once searching for entries
    QTest::addColumn<QUrl>("url");

    const QByteArray local("UseLocalProvidersFile=true");
    QTest::newRow("ProvidersUrl") << QByteArray("ProvidersUrl=http://example.invalid/providers.xml") << QByteArray() << false
                                  << QUrl(QStringLiteral("http://example.invalid/providers.xml"));
    QTest::newRow("static") << local
                            << QByteArray(
                                   "<knewstuffproviders><provider downloadurl=\"http://example.invalid/feed.xml\" "
                                   "nouploadurl=\"https://example.invalid/\"><title>test</title></provider></knewstuffproviders>")
                            << true << QUrl(QStringLiteral("http://example.invalid/feed.xml"));
#ifdef SYNDICATION_FOUND
    QTest::newRow("opds") << local
                          << QByteArray(
                                 "<knewstuffproviders><provider type=\"opds\" downloadurl=\"http://example.invalid/opds.xml\">"
                                 "<title>test</title></provider></knewstuffproviders>")
                          << true << QUrl(QStringLiteral("http://example.invalid/opds.xml"));
#endif
}

void InstallationTest::testInsecureProvider()
{
    QFETCH(QByteArray, providersKey);
    QFETCH(QByteArray, providersFile);
    QFETCH(bool, search);
    QFETCH(QUrl, url);

    RecordingProxy proxy;
    QVERIFY(proxy.start());

    QTemporaryDir dir;
    const auto writeFile = [&dir](const QString &name, const QByteArray &data) {
        QFile file(dir.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
    };
    QVERIFY(writeFile(QStringLiteral("insecure.knsrc"), "[KNewStuff]\nTargetDir=demo\n" + providersKey + '\n'));
    QVERIFY(writeFile(QStringLiteral("insecure.providers"), providersFile));

    EngineBase engine;
    QSignalSpy errorSpy(&engine, &EngineBase::signalErrorCode);
    QSignalSpy loadedSpy(&engine, &EngineBase::signalProvidersLoaded);
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Using HTTPS instead of the insecure URL")));
    QVERIFY(engine.init(dir.filePath(QStringLiteral("insecure.knsrc"))));
    if (search) {
        QVERIFY(loadedSpy.wait());
        QCOMPARE(errorSpy.count(), 0);
        engine.search(SearchRequest())->fetch();
    }
    QVERIFY(errorSpy.wait());
    QCOMPARE(errorSpy.count(), 1);
    QCOMPARE(errorSpy.at(0).at(0).value<KNSCore::ErrorCode::ErrorCode>(), KNSCore::ErrorCode::ProviderError);
    const QString message = errorSpy.at(0).at(1).toString();
    QVERIFY2(message.contains(QLatin1String("using a secure connection")), qPrintable(message));
    QVERIFY2(message.contains(url.toString()), qPrintable(message));
    QCOMPARE(errorSpy.at(0).at(2).toUrl(), url);
    proxy.verifyOnlySecureRequests();
}

QTEST_MAIN(InstallationTest)

#include "installationtest.moc"
