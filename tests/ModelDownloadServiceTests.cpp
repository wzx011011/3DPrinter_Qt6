#include "core/services/ModelDownloadService.h"

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QTemporaryDir>
#include <QtNetwork>
#include <QtTest>

/// Loopback file server: serves a fixed payload on /file.bin (with
/// Content-Length) and /big.bin slowly enough to exercise cancel.
class DownloadStub : public QObject
{
  Q_OBJECT
public:
  QByteArray payload;
  int hits = 0;
  /// trickle: send headers + first 100 bytes only, then hold the socket —
  /// guarantees the client-side download stays in flight for cancel tests.
  bool trickle = false;

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer = QByteArray{}]() mutable {
        buffer += socket->readAll();
        if (!buffer.contains("\r\n\r\n"))
          return;
        hits++;
        const QByteArray head = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: "
                                + QByteArray::number(payload.size()) + "\r\nConnection: close\r\n\r\n";
        if (trickle) {
          socket->write(head + payload.left(100)); // body held: in-flight
        } else {
          socket->write(head + payload);
          socket->disconnectFromHost();
        }
        buffer.clear();
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });
    return true;
  }
  int port() const { return server_.serverPort(); }

private:
  QTcpServer server_;
};

class ModelDownloadServiceTests : public QObject
{
  Q_OBJECT

  QTemporaryDir dir_;

private slots:
  void initTestCase()
  {
    QVERIFY(dir_.isValid());
  }

  void downloadWritesFileAndSignals()
  {
    DownloadStub stub;
    stub.payload = QByteArray(2048, 'A');
    QVERIFY(stub.start());

    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QSignalSpy finishedSpy(&svc, &ModelDownloadService::downloadFinished);
    QSignalSpy failedSpy(&svc, &ModelDownloadService::downloadFailed);

    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    connect(&svc, &ModelDownloadService::downloadFinished, &loop,
            &QEventLoop::quit);
    connect(&svc, &ModelDownloadService::downloadFailed, &loop,
            &QEventLoop::quit);
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/file.bin").arg(stub.port()),
                      QStringLiteral("u1"), QStringLiteral("m1"),
                      QStringLiteral("f1"), QStringLiteral("stl"),
                      QStringLiteral("benchy"));
    loop.exec();

