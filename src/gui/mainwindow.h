#pragma once

#include <DirScanCore/scantypes.h>

#include <QElapsedTimer>
#include <QMainWindow>
#include <QString>
#include <QTimer>

QT_BEGIN_NAMESPACE
namespace Ui {
    class MainWindow;
}
QT_END_NAMESPACE

class FileTableModel;
class ScanWorker;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

private slots:
    void onBrowseClicked();
    void onScanButtonClicked();
    void onClearClicked();
    void onScanStateChanged(ScanState state);
    void onEntriesFound(const FileEntryList &entries);

private:
    void startScan();
    void stopScan();
    void updateStatus();
    /// 刷新「用时」标签（与状态栏分开，免得两边的文字互相覆盖）
    void updateElapsed();

    /// 按 CPU 核心数填线程数下拉框
    void populateThreadCounts();
    /// 下拉框当前选中的线程数（无效时返回 0，交给 ScanWorker 用默认值）
    int currentThreadCount() const;
    /// 把毫秒格式化成「1.2 秒」/「1 分 05 秒」
    static QString formatElapsed(qint64 ms);

    Ui::MainWindow *ui;
    FileTableModel *m_model = nullptr;

    ScanWorker *m_worker = nullptr;  ///< 只在扫描期间非空，走到终态即清

    /// worker 最近一次报上来的状态（只由 onScanStateChanged 写）。
    /// 状态栏文案和按钮分支都读它，避免再散出第二个"我在不在停止"的布尔量。
    ScanState m_state = ScanState::Ready;

    QElapsedTimer m_elapsed;  ///< 本次扫描用时
    QTimer m_statusTimer;     ///< 每秒刷新一次状态栏，保证用时在没产出时也在走
    QString m_scanDir;
    qint64 m_scannedCount = 0;
};
