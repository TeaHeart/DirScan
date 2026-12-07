#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "filetablemodel.h"
#include <DirScanCore/scanworker.h>

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QList>
#include <QLocale>
#include <QMessageBox>
#include <QThread>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    // 跨线程传 FileEntryList 需要注册
    qRegisterMetaType<FileEntryList>("FileEntryList");

    m_model = new FileTableModel(this);
    ui->resultTable->setModel(m_model);

    QHeaderView *header = ui->resultTable->horizontalHeader();
    header->setSectionResizeMode(FileTableModel::PathColumn, QHeaderView::Stretch);
    // 大小列默认 100px，但允许用户拖动调整
    header->setSectionResizeMode(FileTableModel::SizeColumn, QHeaderView::Interactive);
    header->setMinimumSectionSize(60);
    ui->resultTable->setColumnWidth(FileTableModel::SizeColumn, 100);
    header->setStretchLastSection(false);
    ui->resultTable->verticalHeader()->setVisible(false);
    ui->resultTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    ui->resultTable->verticalHeader()->setDefaultSectionSize(22);
    ui->resultTable->setWordWrap(false);

    connect(ui->browseButton, &QPushButton::clicked, this, &MainWindow::onBrowseClicked);
    connect(ui->scanButton, &QPushButton::clicked, this, &MainWindow::onScanButtonClicked);
    connect(ui->clearButton, &QPushButton::clicked, this, &MainWindow::onClearClicked);

    // 扫到大目录里长时间没有新文件时，也要让用时继续走
    m_statusTimer.setInterval(1000);
    connect(&m_statusTimer, &QTimer::timeout, this, &MainWindow::updateElapsed);

    populateThreadCounts();
}

void MainWindow::populateThreadCounts()
{
    QComboBox *combo = ui->threadCountCombo;
    combo->clear();

    const int maxThreads = ScanWorker::maxThreadCount();
    for (int i = 1; i <= maxThreads; ++i)
        combo->addItem(QString::number(i), i);

    const int preferred = ScanWorker::defaultThreadCount();
    const int index = combo->findData(preferred);
    combo->setCurrentIndex(index >= 0 ? index : 0);
}

int MainWindow::currentThreadCount() const
{
    return ui->threadCountCombo->currentData().toInt();
}

QString MainWindow::formatElapsed(qint64 ms)
{
    if (ms < 60000)
        return tr("%1 秒").arg(QString::number(ms / 1000.0, 'f', 1));

    const qint64 seconds = ms / 1000;
    return tr("%1 分 %2 秒").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
}

MainWindow::~MainWindow()
{
    if (m_worker)
        m_worker->requestStop();

    // 活着的扫描线程可能不止一个：上一轮刚发完 finished 的线程还在退出路上时，
    // 用户就又点开了一轮。QThread 是本窗口的子对象，带着一个还在跑的线程一起
    // 析构就是 "QThread: Destroyed while thread is still running"，所以退场前
    // 把剩下的线程统统等干净——按子对象找，不依赖任何"当前线程"指针。
    const QList<QThread *> threads = findChildren<QThread *>();
    for (QThread *thread : threads) {
        thread->quit();
        thread->wait();
    }

    delete ui;
}

void MainWindow::onBrowseClicked()
{
    const QString startDir = m_scanDir.isEmpty() ? QDir::homePath() : m_scanDir;
    const QString dir = QFileDialog::getExistingDirectory(this, tr("选择要扫描的文件夹"), startDir);

    if (dir.isEmpty()) {
        return;  // 用户取消
    }

    m_scanDir = QDir::cleanPath(dir);
    ui->folderPathEdit->setText(QDir::toNativeSeparators(m_scanDir));
}

void MainWindow::onScanButtonClicked()
{
    if (m_worker)
        stopScan();
    else
        startScan();
}

void MainWindow::onClearClicked()
{
    m_model->clearAll();
    m_scannedCount = 0;
    m_elapsed.invalidate();
    ui->elapsedLabel->clear();
    ui->statusbar->clearMessage();
}

