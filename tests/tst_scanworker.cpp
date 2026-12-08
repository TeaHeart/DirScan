// ScanWorker 的端到端验收：拿 D:\test 那棵树跑一遍真实扫描，看结果集合对不对。
//
// 钉的是 tests/tst_fileapis.cpp 查出来的两件事，它们的表现都是"结果里出现了什么 /
// 没出现什么"：
//   1) junction（D:\test\硬链接 → D:\test\测试链接）不能被当成普通目录再扫一遍，
//      否则同一份内容在结果里出现两条；
//   2) 隐藏项（.隐藏文件 / .隐藏文件夹）不能被 QDirListing 的默认 flags 挡掉。
//
// 顺带钉住两条"看不出来但确实如此"的：拒访问的目录不会贡献任何条目，拒访问的文件
// 本身照样能被列出来（内容读不到不影响元数据）。
//
// 断言只依赖这棵树的**形状**（哪些名字是链接、哪些是隐藏、哪个目录打不开），
// 不依赖文件大小或内容；换一棵形状相同的树可用 DIRSCAN_TEST_ROOT 指过去。
//
// 连接一律 DirectConnection：worker 的信号是从它自己起的 std::thread 里发的，
// 走 queued 就得有事件循环，而这里故意不要——start() 本身就是阻塞的，扫完返回。

#include <DirScanCore/scanworker.h>

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QtTest/QTest>

using namespace Qt::StringLiterals;

namespace {

QString testRoot()
{
    return qEnvironmentVariable("DIRSCAN_TEST_ROOT", QStringLiteral("D:/test"));
}

QString at(const QString &name)
{
    return QDir::cleanPath(QDir(testRoot()).filePath(name));
}

/// 信号是跨线程直连进来的，收东西得自己加锁。
struct Collected
{
    QMutex mutex;
    QStringList paths;
    QList<ScanState> states;

    QStringList sortedPaths() const
    {
        QStringList out = paths;
        out.sort();
        return out;
    }
};

} // namespace

class TestScanWorker : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void scanTree_results();
};

void TestScanWorker::initTestCase()
{
    qInfo().noquote() << "测试树:" << QDir::toNativeSeparators(testRoot());
    if (!QFileInfo(testRoot()).isDir())
        QSKIP(qPrintable(u"测试树不在：%1"_s.arg(testRoot())));

    registerDirScanMetaTypes();
}

void TestScanWorker::scanTree_results()
{
    ScanWorker worker(testRoot(), 4);

    Collected collected;
    // 直连：信号在扫描线程里当场执行，不排队、不需要事件循环。
    connect(&worker, &ScanWorker::entriesFound, &worker,
            [&collected](const FileEntryList &batch) {
                QMutexLocker lock(&collected.mutex);
                for (const FileEntry &entry : batch)
                    collected.paths.append(QDir::cleanPath(entry.path));
            },
            Qt::DirectConnection);
    connect(&worker, &ScanWorker::stateChanged, &worker,
            [&collected](ScanState state) {
                QMutexLocker lock(&collected.mutex);
                collected.states.append(state);
            },
            Qt::DirectConnection);

    worker.start();  // 阻塞到所有扫描线程结束

    const QStringList paths = collected.sortedPaths();
    qInfo().noquote() << "扫到" << paths.size() << "条:";
    for (const QString &path : paths)
        qInfo().noquote() << "  " << path;

    QStringList stateNames;
    for (ScanState state : collected.states)
        stateNames.append(QString::number(int(state)));
    qInfo().noquote() << "状态迁移:" << stateNames;

    QVERIFY2(!collected.states.isEmpty(), qPrintable(u"一条 stateChanged 都没有"_s));
    QVERIFY2(collected.states.last() == ScanState::Completed,
             qPrintable(u"没扫完就结束了，末态不是 Completed"_s));

    // ---- 1) 同一个真实文件只能出现一次 ----
    //
    // junction 和符号链接都让同一个文件有两条路径；canonical 路径能看穿这一点。
    // （真的硬链接也会撞上这条断言，但那属于"要不要去重"的另一个话题，这棵树里没有。）
    QHash<QString, QString> byCanonical;
    for (const QString &path : paths) {
        const QString canonical = QFileInfo(path).canonicalFilePath();
        QVERIFY2(!canonical.isEmpty(), qPrintable(u"canonical 路径为空："_s + path));
        QVERIFY2(!byCanonical.contains(canonical),
                 qPrintable(u"%1 与 %2 指向同一个真实文件：链接被跟了一遍"_s
                                .arg(byCanonical.value(canonical), path)));
        byCanonical.insert(canonical, path);
    }

    // ---- 2) 链接目录下的内容一条都不该有 ----
    for (const QString &linkName : {u"软链接"_s, u"硬链接"_s}) {
        const QString prefix = at(linkName) + u'/';
        for (const QString &path : paths) {
            QVERIFY2(!path.startsWith(prefix),
                     qPrintable(u"%1 是链接目录，它的内容不该出现在结果里：%2"_s
                                    .arg(linkName, path)));
        }
    }

    // ---- 3) 隐藏项要在（默认 flags 会把它们挡掉）----
    const QString hiddenFile = at(u".隐藏文件"_s);
    QVERIFY2(QFileInfo(hiddenFile).isHidden(), qPrintable(u".隐藏文件 本身不是隐藏属性"_s));
    QVERIFY2(paths.contains(hiddenFile), qPrintable(u"隐藏文件没被扫到"_s));

    const QString hiddenDir = at(u".隐藏文件夹"_s);
    bool sawHiddenDirChild = false;
    for (const QString &path : paths) {
        if (path.startsWith(hiddenDir + u'/'))
            sawHiddenDirChild = true;
    }
    QVERIFY2(sawHiddenDirChild, qPrintable(u"隐藏文件夹里的文件没被扫到"_s));

    // ---- 4) 拒访问：文件看得见，目录里一条都没有 ----
    QVERIFY2(paths.contains(at(u"无权限文件.txt"_s)), qPrintable(u"拒访问的文件没被列出来"_s));

    const QString deniedDirPrefix = at(u"无权限文件夹"_s) + u'/';
    for (const QString &path : paths) {
        QVERIFY2(!path.startsWith(deniedDirPrefix),
                 qPrintable(u"拒访问的目录居然扫出了东西：%1"_s.arg(path)));
    }
}

QTEST_GUILESS_MAIN(TestScanWorker)

#include "tst_scanworker.moc"
