# 目录扫描的错误检测

记录"如何检测文件或文件夹扫描失败"的问题分析、Qt 的异常风格说明，以及跨平台方案的示例代码。

相关文件：`src/core/src/scanworker.cpp`、`src/core/include/DirScanCore/scantypes.h`

---

## 1. 问题

当前 `ScanWorker` 无法察觉任何扫描失败：权限不足的目录、坏链接、路径过长的文件，全部被静默跳过，最后仍然报"扫描完成"。用户看到的是"扫了 300 个文件"，而实际有 20 个目录的内容根本没被读到。

## 2. 失败是怎么消失的

### 2.1 `catch (...)` 是死代码（已移除）

最初 `workerLoop()` 里的遍历包了一层 try/catch：

```cpp
try { for (const auto &entry : QDirListing(dir)) { ... } }
catch (...) { }   // 永远不会进来
```

`QDirListing`（Qt 6.8）的 `qdirlisting.h` 里没有任何异常类型：迭代不可用时，`const_iterator` 只是把内部指针置空（`atEnd()` 返回 true）从而结束循环。所以：

- `catch (...)` 永远不会执行 —— 这段已删除，原地留了注释说明原因；
- 目录打不开 → 迭代 0 次 → **与空目录完全无法区分**（这个缺陷仍然存在，见第 4 节的改造方案）。

### 2.2 根目录校验挡不住真正的问题

`validateDirectory()` 用的是 `QFileInfo::isReadable()`，这个判断在两端都不可靠：

- **Windows**：`QFileInfo` 文档明确写着 NTFS 上的权限检查**默认关闭**（出于性能原因），需要自己递增非原子的全局变量 `qt_ntfs_permission_lookup` 才会真正去查 ACL。所以默认配置下 `isReadable()` 基本只要 stat 成功就返回 true，ACL 拒绝列举的目录照样通过校验。
- **Linux**：目录还需要 `x` 位才能列举子项，而 `isReadable()` 只查 `r` 位，两者不等价。

```cpp
// QFileInfo 文档原文
// On NTFS file systems, ownership and permissions checking is disabled by default
// for performance reasons. To enable it, include the following line:
extern Q_CORE_EXPORT int qt_ntfs_permission_lookup;
```

### 2.3 条目级错误无人关心

`entry.size()` 拿不到大小时只给 0；符号链接环、超长路径、被并发删除的条目都没有记录点。

### 2.4 Qt 公开 API 既无异常，也无错误码

逐一核实过 Qt 6.8.3 的头文件和离线文档，`QDir` / `QFileInfo` / `QDirIterator` / `QDirListing` 这几个和"目录扫描"直接相关的类，**全部没有异常，也全部没有 error 查询接口**：

| 类 | 有 error API 吗 | 失败时的表现 |
|---|---|---|
| `QDir` | 无 | 文档原文：`entryList()` / `entryInfoList()` *"Returns an empty list if the directory is unreadable, does not exist, or if nothing matches the specification."* —— 三种完全不同的原因，返回同一个空列表 |
| `QFileInfo` | 无 | 只有 `isReadable()` / `permissions()`；且 NTFS 上权限检查默认关闭（见 2.2） |
| `QDirIterator` | 无 | 同 `QDir`，静默返回空 |
| `QDirListing` | 无 | `qdirlisting.h` 里没有 `hasError()` 之类的东西，文档通篇不提 error |
| `QFileDevice` | 有 `error()` / `errorString()` / `FileError` | 只覆盖 `QFile` 的 open/read/write，`FileError` 枚举里没有"目录列举失败"这一项 |

**细节其实存在，但封在私有 API 里**。`QtCore/6.8.3/QtCore/private/qfilesystemengine_p.h` 有：

```cpp
static bool fillMetaData(const QFileSystemEntry &entry, QFileSystemMetaData &data, ..., QSystemError &error);
```

Qt 内部是拿得到 `QSystemError`（内含 errno / `GetLastError()`）的，但那是 `Qt6::CorePrivate`，外部代码用要私有头、ABI 不跨补丁版本保证，官方明确不建议。

**所以结论是**：在 Qt 公开 API 层面能做的只有事前后验式猜测（`exists()` / `isReadable()`，Windows 上还很弱），要真正知道"哪个目录、为什么失败"，只能自己换枚举实现（方案见第 4 节，代码见第 5 节）。

## 3. Qt 的异常风格（为什么 `QDirListing` 会静默）

"不用异常报错"是 Qt 的设计原则，但"不会抛异常"并不成立，需要分两层看。官方在 `Exception Safety` 页面里的原话：

