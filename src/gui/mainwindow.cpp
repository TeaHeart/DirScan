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

    // 跨线程传 FileEntryList / ScanState 需要注册；这是 core 的契约，入口也在 core，
    // 界面只负责在开始用之前调一次。
    registerDirScanMetaTypes();

    m_model = new FileTableModel(this);
    ui->resultTable->setModel(m_model);

    QHeaderView *header = ui->resultTable->horizontalHeader();
    header->setSectionResizeMode(FileTableModel::PathColumn, QHeaderView::Stretch);
    header->setSectionResizeMode(FileTableModel::SizeColumn, QHeaderView::Fixed);
    ui->resultTable->setColumnWidth(FileTableModel::SizeColumn, 100);
    header->setStretchLastSection(false);
    ui->resultTable->verticalHeader()->setVisible(false);
    ui->resultTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    ui->resultTable->verticalHeader()->setDefaultSectionSize(22);
    ui->resultTable->setWordWrap(false);

    connect(ui->browseButton, &QPushButton::clicked, this, &MainWindow::onBrowseClicked);
    connect(ui->scanButton, &QPushButton::clicked, this, &MainWindow::onScanButtonClicked);
    connect(ui->clearButton, &QPushButton::clicked, this, &MainWindow::onClearClicked);

    // 每秒刷一次「用时」和状态栏里的已扫描数量。
    // 计时器要自己跑：扫大目录时可能长时间没有新文件，用时不能靠"有结果才刷新"。
    // 条数也搭这趟车——每条结果都去 showMessage() 的话，16 线程 × 每 50ms 一批
    // 就是每秒几百次文本重排，而人眼一年也看不出这中间的区别。
    m_statusTimer.setInterval(1000);
    connect(&m_statusTimer, &QTimer::timeout, this, &MainWindow::updateScanDisplay);

    populateThreadCounts();
}

void MainWindow::populateThreadCounts()
{
    QComboBox *combo = ui->threadCountCombo;
    combo->clear();

    const int cpuCount = ScanWorker::defaultThreadCount();
    for (int i = 1; i <= cpuCount; ++i)
        combo->addItem(QString::number(i), i);

    combo->setCurrentIndex(combo->count() - 1);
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
    // 按钮文字和这里的分支同源：只有"扫描中"时它才是"停止扫描"
    if (m_state == ScanState::Scanning)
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

    // 2. 清空表格与计数。按钮/输入/计时器不在这里改，一律等 worker 的
    //    stateChanged 回来统一刷新——界面只是状态的消费者。
    m_model->clearAll();
    m_scannedCount = 0;
    m_elapsed.invalidate();
    ui->elapsedLabel->clear();

    // 3. 起工作线程。ScanWorker 是一次性对象：本次扫描的参数在构造时绑定，
    //    走到终态就由 deleteLater 销毁，下次扫描重新 new 一个。
    //    QThread 也只由 Qt 管：是 this 的子对象，线程退出后自己 deleteLater，
    //    所以下面不需要再留一个 m_thread 成员来记它。
    auto *thread = new QThread(this);
    m_worker = new ScanWorker(m_scanDir, currentThreadCount());
    m_worker->moveToThread(thread);

    connect(thread, &QThread::started, m_worker, &ScanWorker::start);
    connect(m_worker, &ScanWorker::stateChanged, this, &MainWindow::onScanStateChanged);
    // 终态即收线：worker 只有 stateChanged 一个"结束"通知，线程也跟着它退出。
    // 这条连接排在上面那条之后，保证界面先处理完终态（放掉 m_worker、定稿用时）
    // 再让线程退出。
    connect(m_worker, &ScanWorker::stateChanged, thread, [thread](ScanState state) {
        if (state == ScanState::Completed || state == ScanState::Stopped)
            thread->quit();
    });
    connect(m_worker, &ScanWorker::entriesFound, m_model, &FileTableModel::appendEntries);
    connect(m_worker, &ScanWorker::entriesFound, this, &MainWindow::onEntriesFound);
    connect(thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);

    // Scanning 回来之前先按住按钮：否则这段空档里再点一次会被当成"停止"。
    ui->scanButton->setEnabled(false);

    thread->start();
}

