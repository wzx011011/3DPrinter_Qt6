#include "core/services/VibeQuality.h"
#include "core/util/RuntimeResources.h"

#include <libslic3r/TriangleMesh.hpp>
#include <QBuffer>
#include <QJsonDocument>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>
#include <cmath>

using namespace OWzx;
using namespace OWzx::VibeVision;

class VibeVisionTests : public QObject {
  Q_OBJECT

  static QString png(Qt::GlobalColor color)
  {
    QImage image(2, 2, QImage::Format_RGB32);
    image.fill(color);
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    image.save(&buf, "PNG");
    return QString::fromLatin1(buf.data().toBase64());
  }

  static PartFrame frame(Slic3r::TriangleMesh m, double x = 0)
  {
    PartFrame f{std::make_shared<Slic3r::TriangleMesh>(std::move(m)), {}};
    f.matrix[0] = f.matrix[5] = f.matrix[10] = f.matrix[15] = 1;
    f.matrix[12] = x;
    return f;
  }

  static PartMesh bar(double length, float x = 0)
  {
    auto mesh = Slic3r::make_cube(length, 4, 4);
    mesh.translate(x, 0, 0);
    return frame(std::move(mesh)).mesh;
  }

  static Geometry local(double length)
  {
    PartTarget t;
    t.selected = frame(Slic3r::make_cube(10,4,4));
    return evaluateGeometry(t, bar(length), false);
  }

  static Review revise(int score, const QString &prompt = QStringLiteral("extend"))
  {
    return {false, QStringLiteral("too short"), prompt, score, {QStringLiteral("gap")}};
  }

  static Review accept(int score = 90)
  {
    return {true, QStringLiteral("fits"), {}, score, {}};
  }

private slots:
#ifdef Q_OS_WIN
  void deployedReconstructionRunner()
  {
    const QString relative = QStringLiteral("scripts/cad/vibe_reconstruct.py");
    QFile source(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(relative));
    QFile deployed(runtimeResources().filePath(relative));
    QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(source.errorString()));
    QVERIFY2(deployed.open(QIODevice::ReadOnly), qPrintable(deployed.errorString()));
    QVERIFY(!QFileInfo(deployed).isSymLink());
    QVERIFY(QFileInfo(source).canonicalFilePath() != QFileInfo(deployed).canonicalFilePath());
    QVERIFY(source.size() > 0);
    QCOMPARE(deployed.readAll(), source.readAll());
  }
