// Settings files: the format is KConfig's, so what is stored there must be read, and written, the same way.
#include "config/file.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using tkde::config::File;
using tkde::config::Group;

class ConfigTest : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;
    int m_count = 0;

    QString put(const QByteArray &data)
    {
        const QString path = m_dir.filePath(u"file%1.rc"_s.arg(++m_count));
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() ? path : QString();
    }
    static QByteArray get(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("(no file)");
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(false);
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(m_dir.filePath(u"config"_s)));
        QCoreApplication::setApplicationName(u"tinoxide"_s);
    }

    void names()
    {
        QCOMPARE(File::open()->name(), u"tinoxiderc"_s);
        QCOMPARE(File::open()->path(), m_dir.filePath(u"config/tinoxiderc"_s));
        QCOMPARE(File::open(u"tinoxiderc"_s), File::open());
        QCOMPARE(File::open(u"/a/b.rc"_s)->path(), u"/a/b.rc"_s);
    }

    void reads()
    {
        qputenv("TKDE_TEST", "value");
        const auto file = File::open(put("top=1\n"
                                         "# a comment=no entry\n"
                                         "[A]\n"
                                         "  spaced key =  text with = and ; and \xc3\xbc  \n"
                                         "ends=\\sx\\s\n"
                                         "escapes=a\\tb\\nc\\\\d\\x41\\;\n"
                                         "bytes=\\x01\\xff\n"
                                         "list=a,b\\\\,c,,d\n"
                                         "one=\\\\0\n"
                                         "empty=\n"
                                         "sizes=100,200,-1\n"
                                         "color=51,102,153\n"
                                         "alpha=1,2,3,4\n"
                                         "named=#336699\n"
                                         "yes=On\n"
                                         "no=off\n"
                                         "path[$e]=$HOME/x/${TKDE_TEST}/$$5/$TKDE_TEST.txt\n"
                                         "gone[$d]\n"
                                         "deleted[$d]=1\n"
                                         "twice=1\n"
                                         "[A][B \\x5dC]\n"
                                         "nested=true\n"
                                         "[broken\n"
                                         "lost=1\n"
                                         "[Event/x][$i]\n"
                                         "slash=1\n"
                                         "[A]\n"
                                         "twice=2"));
        const Group a = file->group(u"A"_s);
        QCOMPARE(a.read(u"spaced key"_s, QString()), u"text with = and ; and ü"_s);
        QCOMPARE(a.read(u"ends"_s, QString()), u" x "_s);
        QCOMPARE(a.read(u"escapes"_s, QString()), u"a\tb\nc\\dA\\;"_s);
        QCOMPARE(a.read(u"bytes"_s, QByteArray()), QByteArray("\x01\xff"));
        QCOMPARE(a.read(u"list"_s, QStringList()), QStringList({u"a"_s, u"b,c"_s, QString(), u"d"_s}));
        QCOMPARE(a.read(u"one"_s, QStringList()), QStringList({QString()}));
        QVERIFY(a.has(u"empty"_s) && a.read(u"empty"_s, QStringList({u"x"_s})).isEmpty());
        QCOMPARE(a.read(u"sizes"_s, QList<int>()), QList<int>({100, 200, -1}));
        QCOMPARE(a.read(u"list"_s, QList<int>({7})), QList<int>({7}));
        QCOMPARE(a.read(u"color"_s, QColor()), QColor(51, 102, 153));
        QCOMPARE(a.read(u"alpha"_s, QColor()), QColor(1, 2, 3, 4));
        QCOMPARE(a.read(u"named"_s, QColor()), QColor(51, 102, 153));
        QCOMPARE(a.read(u"list"_s, QColor(Qt::red)), QColor(Qt::red));
        QCOMPARE(a.read(u"yes"_s, false), true);
        QCOMPARE(a.read(u"no"_s, true), false);
        QCOMPARE(a.read(u"list"_s, 5), 5);
        QCOMPARE(a.read(u"twice"_s, 0), 2);
        QCOMPARE(a.read(u"path"_s, QString()), QDir::homePath() + u"/x/value/$5/value.txt"_s);
        QVERIFY(!a.has(u"gone"_s) && !a.has(u"deleted"_s) && !a.has(u"lost"_s));
        QCOMPARE(a.groups(), QStringList({u"B ]C"_s}));
        QCOMPARE(a.group(u"B ]C"_s).read(u"nested"_s, false), true);
        QCOMPARE(file->groups(), QStringList({u"A"_s, u"Event/x"_s}));
        QVERIFY(file->group(u"Event/x"_s).has(u"slash"_s));
        QVERIFY(!file->group(u"nope"_s).exists());
    }

    void writes()
    {
        const QString path = m_dir.filePath(u"new/deep/w.rc"_s);
        const auto file = File::open(path);
        Group g = file->group(u"G [x]"_s);
        g.write(u"a=b"_s, u" lead, \\ and trail "_s);
        g.write(u"bytes"_s, QByteArray("\x01\xff\xc3\xbc", 4));
        g.write(u"list"_s, QStringList({u"a"_s, u"b,c"_s, u"d\\"_s}));
        g.write(u"one"_s, QStringList({QString()}));
        g.write(u"empty"_s, QString());
        g.write(u"double"_s, 0.1);
        g.write(u"big"_s, qint64(123456789012));
        g.write(u"color"_s, QColor(1, 2, 3, 4));
        g.writePath(u"home"_s, QDir::homePath() + u"/a$b"_s);
        g.writePath(u"other"_s, QDir::homePath() + u"x"_s);
        QVERIFY(!QFile::exists(path));
        QVERIFY(file->sync());
        QCOMPARE(get(path), "[G \\x5bx\\x5d]\n"
                            "a\\x3db=\\slead, \\\\ and trail\\s\n"
                            "bytes=\\x01\\xff\xc3\xbc\n"
                            "list=a,b\\\\,c,d\\\\\\\\\n"
                            "one=\\\\0\n"
                            "empty=\n"
                            "double=0.1\n"
                            "big=123456789012\n"
                            "color=1,2,3,4\n"
                            "home[$e]=$HOME/a$$b\n"
                            "other[$e]=" +
                                QDir::homePath().toUtf8() + "x\n");
        QCOMPARE(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        QCOMPARE(g.read(u"a=b"_s, QString()), u" lead, \\ and trail "_s);
        QCOMPARE(g.read(u"home"_s, QString()), QDir::homePath() + u"/a$b"_s);
        QCOMPARE(g.read(u"list"_s, QStringList()), QStringList({u"a"_s, u"b,c"_s, u"d\\"_s}));
        QCOMPARE(g.read(u"one"_s, QStringList()), QStringList({QString()}));
    }

    void keepsTheRest()
    {
        const QString path = put("# mine\n[A]\n# about x\nx = 1\ny=2\n\n[A][Sub]\ns=1\n\n[B]\nz=1\n");
        const auto file = File::open(path);
        file->group(u"A"_s).write(u"x"_s, 1); // the same value: the line stays as it is
        file->group(u"A"_s).write(u"y"_s, 3);
        file->group(u"A"_s).write(u"n"_s, true);
        file->group(u"C"_s).group(u"D"_s).write(u"c"_s, 1);
        QVERIFY(file->sync());
        QCOMPARE(get(path), "# mine\n[A]\n# about x\nx = 1\ny=3\nn=true\n\n[A][Sub]\ns=1\n\n[B]\nz=1\n\n[C][D]\nc=1\n");
        file->group(u"A"_s).removeAll();
        file->group(u"B"_s).remove(u"z"_s);
        QVERIFY(file->sync());
        QCOMPARE(file->groups(), QStringList({u"C"_s}));
        QCOMPARE(get(path), "# mine\n[B]\n\n[C][D]\nc=1\n");
    }

    void mergesWithOthers()
    {
        const QString path = put("[A]\nx=1\ny=1\n");
        const auto file = File::open(path);
        file->track(true);
        file->group(u"A"_s).write(u"x"_s, 2);
        { // another program writes between our change and the sync
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write("[A]\nx=1\ny=5\n[B]\nb=1\n") > 0);
        }
        QVERIFY(file->sync());
        QCOMPARE(get(path), "[A]\nx=2\ny=5\n[B]\nb=1\n");
        const QMap<QStringList, QStringList> expected{{{u"A"_s}, {u"y"_s}}, {{u"B"_s}, {u"b"_s}}};
        QCOMPARE(file->news(), expected);
        QVERIFY(file->news().isEmpty());
        // open() notices changes without being told
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly) && f.write("[A]\ny=1234\n") > 0);
        f.close();
        QCOMPARE(File::open(path)->group(u"A"_s).read(u"y"_s, 0), 1234);
        QVERIFY(!file->group(u"A"_s).has(u"x"_s));
        file->track(false);
    }

    void unwritable()
    {
        const auto file = File::open(u"/proc/no/such.rc"_s);
        file->group(u"A"_s).write(u"x"_s, 1);
        QVERIFY(!file->sync());
        QVERIFY(!file->group(u"A"_s).has(u"x"_s)); // no pretending
        QVERIFY(file->sync());
    }

    void linkStays()
    {
        const QString target = put("[A]\nx=1\n");
        const QString link = m_dir.filePath(u"link.rc"_s);
        QVERIFY(QFile::link(target, link));
        const auto file = File::open(link);
        file->group(u"A"_s).write(u"x"_s, 2);
        QVERIFY(file->sync());
        QVERIFY(QFileInfo(link).isSymLink());
        QCOMPARE(get(target), "[A]\nx=2\n");
    }

    /// The event definitions the IDE ships.
    void notifyrc()
    {
        const auto rc = File::open(QStringLiteral(TKDE_RESOURCES_DIR "/notifications/tinoxide.notifyrc"));
        for (const char *event : {"buildFinished", "buildFailed", "testsFinished", "testsFailed", "languageServerCrashed"}) {
            const Group g = rc->group(u"Event/"_s + QString::fromLatin1(event));
            QVERIFY(g.exists());
            QVERIFY(!g.read(u"Name"_s, QString()).isEmpty());
            QVERIFY(!g.read(u"Comment"_s, QString()).isEmpty());
            QCOMPARE(g.read(u"Action"_s, QString()), u"Popup"_s);
        }
        QCOMPARE(rc->group(u"Global"_s).read(u"Name"_s, QString()), u"Tinox IDE"_s);
    }
};

QTEST_GUILESS_MAIN(ConfigTest)
#include "config_test.moc"
