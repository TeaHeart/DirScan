#pragma once

#include "scantypes.h"

#include <QMainWindow>
#include <QString>

QT_BEGIN_NAMESPACE
namespace Ui {
    class MainWindow;
}
QT_END_NAMESPACE

class QThread;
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
    void onEntriesFound(const FileEntryList &entries);
    void onScanFinished(qint64 filesScanned, bool stopped);

private:
    void startScan();
    void stopScan();
    void setScanning(bool scanning);
    void updateStatus();

    Ui::MainWindow *ui;
    FileTableModel *m_model = nullptr;

    QThread *m_thread = nullptr;
    ScanWorker *m_worker = nullptr;

    QString m_scanDir;
    qint64 m_scannedCount = 0;
};
