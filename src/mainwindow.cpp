#include "ui_mainwindow.h"
#include "speedgraph.hpp"
#include "smart_view.hpp"
#include "authorized_disk.hpp"
#include "language.hpp"
#include "privileged_client.hpp"
#include "smart.hpp"
#include "device.hpp"
#include "scan.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QElapsedTimer>
#include <QDialog>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QFormLayout>
#include <QIcon>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QtMath>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QMessageBox>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSvgRenderer>
#include <QWheelEvent>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <QTextBrowser>

#include <array>
#include <deque>
#include <algorithm>
#include <memory>
#include <limits>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cmath>

namespace {

constexpr int cellPitch = 10;
enum class Cell { under3, under10, under50, under150, under500, over500, ioError, timeout, shortRead, pending };
struct Category {
    const char* label;
    const char* color;
};
constexpr Category categories[] = {
    {QT_TRANSLATE_NOOP("MainWindow", "< 3 ms"), "#258fd0"}, 
    {QT_TRANSLATE_NOOP("MainWindow", "3–<10 ms"), "#e7b44a"}, 
    {QT_TRANSLATE_NOOP("MainWindow", "10–<50 ms"), "#326456"},
    {QT_TRANSLATE_NOOP("MainWindow", "50–<150 ms"), "#43a449"}, 
    {QT_TRANSLATE_NOOP("MainWindow", "150–<500 ms"), "#df5f43"}, 
    {QT_TRANSLATE_NOOP("MainWindow", "≥ 500 ms"), "#a6453a"},
    {QT_TRANSLATE_NOOP("MainWindow", "ERR"), "#153bb5"},
    {QT_TRANSLATE_NOOP("MainWindow", "TIME"), "#a778c7"}, 
    {QT_TRANSLATE_NOOP("MainWindow", "SHORT"), "#b66d24"}, {"", "#30343a"},
};
constexpr auto categoryCount = static_cast<std::size_t>(Cell::pending);
using Counts = std::array<std::uint64_t, categoryCount>;

Cell classify(const BlockResult& result) {
    switch (result.status) {
        case ReadStatus::ioError:   return Cell::ioError;
        case ReadStatus::timeout:   return Cell::timeout;
        case ReadStatus::shortRead: return Cell::shortRead;
        case ReadStatus::ok:        break;
    }
    constexpr std::int64_t limits[] = {3000000, 10000000, 50000000, 150000000, 500000000};
    return static_cast<Cell>(std::upper_bound(std::begin(limits), std::end(limits), result.latencyNs) - std::begin(limits));
}

struct ScanError {
    std::uint64_t offset;
    std::uint32_t requested;
    std::uint32_t read;
    QString detail;
};

constexpr std::size_t maxLogEntries = 1000;
constexpr std::size_t historyCapacity = 960000;
constexpr std::size_t historyTrim = 4096;

struct LiveCell {
    Cell color;
    std::uint64_t offset;
    std::uint32_t length;
    std::int64_t latency;
};

constexpr std::uint64_t maxSpeedSamples = 1024;

struct Progress {
    std::vector<SpeedSample> samples;
    std::uint64_t sampleSize = 1;
    std::mutex mutex;
    bool stop = false;
    bool pauseRequested = false;
    bool paused = false;
    std::condition_variable wake;
    using Clock = std::chrono::steady_clock;
    Clock::time_point pausedAt;
    Clock::duration pausedTime{};

    bool waitBetweenRequests() {
        std::unique_lock lock(mutex);
        if (pauseRequested && !stop) {
            pausedAt = Clock::now();
            paused = true;
            wake.wait(lock, [this] { return stop || !pauseRequested; });
            pausedTime += Clock::now() - pausedAt;
            paused = false;
        }
        return stop;
    }

    void requestStop() {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        wake.notify_all();
    }
    std::uint64_t total = 0;
    ScanSummary summary;
    std::uint64_t offset = 0;
    std::uint32_t unit = 1;
    std::uint64_t bytesRead = 0;
    Counts counts{};
    std::uint32_t blockBytes = 0;
    std::vector<ScanError> errors;
    std::deque<LiveCell> live;
    std::uint64_t requests = 0;
    QString error;
};

class LiveMap final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(LiveMap)
public:
    LiveMap() { setMinimumSize(384, 120); }

    int physicalPitch() const { return std::max(1, qRound(cellPitch * devicePixelRatioF())); }
    int physicalWidth() const { return qRound(width() * devicePixelRatioF()); }
    int physicalHeight() const { return qRound(height() * devicePixelRatioF()); }
    int columnCount() const { return std::max(1, physicalWidth() / physicalPitch()); }
    int rowCount() const { return std::max(1, physicalHeight() / physicalPitch()); }
    qreal physicalCellWidth() const { return static_cast<qreal>(physicalWidth()) / columnCount(); }
    qreal physicalCellHeight() const { return static_cast<qreal>(physicalHeight()) / rowCount(); }

    void setRequests(std::vector<LiveCell> requests, bool atLatest, std::uint32_t unit) {
        m_requests = std::move(requests);
        m_atLatest = atLatest;
        m_unit = unit;
        update();
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() != QEvent::ToolTip) {
            return QWidget::event(event);
        }

        const auto* help = static_cast<QHelpEvent*>(event);
        const auto pos = help->pos();
        if (!rect().contains(pos)) {
            return true;
        }
        
