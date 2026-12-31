#include "smart_view.hpp"

#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace {

QString valueText(const QJsonObject& object, const QString& key) {
    const auto exact = object.value(key + QStringLiteral("_s")).toString();
    if (!exact.isEmpty()) {
        return exact;
    }
    const auto value = object.value(key);
    if (value.isString()) {
        return value.toString();
    }
    if (value.isDouble()) {
        return value.toVariant().toString();
    }
    if (value.isBool()) {
        return value.toBool() ? QObject::tr("Yes") : QObject::tr("No");
    }
    return {};
}

QString quantity(const QString& value, const QString& format) {
    return value.isEmpty() ? QString() : format.arg(value);
}

QString capacity(const QString& value, double multiplier = 1.0) {
    bool valid = false;
    double bytes = value.toDouble(&valid) * multiplier;
    if (!valid) {
        return {};
    }
    const char* units[] = {"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    int unit = 0;
    while (bytes >= 1000 && unit < 6) {
        bytes /= 1000;
        ++unit;
    }
    return QStringLiteral("%1 %2").arg(QLocale().toString(bytes, 'f', unit ? 2 : 0),
                                       QString::fromLatin1(units[unit]));
}

void setField(QLabel* label, const QString& value) {
    label->setText(value.isEmpty() ? QStringLiteral("—") : value);
}

} // namespace

SmartView::SmartView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_model = new QLabel;
    m_model->setWordWrap(true);
    auto font = m_model->font();
    font.setBold(true);
    font.setPointSizeF(font.pointSizeF() * 1.25);
    m_model->setFont(font);
    layout->addWidget(m_model);

    auto* details = new QHBoxLayout;
    auto* identity = new QFormLayout;
    auto* usage = new QFormLayout;
    const QString identityLabels[] = {tr("Firmware"), tr("Serial number"), tr("Protocol"), tr("Capacity")};
    const QString usageLabels[] = {tr("Power-on hours"), tr("Power cycles"), tr("Host reads"), tr("Host writes")};
    for (int i = 0; i < 4; ++i) {
        m_identity[i] = new QLabel;
        m_usage[i] = new QLabel;
        for (auto* field : {m_identity[i], m_usage[i]}) {
            field->setTextFormat(Qt::PlainText);
            field->setTextInteractionFlags(Qt::TextSelectableByMouse);
        }
        identity->addRow(identityLabels[i], m_identity[i]);
        usage->addRow(usageLabels[i], m_usage[i]);
    }
    details->addLayout(identity, 1);
    details->addLayout(usage, 1);
    layout->addLayout(details);

    auto* indicators = new QHBoxLayout;
    m_health = new QLabel;
    m_endurance = new QLabel;
    m_endurance->setToolTip(tr("Estimated remaining write endurance reported by the drive. "
                             "It does not predict when the drive will fail."));
    m_temperature = new QLabel;
    for (auto* label : {m_health, m_endurance, m_temperature}) {
        label->setTextFormat(Qt::PlainText);
        label->setMinimumHeight(30);
        indicators->addWidget(label, 1);
    }
    layout->addLayout(indicators);
    m_message = new QLabel;
    m_message->setTextFormat(Qt::PlainText);
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_message);

    m_tabs = new QTabWidget;
    m_attributes = new QTreeWidget;
    m_attributes->setRootIsDecorated(false);
    m_attributes->setUniformRowHeights(true);
    m_attributes->setAlternatingRowColors(true);
    m_attributes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_attributes->setHeaderLabels({tr("ID"), tr("Attribute"), tr("Current"), tr("Worst"),
                                  tr("Threshold"), tr("Raw value")});
    auto* header = m_attributes->header();
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    m_raw = new QPlainTextEdit;
    m_raw->setReadOnly(true);
    m_raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_tabs->addTab(m_attributes, tr("Attributes"));
    m_tabs->addTab(m_raw, tr("Raw report"));
    layout->addWidget(m_tabs, 1);
    clear();
}

