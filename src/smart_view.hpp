#pragma once

#include <QWidget>
#include <QCoreApplication>

class QLabel;
class QPlainTextEdit;
class QTabWidget;
class QTreeWidget;

class SmartView final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(SmartView)
public:
    explicit SmartView(QWidget* parent = nullptr);

    void clear();
    void setMessage(const QString& message);
    void showReport(const QByteArray& output, const QByteArray& diagnostics, int exitCode, bool exited);

private:
    QLabel* m_model;
    QLabel* m_health;
    QLabel* m_endurance;
    QLabel* m_temperature;
    QLabel* m_identity[4];
    QLabel* m_usage[4];
    QLabel* m_message;
    QTabWidget* m_tabs;
    QTreeWidget* m_attributes;
    QPlainTextEdit* m_raw;
};