        const auto dpr = devicePixelRatioF();
        const auto physicalX = qFloor(pos.x() * dpr);
        const auto physicalY = qFloor(pos.y() * dpr);
        const auto columns = columnCount();
        const auto cellWidth = physicalCellWidth();
        const auto cellHeight = physicalCellHeight();
        const auto column = std::min(columns - 1, qFloor(physicalX / cellWidth));
        const auto row = qFloor(physicalY / cellHeight);
        const auto columnOffset = physicalX - column * cellWidth;
        const auto rowOffset = physicalY - row * cellHeight;
        const auto lastVisibleRow = rowCount() - 1;
        const auto index = static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
                           static_cast<std::size_t>(column);
        if ((column + 1 < columns && columnOffset >= cellWidth - 1) ||
            (row < lastVisibleRow && rowOffset >= cellHeight - 1) || index >= m_requests.size()) {
            QToolTip::hideText();
            return true;
        }

        const auto& request = m_requests[index];
        const auto first = request.offset / m_unit;
        const auto last = (request.offset + request.length - 1) / m_unit;
        const auto range = tr("LBA %1–%2").arg(first).arg(last);
        const auto duration = tr("%1 ms").arg(request.latency / 1000000.0, 0, 'f', 3);
        const auto result = request.color >= Cell::ioError
            ? QCoreApplication::translate("MainWindow", categories[static_cast<std::size_t>(request.color)].label) + QStringLiteral(" · ") + duration
            : duration;
        QToolTip::showText(help->globalPos(), range + QStringLiteral(" · ") + result, this);
        return true;
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const auto dpr = devicePixelRatioF();
        painter.scale(1.0 / dpr, 1.0 / dpr);
        painter.setClipRect(QRect(0, 0, physicalWidth(), physicalHeight()));
        const auto columns = columnCount();
        painter.fillRect(QRect(0, 0, physicalWidth(), physicalHeight()), QColor(categories[static_cast<std::size_t>(Cell::pending)].color));
        const auto cellWidth = physicalCellWidth();
        const auto cellHeight = physicalCellHeight();
        const auto lastVisibleRow = rowCount() - 1;
        for (std::size_t i = 0; i < m_requests.size(); ++i) {
            const int column = static_cast<int>(i % static_cast<std::size_t>(columns));
            const int row = static_cast<int>(i / static_cast<std::size_t>(columns));
            const auto index = static_cast<std::size_t>(i);
            const auto cell = m_requests[index].color;
            const auto cellRectWidth = cellWidth - (column + 1 < columns ? 1 : 0);
            const auto cellRectHeight = cellHeight - (row < lastVisibleRow ? 1 : 0);
            const QRectF rect(column * cellWidth, row * cellHeight,
                              cellRectWidth, cellRectHeight);
            if (rect.bottom() <= 0 || rect.top() >= physicalHeight()) continue;
            painter.fillRect(rect, QColor(categories[static_cast<std::size_t>(cell)].color));
            if (cell == Cell::ioError) {
                const auto cross = rect.adjusted(2, 2, -2, -2);
                painter.setPen(QPen(Qt::white, std::max(1, qRound(dpr))));
                painter.drawLine(cross.topLeft(), cross.bottomRight());
                painter.drawLine(cross.bottomLeft(), cross.topRight());
            }
            if (m_atLatest && index + 1 == m_requests.size()) {
                painter.fillRect(QRectF(rect.right() - 1, rect.top(), 1, rect.height()), QColor("#ffffff"));
            }
        }
    }

private:
    std::vector<LiveCell> m_requests;
    bool m_atLatest = true;
    std::uint32_t m_unit = 1;
};

#ifndef __linux__
QString smartDevice(QString path) {
#ifdef _WIN32
    const QString prefix = QStringLiteral("\\\\.\\PhysicalDrive");
    if (path.startsWith(prefix)) {
        return QStringLiteral("/dev/pd") + path.mid(prefix.size());
    }
#endif
    return path;
}

#endif
std::filesystem::path nativePath(const QString& path) {
#ifdef _WIN32
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(QFile::encodeName(path).constData());
#endif
}

struct SectorView {
    QString text;
    QString error;
    std::uint64_t last = 0;
};

// SectorDialog submits one read at a time. Retain the read-only handle until
// the viewer closes so browsing adjacent sectors needs only one authorization
struct SectorSource {
    std::filesystem::path path;
    PrivilegedClient* privileged;
    std::unique_ptr<Device> disk;
};

SectorView readSector(SectorSource& source, std::uint64_t lba) {
    SectorView result;
    try {
        if (!source.disk) {
            source.disk = openGuiDisk(source.path, false, source.privileged);
        }
        const auto& disk = source.disk;
        const auto size = disk->alignment();
        if (size == 0 || size > maxBlockSize || disk->size() < size) {
            throw std::runtime_error(QCoreApplication::translate("DiskAccess", "invalid logical sector size").toStdString());
        }
        result.last = disk->size() / size - 1;
        if (lba > result.last) {
            throw std::out_of_range(QCoreApplication::translate("DiskAccess", "LBA outside disk").toStdString());
        }
        std::vector<char> bytes(size);
        if (disk->read(lba * size, bytes.data(), size) != size) {
            throw std::runtime_error(QCoreApplication::translate("DiskAccess", "incomplete sector read").toStdString());
        }

        constexpr char hex[] = "0123456789ABCDEF";
        for (std::size_t offset = 0; offset < bytes.size(); offset += 16) {
            QString address = QString::number(offset, 16).rightJustified(4, '0').toUpper();
            QString data;
            QString ascii;
            for (std::size_t column = 0; column < 16; ++column) {
                if (offset + column >= bytes.size()) {
                    data += "   ";
                    continue;
                }
                const auto byte = static_cast<unsigned char>(bytes[offset + column]);
                data += QLatin1Char(hex[byte >> 4]);
                data += QLatin1Char(hex[byte & 15]);
                data += QLatin1Char(' ');
                ascii += QLatin1Char(byte >= 32 && byte <= 126 ? static_cast<char>(byte) : '.');
            }
            result.text += address + "  " + data + " |" + ascii + "|\n";
        }
    } catch (const std::exception& error) {
        result.error = QString::fromLocal8Bit(error.what());
    }
    return result;
}