void SmartView::clear() {
    m_model->setTextFormat(Qt::PlainText);
    m_model->setText(tr("No SMART report"));
    for (int i = 0; i < 4; ++i) {
        setField(m_identity[i], {});
        setField(m_usage[i], {});
    }
    m_health->setText(tr("Health: unknown"));
    m_health->setStyleSheet({});
    m_endurance->hide();
    m_temperature->setText(tr("Temperature: —"));
    m_attributes->clear();
    m_raw->clear();
    setMessage({});
    m_tabs->setCurrentIndex(0);
}

void SmartView::setMessage(const QString& message) {
    m_message->setText(message);
    m_message->setVisible(!message.isEmpty());
}

void SmartView::showReport(const QByteArray& output, const QByteArray& diagnostics, int exitCode, bool exited) {
    clear();
    m_raw->setPlainText(QString::fromUtf8(output));
    if (!diagnostics.isEmpty()) {
        m_raw->appendPlainText(QString::fromLocal8Bit(diagnostics));
    }

    const auto report = QJsonDocument::fromJson(output);
    const auto data = report.object();
    const auto meta = data.value("smartctl").toObject();
    const auto nvme = data.value("nvme_smart_health_information_log").toObject();
    const auto ata = data.value("ata_smart_attributes").toObject().value("table").toArray();
    const auto power = data.value("power_on_time").toObject();
    const auto protocol = data.value("device").toObject().value("protocol").toString();
    const auto model = data.value("model_name").toString(data.value("product").toString());
    m_model->setText(model.isEmpty() ? tr("SMART report") : model);

    setField(m_identity[0], data.value("firmware_version").toString(data.value("revision").toString()));
    setField(m_identity[1], data.value("serial_number").toString());
    setField(m_identity[2], protocol);
    setField(m_identity[3], capacity(valueText(data.value("user_capacity").toObject(), QStringLiteral("bytes"))));
    auto hours = valueText(power, QStringLiteral("hours"));
    if (hours.isEmpty()) {
        hours = valueText(nvme, QStringLiteral("power_on_hours"));
    }
    auto cycles = valueText(data, QStringLiteral("power_cycle_count"));
    if (cycles.isEmpty()) {
        cycles = valueText(nvme, QStringLiteral("power_cycles"));
    }
    setField(m_usage[0], quantity(hours, tr("%1 h")));
    setField(m_usage[1], cycles);
    setField(m_usage[2], capacity(valueText(nvme, QStringLiteral("data_units_read")), 512000));
    setField(m_usage[3], capacity(valueText(nvme, QStringLiteral("data_units_written")), 512000));

    const auto passed = data.value("smart_status").toObject().value("passed");
    if (passed.isBool()) {
        m_health->setText(passed.toBool() ? tr("Health: passed") : tr("Health: failing"));
        m_health->setStyleSheet(passed.toBool()
            ? QStringLiteral("QLabel { color: #155e42; background: #d7f0e2; padding: 5px 8px; }")
            : QStringLiteral("QLabel { color: #92293b; background: #f9dce1; padding: 5px 8px; }"));
    }
    auto used = nvme.value("percentage_used");
    const auto rotation = data.value("rotation_rate");
    const bool isSolidState = !nvme.isEmpty() || protocol == QStringLiteral("NVMe") ||
        (rotation.isDouble() && rotation.toInt(-1) == 0);
    if (!used.isDouble() && isSolidState) {
        used = data.value("endurance_used").toObject().value("current_percent");
    }
    const double percentUsed = used.toDouble(-1);
    if (isSolidState && percentUsed >= 0 && std::isfinite(percentUsed)) {
        const auto remaining = 100.0 - std::min(percentUsed, 100.0);
        m_endurance->setText(tr("Remaining endurance: %1%").arg(remaining, 0, 'f', 0));
        m_endurance->show();
    } else if (isSolidState) {
        m_endurance->setText(tr("Remaining endurance: unavailable"));
        m_endurance->show();
    }

    auto temp = valueText(data.value("temperature").toObject(), QStringLiteral("current"));
    if (temp.isEmpty()) {
        temp = valueText(nvme, QStringLiteral("temperature"));
    }
    if (!temp.isEmpty()) {
        m_temperature->setText(tr("Temperature: %1 °C").arg(temp));
    }

    const bool normalized = !ata.isEmpty();
    for (int column : {2, 3, 4}) {
        m_attributes->setColumnHidden(column, !normalized);
    }
    for (const auto& entry : ata) {
        const auto attribute = entry.toObject();
        const auto raw = attribute.value("raw").toObject();
        auto name = attribute.value("name").toString();
        name.replace('_', ' ');
        auto value = raw.value("string").toString();
        if (value.isEmpty()) {
            value = valueText(raw, QStringLiteral("value"));
        }
        auto* row = new QTreeWidgetItem(m_attributes, {
            valueText(attribute, QStringLiteral("id")), name,
            valueText(attribute, QStringLiteral("value")), valueText(attribute, QStringLiteral("worst")),
            valueText(attribute, QStringLiteral("thresh")), value
        });
        const auto failed = attribute.value("when_failed").toString();
        if (!failed.isEmpty() && failed != "-") {
            row->setToolTip(1, tr("SMART threshold report: %1").arg(failed));
            row->setText(1, tr("%1 (%2)").arg(name, failed));
        }
    }

    const auto addMetric = [this](const QJsonObject& object, const char* key,
                                  const QString& label, const QString& suffix = QString()) {
        const auto text = valueText(object, QString::fromLatin1(key));
        if (!text.isEmpty()) {
            new QTreeWidgetItem(m_attributes, {QString(), label, {}, {}, {}, text + suffix});
        }
    };
    addMetric(nvme, "critical_warning", tr("Critical warning"));
    addMetric(nvme, "temperature", tr("Composite temperature"), QStringLiteral(" °C"));
    addMetric(nvme, "available_spare", tr("Available spare"), QStringLiteral("%"));
    addMetric(nvme, "available_spare_threshold", tr("Spare threshold"), QStringLiteral("%"));
    addMetric(nvme, "percentage_used", tr("Percentage used"), QStringLiteral("%"));
    addMetric(nvme, "data_units_read", tr("Data units read"));
    addMetric(nvme, "data_units_written", tr("Data units written"));
    addMetric(nvme, "host_reads", tr("Host read commands"));
    addMetric(nvme, "host_writes", tr("Host write commands"));
    addMetric(nvme, "controller_busy_time", tr("Controller busy time"), tr(" min"));
    addMetric(nvme, "power_cycles", tr("Power cycles"));
    addMetric(nvme, "power_on_hours", tr("Power-on hours"), tr(" h"));
    addMetric(nvme, "unsafe_shutdowns", tr("Unsafe shutdowns"));
    addMetric(nvme, "media_errors", tr("Media and data integrity errors"));
    addMetric(nvme, "num_err_log_entries", tr("Error log entries"));
    addMetric(data, "scsi_grown_defect_list", tr("Grown defect list"));
    const auto scsi = data.value("scsi_error_counter_log").toObject();
    addMetric(scsi.value("read").toObject(), "total_uncorrected_errors", tr("Uncorrected read errors"));
    addMetric(scsi.value("write").toObject(), "total_uncorrected_errors", tr("Uncorrected write errors"));

    QStringList messages;
    if (!exited) {
        messages << tr("smartctl terminated unexpectedly.");
    }
    for (const auto& entry : meta.value("messages").toArray()) {
        const auto message = entry.toObject().value("string").toString();
        if (!message.isEmpty() && !messages.contains(message)) {
            messages << message;
        }
    }
    if (!report.isObject() || exitCode != 0) {
        messages << tr("smartctl exit code: %1. See Raw report for details.").arg(exitCode);
    } else if (m_attributes->topLevelItemCount() == 0) {
        messages << tr("No SMART attributes were reported by this device.");
    }
    setMessage(messages.join(QLatin1Char('\n')));
}
