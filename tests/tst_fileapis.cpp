// D:\test 上的 Qt 文件 API 探针。
//
// 这不是"跑完就绿"的功能测试，而是把几套列举/查询 API 摆在同一棵树上，看它们各自
// 报什么。要回答的是 src/core/src/scanworker.cpp 里还挂着的两件事：
//
//   1) 目录打不开（拒绝访问）时，QDirListing 只是"迭代 0 次"，跟一个真正的空目录
//      一模一样，失败被静默吞掉。有没有别的 Qt API 能看出区别？
//   2) workerLoop 用 isSymLink() 挡链接环。符号链接挡得住，Windows 的 junction
//      挡得住吗？挡不住就会把链接目标整个再扫一遍，自引用的还会无限增长。
//
// 输出：每个 slot 打一张表（qInfo/qWarning），人肉看。
// 断言：只钉"跟机器无关、必须成立"的事实（两套 API 说法一致、普通文件的大小对得上、
// 拒访问的文件打得开与否）。依赖 ACL 和链接实现的结论只打印不断言——那些数字一旦
// 被断言钉死，换台机器或升个 Qt 就是红的，而它们恰恰是最该被看一眼的部分。
//
// 测试树的位置可用环境变量覆盖：DIRSCAN_TEST_ROOT=D:/别的路径
// 默认 D:/test；目录不存在时整轮 QSKIP。

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QSysInfo>
#include <QtTest/QTest>

using namespace Qt::StringLiterals;

namespace {

QString testRoot()
{
    return qEnvironmentVariable("DIRSCAN_TEST_ROOT", QStringLiteral("D:/test"));
}

QString at(const QString &name)
{
    return QDir(testRoot()).filePath(name);
}

/// 打印用：true/false 缩成一个字符，一行里塞得下更多信息。
QString tf(bool v)
{
    return v ? u"T"_s : u"F"_s;
}

/// 最全的过滤器：普通项 + 隐藏 + 系统 + 不带 "." / ".."。
/// QDir / QDirIterator 用它当"这棵树到底有什么"的标准答案。
constexpr QDir::Filters kAllFilters =
    QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

QStringList namesFromQDir(const QString &dir)
{
    QStringList names = QDir(dir).entryList(kAllFilters);
    names.sort();
    return names;
}

QStringList namesFromQDirIterator(const QString &dir)
{
    QStringList names;
    for (QDirIterator it(dir, kAllFilters); it.hasNext();) {
        it.next();
        names.append(it.fileName());
    }
    names.sort();
    return names;
}

QStringList namesFromDirListing(const QString &dir, QDirListing::IteratorFlags flags)
{
    QStringList names;
    for (const auto &entry : QDirListing(dir, flags))
        names.append(entry.fileName());
    names.sort();
    return names;
}

/// lhs 里有、rhs 里没有的（两边都已排好序，纯为了打印差集）。
QStringList minus(const QStringList &lhs, const QStringList &rhs)
{
    QStringList out;
    for (const QString &name : lhs) {
        if (!rhs.contains(name))
            out.append(name);
    }
    return out;
}

/// 跟属性、ACL、链接类型都无关，任何平台上都该被列出来的条目。
QStringList coreEntries()
{
    return {
        u"常规文件.txt"_s,   u"无大小文件.txt"_s, u"无权限文件.txt"_s, u"无权限文件夹"_s,
        u"测试链接"_s,       u"软链接"_s,         u"硬链接"_s,
    };
}

/// 把权限位打成 rwx 四组（Owner/User/Group/Other），跟 ls 的顺序一样，好认。
QString permString(QFile::Permissions p)
{
    const auto triple = [&p](QFileDevice::Permission r, QFileDevice::Permission w,
                             QFileDevice::Permission x) {
        QString s;
        s += p.testFlag(r) ? 'r' : '-';
        s += p.testFlag(w) ? 'w' : '-';
        s += p.testFlag(x) ? 'x' : '-';
        return s;
    };
    return triple(QFileDevice::ReadOwner, QFileDevice::WriteOwner, QFileDevice::ExeOwner)
           + triple(QFileDevice::ReadUser, QFileDevice::WriteUser, QFileDevice::ExeUser)
           + triple(QFileDevice::ReadGroup, QFileDevice::WriteGroup, QFileDevice::ExeGroup)
           + triple(QFileDevice::ReadOther, QFileDevice::WriteOther, QFileDevice::ExeOther);
}

} // namespace