class SectorDialog final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(SectorDialog)
public:
    SectorDialog(QWidget* parent, std::filesystem::path path, std::uint64_t initial,
                 PrivilegedClient* privileged) 
                 : QDialog(parent), m_source(std::make_shared<SectorSource>(SectorSource{std::move(path), privileged, nullptr})) 
{
        setWindowTitle(tr("Sector Viewer"));
        resize(710, 490);
        auto* layout = new QVBoxLayout(this);
        auto* controls = new QHBoxLayout;
        controls->addWidget(new QLabel(tr("LBA")));
        controls->addWidget(m_address, 1);
        controls->addWidget(m_previousButton);
        controls->addWidget(m_nextButton);
        controls->addWidget(m_goButton);
        layout->addLayout(controls);
        layout->addWidget(m_status);
        m_output->setReadOnly(true);
        m_output->setLineWrapMode(QPlainTextEdit::NoWrap);
        m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(m_output, 1);
        connect(m_goButton, &QPushButton::clicked, this, [this] { goToAddress(); });
        connect(m_address, &QLineEdit::returnPressed, this, [this] { goToAddress(); });
        connect(m_previousButton, &QPushButton::clicked, this, [this] { loadSector(m_current - 1); });
        connect(m_nextButton, &QPushButton::clicked, this, [this] { loadSector(m_current + 1); });
        connect(&m_watcher, &QFutureWatcher<SectorView>::finished, this, [this] {
            const auto view = m_watcher.result();
            m_address->setEnabled(true);
            m_goButton->setEnabled(true);
            m_previousButton->setEnabled(m_current > 0);
            m_nextButton->setEnabled(m_current < view.last);
            m_status->setText(view.error.isEmpty() ? tr("LBA %1 / %2").arg(m_current).arg(view.last) : view.error);
            m_output->setPlainText(view.text);
        });
        loadSector(initial);
    }

protected:
    void reject() override {
        if (!m_watcher.isRunning()) {
            QDialog::reject();
        }
    }

    void closeEvent(QCloseEvent* event) override {
        if (m_watcher.isRunning()) {
            m_status->setText(tr("Waiting for the current sector read…"));
            event->ignore();
            return;
        }
        QDialog::closeEvent(event);
    }

private:
    void goToAddress() {
        bool valid = false;
        const auto address = m_address->text().toULongLong(&valid);
        if (valid && !m_watcher.isRunning()) {
            loadSector(address);
        } else if (!valid) {
            m_status->setText(tr("Enter a valid LBA."));
        }
    }

    void loadSector(std::uint64_t lba) {
        m_current = lba;
        m_address->setText(QString::number(lba));
        m_address->setEnabled(false);
        m_previousButton->setEnabled(false);
        m_nextButton->setEnabled(false);
        m_goButton->setEnabled(false);
        m_status->setText(tr("Reading LBA %1…").arg(lba));
        m_output->clear();
        m_watcher.setFuture(QtConcurrent::run([source = m_source, lba] { return readSector(*source, lba); }));
    }

    std::shared_ptr<SectorSource> m_source;
    std::uint64_t m_current = 0;
    QLineEdit* m_address = new QLineEdit;
    QPushButton* m_previousButton = new QPushButton(QCoreApplication::translate("SectorDialog", "Previous"));
    QPushButton* m_nextButton = new QPushButton(QCoreApplication::translate("SectorDialog", "Next"));
    QPushButton* m_goButton = new QPushButton(QCoreApplication::translate("SectorDialog", "Go"));
    QLabel* m_status = new QLabel;
    QPlainTextEdit* m_output = new QPlainTextEdit;
    QFutureWatcher<SectorView> m_watcher;
};

void showAbout(QWidget* parent) {
    QDialog about(parent);
    about.setWindowTitle(QObject::tr("About QDisk Surface Check"));
    about.resize(640, 450);
    auto* layout = new QVBoxLayout(&about);
    auto* title = new QLabel(QStringLiteral("QDisk Surface Check"));
    auto font = title->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.4);
    title->setFont(font);
    layout->addWidget(title);
    layout->addWidget(new QLabel(QObject::tr("Version %1").arg(QApplication::applicationVersion())));
    layout->addWidget(new QLabel(QObject::tr("Disk surface diagnostics, SMART and sector viewing.")));
    layout->addWidget(new QLabel(QStringLiteral("Copyright (c) 2026 Daniil Nabiulin")));
    layout->addWidget(new QLabel(QObject::tr("License: GNU GPL v3.0")));
    auto* tabs = new QTabWidget;
    const auto addDocument = [tabs](const QString& name, const QString& resource, bool markdown) {
        QFile file(resource);
        auto* text = new QTextBrowser;
        text->setOpenExternalLinks(true);
        if (file.open(QIODevice::ReadOnly)) {
            const auto body = QString::fromUtf8(file.readAll());
            if (markdown) {
                text->setMarkdown(body);
            } else {
                text->setPlainText(body);
            }
        }
        tabs->addTab(text, name);
    };
    addDocument(QObject::tr("Third-party software"), QStringLiteral(":/about/THIRD_PARTY_NOTICES.md"), true);
    addDocument(QObject::tr("GPL 3.0"), QStringLiteral(":/about/LICENSE"), false);
    layout->addWidget(tabs, 1);
    auto* buttons = new QHBoxLayout;
    auto* qt = new QPushButton(QObject::tr("About Qt"));
    auto* close = new QPushButton(QObject::tr("Close"));
    buttons->addWidget(qt);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    QObject::connect(qt, &QPushButton::clicked, &about, &QApplication::aboutQt);
    QObject::connect(close, &QPushButton::clicked, &about, &QDialog::accept);
    about.exec();
}

