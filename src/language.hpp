#pragma once

#include <QTranslator>

class QWidget;

class Language {
public:
    void load();
    static bool choose(QWidget* parent);

private:
    QTranslator m_qt;
    QTranslator m_application;
};