#endif
  void codexProcess()
  {
    using namespace std::chrono_literals;
    NativeAiAgentRuntime::Config cfg;
    cfg.protocol = AiApiProtocol::CliCodex;
    cfg.baseUrl = QCoreApplication::applicationFilePath();
    cfg.model = QStringLiteral("gpt-6.3-astra");
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    QCOMPARE(codexDesign(cfg,"design",{},cancelled,true).text,QStringLiteral("max"));
    QCOMPARE(codexDesign(cfg,"design",{},cancelled,false).text,QStringLiteral("high"));
    cfg.model = QStringLiteral("other");
    QCOMPARE(codexDesign(cfg,"design",{},cancelled,true).text,QStringLiteral("high"));
    cfg.model = QStringLiteral("stall");
    const auto timeout = codexDesign(cfg,"design",{},cancelled,true,100ms);
    QVERIFY(timeout.timedOut && timeout.text.isEmpty());
    auto running = QtConcurrent::run([cfg,cancelled] {
      return codexDesign(cfg,"design",{},cancelled,true,5s);
    });
    QTest::qWait(150);
    cancelled->store(true);
    QTRY_VERIFY_WITH_TIMEOUT(running.isFinished(),1000);
    const auto stopped = running.result();
    QVERIFY(!stopped.timedOut && stopped.text.isEmpty());
    cancelled->store(false);
    cfg.baseUrl += QStringLiteral(".missing");
    const auto invalid = codexDesign(cfg,"design",{},cancelled,false);
    QVERIFY(!invalid.timedOut && invalid.text.isEmpty());
  }

  void transport_data()
  {
    QTest::addColumn<bool>("anthropic");
    QTest::newRow("anthropic") << true;
    QTest::newRow("openai") << false;
  }

  void transport()
  {
    QFETCH(bool, anthropic);
    using Runtime = NativeAiAgentRuntime;
    Runtime runtime(nullptr);
    Runtime::Config config;
    config.apiKey = QStringLiteral("test");
    config.baseUrl = QStringLiteral("https://example.invalid");
    config.protocol = anthropic ? AiApiProtocol::Anthropic : AiApiProtocol::OpenAi;
    runtime.configure(config);
    QList<QByteArray> bodies;
    Runtime::FinishedCallback finish;
    Runtime::ChunkCallback chunk;
    runtime.setRequestSenderForTest([&](const QUrl &, const auto &, const QByteArray &body,
                                        auto sendChunk, auto complete) -> Runtime::AbortCallback {
      bodies.append(body);
      chunk = sendChunk;
      finish = complete;
      return {};
    });
    const auto success = [&] {
      chunk(anthropic ? R"({"content":[{"type":"text","text":"ok"}],"stop_reason":"end_turn"})"
                      : R"({"choices":[{"message":{"role":"assistant","content":"ok"},"finish_reason":"stop"}]})");
      finish(200, {});
    };
    const auto first = png(Qt::red);
    const auto second = png(Qt::blue);
    const auto text = QStringLiteral("test request");
    QSignalSpy turns(&runtime, &Runtime::turnFinished);
    QVERIFY(!runtime.sendVisualMessage(text, {}));
    QVERIFY(runtime.sendMessage(text));
    QCOMPARE(bodies.size(), 1);
    QVERIFY(!bodies.last().contains("iVBOR"));
    success();
    QVERIFY(runtime.sendVisualMessage(text, {{QStringLiteral("front"), first}}));
    QCOMPARE(bodies.size(), 2);
    const auto messages = QJsonDocument::fromJson(bodies.last()).object().value("messages").toArray();
    QVERIFY(!messages.isEmpty());
    const auto blocks = messages.last().toObject().value("content").toArray();
    QCOMPARE(blocks.size(), 3);
    QCOMPARE(blocks.at(0).toObject().value("text").toString(), text);
    QCOMPARE(blocks.at(1).toObject().value("text").toString(), QStringLiteral("front"));
    const auto image = blocks.at(2).toObject();
    if (anthropic) {
      QCOMPARE(image.value("type").toString(), QStringLiteral("image"));
      const auto source = image.value("source").toObject();
      QCOMPARE(source.value("type").toString(), QStringLiteral("base64"));
      QCOMPARE(source.value("media_type").toString(), QStringLiteral("image/png"));
      QCOMPARE(source.value("data").toString(), first);
    } else {
      QCOMPARE(image.value("type").toString(), QStringLiteral("image_url"));
      QCOMPARE(image.value("image_url").toObject().value("url").toString(),
               QStringLiteral("data:image/png;base64,") + first);
    }
    success();
    QCOMPARE(turns.size(), 2);
    QVERIFY(!turns.last().first().toBool());
    QVERIFY(runtime.sendVisualMessage(text, {{QStringLiteral("rear"), second}}));
    QVERIFY(!bodies.last().contains(first.toLatin1()));
    QVERIFY(bodies.last().contains(second.toLatin1()));
    auto stale = finish;
    runtime.cancelTurn();
    QVERIFY(runtime.sendMessage(text));
    stale(422, {});
    QVERIFY(runtime.busy());
    QVERIFY(!bodies.last().contains("iVBOR"));
    success();
    QVERIFY(runtime.sendVisualMessage(text, {{QStringLiteral("rear"), second}}));
    finish(422, {});
    QCOMPARE(bodies.size(), 5);
    QVERIFY(!runtime.busy());
    QVERIFY(turns.last().first().toBool());

    config.protocol = AiApiProtocol::CliCodex;
    runtime.configure(config);
    QVERIFY(!runtime.sendVisualMessage(text, {{QStringLiteral("rear"), second}}));
  }

  void views()
  {
    const auto url = QStringLiteral("data:image/png;base64,") + png(Qt::green);
    const QStringList views{url, url, url, url};
    QCOMPARE(VibeVision::targetImages(views, {}, {}).size(), 4);
    QCOMPARE(VibeVision::reviewImages(views + views).size(), 8);
    QVERIFY(VibeVision::reviewImages(views).isEmpty());
    QVector<SurfaceView> maps(4);
    maps[2].side = 2;
    maps[2].faces = {0, 1, -1, 2};
    maps[2].depth = {-5, 5, 1000, 0};
    QImage area(2, 2, QImage::Format_Grayscale8);
    area.fill(0);
    area.scanLine(0)[1] = 255;
    SurfaceMask mask{area, {}, 1, 2};
    const auto images = VibeVision::targetImages(views, maps, mask);
    QCOMPARE(images.size(), 6);
    auto decode = [&](int i) {
      return QImage::fromData(QByteArray::fromBase64(images[i].base64Png.toLatin1()));
    };
    QCOMPARE(decode(4), area);
    auto depth = decode(5);
    QCOMPARE(depth.size(), area.size());
    QCOMPARE(qGray(depth.pixel(0, 1)), 0);
    QCOMPARE(qGray(depth.pixel(1, 0)), 255);
    QVERIFY(qGray(depth.pixel(0, 0)) < qGray(depth.pixel(1, 1)));
    maps.append(SurfaceView(maps[2]));
    mask.view = 4;
    const auto custom = VibeVision::targetImages(views + QStringList{url}, maps, mask);
    QCOMPARE(custom.size(), 7);
    QCOMPARE(custom[5].base64Png, images[4].base64Png);
    QCOMPARE(custom[6].base64Png, images[5].base64Png);
    mask.view = 2;
    maps.removeLast();
    maps[2].faces[1] = -1;
    QVERIFY(VibeVision::targetImages(views, maps, mask).isEmpty());
  }

  void reviews()
  {
    auto review = VibeVision::parseReview(QStringLiteral(R"({"decision":"accept","reason":"fits","prompt":""})"));
    QVERIFY(review && review->accept);
    QCOMPARE(review->score, -1);
    review = VibeVision::parseReview(QStringLiteral(R"({"decision":"revise","reason":"gap","prompt":" extend "})"));
    QVERIFY(review && !review->accept);
    QCOMPARE(review->prompt, QStringLiteral("extend"));
    QCOMPARE(review->reason, QStringLiteral("gap"));
    for (const auto *bad : {"{}", "accept", R"({"decision":"accept","reason":false,"prompt":""})",
                            R"({"decision":"revise","reason":"gap","prompt":" "})",
                            R"({"decision":"accept","reason":"ok","prompt":"change"})",
                            R"({"decision":"maybe","reason":"ok","prompt":"change"})"})
      QVERIFY(!VibeVision::parseReview(QString::fromLatin1(bad)));
  }

  void structuredReview()
  {
    const auto reply = QStringLiteral(R"({"decision":"revise","reason":"gap","prompt":"extend","score":%1,"issues":%2})");
    auto review = parseReview(reply.arg(QStringLiteral("78"), QStringLiteral(R"([" too short ","gap"])")));
    QVERIFY(review);
    QCOMPARE(review->score, 78);
    QCOMPARE(review->issues, QStringList({QStringLiteral("too short"), QStringLiteral("gap")}));
    for (const auto *bad : {"-1", "101", "82.3", "null", "false", R"("90")"})
      QVERIFY(!parseReview(reply.arg(QString::fromLatin1(bad), QStringLiteral("[]"))));
    for (const auto *bad : {"null", R"("text")", "[{}]", R"([" "])", R"(["a","b","c","d","e","f","g","h","i"])"})
      QVERIFY(!parseReview(reply.arg(QStringLiteral("72"), QString::fromLatin1(bad))));
    QVERIFY(!parseReview(QStringLiteral(R"({"decision":"accept","reason":"ok","prompt":"","score":99})")));
    QVERIFY(!parseReview(QStringLiteral(R"({"decision":"accept","reason":"ok","prompt":"","issues":[]})")));
    QVERIFY(!parseReview(QStringLiteral(R"({"decision":"accept","reason":"ok","prompt":"","score":84,"issues":[]})")));
    QVERIFY(!parseReview(QStringLiteral(R"({"decision":"accept","reason":"ok","prompt":"","score":95,"issues":["gap"]})")));
    QVERIFY(parseReview(QStringLiteral(R"({"decision":"accept","reason":"ok","prompt":"","score":85,"issues":[]})")));
  }

  void sameHostConflict()
  {
    // Both fingers belong to one sibling. The longer replacement hits the
    // second finger while retaining the larger original joint.
    PartTarget t;
    t.selected = frame(Slic3r::make_cube(10,4,4), 40);
    auto host = Slic3r::make_cube(4,4,4);
    auto other = Slic3r::make_cube(2,4,4);
    other.translate(16,0,0);
    host.merge(other);
    t.others = {frame(std::move(host), 40)};
    auto clean = evaluateGeometry(t, bar(11), true);
    QVERIFY(clean.valid && clean.assembly && !clean.incomplete);
    QVERIFY(std::abs(clean.reference.volume - 64) < 2);
    QVERIFY(std::abs(clean.joint.volume - 64) < 2);
    QVERIFY(!clean.missing() && !clean.shifted());
    QCOMPARE(clean.conflicts, 0);
    auto collision = evaluateGeometry(t, bar(20), true);
    QVERIFY(collision.valid && !collision.missing());
    QCOMPARE(collision.conflicts, 1);
    QVERIFY(std::abs(collision.outsideVolume - 32) < 3);
    auto misplaced = evaluateGeometry(t, bar(4,15), true);
    QVERIFY(misplaced.valid && misplaced.missing());
    QCOMPARE(misplaced.conflicts, 1);

    ReviewLoop loop;
    QVERIFY(loop.step(13, clean, revise(70)).revise);
    const auto result = loop.step(14, collision, accept(100));
    QCOMPARE(result.outcome, Outcome::Regression);
    QCOMPARE(result.bestSerial, 13);
    QVERIFY(!result.revise && result.prompt.isEmpty());
    ReviewLoop risk;
    QCOMPARE(risk.step(1, misplaced, accept()).outcome, Outcome::Uncertain);
  }

  void jointOffsetAndScope()
  {
    PartTarget t;
    t.selected = frame(Slic3r::make_cube(4,4,4), 30);
    t.others = {frame(Slic3r::make_cube(20,4,4), 28)};
    auto shifted = evaluateGeometry(t, bar(4,3), true);
    QVERIFY(shifted.valid && shifted.shifted() && !shifted.missing());
    QVERIFY(std::abs(shifted.offset - 3.) < .1);
    QCOMPARE(shifted.conflicts, 0);
    auto detached = evaluateGeometry(t, bar(4,30), true);
    QVERIFY(detached.valid && detached.missing());
    QCOMPARE(detached.conflicts, 0);
    auto sculpt = evaluateGeometry(t, bar(4,30), false);
    QVERIFY(sculpt.valid && !sculpt.assembly && !sculpt.missing());
    QVERIFY(sculpt.summary().isEmpty());
    auto aligned = evaluateGeometry(t, bar(5), true);
    ReviewLoop loop;
    QVERIFY(loop.step(1, shifted, revise(80)).revise);
    QCOMPARE(loop.step(2, aligned, accept(85)).outcome, Outcome::Accepted);
    QCOMPARE(loop.bestSerial(), 2);

    // A matching location alone is insufficient if the host changes.
    t.others = {frame(Slic3r::make_cube(1,4,4), 30), frame(Slic3r::make_cube(1,4,4), 34)};
    auto wrongHost = evaluateGeometry(t, bar(1,4), true);
    QVERIFY(wrongHost.missing());
    QCOMPARE(wrongHost.conflicts, 1);
    t.others.erase(t.others.begin());
    auto touching = evaluateGeometry(t, bar(4), true);
    QVERIFY(touching.valid && !touching.missing());
    QCOMPARE(touching.reference.volume, 0.);
    QCOMPARE(touching.conflicts, 0);
    t.others.front().matrix[0] = 0;
    auto incomplete = evaluateGeometry(t, bar(4), true);
    QVERIFY(incomplete.incomplete);
    ReviewLoop unknown;
    QCOMPARE(unknown.step(1, incomplete, accept()).outcome, Outcome::Uncertain);
    QCOMPARE(unknown.bestSerial(), 0);
  }

  void invalidGeometry()
  {
    PartTarget t;
    t.selected = frame(Slic3r::make_cube(4,4,4));
    QVERIFY(!evaluateGeometry(t, {}, true).valid);
    auto empty = std::make_shared<Slic3r::TriangleMesh>();
    QVERIFY(!evaluateGeometry(t, empty, true).valid);
    auto split = Slic3r::make_cube(4,4,4);
    split.merge(*bar(2,10));
    QVERIFY(!evaluateGeometry(t, frame(std::move(split)).mesh, true).valid);
    auto damaged = std::make_shared<Slic3r::TriangleMesh>(Slic3r::make_cube(4,4,4));
    damaged->its.indices.front()[1] = -1;
    QVERIFY(!evaluateGeometry(t, damaged, true).valid);
    ReviewLoop loop;
    QVERIFY(loop.step(9, local(4), revise(70)).revise);
    QCOMPARE(loop.step(10, {}, accept()).outcome, Outcome::Invalid);
    QCOMPARE(loop.bestSerial(), 9);
  }

  void stopRules()
  {
    const auto first = local(4), second = local(5), third = local(6);
    ReviewLoop limit;
    QVERIFY(limit.step(11, first, revise(20)).revise);
    QVERIFY(limit.step(12, second, revise(50, QStringLiteral("thicken"))).revise);
    const auto last = limit.step(13, third, revise(60, QStringLiteral("round edges")));
    QVERIFY(!last.revise && last.prompt.isEmpty());
    QCOMPARE(last.outcome, Outcome::Limit);
    QCOMPARE(limit.bestSerial(), 13);
    QCOMPARE(limit.step(14, local(7), accept()).outcome, Outcome::Limit);
    QCOMPARE(limit.rounds(), 3);

    ReviewLoop worse;
    QVERIFY(worse.step(1, first, revise(77)).revise);
    QCOMPARE(worse.step(2, second, revise(50)).outcome, Outcome::Regression);
    QCOMPARE(worse.bestSerial(), 1);
    ReviewLoop duplicate;
    QVERIFY(duplicate.step(1, first, revise(60)).revise);
    QCOMPARE(duplicate.step(2, local(4), accept()).outcome, Outcome::Repeated);
    QCOMPARE(duplicate.bestSerial(), 1);
    ReviewLoop repeated;
    QVERIFY(repeated.step(1, first, revise(70)).revise);
    QCOMPARE(repeated.step(2, second, revise(80, QStringLiteral(" EXTEND "))).outcome, Outcome::Repeated);
    QCOMPARE(repeated.bestSerial(), 2);
    ReviewLoop done;
    QCOMPARE(done.step(11, first, accept()).outcome, Outcome::Accepted);
    QCOMPARE(done.rounds(), 1);
    QCOMPARE(done.bestSerial(), 11);
  }

  void malformedReviewKeepsBest()
  {
    auto unresolved = accept();
    unresolved.issues = QStringList{QStringLiteral("still detached")};
    for (const Review &review : {accept(-1), accept(101), accept(84), unresolved, revise(55, {})}) {
      ReviewLoop loop;
      QVERIFY(loop.step(8, local(5), revise(60)).revise);
      const auto result = loop.step(9, local(6), review);
      QCOMPARE(result.outcome, Outcome::Invalid);
      QCOMPARE(result.bestSerial, 8);
      QVERIFY(!result.revise && result.prompt.isEmpty());
    }
    ReviewLoop first;
    QCOMPARE(first.step(10, local(4), accept(-1)).bestSerial, 0);
  }
};
int main(int argc, char **argv)
{
  QCoreApplication app(argc,argv);
  const auto args = app.arguments();
  // Offline child process for the production QProcess transport. Never
  // resolve the user's Codex executable or use its login in this test.
  if (args.value(1) == "exec") {
    if (args.value(args.indexOf("-m")+1) == "stall") {
      QThread::sleep(10);
      return 1;
    }
    if (!args.contains("-o") || !args.contains("--ignore-user-config") ||
        !args.contains("--ephemeral") || !args.contains("read-only")) return 2;
    // The offline CLI child must receive this as a configuration override,
    // not as part of the design prompt or the model argument.
    const int docs = args.indexOf("project_doc_max_bytes=0");
    if (docs <= 0 || args.at(docs - 1) != "-c") return 5;
    QFile output(args.value(args.indexOf("-o")+1));
    if (!output.open(QIODevice::NewOnly | QIODevice::WriteOnly)) return 3;
    if (args.contains("model_reasoning_effort=\"max\"")) output.write("max");
    else if (args.contains("model_reasoning_effort=\"high\"")) output.write("high");
    else return 4;
    return 0;
  }
  VibeVisionTests tests;
  return QTest::qExec(&tests,argc,argv);
}
#include "VibeVisionTests.moc"