class MainWindow final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(MainWindow)
public:
    explicit MainWindow(PrivilegedClient* privileged = nullptr, bool* restartRequested = nullptr)
        : m_privileged(privileged), m_restartRequested(restartRequested) {
        ui.setupUi(this);
        auto positionPolicy = ui.position->sizePolicy();
        positionPolicy.setHorizontalPolicy(QSizePolicy::Ignored);
        ui.position->setSizePolicy(positionPolicy);
        ui.position->setMinimumWidth(0);
        ui.position->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        auto statusPolicy = ui.scanStatus->sizePolicy();
        statusPolicy.setHorizontalPolicy(QSizePolicy::Ignored);
        ui.scanStatus->setSizePolicy(statusPolicy);
        ui.scanStatus->setMinimumWidth(0);
        ui.scanStatus->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        ui.mapHost->addWidget(m_liveMap);
        ui.mapHost->addWidget(m_speedGraph);
        m_speedGraph->hide();
        connect(ui.scanView, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
            m_liveMap->setVisible(index == 0);
            m_speedGraph->setVisible(index == 1);
            ui.mapScroll->setVisible(index == 0);
            ui.latest->setVisible(index == 0);
            showMap();
        });
        ui.smartHost->addWidget(m_smartView);
        connect(ui.language, &QPushButton::clicked, this, [this] {
            if (Language::choose(this) && m_restartRequested) {
                *m_restartRequested = true;
                QCoreApplication::quit();
            }
        });
        connect(ui.about, &QPushButton::clicked, this, [this] { showAbout(this); });
        m_liveMap->installEventFilter(this);
        connect(ui.mapScroll, &QScrollBar::valueChanged, this, [this](int value) {
            m_followMap = value == ui.mapScroll->maximum();
            m_viewportRequest = (m_mapFirstRow + static_cast<std::uint64_t>(value)) * m_mapColumns;
            showMap();
        });
        connect(ui.latest, &QPushButton::clicked, this, [this] {
            m_followMap = true;
            showMap();
        });
        ui.legend->setRowStretch(static_cast<int>(categoryCount), 1);
        for (std::size_t i = 0; i < categoryCount; ++i) {
            const auto& category = categories[i];
            const int row = static_cast<int>(i);
            auto* label = new QLabel(tr(category.label));
            const int side = std::max(12, label->fontMetrics().ascent());
            QPixmap swatch(side, side);
            swatch.fill(QColor(category.color));
            if (i == static_cast<std::size_t>(Cell::ioError)) {
                QPainter painter(&swatch);
                painter.setPen(QPen(Qt::white, 2));
                const auto cross = swatch.rect().adjusted(3, 3, -3, -3);
                painter.drawLine(cross.topLeft(), cross.bottomRight());
                painter.drawLine(cross.bottomLeft(), cross.topRight());
            }
            auto* marker = new QLabel;
            marker->setPixmap(swatch);
            m_countLabels[i] = new QLabel("0");
            m_countLabels[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            m_countLabelWidth = QFontMetrics(m_countLabels[i]->font()).horizontalAdvance(QStringLiteral("0")) + 8;
            m_countLabels[i]->setFixedWidth(m_countLabelWidth);
            ui.legend->addWidget(marker, row, 0, Qt::AlignCenter);
            ui.legend->addWidget(label, row, 1);
            ui.legend->addWidget(m_countLabels[i], row, 2);
        }
        connect(ui.refresh, &QPushButton::clicked, this, [this] { refreshDisks(); });
        connect(ui.devices, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] {
            m_smartView->clear();
            m_history.reset();
            m_followMap = true;
            showMap();
            ui.errorLog->clear();
            for (auto* count : m_countLabels) {
                count->setText("0");
            }
            ui.position->clear();
            m_lastLba = 0;
            ui.scanStatus->setText(ui.devices->currentIndex() >= 0 ? tr("Ready") : tr("Select a disk"));
            updateControls();
            scheduleSmartRead();
        });
        connect(ui.start, &QPushButton::clicked, this, [this] { startScan(); });
        connect(ui.stop, &QPushButton::clicked, this, [this] {
            m_progress->requestStop();
            updateControls();
        });
        connect(ui.pause, &QPushButton::clicked, this, [this] {
            {
                std::lock_guard lock(m_progress->mutex);
                m_progress->pauseRequested = !m_progress->pauseRequested;
            }
            m_progress->wake.notify_all();
            showProgress();
            updateControls();
        });
        connect(ui.sectors, &QPushButton::clicked, this, [this] {
            SectorDialog viewer(this, nativePath(ui.devices->currentData().toString()), m_lastLba, m_privileged);
            viewer.exec();
        });
        connect(&m_timer, &QTimer::timeout, this, [this] { showProgress(); updateControls(); });
        connect(&m_watcher, &QFutureWatcher<void>::finished, this, [this] {
            m_timer.stop();
            showProgress();
            m_progress.reset();
            updateControls();
            if (m_closing) {
                close();
            } else {
                scheduleSmartRead();
            }
        });
        connect(&m_smartWatcher, &QFutureWatcher<PrivilegedSmartResult>::finished, this, [this] {
            const auto report = m_smartWatcher.result();
            m_smartView->showReport(QByteArray::fromStdString(report.output),
                                   QByteArray::fromStdString(report.error), report.exitCode, true);
            updateControls();
            if (m_closing && !m_progress) close();
        });
        m_autoSmart.setSingleShot(true);
        connect(&m_autoSmart, &QTimer::timeout, this, [this] {
            if (ui.tabs->currentWidget() == ui.smartPage) {
                requestSmart();
            }
        });
        connect(ui.tabs, &QTabWidget::currentChanged, this, [this] { scheduleSmartRead(); });
        connect(ui.smart, &QPushButton::clicked, this, [this] { requestSmart(); });
        connect(&m_smartProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                m_smartView->setMessage(tr("Could not start smartctl: %1. Check that smartmontools is installed "
                                          "and compatible with this system.").arg(m_smartProcess.errorString()));
            }
            updateControls();
        });
        connect(&m_smartProcess, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
            showSmart(code, status);
            updateControls();
        });
        connect(&m_smartProcess, &QProcess::stateChanged, this, [this] { updateControls(); });
        refreshDisks();
    }