class TestFileApis : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void dirListingDefaults();
    void listingApisAgreeOnCoreEntries();
    void dirListingSizeMatchesQFileInfo();
    void symlinkDir();
    void junctionDir();
    void unreadableFile();
    void unreadableDirectory();
    void hiddenEntries();
};

void TestFileApis::initTestCase()
{
    qInfo().noquote() << "Qt" << qVersion() << "|" << QSysInfo::prettyProductName();
    qInfo().noquote() << "测试树:" << QDir::toNativeSeparators(testRoot());

    if (!QFileInfo(testRoot()).isDir()) {
        QSKIP(qPrintable(
            u"测试树不在：%1（可以用 DIRSCAN_TEST_ROOT 指向别处）"_s.arg(testRoot())));
    }
}

void TestFileApis::dirListingDefaults()
{
    // scanworker 用的就是这个形式：QDirListing(dir)，一个 flag 都不给。
    // 摊开看它给不给隐藏项、怎么报链接、拒访问的条目在不在。
    qInfo().noquote() << "== QDirListing(root)，默认 flags ==";

    QStringList names;
    for (const auto &entry : QDirListing(testRoot())) {
        names.append(entry.fileName());
        qInfo().noquote() << QStringLiteral("  dir=%1 file=%2 sym=%3 hidden=%4 size=%5  %6")
                                 .arg(tf(entry.isDir()), tf(entry.isFile()), tf(entry.isSymLink()),
                                      tf(entry.isHidden()))
                                 .arg(entry.size())
                                 .arg(entry.fileName());
    }
    names.sort();
    qInfo().noquote() << "  共" << names.size() << "条:" << names;

    // 这七条跟隐藏属性和 ACL 都无关，任何平台上都该出现。
    for (const QString &name : coreEntries())
        QVERIFY2(names.contains(name), qPrintable(u"默认列举里少了 "_s + name));

    // 默认不带 "." / ".."（要带得显式给 IncludeDotAndDotDot）。
    QVERIFY(!names.contains(u"."_s));
    QVERIFY(!names.contains(u".."_s));
}

void TestFileApis::listingApisAgreeOnCoreEntries()
{
    const QStringList viaQDir = namesFromQDir(testRoot());
    const QStringList viaIterator = namesFromQDirIterator(testRoot());
    const QStringList listingAll =
        namesFromDirListing(testRoot(), QDirListing::IteratorFlag::IncludeHidden);
    const QStringList listingDefault =
        namesFromDirListing(testRoot(), QDirListing::IteratorFlag::Default);

    // 同一条路径、同一组 filter：两套老 API 必须一模一样，不然是它们自己有 bug。
    QCOMPARE(viaIterator, viaQDir);

    // IncludeHidden 是默认的超集（默认挡掉的只可能是隐藏项）。
    for (const QString &name : listingDefault)
        QVERIFY2(listingAll.contains(name), qPrintable(u"IncludeHidden 反而少了 "_s + name));
    for (const QString &name : coreEntries())
        QVERIFY2(listingAll.contains(name),
                 qPrintable(u"QDirListing(IncludeHidden) 少了 "_s + name));

    // 差集只打印：默认 flags 到底额外挡掉了什么，这台机器上一目了然。
    qInfo().noquote() << "== 列举结果对照 ==";
    qInfo().noquote() << "  QDir/QDirIterator :" << viaQDir;
    qInfo().noquote() << "  QDirListing(全)   :" << listingAll;
    qInfo().noquote() << "  QDirListing(默认) :" << listingDefault;
    qInfo().noquote() << "  全的有、默认没有  :" << minus(listingAll, listingDefault);
    qInfo().noquote() << "  默认的有、老的没有:" << minus(listingDefault, viaQDir);
}

