#include "hosting/Hosting.h"
#include "mainwindow/MainWindow.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QSettings>
#include <QStyleFactory>

static void setupIdentityAndSettings(bool migrate)
{
    QCoreApplication::setApplicationName(QStringLiteral("GitDesk Qt"));
    QCoreApplication::setOrganizationName(QStringLiteral("GitDeskQt"));
    QCoreApplication::setApplicationVersion(QStringLiteral(GITDESK_VERSION));
    // Settings live in a plain INI file (Windows: %APPDATA%\GitDeskQt, Linux: ~/.config/GitDeskQt).
    // GITDESK_CONFIG_DIR points it elsewhere, e.g. for tests that must not touch the real settings.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    const QString configDir = qEnvironmentVariable("GITDESK_CONFIG_DIR");
    if (!configDir.isEmpty()) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, configDir);
        return;
    }
#ifdef Q_OS_WIN
    if (migrate) {
        // One-time move from the registry, where versions before 0.2 stored their settings.
        QSettings ini;
        QSettings reg(QSettings::NativeFormat, QSettings::UserScope, QCoreApplication::organizationName(),
                      QCoreApplication::applicationName());
        if (ini.allKeys().isEmpty() && !reg.allKeys().isEmpty()) {
            const QStringList keys = reg.allKeys();
            for (const QString &k : keys)
                ini.setValue(k, reg.value(k));
        }
    }
#else
    Q_UNUSED(migrate)
#endif
}

int main(int argc, char *argv[])
{
    // git runs this executable as GIT_ASKPASS to get the token of a connected account.
    if (Hosting::isAskPassInvocation()) {
        QCoreApplication app(argc, argv);
        setupIdentityAndSettings(false);
        return Hosting::runAskPass(argc, argv);
    }

    QApplication app(argc, argv);
    setupIdentityAndSettings(true);
    QApplication::setDesktopFileName(QStringLiteral("gitdesk-qt")); // Wayland/X11 window grouping
    // Fusion looks the same on Windows, Linux and macOS; colors come from Theme.
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    QIcon appIcon;
    for (int size : {16, 24, 32, 48, 64, 128, 256})
        appIcon.addFile(QStringLiteral(":/ui/icons/gitdesk-qt-%1.png").arg(size), QSize(size, size));
    QApplication::setWindowIcon(appIcon);
    QGuiApplication::setDesktopFileName(QStringLiteral("gitdesk-qt")); // Wayland: match the .desktop icon

#ifdef Q_OS_WIN
    QFont f(QStringLiteral("Segoe UI"));
    f.setPointSizeF(9.5);
    QApplication::setFont(f);
#endif

    // "GitDeskQt <folder>" opens that repository (e.g. from a file manager or a terminal).
    QString repo;
    for (const QString &arg : app.arguments().mid(1))
        if (!arg.startsWith(QLatin1Char('-')) && QFileInfo(arg).isDir()) {
            repo = QFileInfo(arg).absoluteFilePath();
            break;
        }
    auto *w = new MainWindow(repo, true);
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->show();
    return app.exec();
}