> Qt itself will not throw exceptions. Instead, error codes are used. In addition, some classes have user visible error messages, for example `QIODevice::errorString()` or `QSqlQuery::lastError()`. This has historical and practical reasons - turning on exceptions can increase the library size by over 20%.

### 3.1 默认风格：错误用返回值

| 形式 | 例子 |
|---|---|
| `bool` 返回 | `QFile::open()`、`QDir::mkpath()`、`QAbstractItemModel::setData()` |
| 出参 + `bool` | `QString::toInt(bool *ok)` |
| 错误码 / 错误对象 | `QFileDevice::error()`、`QSqlError`、`QJsonParseError`、`QXmlStreamReader::error()` |
| 信号通知 | `QNetworkReply::errorOccurred`、`QProcess::errorOccurred` |
| 诊断输出 | `qWarning` / `qCritical`（只记录，不改变控制流） |
| 断言 | `Q_ASSERT`、`qFatal`、`Q_UNREACHABLE`，直接 abort，不是异常 |

`QDirListing` 打不开目录时返回空迭代器，正是因为在这个体系里"失败"本来就不该表现为抛异常。

### 3.2 但异常确实存在

- **分配失败会抛 `std::bad_alloc`**：Qt 默认开异常编译（MSVC `/EHsc`、GCC/Clang `-fexceptions`）。
- **`QException` / `QUnhandledException`**（`QtCore/qexception.h`）：用于跨线程搬运异常，头文件上有 `QT_REQUIRE_CONFIG(future)` —— 这套机制基本只服务于 `QtConcurrent` / `QFuture`。工作线程抛出的异常被 `QFutureInterface` 捕获，在 `QFuture::result()` / `waitForFinished()` 里重新抛出。
- **`QT_TRY` / `QT_CATCH` / `QT_THROW` / `QT_RETHROW` 宏**（`QtCore/qexceptionhandling.h`）：Qt 内部用宏包住 try/catch，定义 `QT_NO_EXCEPTIONS` 时退化成 `if (true) / else` 和 `qt_noop()`。
- **`QT_NO_EXCEPTIONS` 是可选项**：Qt 可用 `-no-exceptions` 配置，但 `QException` 相关 API 会整块消失。

### 3.3 两条硬性约束

- **异常绝不能穿过事件循环 / 信号槽边界**。文档原文：从被信号槽机制调用的槽里抛异常是 *undefined behaviour*，除非在槽内部就被处理掉 —— 异常会沿着 Qt 的栈展开，而那段代码不保证异常安全。所以工作线程里的失败只能自己接住并转成信号。
- **异常唯一被支持的恢复场景是"退出事件循环并清理后结束程序"**。文档明确说捕获异常后 GUI 相关函数已经不保证可调用，不能拿异常做正常流程控制。

结论：`DirScanCore` 这种库应该走"错误码 + 出参 + 信号"的路线，只有 `QtConcurrent` 任务里的跨线程错误传递才值得用异常。

## 4. 检测方案（三层）

### 4.1 目录级（核心）

必须换成能报错误的枚举接口：`std::filesystem` 的 `error_code` 重载（内部就是 `FindFirstFileW` / `opendir`，跨平台一份代码），或平台原生 API。

不要加 `std::filesystem::directory_options::skip_permission_denied` —— 它会把拒绝访问直接变成静默跳过，正好抵消检测的意义。

### 4.2 整体级

收尾统计不要只报 `filesScanned`，至少带上 `dirsVisited` / `dirsFailed`：

- `filesScanned == 0 && dirsFailed > 0` → 应视为**整体失败**，不能显示"扫描完成"；
- `dirsFailed > 0` → 状态栏提示"扫描完成，共 N 个文件；M 项无法访问"，并可展开明细；
- 用户主动中止（`stopped == true`）要和"失败"区分开。

注意：`MainWindow::updateStatus()` 每秒会重写状态栏，错误摘要必须留到 `onScanFinished()` 之后再显示，否则会被刷掉。

### 4.3 条目级

单条目的 `is_directory` / `file_size` 失败（坏链接、权限、被并发删除）单独记录，但保留条目本身。

## 5. 跨平台示例代码

### 5.1 错误类型（`scantypes.h`）

