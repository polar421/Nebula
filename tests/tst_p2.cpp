// SPDX-License-Identifier: GPL-3.0-or-later
// P2 contract tests: schema validation, scoped test authorization and
// loopback-only test streaming rules.
#include "control/Control.h"
#include "core/TestAuthorization.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

using namespace nb;

namespace {

QJsonObject objectSchema(const QJsonObject &properties, const QJsonArray &required = {})
{
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"), required},
                       {QStringLiteral("additionalProperties"), false}};
}

bool writeFile(const QString &path, const QByteArray &data, mode_t mode)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (f.write(data) != data.size())
        return false;
    f.close();
    return ::chmod(QFile::encodeName(path).constData(), mode) == 0;
}

QByteArray authJson(const QString &session, const QString &expires,
                    const QStringList &ops, const QStringList &tempDirs)
{
    QJsonObject o{{QStringLiteral("mode"), QStringLiteral("automated-testing")},
                  {QStringLiteral("session_id"), session},
                  {QStringLiteral("project_dir"), QDir::currentPath()},
                  {QStringLiteral("expires_at"), expires},
                  {QStringLiteral("authorized_operations"), QJsonArray::fromStringList(ops)},
                  {QStringLiteral("temp_dirs"), QJsonArray::fromStringList(tempDirs)},
                  {QStringLiteral("destinations"), QJsonArray{QStringLiteral("rtmp://127.0.0.1")}},
                  {QStringLiteral("allow_git"), false}};
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

} // namespace

class TestP2 : public QObject {
    Q_OBJECT
private slots:
    void cleanup()
    {
        qunsetenv("NEBULA_TEST_AUTHORIZATION");
    }

