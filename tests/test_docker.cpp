#include "platform/docker.h"

#include <QtTest>

using namespace lazycoder;

class TestDocker : public QObject {
  Q_OBJECT
private slots:
  void containersAreMatchedByComposeDirOrMounts()
  {
    const QString root = QStringLiteral("/home/sanjaim/Desktop/Projects/telegram_stream");
    const auto labels = [](const QJsonObject &value) {
      return QJsonObject{{QStringLiteral("Config"), QJsonObject{{QStringLiteral("Labels"), value}}}};
    };
    QVERIFY(DockerService::containerInProject(
        labels({{QStringLiteral("com.docker.compose.project.working_dir"), root + QStringLiteral("/backend")}}), root));
    QVERIFY(DockerService::containerInProject(
        QJsonObject{{QStringLiteral("Config"), QJsonObject{}},
                    {QStringLiteral("Mounts"), QJsonArray{QJsonObject{{QStringLiteral("Source"), root + QStringLiteral("/data")}}}}},
        root));
    // Containers from other projects never leak in.
    QVERIFY(!DockerService::containerInProject(
        labels({{QStringLiteral("com.docker.compose.project.working_dir"), QStringLiteral("/home/sanjaim/Desktop/Projects/Learn")}}), root));
    QVERIFY(!DockerService::containerInProject(
        QJsonObject{{QStringLiteral("Config"), QJsonObject{}},
                    {QStringLiteral("Mounts"), QJsonArray{QJsonObject{{QStringLiteral("Source"), QStringLiteral("/var/lib/postgres")}}}}},
        root));
    // A parent project only owns a nested workspace's containers the other way round.
    QVERIFY(!DockerService::containerInProject(
        labels({{QStringLiteral("com.docker.compose.project.working_dir"), QStringLiteral("/home/sanjaim/Desktop/Projects")}}), root));
    QVERIFY(DockerService::containerInProject(
        labels({{QStringLiteral("com.docker.compose.project.working_dir"), root}}),
        QStringLiteral("/home/sanjaim/Desktop/Projects")));
    // A sibling sharing the prefix is not inside the project.
    QVERIFY(!DockerService::containerInProject(
        labels({{QStringLiteral("com.docker.compose.project.working_dir"), root + QStringLiteral("_old")}}), root));
    QVERIFY(!DockerService::containerInProject(QJsonObject{}, root));
  }

  void volumesAreMatchedByLabelProjectOrPrefix()
  {
    const QString root = QStringLiteral("/home/sanjaim/Desktop/Projects/telegram_stream");
    const QStringList projects{QStringLiteral("telegram_stream")};
    QVERIFY(DockerService::volumeInProject(
        QJsonObject{{QStringLiteral("Name"), QStringLiteral("x")},
                    {QStringLiteral("Labels"), QJsonObject{{QStringLiteral("com.docker.compose.project"), QStringLiteral("telegram_stream")}}}},
        root, projects));
    QVERIFY(DockerService::volumeInProject(QJsonObject{{QStringLiteral("Name"), QStringLiteral("telegram_stream_pgdata")}}, root, projects));
    QVERIFY(!DockerService::volumeInProject(QJsonObject{{QStringLiteral("Name"), QStringLiteral("other_pgdata")}}, root, projects));
    QVERIFY(DockerService::volumeInProject(
        QJsonObject{{QStringLiteral("Name"), QStringLiteral("x")},
                    {QStringLiteral("Labels"), QJsonObject{{QStringLiteral("com.docker.compose.project.working_dir"), root + QStringLiteral("/db")}}}},
        root, {}));
    QVERIFY(!DockerService::volumeInProject(QJsonObject{{QStringLiteral("Name"), QStringLiteral("x")}}, root, {}));
  }

  void rejectsUnknownActionsAndIds()
  {
    DockerService service(QStringLiteral("/tmp"));
    QString error;
    QVERIFY(!service.action(QStringLiteral("abc123"), QStringLiteral("explode"), &error));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!service.action(QStringLiteral("not-a-container"), QStringLiteral("stop"), &error));
    QVERIFY(!error.isEmpty());
  }
};

QTEST_MAIN(TestDocker)
#include "test_docker.moc"