```cpp
/// 一次扫描中的单条错误记录
struct ScanError
{
    enum Kind {
        Permission,  ///< 拒绝访问
        NotFound,    ///< 不存在（多半是被并发删除，可忽略）
        TooLong,     ///< 路径过长 / 递归过深
        IoError,     ///< 其他 IO 错误
        Other
    };

    QString path;        ///< 出问题的目录或文件
    Kind    kind = Other;
    qint64  code = 0;    ///< 原始错误码，排查用（Windows/Linux 取值不同）
    QString message;     ///< 系统给出的错误文案
};

using ScanErrorList = QVector<ScanError>;
Q_DECLARE_METATYPE(ScanErrorList)
```

`code` 与 `message` 必须保留原文：`std::errc` 到 Windows 错误码的映射并不完整，只依赖 `kind` 会丢信息。

### 5.2 路径与编码转换

`std::filesystem::path` 在 Windows 上是 UTF-16、在 POSIX 上是字节串，这是唯一的平台差异点：

```cpp
#if defined(_WIN32)
inline std::filesystem::path toFsPath(const QString &s)
{ return std::filesystem::path(s.toStdWString()); }

inline QString fromFsPath(const std::filesystem::path &p)
{ return QString::fromStdWString(p.wstring()); }
#else
inline std::filesystem::path toFsPath(const QString &s)
{ return std::filesystem::path(QFile::encodeName(s).constData()); }

inline QString fromFsPath(const std::filesystem::path &p)
{ return QFile::decodeName(p.native().c_str()); }
#endif
```

用 `QFile::encodeName` / `decodeName` 走本地 8-bit 编码，Linux 上非 UTF-8 locale（如 GB18030）的文件名才不会乱码。

### 5.3 单目录遍历

```cpp
namespace fs = std::filesystem;

static ScanError makeError(const QString &path, const std::error_code &ec)
{
    ScanError e;
    e.path    = path;
    e.code    = ec.value();
    e.message = QString::fromStdString(ec.message());

    if (ec == std::errc::permission_denied)               e.kind = ScanError::Permission;
    else if (ec == std::errc::no_such_file_or_directory)  e.kind = ScanError::NotFound;
    else if (ec == std::errc::filename_too_long)          e.kind = ScanError::TooLong;
    else                                                  e.kind = ScanError::IoError;
    return e;
}

/// 遍历一个目录（非递归，子目录由调用方入队）。
/// @return false 表示整个目录打不开，调用方可根据层级决定是否中止
static bool listOneDirectory(const QString &dirPath,
                             QVector<QString> *subDirs,
                             FileEntryList *files,
                             ScanErrorList *errors)
{
    const fs::path dir = toFsPath(dirPath);
    std::error_code ec;

    fs::directory_iterator it(dir, ec);
    if (ec) {                                   // 检查点 1：目录打不开
        errors->append(makeError(dirPath, ec));
        return false;
    }

    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {        // 检查点 2：枚举中途出错
        if (ec) {
            errors->append(makeError(dirPath, ec));
            break;
        }

        const fs::directory_entry &entry = *it;
        const QString childPath = fromFsPath(entry.path());

        std::error_code typeEc;
        const fs::file_status st = entry.symlink_status(typeEc);  // 不跟随链接，天然避免符号链接环
        if (typeEc) {                                            // 检查点 3：条目元数据失败
            errors->append(makeError(childPath, typeEc));
            continue;
        }

        if (fs::is_directory(st)) {
            subDirs->append(childPath);
        } else if (fs::is_regular_file(st)) {
            std::error_code sizeEc;
            const auto size = entry.file_size(sizeEc);
            if (sizeEc)
                errors->append(makeError(childPath, sizeEc));  // 大小拿不到，但条目确实存在
            files->append(FileEntry{childPath, sizeEc ? 0 : static_cast<qint64>(size)});
        }
        // 其他类型（符号链接、junction、设备、socket）按需忽略或单独统计
    }

    return true;
}
```

三个检查点分别对应：目录打不开 / 枚举到一半出错 / 单条目 stat 失败。凑齐这三处，才能区分"空目录"和"读不了的目录"。

### 5.4 接入线程循环

```cpp
QVector<QString> subDirs;
FileEntryList    files;
ScanErrorList    dirErrors;

listOneDirectory(dir, &subDirs, &files, &dirErrors);

// 根目录失败 = 整体失败，不要报"扫描完成"
if (!dirErrors.isEmpty() && depth == 0)
    m_fatalError = dirErrors.first();

{
    std::lock_guard<std::mutex> lock(m_queueMutex);
    // 上限保护：几十万个拒绝目录会冲爆队列和界面，只留前 kMaxErrors 条明细，其余仅计数
    const int room = kMaxErrors - m_errors.size();
    if (room > 0)
        m_errors.append(dirErrors.mid(0, room));
    m_errorOverflow += std::max(0, dirErrors.size() - room);

    --m_busyWorkers;
    for (auto &sub : subDirs)
        m_dirQueue.push_back(DirTask{std::move(sub), depth + 1});  // 队列元素带深度，用于防环
}
m_queueCv.notify_all();
```