    void schemaValidatorHandlesObjectContract()
    {
        QJsonObject widthProp;
        widthProp.insert(QStringLiteral("type"), QStringLiteral("integer"));
        widthProp.insert(QStringLiteral("minimum"), 16);
        widthProp.insert(QStringLiteral("maximum"), 8192);
        QJsonObject modeProp;
        modeProp.insert(QStringLiteral("type"), QStringLiteral("string"));
        modeProp.insert(QStringLiteral("enum"), QJsonArray{QStringLiteral("quality"), QStringLiteral("cbr")});
        QJsonObject heightProp;
        heightProp.insert(QStringLiteral("type"), QStringLiteral("number"));
        QJsonObject itemProp;
        itemProp.insert(QStringLiteral("type"), QStringLiteral("string"));
        QJsonObject tagsProp;
        tagsProp.insert(QStringLiteral("type"), QStringLiteral("array"));
        tagsProp.insert(QStringLiteral("items"), itemProp);
        tagsProp.insert(QStringLiteral("minItems"), 1);
        QJsonObject props;
        props.insert(QStringLiteral("width"), widthProp);
        props.insert(QStringLiteral("mode"), modeProp);
        props.insert(QStringLiteral("height"), heightProp);
        props.insert(QStringLiteral("tags"), tagsProp);
        const QJsonObject schema = objectSchema(props, QJsonArray{QStringLiteral("width"), QStringLiteral("mode")});

        QString error;
        QJsonObject valid{{QStringLiteral("width"), 1920},
                          {QStringLiteral("mode"), QStringLiteral("cbr")},
                          {QStringLiteral("height"), 1080.5},
                          {QStringLiteral("tags"), QJsonArray{QStringLiteral("a")}}};
        QVERIFY2(Control::validateSchema(schema, valid, &error), qPrintable(error));

        QJsonObject missing = valid;
        missing.remove(QStringLiteral("mode"));
        QVERIFY(!Control::validateSchema(schema, missing, &error));
        QVERIFY(error.contains(QStringLiteral("mode")));

        QJsonObject extra = valid;
        extra.insert(QStringLiteral("unknown"), true);
        QVERIFY(!Control::validateSchema(schema, extra, &error));
        QVERIFY(error.contains(QStringLiteral("unknown")));

        QJsonObject wrongType = valid;
        wrongType.insert(QStringLiteral("width"), QStringLiteral("1920"));
        QVERIFY(!Control::validateSchema(schema, wrongType, &error));
        QVERIFY(error.contains(QStringLiteral("width")));

        QJsonObject fractional = valid;
        fractional.insert(QStringLiteral("width"), 1920.5);
        QVERIFY(!Control::validateSchema(schema, fractional, &error));

        QJsonObject low = valid;
        low.insert(QStringLiteral("width"), 8);
        QVERIFY(!Control::validateSchema(schema, low, &error));
        QVERIFY(error.contains(QStringLiteral("at least")));

        QJsonObject high = valid;
        high.insert(QStringLiteral("width"), 9000);
        QVERIFY(!Control::validateSchema(schema, high, &error));
        QVERIFY(error.contains(QStringLiteral("at most")));

        QJsonObject badEnum = valid;
        badEnum.insert(QStringLiteral("mode"), QStringLiteral("vbr"));
        QVERIFY(!Control::validateSchema(schema, badEnum, &error));
        QVERIFY(error.contains(QStringLiteral("enum")));

        QJsonObject badArray = valid;
        badArray.insert(QStringLiteral("tags"), QJsonArray{QJsonValue(42)});
        QVERIFY(!Control::validateSchema(schema, badArray, &error));
        QVERIFY(error.contains(QStringLiteral("tags[0]")));

        QJsonObject emptyArray = valid;
        emptyArray.insert(QStringLiteral("tags"), QJsonArray{});
        QVERIFY(!Control::validateSchema(schema, emptyArray, &error));

        QJsonObject numberAllowed = valid;
        numberAllowed.insert(QStringLiteral("height"), 1080);
        QVERIFY2(Control::validateSchema(schema, numberAllowed, &error), qPrintable(error));

        // Alias fields and nullable extensions remain accepted when declared.
        const QJsonObject aliasSchema = objectSchema(
            {{QStringLiteral("mute"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
             {QStringLiteral("muted"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
             {QStringLiteral("note"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                  {QStringLiteral("nullable"), true}}}});
        QString aliasError;
        QVERIFY(Control::validateSchema(aliasSchema,
                                        QJsonObject{{QStringLiteral("mute"), true},
                                                    {QStringLiteral("muted"), false},
                                                    {QStringLiteral("note"), QJsonValue::Null}},
                                        &aliasError));
    }

    void loopbackUrlDetection()
    {
        QVERIFY(isLoopbackRtmpUrl(QStringLiteral("rtmp://127.0.0.1:1935/live")));
        QVERIFY(isLoopbackRtmpUrl(QStringLiteral("rtmp://localhost/live/key")));
        QVERIFY(isLoopbackRtmpUrl(QStringLiteral("rtmp://[::1]:1935/live")));
        QVERIFY(!isLoopbackRtmpUrl(QStringLiteral("rtmp://192.168.1.5/live")));
        QVERIFY(!isLoopbackRtmpUrl(QStringLiteral("rtmp://example.com/live")));
        QVERIFY(!isLoopbackRtmpUrl(QStringLiteral("rtmp://127.example.com/live")));
        QVERIFY(!isLoopbackRtmpUrl(QStringLiteral("rtmp://127.0.0.1@example.com/live")));
        QVERIFY(!isLoopbackRtmpUrl(QStringLiteral("https://127.0.0.1/live")));
        QVERIFY(!isLoopbackRtmpUrl(QString()));
    }

    void tempPathDetection()
    {
        QVERIFY(isInsideTempPath(QStringLiteral("/tmp/nebula-test/recording.mkv")));
        QVERIFY(isInsideTempPath(QStringLiteral("/var/tmp/nebula-test/recording.mkv")));
        QVERIFY(!isInsideTempPath(QStringLiteral("/home/user/Videos/Nebula/recording.mkv")));
        QVERIFY(!isInsideTempPath(QStringLiteral("/tmp/../home/user/recording.mkv")));
        QVERIFY(!isInsideTempPath(QString()));
    }

    void testAuthorizationMissingAndMalformedFailClosed()
    {
        QVERIFY(!TestAuthorization::fromEnvironment().active());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("auth.json"));

        QVERIFY(writeFile(path, "{not json", 0600));
        qputenv("NEBULA_TEST_AUTHORIZATION", QFile::encodeName(path));
        TestAuthorization bad = TestAuthorization::fromEnvironment();
        QVERIFY(!bad.valid);
        QVERIFY(!bad.active());
        QVERIFY(!bad.error.isEmpty());

        QVERIFY(writeFile(path, authJson(QStringLiteral("s1"), QStringLiteral("2035-01-01T00:00:00Z"),
                                         {QStringLiteral("recording")}, {dir.path()}),
                          0644));
        TestAuthorization insecure = TestAuthorization::fromEnvironment();
        QVERIFY(!insecure.active());
        QVERIFY(insecure.error.contains(QStringLiteral("group or other")));

        QVERIFY(writeFile(path, authJson(QStringLiteral("s1"), QStringLiteral("2035-01-01T00:00:00Z"),
                                         {QStringLiteral("recording")}, {}),
                          0600));
        TestAuthorization noTemp = TestAuthorization::fromEnvironment();
        QVERIFY(!noTemp.active());
        QVERIFY(noTemp.error.contains(QStringLiteral("temp_dirs")));

        QJsonObject wrongMode = QJsonDocument::fromJson(
            authJson(QStringLiteral("s1"), QStringLiteral("2035-01-01T00:00:00Z"),
                     {QStringLiteral("recording")}, {dir.path()})).object();
        wrongMode.insert(QStringLiteral("mode"), QStringLiteral("production"));
        QVERIFY(writeFile(path, QJsonDocument(wrongMode).toJson(QJsonDocument::Compact), 0600));
        QVERIFY(!TestAuthorization::fromEnvironment().active());

        const QString link = dir.filePath(QStringLiteral("auth-link.json"));
        QVERIFY(::symlink(QFile::encodeName(path).constData(),
                          QFile::encodeName(link).constData()) == 0);
        qputenv("NEBULA_TEST_AUTHORIZATION", QFile::encodeName(link));
        QVERIFY(!TestAuthorization::fromEnvironment().active());
    }

    void testAuthorizationIsScopedAndExpires()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QTemporaryDir allowed;
        QVERIFY(allowed.isValid());
        const QString authPath = dir.filePath(QStringLiteral("auth.json"));
        const QString allowedPath = allowed.path();
        const QString inside = allowed.filePath(QStringLiteral("recording.mkv"));
        QVERIFY(writeFile(inside, "media", 0600));

        QVERIFY(writeFile(authPath,
                          authJson(QStringLiteral("session-42"), QStringLiteral("2035-01-01T00:00:00Z"),
                                   {QStringLiteral("recording"), QStringLiteral("streaming")},
                                   {allowedPath}),
                          0600));
        qputenv("NEBULA_TEST_AUTHORIZATION", QFile::encodeName(authPath));

        TestAuthorization auth = TestAuthorization::fromEnvironment();
        QVERIFY2(auth.active(), qPrintable(auth.error));
        QCOMPARE(auth.sessionId, QStringLiteral("session-42"));
        QVERIFY(auth.allowsOperation(QStringLiteral("recording")));
        QVERIFY(auth.allowsOperation(QStringLiteral("streaming")));
        QVERIFY(!auth.allowsOperation(QStringLiteral("credentials")));
        QVERIFY(auth.allowsPath(inside));
        QVERIFY(!auth.allowsPath(dir.filePath(QStringLiteral("outside.mkv"))));
        QVERIFY(!auth.allowsPath(QStringLiteral("/home/user/Videos/Nebula/recording.mkv")));
        // Traversal out of the authorized temporary folder is rejected.
        QVERIFY(!auth.allowsPath(allowedPath + QStringLiteral("/../escape.mkv")));

        // Expired authorization parses but cannot be used.
        QVERIFY(writeFile(authPath,
                          authJson(QStringLiteral("expired"), QStringLiteral("2020-01-01T00:00:00Z"),
                                   {QStringLiteral("recording")}, {allowedPath}),
                          0600));
        TestAuthorization expired = TestAuthorization::fromEnvironment();
        QVERIFY(expired.valid);
        QVERIFY(!expired.active());
        QVERIFY(!expired.allowsOperation(QStringLiteral("recording")));
        QVERIFY(!expired.allowsPath(inside));

        // Missing operations list authorizes nothing.
        QVERIFY(writeFile(authPath,
                          authJson(QStringLiteral("no-ops"), QStringLiteral("2035-01-01T00:00:00Z"),
                                   {}, {allowedPath}),
                          0600));
        TestAuthorization noOps = TestAuthorization::fromEnvironment();
        QVERIFY(noOps.active());
        QVERIFY(!noOps.allowsOperation(QStringLiteral("recording")));
    }
};

QTEST_MAIN(TestP2)
#include "tst_p2.moc"