    QVERIFY(failedSpy.isEmpty());
    QCOMPARE(finishedSpy.count(), 1);
    const QString path = finishedSpy.first().at(1).toString();
    QVERIFY(path.contains(QStringLiteral("/u1/models/m1/")));
    QVERIFY(path.endsWith(QStringLiteral("benchy.stl")));
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), stub.payload);
    QVERIFY(!QFile::exists(path + QStringLiteral(".part")));
  }

  void cancelFromStartNotification()
  {
    DownloadStub stub;
    QVERIFY(stub.start());
    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QSignalSpy canceled(&svc, &ModelDownloadService::downloadCanceled);
    connect(&svc, &ModelDownloadService::stateChanged, &svc, [&] {
      if (svc.busy()) svc.cancelLatest();
    });
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/f").arg(stub.port()),
                      "u", "m", "cancel", "stl", "cancel");
    QTRY_VERIFY_WITH_TIMEOUT(!svc.busy(), 1000);
    QCOMPARE(canceled.size(), 1);
  }

  void latestFallsBackToPendingFile()
  {
    DownloadStub slow, fast;
    slow.trickle = true;
    slow.payload = QByteArray(2048, 's');
    fast.payload = "done";
    QVERIFY(slow.start());
    QVERIFY(fast.start());
    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QSignalSpy done(&svc, &ModelDownloadService::downloadFinished);
    QSignalSpy canceled(&svc, &ModelDownloadService::downloadCanceled);
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/f").arg(slow.port()),
                      "u", "m", "a/b", "stl", "older");
    QTRY_VERIFY(slow.hits);
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/f").arg(fast.port()),
                      "u", "m", "a_b", "stl", "newer");
    QTRY_COMPARE(done.size(), 1);
    QCOMPARE(svc.currentName(), QStringLiteral("older"));
    QVERIFY(svc.progressPercent() < 100);
    svc.cancelLatest();
    QTRY_COMPARE(canceled.size(), 1);
    QCOMPARE(canceled.first().first().toString(), QStringLiteral("a/b"));
    QVERIFY(!svc.busy());
  }

  void emptyDownloadNeverImports()
  {
    DownloadStub stub;
    QVERIFY(stub.start());
    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QSignalSpy failed(&svc, &ModelDownloadService::downloadFailed);
    QSignalSpy done(&svc, &ModelDownloadService::downloadFinished);
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/f").arg(stub.port()),
                      "u", "m", "zero", "3mf", "zero");
    QTRY_VERIFY(!svc.busy());
    QCOMPARE(failed.size(), 1);
    QVERIFY(done.isEmpty());
  }

  void shutdownRemovesPartialDownloads()
  {
    DownloadStub slow;
    slow.trickle = true;
    slow.payload = QByteArray(2048, 's');
    QVERIFY(slow.start());
    QTemporaryDir root;
    QDir folder(root.filePath("u/models/m"));
    {
      ModelDownloadService svc;
      svc.setDownloadRoot(root.path());
      for (const auto &id : {"a/b", "a_b"})
        svc.startDownload(QStringLiteral("http://127.0.0.1:%1/f").arg(slow.port()),
                          "u", "m", id, "stl", "same");
      QTRY_COMPARE(slow.hits, 2);
      QCOMPARE(folder.entryList(QDir::Files | QDir::Hidden).size(), 2);
    }
    QVERIFY(folder.entryList(QDir::Files | QDir::Hidden).isEmpty());
  }

  void duplicateNamesGetNumberedSuffix()
  {
    DownloadStub stub;
    stub.payload = "x";
    QVERIFY(stub.start());

    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QStringList paths;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    connect(&svc, &ModelDownloadService::downloadFailed, &loop, &QEventLoop::quit);
    connect(&svc, &ModelDownloadService::downloadFinished,
            [&](const QString &, const QString &path) {
              paths << path;
              if (paths.size() == 3)
                loop.quit();
            });
    for (int i = 0; i < 3; ++i) {
      svc.startDownload(QStringLiteral("http://127.0.0.1:%1/f.bin").arg(stub.port()),
                        QStringLiteral("u1"), QStringLiteral("m1"),
                        QStringLiteral("dup%1").arg(i), QStringLiteral("stl"),
                        QStringLiteral("same-name"));
    }
    loop.exec();
    QCOMPARE(paths.size(), 3);
    QVERIFY(paths.at(0).endsWith(QStringLiteral("same-name.stl")));
    QVERIFY(paths.at(1).endsWith(QStringLiteral("same-name (1).stl")));
    QVERIFY(paths.at(2).endsWith(QStringLiteral("same-name (2).stl")));
  }

  void cancelRemovesPartFile()
  {
    DownloadStub stub;
    stub.trickle = true;
    stub.payload = QByteArray(1 << 20, 'B');
    QVERIFY(stub.start());

    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QEventLoop loop;
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    QSignalSpy canceledSpy(&svc, &ModelDownloadService::downloadCanceled);
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/big.bin").arg(stub.port()),
                      QStringLiteral("u1"), QStringLiteral("m1"),
                      QStringLiteral("c1"), QStringLiteral("3mf"),
                      QStringLiteral("big"));
    QTimer::singleShot(50, &svc, [&svc]() { svc.cancel(QStringLiteral("c1")); });
    loop.exec();

    QCOMPARE(canceledSpy.count(), 1);
    QVERIFY(!svc.busy());
  }

  void webSuppliedPathsStayUnderDownloadRoot()
  {
    // C5 (review 2026-11-03): name/userId/modelId/fileFormat come from the
    // mall page. Traversal, executable formats and non-https remote URLs are
    // refused or neutralised; the file always lands under the download root.
    DownloadStub stub;
    stub.payload = QByteArray(64, 'B');
    QVERIFY(stub.start());

    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    QSignalSpy finishedSpy(&svc, &ModelDownloadService::downloadFinished);
    QSignalSpy failedSpy(&svc, &ModelDownloadService::downloadFailed);

    // Executable format: refused before any request.
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/x.bin").arg(stub.port()),
                      QStringLiteral("u1"), QStringLiteral("m1"),
                      QStringLiteral("evil1"), QStringLiteral("bat"),
                      QStringLiteral("../../../../Startup/x"));
    QCOMPARE(failedSpy.count(), 1);
    // Remote plain http: refused.
    svc.startDownload(QStringLiteral("http://example.com/x.stl"),
                      QStringLiteral("u1"), QStringLiteral("m1"),
                      QStringLiteral("evil2"), QStringLiteral("stl"),
                      QStringLiteral("x"));
    QCOMPARE(failedSpy.count(), 2);
    QCOMPARE(stub.hits, 0);

    // Traversal in every component: neutralised, lands under the root.
    QEventLoop loop;
    connect(&svc, &ModelDownloadService::downloadFinished, &loop, &QEventLoop::quit);
    connect(&svc, &ModelDownloadService::downloadFailed, &loop, &QEventLoop::quit);
    svc.startDownload(QStringLiteral("http://127.0.0.1:%1/x.bin").arg(stub.port()),
                      QStringLiteral("../../u"), QStringLiteral("..\\..\\m"),
                      QStringLiteral("../f"), QStringLiteral(".STL"),
                      QStringLiteral("../../../../escape"));
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(finishedSpy.count(), 1);
    const QString path = finishedSpy.first().at(1).toString();
    const QString root = QDir::cleanPath(QFileInfo(dir_.path()).absoluteFilePath());
    QVERIFY2(QDir::cleanPath(QFileInfo(path).absoluteFilePath()).startsWith(root + QLatin1Char('/')),
             qPrintable(path));
    QVERIFY(!path.contains(QStringLiteral("..")));
    QVERIFY(path.endsWith(QStringLiteral(".stl")));
    QVERIFY(QFile::exists(path));
  }

  void stateReportShapes()
  {
    ModelDownloadService svc;
    svc.setDownloadRoot(dir_.path());
    const QVariantMap state = svc.downloadState();
    QVERIFY(state.value(QStringLiteral("models")).toList().isEmpty());
    QVERIFY(state.value(QStringLiteral("3mfs")).toList().isEmpty());
    // forgetting an unknown id is a no-op
    svc.forgetDownload(QStringLiteral("nope"));
    QCOMPARE(svc.activeCount(), 0);
  }
};

QTEST_MAIN(ModelDownloadServiceTests)
#include "ModelDownloadServiceTests.moc"