队列元素带上 `depth`，配合 `if (depth >= kMaxDepth) { 记一条 TooLong; continue; }` 即可兜住 junction / 挂载点成环。若要做精确去重，需要平台相关的目录身份：Windows 用 `VolumeSerial + FileIndex`，POSIX 用 `st_dev + st_ino`。

信号建议改为：

```cpp
void finished(qint64 filesScanned, int dirsVisited, int dirsFailed, bool stopped);
void fatalError(const ScanError &error);        // 根目录读不了等致命情况
void scanErrorsReady(const ScanErrorList &errors, int overflow);  // 收尾一次性发出，避免信号风暴
```

## 6. 平台差异

| 差异点 | Windows | Linux / macOS |
|---|---|---|
| 长路径 | > 260 会被截断或报 206；MSVC 2019+ 自动加 `\\?\`，**MinGW 的 libstdc++ 不一定** | 无限制（`PATH_MAX` 4096） |
| 权限语义 | 只有 ACL 拒绝；`isReadable()` 几乎恒真 | 看 mode 位，目录还需 `x` 位才能列举 |
| 错误码落点 | `GetLastError()` 5 / 3 / 206，`errc` 映射不完全 | `errno` 的 `EACCES` / `ENOENT` / `ENAMETOOLONG` |
| `ec.message()` 语言 | `FormatMessage`，随系统语言 | `strerror`，随 `LC_MESSAGES` |
| junction / 挂载点 | junction 不是 symlink，`symlink_status` 识别不出，**会成环** | symlink 身份明确，好判断 |
| 隐藏文件 | Hidden 属性 | 点开头 |
| 目录/文件身份（去重防环） | VolumeSerial + FileIndex | `st_dev` + `st_ino` |

本项目使用 `mingw_64` 构建：libstdc++ 的 `filesystem` 在 Windows 上对长路径支持弱于 MSVC。若目标包含"扫描整个磁盘"，要么给 exe 加 `longPathAware` manifest 并在 `toFsPath()` 里统一拼 `\\?\` 前缀，要么这部分改用 MSVC 构建。

## 7. 改动清单

1. `src/core/include/DirScanCore/scantypes.h`：加 `ScanError` / `ScanErrorList`，注册元类型。
2. 新增 `src/core/include/DirScanCore/directorylister.h` + `src/core/src/directorylister.cpp`：把 5.2 / 5.3 的代码独立出来，`ScanWorker` 只调它。
3. `src/core/src/scanworker.cpp`：`workerLoop()` 里的 `QDirListing` 循环换成 `listOneDirectory()`；错误累计进成员；`finished` 增带统计量。
4. `src/gui/mainwindow.cpp`：`onScanFinished()` 显示"共 N 个文件；M 项无法访问"，提供明细入口。
5. 行为变化（需确认）：隐藏文件会出现在结果里（`QDirListing` 默认不含）；符号链接不再被跟随，只记链接自身。

## 8. 备注

- `std::filesystem` 需要 C++17，项目已在 `CMakeLists.txt` 里设为 `CMAKE_CXX_STANDARD 17`，无需改动。
- 核实依据（本机 Qt 6.8.3 安装）：
  - `D:/App/Qt/6.8.3/mingw_64/include/QtCore/qdirlisting.h` —— 无异常类型、无 error 接口
  - `.../QtCore/qdir.h`、`qfileinfo.h`、`qdiriterator.h` —— 同样无 error 接口
  - `.../QtCore/qfiledevice.h` —— 只有 `FileError` / `error()` / `errorString()`，仅覆盖文件 open/read/write
  - `.../QtCore/6.8.3/QtCore/private/qfilesystemengine_p.h`、`qsystemerror_p.h` —— 错误细节只在这里
  - `.../QtCore/qexception.h`、`qexceptionhandling.h` —— `QException` 与 `QT_TRY/QT_CATCH` 宏
  - `D:/App/Qt/Docs/Qt-6.8.3/qtdoc/exceptionsafety.html` —— "Qt itself will not throw exceptions" 原文
  - `D:/App/Qt/Docs/Qt-6.8.3/qtcore/qdir.html`、`qfileinfo.html` —— 空列表 / NTFS 权限说明原文