void MainWindow::startScan()
{
    // 1. 校验路径合法性（不存在 / 不是目录 / 无权限 都会在这里拦下）
    QString error;
    if (!ScanWorker::validateDirectory(m_scanDir, &error)) {
        QMessageBox::warning(this, tr("无法开始扫描"), error);
        return;
    }

    // 2. 清空表格，计时开始
    m_model->clearAll();
    m_scannedCount = 0;
    m_elapsed.start();

    // 3. 禁用输入框、线程数下拉框与选择按钮，按钮文字改为"停止扫描"
    setScanning(true);
    updateStatus();
    updateElapsed();

    // 4. 起工作线程。ScanWorker 是一次性对象：本次扫描的参数在构造时绑定，
    //    扫完（finished）就由 deleteLater 销毁，下次扫描重新 new 一个。
    //    QThread 也只由 Qt 管：是 this 的子对象，线程退出后自己 deleteLater，
    //    所以下面不需要再留一个 m_thread 成员来记它。
    auto *thread = new QThread(this);
    m_worker = new ScanWorker(m_scanDir, currentThreadCount());
    m_worker->moveToThread(thread);

    connect(thread, &QThread::started, m_worker, &ScanWorker::start);
    connect(m_worker, &ScanWorker::entriesFound, m_model, &FileTableModel::appendEntries);
    connect(m_worker, &ScanWorker::entriesFound, this, &MainWindow::onEntriesFound);
    connect(m_worker, &ScanWorker::finished, this, &MainWindow::onScanFinished);
    connect(m_worker, &ScanWorker::finished, thread, &QThread::quit);
    connect(thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);

    thread->start();
}

void MainWindow::stopScan()
{
    if (!m_worker)
        return;

    ui->scanButton->setEnabled(false);  // 等 finished 回来再恢复，避免重复点击
    m_stopping = true;
    updateStatus();
    updateElapsed();                    // 定时器还在跑，之后每秒继续刷新
    m_worker->requestStop();
}

void MainWindow::onEntriesFound(const FileEntryList &entries)
{
    m_scannedCount += entries.size();
    updateStatus();
}

void MainWindow::updateStatus()
{
    const QString scanned = QLocale().toString(m_scannedCount);

    if (m_stopping) {
        ui->statusbar->showMessage(tr("正在停止扫描…（已扫描 %1 个文件）").arg(scanned));
    } else {
        ui->statusbar->showMessage(tr("正在扫描：%1 — 已扫描 %2 个文件")
                                       .arg(QDir::toNativeSeparators(m_scanDir), scanned));
    }
}

void MainWindow::updateElapsed()
{
    ui->elapsedLabel->setText(tr("用时 %1").arg(formatElapsed(m_elapsed.elapsed())));
}

void MainWindow::onScanFinished(qint64 filesScanned, bool stopped)
{
    // 只放掉 worker（线程退出时由 deleteLater 释放），按钮逻辑拿它当"正在扫描"的判据。
    // QThread 还在退出路上，这里不碰它：它的生命周期完全由 Qt 管。
    m_worker = nullptr;

    updateElapsed();      // 停表之前把最终用时定稿
    setScanning(false);   // 顺带停掉定时器

    ui->statusbar->showMessage(stopped
        ? tr("扫描已停止，共扫描 %1 个文件").arg(QLocale().toString(filesScanned))
        : tr("扫描完成，共扫描 %1 个文件").arg(QLocale().toString(filesScanned)));
}

void MainWindow::setScanning(bool scanning)
{
    ui->folderPathEdit->setEnabled(!scanning);
    ui->browseButton->setEnabled(!scanning);
    ui->threadCountCombo->setEnabled(!scanning);
    ui->clearButton->setEnabled(!scanning);
    ui->scanButton->setEnabled(true);
    ui->scanButton->setText(scanning ? tr("停止扫描") : tr("开始扫描"));

    // 只在扫描期间让状态栏每秒自刷新
    if (scanning) {
        m_stopping = false;
        m_statusTimer.start();
    } else {
        m_statusTimer.stop();
    }
}