void TestFileApis::dirListingSizeMatchesQFileInfo()
{
    // DirEntry::size() 和 QFileInfo::size() 对同一个条目必须报同一个数——链接、
    // junction、拒访问的文件都过一遍。拒访问的意义在于：内容读不到，元数据还在。
    //
    // 只比"普通文件且不是链接"：目录的 size 各端含义不同（DirEntry 报目录项大小），
    // 符号链接还可能报目标的大小，两者本来就允许多少不一样。
    qInfo().noquote() << "== 大小对照 ==";

    bool sawDeniedFile = false;
    for (const auto &entry : QDirListing(testRoot(), QDirListing::IteratorFlag::IncludeHidden)) {
        const QFileInfo info(entry.filePath());
        qInfo().noquote() << QStringLiteral("  %1  DirEntry=%2  QFileInfo=%3  file=%4 dir=%5 sym=%6")
                                 .arg(entry.fileName())
                                 .arg(entry.size())
                                 .arg(info.size())
                                 .arg(tf(info.isFile()), tf(info.isDir()), tf(info.isSymLink()));

        if (entry.isFile() && !entry.isSymLink()) {
            QCOMPARE(entry.size(), info.size());
            const qint64 expected = (entry.fileName() == u"无大小文件.txt"_s) ? 0 : -1;
            if (expected >= 0)
                QCOMPARE(info.size(), expected);
            if (entry.fileName() == u"无权限文件.txt"_s) {
                sawDeniedFile = true;
                QVERIFY2(info.size() > 0, qPrintable(u"拒访问的文件连大小都读不到"_s));
            }
        }
    }
    QVERIFY2(sawDeniedFile, qPrintable(u"无权限文件.txt 没有作为普通文件出现"_s));
}

void TestFileApis::symlinkDir()
{
    // 软链接：真正的目录符号链接（dir /AL 报 <SYMLINKD>）。
    const QFileInfo link(at(u"软链接"_s));
    const QFileInfo target(at(u"测试链接"_s));

    qInfo().noquote() << "== 软链接 ==";
    qInfo().noquote() << QStringLiteral("  sym=%1 dir=%2 file=%3 exists=%4 size=%5")
                             .arg(tf(link.isSymLink()), tf(link.isDir()), tf(link.isFile()),
                                  tf(link.exists()))
                             .arg(link.size());
    qInfo().noquote() << "  symLinkTarget   :" << link.symLinkTarget();
    qInfo().noquote() << "  canonicalFilePath:" << link.canonicalFilePath();

    QVERIFY(link.isSymLink());
    QVERIFY(link.isDir());  // Windows 的目录符号链接：isSymLink 和 isDir 同时为真
    QCOMPARE(QFileInfo(link.symLinkTarget()).canonicalFilePath(), target.canonicalFilePath());

    // QDirListing 的 DirEntry 也得报 symlink——scanworker 里那句 isSymLink() 就靠它。
    bool seen = false;
    for (const auto &entry : QDirListing(testRoot())) {
        if (entry.fileName() != u"软链接"_s)
            continue;
        seen = true;
        qInfo().noquote() << QStringLiteral("  DirEntry: sym=%1 dir=%2 file=%3")
                                 .arg(tf(entry.isSymLink()), tf(entry.isDir()), tf(entry.isFile()));
        QVERIFY(entry.isSymLink());
    }
    QVERIFY2(seen, qPrintable(u"默认列举里没有 软链接"_s));
}

