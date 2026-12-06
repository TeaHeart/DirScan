#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QDir>
#include <QFileDialog>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    connect(ui->browseButton, &QPushButton::clicked, this, &MainWindow::onBrowseClicked);
}

MainWindow::~MainWindow()
{
    delete ui;
}

void MainWindow::onBrowseClicked()
{
    const QString startDir = m_scanDir.isEmpty() ? QDir::homePath() : m_scanDir;
    const QString dir = QFileDialog::getExistingDirectory(this, tr("选择要扫描的文件夹"), startDir);

    if (dir.isEmpty()) {
        return;  // 用户取消
    }

    m_scanDir = dir;
    ui->folderPathEdit->setText(QDir::toNativeSeparators(dir));
}