void MainWindow::stopScan()
{
    // 按钮/状态栏都由 worker 的 stateChanged 带回来（requestStop 是从 GUI 线程调的，
    // 那条连接是直连，界面当场就切到"停止中"；如果扫描线程还没起，带回来的直接就是
    // 终态 Stopped，见 ScanState）。
    if (m_worker)
        m_worker->requestStop();
}

void MainWindow::onScanStateChanged(ScanState state)
{
    // 界面的启用/禁用、文字、计时器、收尾文案都只在这一个函数里改。
    m_state = state;

    const bool active = (state == ScanState::Scanning || state == ScanState::Stopping);

    ui->folderPathEdit->setEnabled(!active);
    ui->browseButton->setEnabled(!active);
    ui->threadCountCombo->setEnabled(!active);
    ui->clearButton->setEnabled(!active);
    ui->scanButton->setText(active ? tr("停止扫描") : tr("开始扫描"));
    ui->scanButton->setEnabled(state != ScanState::Stopping);  // 停止中不许再点

    switch (state) {
    case ScanState::Scanning:
        m_elapsed.start();
        m_statusTimer.start();
        break;  // 尾部的统一刷新会立刻显示"用时 0.0 秒"，不用等第一次 tick
    case ScanState::Stopping:
        break;  // 计时器继续跑，状态栏由尾部统一刷新
    case ScanState::Ready:
    case ScanState::Completed:
    case ScanState::Stopped:
        // 终态 = 这一轮结束了：放掉 worker（它随后由线程退出的 deleteLater 释放），
        // 停掉计时器并把最终用时定稿。条数这时已经收齐——所有 entriesFound 都在
        // 终态之前发出，队列是 FIFO 的，所以 m_scannedCount 就是总数。
        //
        // 只置空指针、不 delete：Ready → Stopped 这条终态是 requestStop() 在 GUI
        // 线程里同步发出来的（直连），现在删就是"发信号期间删掉 this"，requestStop()
        // 返回前还要用 m_queueCv。释放一律交给线程退出后的 deleteLater。
        m_worker = nullptr;
        m_statusTimer.stop();
        break;
    }

    updateScanDisplay();
}

void MainWindow::onEntriesFound(const FileEntryList &entries)
{
    // 只累计，不刷界面：状态栏的条数由 m_statusTimer 每秒统一刷一次。
    // 终态那一刻的最终数字不受影响——所有 entriesFound 都在终态之前送达，
    // 而终态会走 onScanStateChanged → updateScanDisplay()。
    m_scannedCount += entries.size();
}

void MainWindow::updateScanDisplay()
{
    // 界面文案的唯一写入口：「用时」标签和状态栏（状态 + 条数）一把刷完。
    // 调用点只有两个，都是"这一屏该重画了"：状态迁移、每秒一次的 tick。
    //
    // 「用时」只在计时器有效时才动：它只在 Scanning 启动，而停止请求早于 start()
    // 真正跑起来时走的是 Ready → Stopped（见 ScanState），那时一次都没计过时——
    // 对无效的 QElapsedTimer 调 elapsed() 结果未定义，界面上会蹦出一个离谱的数字。
    // 标签在 startScan()/清空时已经清过，这里跳过即可。
    if (m_elapsed.isValid())
        ui->elapsedLabel->setText(tr("用时 %1").arg(formatElapsed(m_elapsed.elapsed())));

    const QString scanned = QLocale().toString(m_scannedCount);

    QString msg;
    switch (m_state) {
    case ScanState::Ready:
        break;
    case ScanState::Scanning:
        msg = tr("正在扫描，已扫描 %1 个文件").arg(scanned);
        break;
    case ScanState::Stopping:
        msg = tr("正在停止扫描，已扫描 %1 个文件").arg(scanned);
        break;
    case ScanState::Completed:
        msg = tr("扫描完成，共扫描 %1 个文件").arg(scanned);
        break;
    case ScanState::Stopped:
        msg = tr("扫描已停止，共扫描 %1 个文件").arg(scanned);
        break;
    }

    ui->statusbar->showMessage(msg);
}