void TestFileApis::junctionDir()
{
    // 名字叫"硬链接"，其实是 **junction**（dir /AL 报 <JUNCTION>），不是符号链接，
    // 也不是硬链接。这里要看的就是：Qt 会不会把它当符号链接。
    //
    // 结论直接影响 scanworker：workerLoop 靠 isSymLink() 跳过链接，junction 要是
    // 报 false，它就会以 isDir() == true 的身份进目录队列，把目标目录整个再扫一遍。
    const QFileInfo junction(at(u"硬链接"_s));

    qInfo().noquote() << "== junction（D:/test/硬链接）==";
    qInfo().noquote() << QStringLiteral("  isJunction=%1 sym=%2 dir=%3 file=%4 exists=%5")
                             .arg(tf(junction.isJunction()), tf(junction.isSymLink()),
                                  tf(junction.isDir()), tf(junction.isFile()), tf(junction.exists()));
    qInfo().noquote() << "  junctionTarget :" << junction.junctionTarget();
    qInfo().noquote() << "  symLinkTarget  :" << junction.symLinkTarget();
    qInfo().noquote() << "  canonicalFilePath:" << junction.canonicalFilePath();

    QVERIFY2(junction.isJunction(),
             qPrintable(u"D:/test/硬链接 应该是个 junction（dir /AL 报 <JUNCTION>）"_s));
    QVERIFY(junction.isDir());

    // 下面两条只打印不断言：Qt 认不认 junction 是 symlink 属于实现细节，随版本/平台
    // 变化，钉成断言就是给别人埋雷。但数字一翻就说明 workerLoop 的跳过逻辑有缺口。
    if (!junction.isSymLink()) {
        qWarning().noquote()
            << "  !! junction 不是 symlink：scanworker 会把它当普通目录再扫一遍（链接环挡不住）";
    }
    if (junction.isSymLink()) {
        qInfo().noquote() << "  ok: junction 被报成 symlink，workerLoop 的跳过逻辑能挡住它";
    }

    bool seen = false;
    for (const auto &entry : QDirListing(testRoot())) {
        if (entry.fileName() != u"硬链接"_s)
            continue;
        seen = true;
        qInfo().noquote() << QStringLiteral("  DirEntry: sym=%1 dir=%2 file=%3 size=%4")
                                 .arg(tf(entry.isSymLink()), tf(entry.isDir()), tf(entry.isFile()))
                                 .arg(entry.size());
    }
    QVERIFY2(seen, qPrintable(u"默认列举里没有 硬链接"_s));
}

void TestFileApis::unreadableFile()
{
    // 无权限文件.txt：ACL 是 BUILTIN\Users:(N)（拒绝全部），但目录项本身看得见。
    const QFileInfo info(at(u"无权限文件.txt"_s));

    qInfo().noquote() << "== 无权限文件.txt ==";
    qInfo().noquote() << QStringLiteral("  exists=%1 file=%2 size=%3 readable=%4 writable=%5")
                             .arg(tf(info.exists()), tf(info.isFile()))
                             .arg(info.size())
                             .arg(tf(info.isReadable()), tf(info.isWritable()));
    qInfo().noquote() << "  permissions     :" << permString(info.permissions());

    // 元数据看得见（枚举和 stat 都不需要读内容）。
    QVERIFY(info.exists());
    QVERIFY(info.isFile());
    QVERIFY(info.size() > 0);

    // 内容打不开：这条跟机器无关，ACL 拒绝就是拒绝。
    QFile file(info.filePath());
    const bool opened = file.open(QIODevice::ReadOnly);
    if (opened)
        file.close();
    qInfo().noquote() << "  open(只读)      :" << tf(opened) << "|" << file.errorString();
    QVERIFY2(!opened, qPrintable(u"拒绝访问的文件居然打开了，测试树的前提不成立（ACL 没拦）"_s));
}

