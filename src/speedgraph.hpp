#pragma once

#include <QCoreApplication>
#include <QWidget>

#include <cstdint>
#include <vector>

struct SpeedSample {
    std::uint64_t offset = 0;
    std::uint64_t span = 0;
    std::uint64_t bytes = 0;
    std::int64_t startNs = 0;
    std::int64_t endNs = 0;
    bool error = false;

    double speed() const {
        const auto elapsedNs = endNs - startNs;
        return elapsedNs > 0 ? double(bytes) * 1e9 / elapsedNs / 1048576 : 0;
    }
};

class SpeedGraph final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(SpeedGraph)
public:
    SpeedGraph();
    void reset();
    void refresh(const std::vector<SpeedSample>& samples, std::uint64_t start, std::uint64_t length,
                 std::uint64_t processed, std::uint32_t unit);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent*) override;

private:
    double smoothedSpeed(std::size_t index) const;
    QRect plotArea() const;

    std::vector<SpeedSample> m_samples;
    std::uint64_t m_start = 0;
    std::uint64_t m_length = 0;
    std::uint64_t m_processed = 0;
    std::uint32_t m_unit = 1;
    double m_scaleLimit = 0;
};
