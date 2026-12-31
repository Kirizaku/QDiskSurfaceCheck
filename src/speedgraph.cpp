#include "speedgraph.hpp"

#include <QCoreApplication>
#include <QHelpEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <cmath>

SpeedGraph::SpeedGraph() {
    setMinimumSize(384, 120);
}

void SpeedGraph::reset() {
    m_scaleLimit = 0;
    refresh({}, 0, 0, 0, 1);
}

void SpeedGraph::refresh(const std::vector<SpeedSample>& samples, std::uint64_t start, std::uint64_t length,
                         std::uint64_t processed, std::uint32_t unit) {
    if (m_processed == processed && m_start == start && m_length == length && m_unit == unit) return;
    m_samples = samples;
    m_start = start;
    m_length = length;
    m_processed = processed;
    m_unit = unit;
    update();
}

bool SpeedGraph::event(QEvent* event) {
    if (event->type() != QEvent::ToolTip) return QWidget::event(event);
    auto* help = static_cast<QHelpEvent*>(event);
    const auto area = plotArea();
    if (area.contains(help->pos()) && m_length) {
        const auto dataWidth = area.width() - 1;
        const auto offset = std::min(m_length - 1, std::uint64_t(double(help->pos().x() - area.left()) / dataWidth * m_length));
        const auto sample = std::lower_bound(m_samples.begin(), m_samples.end(), m_start + offset,
            [](const SpeedSample& item, std::uint64_t position) { return item.offset + item.span <= position; });
        if (offset < m_processed && sample != m_samples.end()) {
            const auto value = sample->bytes ? QString::number(sample->speed(), 'f', 2) + tr(" MiB/s") : QStringLiteral("—");
            QToolTip::showText(help->globalPos(), QStringLiteral("LBA %1–%2 · %3").arg(sample->offset / m_unit)
                .arg((sample->offset + sample->span - 1) / m_unit).arg(value)
                + (sample->error ? tr(" · Read error") : QString()), this);
            return true;
        }
    }
    QToolTip::hideText();
    return true;
}

void SpeedGraph::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#161c22"));
    const auto area = plotArea();
    double peak = 0;
    for (std::size_t i = 0; i < m_samples.size(); ++i) peak = std::max(peak, smoothedSpeed(i));
    m_scaleLimit = std::max(m_scaleLimit, std::ceil(peak * 1.1 / 10) * 10);
    const double limit = std::max(10.0, m_scaleLimit);
    const int rows = std::clamp(area.height() / 42, 2, 6);
    for (int i = 0; i <= rows; ++i) {
        const int y = area.bottom() - i * (area.height() - 1) / rows;
        painter.setPen(QColor("#39434c"));
        painter.drawLine(area.left(), y, area.right(), y);
        painter.setPen(Qt::white);
        painter.drawText(QRect(0, y - 10, area.left() - 6, 20), Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(limit * i / rows, 'f', 1));
    }
    painter.drawText(6, fontMetrics().ascent() + 2, tr("MiB/s"));
    const int columns = std::clamp(area.width() / 110, 1, 8);
    for (int i = 0; i <= columns; ++i) {
        const int x = area.left() + i * (area.width() - 1) / columns;
        painter.setPen(QColor("#39434c"));
        painter.drawLine(x, area.top(), x, area.bottom());
        painter.setPen(Qt::white);
        const double gib = (double(m_start) + double(m_length) * i / columns) / 1073741824.0;
        const QString label = QString::number(gib, 'f', 2);
        painter.drawText(QRect(x - 50, area.bottom() + 3, 100, fontMetrics().height()),
                         Qt::AlignCenter, label);
    }
    painter.drawText(6, area.bottom() + fontMetrics().ascent() + 3, tr("GiB"));
    if (!m_length) return;
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath line;
    bool connected = false;
    QVector<QPointF> errors;
    painter.save();
    painter.setClipRect(area);
    for (std::size_t i = 0; i < m_samples.size(); ++i) {
        const auto& sample = m_samples[i];
        const auto startOffset = sample.offset - m_start;
        const auto endOffset = std::min(startOffset + sample.span, m_processed);
        const double dataWidth = area.width() - 1;
        const double x = area.left() + double(startOffset) / m_length * dataWidth;
        const double xEnd = area.left() + double(endOffset) / m_length * dataWidth;
        const double y = area.bottom() - smoothedSpeed(i) / limit * (area.height() - 1);
        if (sample.error) errors.append(QPointF(x, y));
        if (!sample.bytes) {
            connected = false;
            continue;
        }
        if (connected) line.lineTo(x, y);
        else line.moveTo(x, y);
        line.lineTo(xEnd, y);
        connected = !sample.error;
    }
    painter.setPen(QPen(QColor("#49baff"), 1.5));
    painter.drawPath(line);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#ff4444"));
    for (const auto& point : errors) painter.drawEllipse(point, 3, 3);
    painter.restore();
}

double SpeedGraph::smoothedSpeed(std::size_t index) const {
    const auto first = index > 2 ? index - 2 : 0;
    const auto last = std::min(m_samples.size() - 1, index + 2);
    std::uint64_t bytes = 0;
    std::int64_t elapsedNs = 0;
    for (auto sampleIndex = first; sampleIndex <= last; ++sampleIndex) {
        const auto& sample = m_samples[sampleIndex];
        bytes += sample.bytes;
        elapsedNs += sample.endNs - sample.startNs;
    }
    return elapsedNs > 0 ? double(bytes) * 1e9 / elapsedNs / 1048576 : 0;
}

QRect SpeedGraph::plotArea() const {
    return rect().adjusted(fontMetrics().horizontalAdvance(QStringLiteral("00000.0")) + 10,
                           fontMetrics().height() + 8, -52, -fontMetrics().height() - 8);
}