void TestFileApis::unreadableDirectory()
{
    // 无权限文件夹：目录项看得见（父目录能列），内容列不出来。
    // 三条列举路径全都只表现为"空目录"，拿不到任何错误——这就是 scanworker 里
    // 那条 TODO 的由来：它会把"打不开"报成"扫完了"。
    const QString dir = at(u"无权限文件夹"_s);
    const QFileInfo info(dir);

    int viaListing = 0;
    for (const auto &entry : QDirListing(dir)) {
        Q_UNUSED(entry);
        ++viaListing;
    }
    const int viaQDir = QDir(dir).entryList(kAllFilters).size();
    int viaIterator = 0;
    for (QDirIterator it(dir, kAllFilters); it.hasNext(); it.next())
        ++viaIterator;

    qInfo().noquote() << "== 无权限文件夹 ==";
    qInfo().noquote() << QStringLiteral("  exists=%1 dir=%2 readable=%3  QDir::isReadable=%4")
                             .arg(tf(info.exists()), tf(info.isDir()), tf(info.isReadable()),
                                  tf(QDir(dir).isReadable()));
    qInfo().noquote() << QStringLiteral("  条目数: QDirListing=%1  QDir=%2  QDirIterator=%3")
                             .arg(viaListing)
                             .arg(viaQDir)
                             .arg(viaIterator);
    qInfo().noquote() << "  permissions     :" << permString(info.permissions());

    // 三条路一致报 0。目录里其实有一个文件（tree 也读不到），所以"0 条"不等于空目录。
    QCOMPARE(viaListing, 0);
    QCOMPARE(viaQDir, 0);
    QCOMPARE(viaIterator, 0);

    // 下面这些是"能不能提前发现打不开"的候选：只打印，看哪个数最可信。
    // isReadable() 为 F 就说明"迭代之前先问一句"是可行的探测办法；
    // 为 T 就说明 Qt 自己也看不出来，只能换 std::filesystem + error_code，或者
    // 迭代前后比对（都不可靠）。决策材料在这里，结论不在这里。
    QFile probe(dir);
    const bool opened = probe.open(QIODevice::ReadOnly);
    if (opened)
        probe.close();
    qInfo().noquote() << "  QFile::open(目录只读):" << tf(opened) << "|" << probe.errorString();
}

void TestFileApis::hiddenEntries()
{
    // 名字带点，在 Windows 上**不**等于隐藏——隐藏要看 FILE_ATTRIBUTE_HIDDEN。
    // 所以这里只打印 isHidden 的真实取值，再顺手核对 QDirListing 默认档了什么。
    qInfo().noquote() << "== 隐藏项 ==";
    for (const QString &name : {u".隐藏文件"_s, u".隐藏文件夹"_s}) {
        const QFileInfo info(at(name));
        qInfo().noquote() << QStringLiteral("  %1  isHidden=%2 exists=%3")
                                 .arg(name, tf(info.isHidden()), tf(info.exists()));
    }

    const QStringList withHidden =
        namesFromDirListing(testRoot(), QDirListing::IteratorFlag::IncludeHidden);
    const QStringList withoutHidden =
        namesFromDirListing(testRoot(), QDirListing::IteratorFlag::Default);
    qInfo().noquote() << "  IncludeHidden 多出来的:" << minus(withHidden, withoutHidden);

    // 隐藏文件夹内容物本身没权限问题，普通读取应该拿得到：确认"看不到"只跟名字/属性有关，
    // 不是 ACL 的锅。
    const QStringList children = QDir(at(u".隐藏文件夹"_s)).entryList(kAllFilters);
    qInfo().noquote() << "  .隐藏文件夹 内容:" << children;
    QVERIFY2(children.contains(u"常规文件.txt"_s),
             qPrintable(u".隐藏文件夹 里的 常规文件.txt 没读到"_s));
}

QTEST_GUILESS_MAIN(TestFileApis)

#include "tst_fileapis.moc"