protected:
    bool eventFilter(QObject* object, QEvent* event) override {
        if (object == m_liveMap && event->type() == QEvent::Resize) {
            QTimer::singleShot(0, this, [this] { showMap(); });
        }
        if (object == m_liveMap && event->type() == QEvent::Wheel && ui.mapScroll->isEnabled()) {
            const auto* wheel = static_cast<QWheelEvent*>(event);
            int steps = wheel->angleDelta().y() / 120;
            if (steps == 0 && !wheel->pixelDelta().isNull()) {
                steps = wheel->pixelDelta().y() > 0 ? 1 : -1;
            }
            if (steps != 0) {
                ui.mapScroll->setValue(ui.mapScroll->value() - steps * 3);
            }
            return true;
        }
        return QWidget::eventFilter(object, event);
    }

    void closeEvent(QCloseEvent* event) override {
        if (m_progress || m_smartWatcher.isRunning()) {
            m_closing = true;
            if (m_progress) {
                m_progress->requestStop();
                ui.stop->setEnabled(false);
            }
            event->ignore();
            return;
        }
        if (m_smartProcess.state() != QProcess::NotRunning) {
            m_smartProcess.kill();
        }
        event->accept();
    }

private:
    void refreshDisks() {
        const auto previous = ui.devices->currentData().toString();
        try {
            const auto disks = listDisks();
            ui.devices->clear();
            for (const auto& disk : disks) {
                const auto path = QString::fromStdString(disk.path.u8string());
                const auto model = QString::fromStdString(disk.model);
                ui.devices->addItem(model.isEmpty() ? path : path + QStringLiteral("  ·  ") + model, path);
            }
            const int index = ui.devices->findData(previous);
            if (index >= 0) {
                ui.devices->setCurrentIndex(index);
            }
            ui.scanStatus->setText(ui.devices->count() ? tr("Ready") : tr("No physical disks found."));
        } catch (const std::exception& error) {
            ui.scanStatus->setText(QString::fromLocal8Bit(error.what()));
        }
        updateControls();
    }

    void updateControls() {
        const bool scanning = bool(m_progress);
        const bool smartRunning = m_smartWatcher.isRunning() || m_smartProcess.state() != QProcess::NotRunning;
        const bool hasSource = ui.devices->currentIndex() >= 0;
        for (QWidget* control : std::array<QWidget*, 5>{ui.devices, ui.refresh, ui.offset, ui.length, ui.blockSize}) {
            control->setEnabled(!scanning && !smartRunning);
        }
        ui.direct->setEnabled(hasSource && !scanning && !smartRunning);
        ui.start->setEnabled(hasSource && !scanning && !smartRunning);
        bool stopping = false;
        bool pauseRequested = false;
        bool paused = false;
        if (scanning) {
            std::lock_guard lock(m_progress->mutex);
            stopping = m_progress->stop;
            pauseRequested = m_progress->pauseRequested;
            paused = m_progress->paused;
        }
        ui.stop->setEnabled(scanning && !stopping);
        ui.pause->setEnabled(scanning && !stopping);
        ui.pause->setText(pauseRequested ? tr("Resume") : tr("Pause"));
        ui.sectors->setEnabled(hasSource && !smartRunning &&
                             (!scanning || (paused && pauseRequested && !stopping)));
        ui.smart->setEnabled(hasSource && !scanning && !smartRunning);
    }

    void startScan() {
        bool validOffset = false;
        bool validBlock = false;
        bool validLength = false;
        ScanOptions options;
        options.offset = ui.offset->text().toULongLong(&validOffset);
        const auto blockText = ui.blockSize->text().trimmed();
        const auto block = blockText.isEmpty() ? 0 : blockText.toULongLong(&validBlock);
        const auto length = ui.length->text().trimmed();
        if (!length.isEmpty()) {
            options.length = length.toULongLong(&validLength);
        }
        if (!validOffset || (!blockText.isEmpty() && (!validBlock || block == 0 || block > maxBlockSize)) ||
            (options.length && (!validLength || *options.length == 0))) {
            ui.scanStatus->setText(tr("Enter a valid LBA, sector count and request size."));
            return;
        }
        options.blockSize = static_cast<std::uint32_t>(block);
        m_shownErrors = 0;
        ui.errorLog->clear();
        m_elapsed.restart();
        const auto path = nativePath(ui.devices->currentData().toString());
        const bool direct = ui.direct->isChecked();
        m_progress = std::make_shared<Progress>();
        m_history = m_progress;
        m_speedGraph->reset();
        m_followMap = true;
        updateControls();
        m_timer.start(16);
        showProgress();
        m_watcher.setFuture(QtConcurrent::run([state = m_progress, path, direct, options, privileged = m_privileged]() mutable {
            try {
                auto source = openGuiDisk(path, direct, privileged);
                const auto unit = source->alignment();
                if (unit == 0 || options.offset > std::numeric_limits<std::uint64_t>::max() / unit ||
                    (options.length && *options.length > std::numeric_limits<std::uint64_t>::max() / unit) ||
                    options.blockSize > maxBlockSize / unit) {
                    throw std::invalid_argument(QCoreApplication::translate("DiskAccess", "scan range or block size exceeds supported limits").toStdString());
                }
                options.offset *= unit;
                if (options.length) {
                    *options.length *= unit;
                }
                options.blockSize = options.blockSize == 0
                    ? std::max(1u, defaultBlockSize / unit) * unit
                    : options.blockSize * unit;
                const auto size = source->size();
                if (options.offset >= size || (options.length && *options.length > size - options.offset)) {
                    throw std::invalid_argument(QCoreApplication::translate("DiskAccess", "scan range exceeds source size").toStdString());
                }
                const auto total = options.length.value_or(size - options.offset);
                {
                    std::lock_guard lock(state->mutex);
                    state->total = total;
                    const auto blocks = total / options.blockSize + (total % options.blockSize != 0);
                    const auto perSample = std::max<std::uint64_t>(1, (blocks + maxSpeedSamples - 1) / maxSpeedSamples);
                    state->sampleSize = perSample * options.blockSize;
                    state->samples.reserve(maxSpeedSamples);
                    state->offset = options.offset;
                    state->unit = unit;
                    state->blockBytes = options.blockSize;
                }
                const auto started = Progress::Clock::now();
                scan(*source, options, [&](const BlockResult& blockResult) {
                    const auto cell = classify(blockResult);
                    std::lock_guard lock(state->mutex);
                    if (state->summary.processed % state->sampleSize == 0) {
                        SpeedSample next;
                        next.offset = blockResult.offset;
                        if (!state->samples.empty()) next.startNs = state->samples.back().endNs;
                        state->samples.push_back(next);
                    }
                    auto& sample = state->samples.back();
                    sample.span += blockResult.requested;
                    sample.endNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                        Progress::Clock::now() - started - state->pausedTime).count();
                    sample.bytes += blockResult.read;
                    if (blockResult.status != ReadStatus::ok) sample.error = true;
                    state->summary.processed += blockResult.requested;
                    if (state->live.size() == historyCapacity) {
                        state->live.erase(state->live.begin(), state->live.begin() + historyTrim);
                    }
                    state->live.push_back({cell, blockResult.offset, blockResult.requested, blockResult.latencyNs});
                    ++state->requests;
                    state->bytesRead += blockResult.read;
                    ++state->counts[static_cast<std::size_t>(cell)];
                    if (blockResult.status != ReadStatus::ok) {
                        ++state->summary.failed;
                        if (state->errors.size() < maxLogEntries) {
                            state->errors.push_back({blockResult.offset, blockResult.requested, 
                                                     blockResult.read, QString::fromLocal8Bit(blockResult.error.c_str())});
                        }
                    }
                }, [state] { return state->waitBetweenRequests(); });
            } catch (const std::exception& error) {
                std::lock_guard lock(state->mutex);
                state->error = QString::fromLocal8Bit(error.what());
            }
        }));
    }

    void showMap() {
        if (ui.scanView->currentIndex() == 1) {
            if (m_history) {
                std::lock_guard lock(m_history->mutex);
                m_speedGraph->refresh(m_history->samples, m_history->offset, m_history->total,
                                      m_history->summary.processed, m_history->unit);
            } else {
                m_speedGraph->reset();
            }
            return;
        }
        std::vector<LiveCell> page;
        std::uint32_t unit = 1;
        std::size_t scrollRows = 0;
        std::size_t row = 0;
        m_firstHistoryRequest = 0;
        m_mapColumns = static_cast<std::size_t>(m_liveMap->columnCount());
        const auto rowsVisible = static_cast<std::size_t>(m_liveMap->rowCount());
        m_mapFirstRow = 0;
        if (m_history) {
            std::lock_guard lock(m_history->mutex);
            const auto& history = *m_history;
            m_firstHistoryRequest = history.requests - history.live.size();
            const auto capacity = rowsVisible * m_mapColumns;
            const auto overflow = history.requests > capacity ? history.requests - capacity : 0;
            const auto partialRow = overflow % m_mapColumns;
            const auto latestGlobalRow = overflow / m_mapColumns + (partialRow ? 1 : 0);
            const auto oldestGlobalRow = (m_firstHistoryRequest + m_mapColumns - 1) / m_mapColumns;
            m_mapFirstRow = oldestGlobalRow;
            scrollRows = latestGlobalRow > oldestGlobalRow ? latestGlobalRow - oldestGlobalRow : 0;
            std::uint64_t pageGlobalRow = oldestGlobalRow;
            if (m_followMap) {
                row = scrollRows;
                pageGlobalRow = std::max(latestGlobalRow, oldestGlobalRow);
            } else {
                const auto requestedGlobalRow = m_viewportRequest / m_mapColumns;
                const auto maximumGlobalRow = oldestGlobalRow + static_cast<std::uint64_t>(scrollRows);
                pageGlobalRow = std::clamp(requestedGlobalRow, oldestGlobalRow, maximumGlobalRow);
                row = static_cast<std::size_t>(pageGlobalRow - oldestGlobalRow);
            }
            const auto globalFirst = pageGlobalRow * m_mapColumns;
            const auto firstRequest = globalFirst - m_firstHistoryRequest;
            const auto first = static_cast<std::size_t>(std::min<std::uint64_t>(firstRequest, static_cast<std::uint64_t>(history.live.size())));
            const auto count = std::min(capacity, history.live.size() - first);
            page.assign(history.live.begin() + first, history.live.begin() + first + count);
            unit = history.unit;
        }
        const QSignalBlocker blocker(ui.mapScroll);
        ui.mapScroll->setPageStep(static_cast<int>(rowsVisible));
        ui.mapScroll->setRange(0, static_cast<int>(scrollRows));
        ui.mapScroll->setValue(static_cast<int>(row));
        ui.mapScroll->setEnabled(scrollRows != 0);
        ui.latest->setEnabled(!m_followMap && scrollRows != 0);
        m_liveMap->setRequests(std::move(page), row == scrollRows, unit);
    }

    void showProgress() {
        const auto& state = *m_progress;
        std::vector<ScanError> newErrors;
        ScanSummary summary;
        QString error;
        Counts counts;
        std::uint32_t blockBytes;
        std::uint64_t total, offset, bytesRead;
        std::uint32_t unit;
        bool stopping, pauseRequested, paused;
        double pauseSeconds;
        {
            std::lock_guard lock(m_progress->mutex);
            summary = state.summary;
            error = state.error;
            counts = state.counts;
            blockBytes = state.blockBytes;
            total = state.total;
            offset = state.offset;
            bytesRead = state.bytesRead;
            unit = state.unit;
            stopping = state.stop;
            pauseRequested = state.pauseRequested;
            paused = state.paused;
            const auto ongoing = paused ? Progress::Clock::now() - state.pausedAt
                                        : Progress::Clock::duration::zero();
            pauseSeconds = std::chrono::duration<double>(state.pausedTime + ongoing).count();
            newErrors.assign(state.errors.begin() + m_shownErrors, state.errors.end());
            m_shownErrors = state.errors.size();
        }

        if (total > 0 && blockBytes > 0) {
            const auto maximumRequests = total / blockBytes + (total % blockBytes != 0);
            const auto text = QLocale().toString(static_cast<qulonglong>(maximumRequests));
            const int neededWidth = QFontMetrics(m_countLabels[0]->font()).horizontalAdvance(text) + 8;
            if (neededWidth > m_countLabelWidth) {
                m_countLabelWidth = neededWidth;
                for (auto* count : m_countLabels) count->setFixedWidth(m_countLabelWidth);
            }
        }

        showMap();
        const bool finished = !m_timer.isActive();
        ui.bar->setValue(total ? static_cast<int>(1000.0 * summary.processed / total)
                                : (finished && error.isEmpty() && !stopping ? 1000 : 0));
        for (std::size_t i = 0; i < categoryCount; ++i) {
            m_countLabels[i]->setText(QLocale().toString(static_cast<qulonglong>(counts[i])));
        }
        const auto seconds = std::max(0.001, m_elapsed.elapsed() / 1000.0 - pauseSeconds);
        const auto rate = bytesRead / seconds / (1024.0 * 1024.0);
        QString eta = QStringLiteral("—");
        if (!finished && !stopping && !pauseRequested && summary.processed > 0) {
            const auto remaining = seconds * (total - summary.processed) / summary.processed;
            const auto etaSeconds = static_cast<quint64>(std::ceil(remaining));
            if (etaSeconds < 60) {
                eta = tr("%1 s").arg(etaSeconds);
            } else if (etaSeconds < 3600) {
                eta = tr("%1 min %2 s").arg(etaSeconds / 60).arg(etaSeconds % 60);
            } else {
                eta = tr("%1 h %2 min").arg(etaSeconds / 3600).arg((etaSeconds % 3600) / 60);
            }
        }
        const auto current = (offset + (summary.processed ? summary.processed - 1 : 0)) / unit;
        const auto end = (offset + (total ? total - 1 : 0)) / unit;
        m_lastLba = current;
        const QLocale locale;
        const auto currentText = locale.toString(static_cast<qulonglong>(current));
        const auto endText = locale.toString(static_cast<qulonglong>(end));
        const auto speedText = locale.toString(rate, 'f', 1);
        const auto blockText = locale.toString(static_cast<qulonglong>(blockBytes));
        ui.position->setText(tr("LBA %1 / %2  ·  %3 MiB/s  ·  ETA %4  ·  Block: %5 bytes")
                              .arg(currentText).arg(endText).arg(speedText).arg(eta).arg(blockText));

        QStringList lines;
        for (const auto& entry : newErrors) {
            const auto first = entry.offset / unit;
            const auto last = (entry.offset + entry.requested - 1) / unit;
            const auto range = tr("LBA %1–%2").arg(first).arg(last);
            const auto detail = entry.detail.isEmpty() ? tr("Short read") : entry.detail;
            lines << tr("%1 · %2 / %3 bytes read · %4").arg(range).arg(entry.read).arg(entry.requested).arg(detail);
        }
        if (finished && summary.failed > m_shownErrors) {
            lines << tr("Additional failed requests: %1").arg(summary.failed - m_shownErrors);
        }
        if (!lines.isEmpty()) {
            ui.errorLog->appendPlainText(lines.join(QLatin1Char('\n')));
        }

        if (!error.isEmpty()) {
            ui.scanStatus->setText(error);
        } else {
            const auto phase = stopping ? (finished ? tr("Stopped") : tr("Stopping"))
                : finished ? tr("Finished") : paused && pauseRequested ? tr("Paused")
                : pauseRequested ? tr("Pausing") : tr("Scanning");
            const auto totalText = locale.toString(static_cast<qulonglong>(total));
            const auto processedText = locale.toString(static_cast<qulonglong>(summary.processed));
            const auto failedText = locale.toString(static_cast<qulonglong>(summary.failed));
            ui.scanStatus->setText(tr("%1 · %2 / %3 bytes · %4 failed blocks")
                                    .arg(phase).arg(processedText).arg(totalText).arg(failedText));
        }
    }

    void scheduleSmartRead() {
        m_autoSmart.stop();
        if (ui.tabs->currentWidget() == ui.smartPage && ui.devices->currentIndex() >= 0 &&
            !m_progress && !m_smartWatcher.isRunning() && m_smartProcess.state() == QProcess::NotRunning) {
            m_autoSmart.start(0);
        }
    }

    void requestSmart() {
        if (m_progress || ui.devices->currentIndex() < 0 ||
            m_smartWatcher.isRunning() || m_smartProcess.state() != QProcess::NotRunning) {
            return;
        }
        m_autoSmart.stop();
        m_smartView->clear();
#ifdef __linux__
        const auto disk = nativePath(ui.devices->currentData().toString());
        auto* privileged = m_privileged;
        m_smartView->setMessage(tr("Reading SMART…"));
        m_smartWatcher.setFuture(QtConcurrent::run([privileged, disk] {
            PrivilegedSmartResult result;
            try {
                result = privileged->readSmart(disk);
            } catch (const std::exception& error) {
                result.error = error.what();
            }
            return result;
        }));
        updateControls();
#else
        const auto program = findSmartctl();
        if (program.empty()) {
            m_smartView->setMessage(tr("smartctl.exe not found. Install smartmontools or place smartctl.exe "
                                      "next to QDisk Surface Check."));
            return;
        }
        m_smartView->setMessage(tr("Reading SMART…"));
        auto executable = QString::fromStdString(program.u8string());
        const auto disk = ui.devices->currentData().toString();
        QStringList arguments{QStringLiteral("-a"), QStringLiteral("--json=v"), QStringLiteral("--"),
                              smartDevice(disk)};
        m_smartProcess.start(executable, arguments);
#endif
    }

    void showSmart(int code, QProcess::ExitStatus status) {
        const auto output = m_smartProcess.readAllStandardOutput();
        const auto diagnostics = m_smartProcess.readAllStandardError();
        m_smartView->showReport(output, diagnostics, code, status == QProcess::NormalExit);
    }

    Ui::MainWindow ui;
    PrivilegedClient* m_privileged = nullptr;
    bool* m_restartRequested = nullptr;
    std::array<QLabel*, categoryCount> m_countLabels{};
    SmartView* m_smartView = new SmartView;
    SpeedGraph* m_speedGraph = new SpeedGraph;
    LiveMap* m_liveMap = new LiveMap;
    QProcess m_smartProcess;
    QFutureWatcher<PrivilegedSmartResult> m_smartWatcher;
    QFutureWatcher<void> m_watcher;
    QTimer m_timer;
    QTimer m_autoSmart;
    std::shared_ptr<Progress> m_progress;
    std::shared_ptr<Progress> m_history;
    std::uint64_t m_firstHistoryRequest = 0;
    std::uint64_t m_mapFirstRow = 0;
    std::uint64_t m_viewportRequest = 0;
    std::size_t m_mapColumns = 1;
    bool m_followMap = true;
    int m_countLabelWidth = 0;
    QElapsedTimer m_elapsed;
    std::uint64_t m_lastLba = 0;
    std::size_t m_shownErrors = 0;
    bool m_closing = false;
};

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Kirizaku"));
    app.setApplicationName("QDisk Surface Check");
    app.setApplicationVersion(QStringLiteral(QDISK_VERSION));
    QSvgRenderer renderer(QStringLiteral(":/icons/qdisksurfacecheck.svg"));
    QIcon icon;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        renderer.render(&painter);
        painter.end();
        icon.addPixmap(pixmap);
    }
    app.setWindowIcon(icon);
    Language language;
    language.load();
    bool restartRequested = false;
    int exitCode = 0;
#ifdef __linux__
    {
        PrivilegedClient privileged;
        try {
            privileged.start();
        } catch (const std::exception& error) {
            QMessageBox::critical(nullptr, QObject::tr("Administrator access required"),
                                  QString::fromLocal8Bit(error.what()));
            return 1;
        }
        MainWindow window(&privileged, &restartRequested);
        window.show();
        exitCode = app.exec();
    }
#else
    {
        MainWindow window(nullptr, &restartRequested);
        window.show();
        exitCode = app.exec();
    }
#endif
    if (restartRequested) {
        const auto program = QCoreApplication::applicationFilePath();
        auto arguments = QCoreApplication::arguments();
        if (!arguments.isEmpty()) arguments.removeFirst();
        if (!QProcess::startDetached(program, arguments)) {
            QMessageBox::critical(nullptr, QObject::tr("Restart failed"), QObject::tr("QDisk Surface Check could not be restarted."));
            return 1;
        }
    }
    return exitCode;
}
