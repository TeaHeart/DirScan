#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "filetablemodel.h"
#include "scanworker.h"

#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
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
}

MainWindow::~MainWindow()
{
    if (m_worker) {
        m_worker->requestStop();
    }
    if (m_thread) {
        m_thread->quit();
        m_thread->wait();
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

    // 2. 清空表格
    m_model->clearAll();
    m_scannedCount = 0;

    // 3. 禁用输入框与选择按钮，按钮文字改为"停止扫描"
    setScanning(true);
    updateStatus();

    // 4. 起工作线程
    m_thread = new QThread(this);
    m_worker = new ScanWorker;
    m_worker->moveToThread(m_thread);

    const QString dir = m_scanDir;
    connect(m_thread, &QThread::started, m_worker, [worker = m_worker, dir] {
        worker->start(dir);
    });
    connect(m_worker, &ScanWorker::entriesFound, m_model, &FileTableModel::appendEntries);
    connect(m_worker, &ScanWorker::entriesFound, this, &MainWindow::onEntriesFound);
    connect(m_worker, &ScanWorker::finished, this, &MainWindow::onScanFinished);
    connect(m_worker, &ScanWorker::finished, m_thread, &QThread::quit);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_thread, &QThread::finished, m_thread, &QObject::deleteLater);

    m_thread->start();
}

void MainWindow::stopScan()
{
    if (!m_worker)
        return;

    ui->scanButton->setEnabled(false);  // 等 finished 回来再恢复，避免重复点击
    ui->statusbar->showMessage(tr("正在停止扫描…（已扫描 %1 个文件）")
                                   .arg(QLocale().toString(m_scannedCount)));
    m_worker->requestStop();
}

void MainWindow::onEntriesFound(const FileEntryList &entries)
{
    m_scannedCount += entries.size();
    updateStatus();
}

void MainWindow::updateStatus()
{
    ui->statusbar->showMessage(tr("正在扫描：%1 — 已扫描 %2 个文件")
                                   .arg(QDir::toNativeSeparators(m_scanDir),
                                        QLocale().toString(m_scannedCount)));
}

void MainWindow::onScanFinished(qint64 filesScanned, bool stopped)
{
    m_worker = nullptr;   // 对象由 deleteLater 释放
    m_thread = nullptr;

    setScanning(false);

    ui->statusbar->showMessage(stopped
        ? tr("扫描已停止，共扫描 %1 个文件").arg(QLocale().toString(filesScanned))
        : tr("扫描完成，共扫描 %1 个文件").arg(QLocale().toString(filesScanned)));
}

void MainWindow::setScanning(bool scanning)
{
    ui->folderPathEdit->setEnabled(!scanning);
    ui->browseButton->setEnabled(!scanning);
    ui->clearButton->setEnabled(!scanning);
    ui->scanButton->setEnabled(true);
    ui->scanButton->setText(scanning ? tr("停止扫描") : tr("开始扫描"));
}
