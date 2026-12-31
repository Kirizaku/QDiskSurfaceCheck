#include "language.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QLibraryInfo>
#include <QLocale>
#include <QStandardPaths>
#include <QSettings>
#include <QVBoxLayout>

#include <memory>

namespace {

std::unique_ptr<QSettings> settings() {
#ifdef Q_OS_LINUX
    auto directory = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (directory.isEmpty()) directory = QDir::homePath() + QStringLiteral("/.config");
    directory += QStringLiteral("/QDiskSurfaceCheck");
    QDir().mkpath(directory);
    return std::make_unique<QSettings>(directory + QStringLiteral("/settings.ini"), QSettings::IniFormat);
#else
    return std::make_unique<QSettings>();
#endif
}

QString preference() {
    return settings()->value(QStringLiteral("language"), QStringLiteral("system")).toString();
}

QString selectedLanguage() {
    const auto saved = preference();
    if (saved == QStringLiteral("en") || saved == QStringLiteral("ru")) {
        return saved;
    }
    for (const auto& language : QLocale::system().uiLanguages()) {
        switch (QLocale(language).language()) {
        case QLocale::Russian: return QStringLiteral("ru");
        case QLocale::English: return QStringLiteral("en");
        default: break;
        }
    }
    return QStringLiteral("en");
}

} // namespace

void Language::load() {
    const auto language = selectedLanguage();
    if (language == QStringLiteral("en")) {
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const auto path = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
#else
    const auto path = QLibraryInfo::location(QLibraryInfo::TranslationsPath);
#endif
    if (m_qt.load(QStringLiteral("qtbase_") + language, path)) {
        qApp->installTranslator(&m_qt);
    }
    if (m_application.load(QStringLiteral(":/i18n/qdisk_") + language + QStringLiteral(".qm"))) {
        qApp->installTranslator(&m_application);
    }
}

bool Language::choose(QWidget* parent) {
    const auto previous = preference();
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Language"));

    auto* layout = new QVBoxLayout(&dialog);
    auto* languages = new QComboBox;
    languages->addItem(QObject::tr("System default"), QStringLiteral("system"));
    languages->addItem(QStringLiteral("English"), QStringLiteral("en"));
    languages->addItem(QStringLiteral("Русский"), QStringLiteral("ru"));
    languages->setCurrentIndex(qMax(0, languages->findData(preference())));
    layout->addWidget(languages);
    layout->addWidget(new QLabel(QObject::tr("The language selection requires an application restart")));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setText(QObject::tr("Save"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QObject::tr("Cancel"));
    layout->addWidget(buttons);
    layout->setSizeConstraint(QLayout::SetFixedSize);
    dialog.adjustSize();
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) return false;
    const auto selected = languages->currentData().toString();
    if (selected == previous) return false;
    auto config = settings();
    config->setValue(QStringLiteral("language"), selected);
    config->sync();

    QMessageBox restart(parent);
    restart.setWindowTitle(QObject::tr("Restart Required"));
    restart.setText(QObject::tr("The selected language will be used after restarting QDisk Surface Check."));
    auto* restartNow = restart.addButton(QObject::tr("Restart Now"), QMessageBox::AcceptRole);
    restart.addButton(QObject::tr("Later"), QMessageBox::RejectRole);
    restart.exec();
    return restart.clickedButton() == restartNow;
}
